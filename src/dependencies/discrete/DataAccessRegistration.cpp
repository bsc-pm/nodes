/*
	This file is part of NODES and is licensed under the terms contained in the COPYING file.

	Copyright (C) 2021-2025 Barcelona Supercomputing Center (BSC)
*/

#include <cassert>
#include <mutex>

#include <nosv.h>

#include "BottomMapEntry.hpp"
#include "CommutativeSemaphore.hpp"
#include "CPUDependencyData.hpp"
#include "DataAccessRegistration.hpp"
#include "TaskDataAccesses.hpp"
#include "TaskiterReductionInfo.hpp"
#include "common/ErrorHandler.hpp"
#include "instrument/OVNIInstrumentation.hpp"
#include "memory/ObjectAllocator.hpp"
#include "system/TaskFinalization.hpp"
#include "taskiter/TaskiterGraph.hpp"
#include "tasks/TaskiterMetadata.hpp"
#include "tasks/TaskMetadata.hpp"


#define __unused __attribute__((unused))

#pragma GCC visibility push(hidden)


class ComputePlace;

namespace DataAccessRegistration {

	typedef TaskDataAccesses::bottom_map_t bottom_map_t;

	static inline void insertAccesses(TaskMetadata *task, CPUDependencyData &hpDependencyData);

	static inline ReductionInfo *allocateReductionInfo(
		DataAccessType &dataAccessType, reduction_index_t reductionIndex,
		reduction_type_and_operator_index_t reductionTypeAndOpIndex,
		void *address, const size_t length, const TaskMetadata &task);

	static inline void releaseReductionInfo(ReductionInfo *info);

	static inline void decreaseDeletableCountOrDelete(TaskMetadata *originator,
		CPUDependencyData &hpDependencyData);

	//! Process all the originators that have become ready
	static inline void processSatisfiedOriginators(CPUDependencyData &hpDependencyData, bool fromBusyThread)
	{
		// In NODES the last task is the immediate successor.
		// This differs from the Nanos6 runtime where we choose the first task with highest priority.
		// This implementation choice has been taken because it allows an easier implementation of
		// mechanisms that want to control the immediate successor, such as taskiter optimizations
		for (int i = 0; i < nanos6_device_t::nanos6_device_type_num; ++i) {
			auto &list = hpDependencyData.getSatisfiedOriginators(i);
			const size_t size = list.size();
			if (size > 0) {
				TaskMetadata **taskArray = list.getArray();

				for (size_t j = 0; j < size - 1; ++j) {
					if (int err = nosv_submit(taskArray[j]->getTaskHandle(), NOSV_SUBMIT_NONE))
						ErrorHandler::fail("nosv_submit failed: ", nosv_get_error_string(err));
				}

				int immediateFlags = fromBusyThread ? NOSV_SUBMIT_NONE : NOSV_SUBMIT_IMMEDIATE;

				if (int err = nosv_submit(taskArray[size - 1]->getTaskHandle(), immediateFlags))
					ErrorHandler::fail("nosv_submit failed: ", nosv_get_error_string(err));
			}
		}

		hpDependencyData.clearSatisfiedOriginators();

		for (TaskMetadata *originator : hpDependencyData._satisfiedCommutativeOriginators) {
			if (int err = nosv_submit(originator->getTaskHandle(), NOSV_SUBMIT_NONE))
				ErrorHandler::fail("nosv_submit failed: ", nosv_get_error_string(err));
		}

		hpDependencyData._satisfiedCommutativeOriginators.clear();
	}

	static inline void processDeletableOriginators(CPUDependencyData &hpDependencyData)
	{
		// As there is no "task garbage collection", the runtime will only
		// destruct the tasks for us if we mark them as not needed on the
		// unregisterTaskDataAccesses call, so this takes care on tasks ended anywhere else

		auto &list = hpDependencyData.getDeletableOriginators();

		for (size_t t = 0; t < list.size(); ++t) {
			TaskMetadata *deletableOriginator = list.get(t);
			assert(deletableOriginator != nullptr);

			TaskFinalization::disposeTask(deletableOriginator);
		}

		hpDependencyData.clearDeletableOriginators();
	}

	static inline void satisfyTask(TaskMetadata *task, CPUDependencyData &hpDependencyData, bool fromBusyThread)
	{
		assert(task != nullptr);

		if (task->decreasePredecessors()) {
			TaskDataAccesses &accessStruct = task->getTaskDataAccesses();
			if (accessStruct._commutativeMask.any() && !CommutativeSemaphore::registerTask(task)) {
				return;
			}

			hpDependencyData.addSatisfiedOriginator(task);

			if (hpDependencyData.fullSatisfiedOriginators()) {
				processSatisfiedOriginators(hpDependencyData, fromBusyThread);
			}
		}
	}

	static inline DataAccessType combineTypes(DataAccessType type1, DataAccessType type2)
	{
		if (type1 == type2) {
			return type1;
		}

		return READWRITE_ACCESS_TYPE;
	}

	static inline void upgradeAccess(DataAccess *access, DataAccessType newType, bool weak)
	{
		DataAccessType oldType = access->getType();

		// Let's not allow combining reductions with other types as it causes problems
		assert((oldType != REDUCTION_ACCESS_TYPE && newType != REDUCTION_ACCESS_TYPE) || (newType == oldType));

		access->setType(combineTypes(oldType, newType));

		// ! weak + weak = !weak :)
		if (access->isWeak() && !weak)
			access->setWeak(false);
	}

	void registerTaskDataAccess(
		TaskMetadata *task, DataAccessType accessType, bool weak, void *address, size_t length,
		reduction_type_and_operator_index_t reductionTypeAndOperatorIndex,
		reduction_index_t reductionIndex, int symbolIndex)
	{
		Instrument::enterRegisterAccesses();

		// This is called once per access in the task and it's purpose is to initialize our DataAccess structure with the
		// arguments of this function. No dependency registration is done here, and this call precedes the "registerTaskDataAccesses"
		// one. All the access structs are constructed in-place in the task array, to prevent allocations.

		assert(task != nullptr);
		assert(address != nullptr);
		assert(length > 0);

		TaskDataAccesses &accessStruct = task->getTaskDataAccesses();
		assert(!accessStruct.hasBeenDeleted());

		bool alreadyExisting;
		DataAccess *access = accessStruct.allocateAccess(address, accessType, task, length, weak, alreadyExisting);
		if (!alreadyExisting) {
			if (!weak) {
				accessStruct.incrementTotalDataSize(length);
			}

			if (accessType == REDUCTION_ACCESS_TYPE) {
				access->setReductionOperator(reductionTypeAndOperatorIndex);
				access->setReductionIndex(reductionIndex);
			}
		} else {
			upgradeAccess(access, accessType, weak);
		}

		access->addToSymbol(symbolIndex);

		// Tuning the number of deps of child taskloops
		task->increaseMaxChildDependencies();

		Instrument::exitRegisterAccesses();
	}

	void propagateMessages(
		CPUDependencyData &hpDependencyData,
		mailbox_t &mailBox,
		ReductionInfo *originalReductionInfo,
		bool fromBusyThread)
	{
		DataAccessMessage next;

		while (!mailBox.empty()) {
			next = mailBox.top();
			mailBox.pop();

			assert(next.from != nullptr);

			if (next.to != nullptr && next.flagsForNext) {
				if (next.to->apply(next, mailBox)) {
					TaskMetadata *task = next.to->getOriginator();
					TaskDataAccesses &accessStruct = task->getTaskDataAccesses();
					assert(!accessStruct.hasBeenDeleted());
					assert(next.to != next.from);

					decreaseDeletableCountOrDelete(task, hpDependencyData);
				}
			}

			bool dispose = false;

			if (next.schedule) {
				TaskMetadata *task = next.from->getOriginator();
				TaskDataAccesses &accessStruct = task->getTaskDataAccesses();
				assert(!accessStruct.hasBeenDeleted());

				satisfyTask(task, hpDependencyData, fromBusyThread);
			}

			if (next.combine) {
				TaskMetadata *task = next.from->getOriginator();
				TaskDataAccesses &accessStruct = task->getTaskDataAccesses();
				assert(!accessStruct.hasBeenDeleted());

				ReductionInfo *reductionInfo = next.from->getReductionInfo();
				assert(reductionInfo != nullptr);

				if (reductionInfo != originalReductionInfo) {
					if (reductionInfo->incrementUnregisteredAccesses()) {
						releaseReductionInfo(reductionInfo);
					}
					originalReductionInfo = reductionInfo;
				}
			}

			if (next.flagsAfterPropagation) {
				TaskMetadata *task = next.from->getOriginator();
				TaskDataAccesses &accessStruct = task->getTaskDataAccesses();
				assert(!accessStruct.hasBeenDeleted());

				dispose = next.from->applyPropagated(next);
			}

			if (dispose) {
				TaskMetadata *task = next.from->getOriginator();
				TaskDataAccesses &accessStruct = task->getTaskDataAccesses();
				assert(!accessStruct.hasBeenDeleted());

				decreaseDeletableCountOrDelete(task, hpDependencyData);
			}
		}
	}

	void finalizeDataAccess(TaskMetadata *task, DataAccess *access, void *address, CPUDependencyData &hpDependencyData, bool fromBusyThread)
	{
		DataAccessType originalAccessType = access->getType();

		// No race, the parent is finished so all childs must be registered by now
		DataAccess *childAccess = access->getChild();
		ReductionInfo *reductionInfo = nullptr;

		mailbox_t &mailBox = hpDependencyData._mailBox;
		assert(mailBox.empty());

		access_flags_t flagsToSet = ACCESS_UNREGISTERED;

		if (childAccess == nullptr) {
			flagsToSet |= (ACCESS_CHILD_WRITE_DONE | ACCESS_CHILD_READ_DONE | ACCESS_CHILD_CONCURRENT_DONE | ACCESS_CHILD_COMMUTATIVE_DONE);
		} else {
			// Place ourselves as successors of the last access.
			DataAccess *lastChild = nullptr;

			TaskDataAccesses &taskAccesses = task->getTaskDataAccesses();
			assert(!taskAccesses.hasBeenDeleted());

			bottom_map_t &bottomMap = taskAccesses._subaccessBottomMap;
			bottom_map_t::iterator itMap = bottomMap.find(address);
			assert(itMap != bottomMap.end());

			BottomMapEntry &node = itMap->second;
			lastChild = node._access;
			assert(lastChild != nullptr);

			lastChild->setSuccessor(access);
			DataAccessMessage m = lastChild->applySingle(ACCESS_HASNEXT | ACCESS_NEXTISPARENT, mailBox);
			__attribute__((unused)) DataAccessMessage m_debug = access->applySingle(m.flagsForNext, mailBox);
			assert(!(m_debug.flagsForNext));
			lastChild->applyPropagated(m);
		}

		if (originalAccessType == REDUCTION_ACCESS_TYPE) {
			reductionInfo = access->getReductionInfo();
			assert(reductionInfo != nullptr);

			if (reductionInfo->incrementUnregisteredAccesses()) {
				releaseReductionInfo(reductionInfo);
			}
		}

		// No need to worry here because no other thread can destroy this access, since we have to
		// finish unregistering all accesses before that can happen.
		DataAccessMessage message;
		message.to = message.from = access;
		message.flagsForNext = flagsToSet;
		bool dispose = access->apply(message, mailBox);

		if (!mailBox.empty()) {
			propagateMessages(hpDependencyData, mailBox, reductionInfo, fromBusyThread);
			assert(!dispose);
		} else if (dispose) {
			decreaseDeletableCountOrDelete(task, hpDependencyData);
		}
	}

	bool registerTaskDataAccesses(TaskMetadata *task, CPUDependencyData &hpDependencyData)
	{
		// This is called once per task, and will create all the dependencies in
		// register_depinfo, to later insert them into the chain in the insertAccesses call
		assert(task != nullptr);

#ifndef NDEBUG
		{
			bool alreadyTaken = false;
			assert(hpDependencyData._inUse.compare_exchange_strong(alreadyTaken, true));
		}
#endif

		// Temporarily add two phantom predecessors to the task, to prevent it being scheduled during dependency
		// registration.
		// Adding one is not enough, since we perform registration by introducing the access into
		// the dependency chain (making it visible to other tasks), and later we decide if it blocks current execution,
		// increasing the number of predecessors. If we only add one, a different thread could satisfy the access
		// between its insertion in the chain and the increase of predecessors, reaching 0 and scheduling the task
		// before registration actually finishes.
		// Later we will remove both phantom predecessors, and check if there are any remaining blockers.
		task->increasePredecessors(2);

		// This part creates the DataAccesses and inserts it to dependency system
		task->registerDependencies();

		insertAccesses(task, hpDependencyData);

		TaskDataAccesses &accessStructures = task->getTaskDataAccesses();
		assert(!accessStructures.hasBeenDeleted());

		if (accessStructures.hasDataAccesses()) {
			task->increaseRemovalBlockingCount();
		}

		processSatisfiedOriginators(hpDependencyData, true);
		processDeletableOriginators(hpDependencyData);

#ifndef NDEBUG
		{
			bool alreadyTaken = true;
			assert(hpDependencyData._inUse.compare_exchange_strong(alreadyTaken, false));
		}
#endif

		// Remove phantom predecessors
		bool ready = task->decreasePredecessors(2);

		// Commutative accesses have to acquire the commutative region
		if (ready && accessStructures._commutativeMask.any()) {
			ready = CommutativeSemaphore::registerTask(task);
		}

		return ready;
	}

	inline void finalizeChildTaskAccesses(TaskDataAccesses &accessStruct, CPUDependencyData &hpDependencyData)
	{
		bottom_map_t &bottomMap = accessStruct._subaccessBottomMap;
		for (bottom_map_t::iterator itMap = bottomMap.begin(); itMap != bottomMap.end(); itMap++) {
			DataAccess *access = itMap->second._access;
			assert(access != nullptr);

			DataAccessMessage m;
			m.from = m.to = access;
			m.flagsAfterPropagation = ACCESS_PARENT_DONE;
			if (access->applyPropagated(m)) {
				decreaseDeletableCountOrDelete(access->getOriginator(), hpDependencyData);
			}

			ReductionInfo *reductionInfo = itMap->second._reductionInfo;
			if (reductionInfo != nullptr) {
				// We cannot close this in case we had a weak reduction
				DataAccess *parentAccess = accessStruct.findAccess(itMap->first);

				if (parentAccess == nullptr || parentAccess->getType() != REDUCTION_ACCESS_TYPE) {
					assert(!reductionInfo->finished());
					if (reductionInfo->markAsClosed()) {
						releaseReductionInfo(reductionInfo);
					}

					itMap->second._reductionInfo = nullptr;
				} else {
					assert(parentAccess->isWeak());
				}
			}
		}
	}

	bool unregisterTaskDataAccesses(TaskMetadata *task, CPUDependencyData &hpDependencyData, bool fromBusyThread)
	{
		Instrument::enterUnregisterAccesses();

		assert(task != nullptr);

		TaskDataAccesses &accessStruct = task->getTaskDataAccesses();
		assert(!accessStruct.hasBeenDeleted());
		assert(hpDependencyData._mailBox.empty());

		TaskMetadata *parentTask = task->getParent();
		const bool taskiterChild = parentTask && parentTask->isTaskiter();

#ifndef NDEBUG
		{
			bool alreadyTaken = false;
			assert(hpDependencyData._inUse.compare_exchange_strong(alreadyTaken, true));
		}
#endif

		if (taskiterChild) {
			finalizeChildTaskAccesses(accessStruct, hpDependencyData);
			accessStruct._subaccessBottomMap.clear();
			processDeletableOriginators(hpDependencyData);
		}

		if (taskiterChild && task->getOriginalPrecessorCount() >= 0) {
			TaskiterMetadata *taskiter = (TaskiterMetadata *)parentTask;
			TaskiterGraph &graph = taskiter->getGraph();

			if (taskiter->cancelled()) {
				// Nevermind, we cancelled the taskiter
#ifndef NDEBUG
				{
					bool alreadyTaken = true;
					assert(hpDependencyData._inUse.compare_exchange_strong(alreadyTaken, false));
				}
#endif
				Instrument::exitUnregisterAccesses();
				return true;
			}

			bool keepIterating = task->decreaseIterations();
			if (keepIterating) {
				task->increaseRemovalBlockingCount();
				task->increaseReleaseCount();

				if (graph.isProcessed()) {
					if (task->getOriginalPrecessorCount() == 0) {
						hpDependencyData.addSatisfiedOriginator(task);
						assert(!hpDependencyData.fullSatisfiedOriginators());
					} else {
						task->increasePredecessors(task->getOriginalPrecessorCount());
					}
				} else {
					// Single step mode
					keepIterating = false;
				}
			}

			if (!task->getGroup()) {
				graph.applySuccessors(task, keepIterating,
					// Do this for each successor
					[&](TaskMetadata *successor) {
						satisfyTask(successor, hpDependencyData, fromBusyThread);
					},
					taskiter->isCancellationDelayed()
				);
			}

			processSatisfiedOriginators(hpDependencyData, fromBusyThread);

#ifndef NDEBUG
			{
				bool alreadyTaken = true;
				assert(hpDependencyData._inUse.compare_exchange_strong(alreadyTaken, false));
			}
#endif

			Instrument::exitUnregisterAccesses();
			return !keepIterating;
		}

		if (accessStruct.hasDataAccesses()) {
			// Release dependencies of all my accesses
			accessStruct.forAll([&](void *address, DataAccess *access) -> bool {
				// Skip if released
				if (!access->isReleased()) {
					finalizeDataAccess(task, access, address, hpDependencyData, fromBusyThread);
				}

				return true;
			});
		}

		finalizeChildTaskAccesses(accessStruct, hpDependencyData);

		// Release commutative mask. The order is important, as this will add satisfied originators
		if (accessStruct._commutativeMask.any())
			CommutativeSemaphore::releaseTask(task, hpDependencyData);

		if (accessStruct.hasDataAccesses()) {
			// All TaskDataAccesses have a deletableCount of 1 for default, so this will return true unless
			// some read/reduction accesses have increased this as well because the task cannot be deleted yet.
			// It also plays an important role in ensuring that a task will not be deleted by another one while
			// it's performing the dependency release

			if (accessStruct.decreaseDeletableCount()) {
				task->decreaseRemovalBlockingCount();
			}
		}

		processSatisfiedOriginators(hpDependencyData, fromBusyThread);
		processDeletableOriginators(hpDependencyData);

#ifndef NDEBUG
		{
			bool alreadyTaken = true;
			assert(hpDependencyData._inUse.compare_exchange_strong(alreadyTaken, false));
		}
#endif

		if (taskiterChild) {
			TaskiterMetadata *taskiter = (TaskiterMetadata *)parentTask;
			size_t iterationCount = taskiter->getIterationCount();
			task->setIterationCount(iterationCount);

			if (iterationCount > 1) {
				task->increaseReleaseCount();
				task->incrementOriginalPredecessorCount();
			}

			// No matter what, keep tasks allocated until processing is done
			task->increaseRemovalBlockingCount();
		}

		Instrument::exitUnregisterAccesses();

		return true;
	}

	static inline void closeBottomReductions(TaskMetadata *task)
	{
		TaskDataAccesses &accessStruct = task->getTaskDataAccesses();
		assert(!accessStruct.hasBeenDeleted());

		bottom_map_t &bottomMap = accessStruct._subaccessBottomMap;
		for (bottom_map_t::iterator itMap = bottomMap.begin(); itMap != bottomMap.end(); itMap++) {
			ReductionInfo *reductionInfo = itMap->second._reductionInfo;

			if (reductionInfo != nullptr) {
				DataAccess *parentAccess = accessStruct.findAccess(itMap->first);

				if (parentAccess == nullptr || parentAccess->getType() != REDUCTION_ACCESS_TYPE) {
					assert(!reductionInfo->finished());
					if (reductionInfo->markAsClosed())
						releaseReductionInfo(reductionInfo);

					itMap->second._reductionInfo = nullptr;
				} else {
					assert(parentAccess->isWeak());
				}
			}
		}
	}

	void handleEnterTaskwait(TaskMetadata *task)
	{
		assert(task != nullptr);

		closeBottomReductions(task);
	}

	static inline void processTaskIter(TaskiterMetadata *taskiter, TaskiterGraph &graph)
	{
		// Reset waiting
		taskiter->setDelayedRelease(true);
		taskiter->increaseReleaseCount();

		// We need to set the child count to the number of tasks.
		// We add 1 for each child task, but then remove one because the count
		// is increased always when leaving the handleEnterTaskwait
		taskiter->increaseWakeUpCount(graph.getNumTasks() - 1);

		if (taskiter->isWhile()) {
			// Add count for the control tasks, except one, as it is implicitly added when
			// we generate the last control task
			taskiter->increaseWakeUpCount(taskiter->getUnroll() - 1);
			// Create an implicit control task
			TaskMetadata *controlTask = taskiter->generateControlTask();
			// Use this after setting control
			graph.setLastControlTask(controlTask);
			// Here the control task should have been scheduled already
		}

		graph.markAsProcessable();
	}

	void handleExitTaskwait(TaskMetadata *task)
	{
		if (task->hasFinished() && task->isTaskiter()) {
			// At this point, as we have delayed dependency release, every child task has executed once, but
			// hasn't been deleted.
			// Thus, we can safely update their counters and dependencies, and re-launch them
			TaskiterMetadata *taskiter = (TaskiterMetadata *)task;
			TaskiterGraph &graph = taskiter->getGraph();

			if (graph.isProcessed()) {
				// We are on the second barrier, let it go through
			} else if (graph.isProcessing()) {
				// Have we single stepped over the taskiter limit?
				if (graph.getSingleSteppedIterations() >= taskiter->getIterationCount()) {
					graph.notifyFinalizationProcessing();
					return;
				}

				// Reset taskwait-related structures
				taskiter->setDelayedRelease(true);
				taskiter->increaseReleaseCount();
				taskiter->increaseWakeUpCount(graph.getNumTasks() - 1);
				if (taskiter->isWhile())
					taskiter->increaseWakeUpCount(taskiter->getUnroll());

				// Notify that one iteration has been executed
				// This will trigger the check to see if the graph has finished processing and thus can be adopted
				graph.executedOneIteration();
			} else if (taskiter->getIterationCount() > 1) {
				processTaskIter(taskiter, graph);
			} else {
				// Taskiter is cancelled after a single iteration
				// Clean-up must be done somewhere else
				graph.notifyFinalizationProcessing();
			}
		}
	}

	static inline void insertAccesses(TaskMetadata *task, CPUDependencyData &hpDependencyData)
	{
		TaskDataAccesses &accessStruct = task->getTaskDataAccesses();
		assert(!accessStruct.hasBeenDeleted());

		TaskMetadata *parentTask = task->getParent();
		assert(parentTask);
		TaskDataAccesses &parentAccessStruct = parentTask->getTaskDataAccesses();
		assert(!parentAccessStruct.hasBeenDeleted());

		const bool isTaskiterChild = parentTask->isTaskiter();

		mailbox_t &mailBox = hpDependencyData._mailBox;
		assert(mailBox.empty());

		// Default deletableCount of 1, plus one for each non-duplicate access
		accessStruct.increaseDeletableCount(1 + accessStruct.getRealAccessNumber());

		// Get all seqs
		accessStruct.forAll([&](void *address, DataAccess *access) -> bool {
			DataAccessType accessType = access->getType();
			ReductionInfo *reductionInfo = nullptr;
			DataAccess *predecessor = nullptr;
			bool weak = access->isWeak();

			bottom_map_t &addresses = parentAccessStruct._subaccessBottomMap;
			// Determine our predecessor safely, and maybe insert ourselves to the map.
			BottomMapEntry &entry = addresses[address];

			if (entry._access != nullptr) {
				// Element already exists.
				predecessor = entry._access;
			}
			entry._access = access;

			if (accessType == COMMUTATIVE_ACCESS_TYPE && !weak) {
				// Calculate commutative mask
				CommutativeSemaphore::combineMaskAndAddress(accessStruct._commutativeMask, address);
			}

			bool dispose = false;
			bool schedule = false;
			DataAccessMessage fromCurrent;
			DataAccess *parentAccess = nullptr;

			if (predecessor == nullptr) {
				if (!parentTask->isTaskiterChild())
					parentAccess = parentAccessStruct.findAccess(address);

				if (parentAccess != nullptr) {
					// In case we need to inherit reduction
					reductionInfo = parentAccess->getReductionInfo();
					// Check that if we got something the parent is weakreduction
					assert(reductionInfo == nullptr || parentAccess->isWeak());
				}
			}

			// Check if we're closing a reduction, or allocate one in case we need it.
			if (accessType == REDUCTION_ACCESS_TYPE) {
				// Note that that task has at least a reduction access
				task->setHasReduction();

				// Get the reduction info from the bottom map. If there is none, check
				// if our parent has one (for weak reductions)
				ReductionInfo *currentReductionInfo = entry._reductionInfo;
				reduction_type_and_operator_index_t typeAndOpIndex = access->getReductionOperator();
				size_t length = access->getLength();

				if (currentReductionInfo == nullptr) {
					currentReductionInfo = reductionInfo;
					// Inherited reductions must be equal
					assert(reductionInfo == nullptr ||
						(reductionInfo->getTypeAndOperatorIndex() == typeAndOpIndex && reductionInfo->getOriginalLength() == length));
				} else {
					reductionInfo = currentReductionInfo;
				}

				if (currentReductionInfo == nullptr ||
					currentReductionInfo->getTypeAndOperatorIndex() != typeAndOpIndex ||
					currentReductionInfo->getOriginalLength() != length) {
					currentReductionInfo = allocateReductionInfo(accessType, access->getReductionIndex(), typeAndOpIndex,
						address, length, *task);
				}

				currentReductionInfo->incrementRegisteredAccesses();
				entry._reductionInfo = currentReductionInfo;

				assert(currentReductionInfo != nullptr);
				assert(currentReductionInfo->getTypeAndOperatorIndex() == typeAndOpIndex);
				assert(currentReductionInfo->getOriginalLength() == length);
				assert(currentReductionInfo->getOriginalAddress() == address);

				access->setReductionInfo(currentReductionInfo);
			} else {
				reductionInfo = entry._reductionInfo;
				entry._reductionInfo = nullptr;
			}

			if (predecessor == nullptr) {
				if (parentAccess != nullptr) {
					parentAccess->setChild(access);

					DataAccessMessage message = parentAccess->applySingle(ACCESS_HASCHILD, mailBox);
					fromCurrent = access->applySingle(message.flagsForNext, mailBox);
					schedule = fromCurrent.schedule;
					assert(!(fromCurrent.flagsForNext));

					dispose = parentAccess->applyPropagated(message);
					assert(!dispose);

					if (dispose)
						decreaseDeletableCountOrDelete(parentTask, hpDependencyData);
				} else {
					schedule = true;
					fromCurrent = access->applySingle(
						ACCESS_READ_SATISFIED | ACCESS_WRITE_SATISFIED | ACCESS_CONCURRENT_SATISFIED | ACCESS_COMMUTATIVE_SATISFIED,
						mailBox);
				}
			} else {
				predecessor->setSuccessor(access);

				DataAccessMessage message = predecessor->applySingle(ACCESS_HASNEXT, mailBox);
				fromCurrent = access->applySingle(message.flagsForNext, mailBox);
				schedule = fromCurrent.schedule;
				assert(!(fromCurrent.flagsForNext));

				dispose = predecessor->applyPropagated(message);
				if (dispose)
					decreaseDeletableCountOrDelete(predecessor->getOriginator(), hpDependencyData);
			}

			if (fromCurrent.combine) {
				assert(access->getType() == REDUCTION_ACCESS_TYPE);
				assert(fromCurrent.flagsAfterPropagation == ACCESS_REDUCTION_COMBINED);
				ReductionInfo *current = access->getReductionInfo();
				if (current != reductionInfo) {
					dispose = current->incrementUnregisteredAccesses();
					assert(!dispose);
				}

				dispose = access->applyPropagated(fromCurrent);
				assert(!dispose);
			}

			if (reductionInfo != nullptr && access->getReductionInfo() != reductionInfo) {
				if (reductionInfo->markAsClosed())
					releaseReductionInfo(reductionInfo);
			}

			if (isTaskiterChild) {
				TaskiterMetadata *taskiter = (TaskiterMetadata *)parentTask;
				TaskiterGraph &graph = taskiter->getGraph();
				graph.addTaskAccess(task, access);
			}

			// Weaks and reductions always start
			if (accessType == REDUCTION_ACCESS_TYPE || weak)
				schedule = true;

			if (!schedule) {
				task->increasePredecessors();
			}

			return true; // Continue iteration
		});
	}

	static inline void releaseReductionInfo(ReductionInfo *info)
	{
		assert(info != nullptr);
		assert(info->finished());

		info->combine();

		if (info->isInTaskiter())
			info->reinitialize();
		else
			ObjectAllocator<ReductionInfo>::deleteObject(info);
	}

	static inline void decreaseDeletableCountOrDelete(TaskMetadata *originator,
		CPUDependencyData &hpDependencyData)
	{
		TaskDataAccesses &accessStruct = originator->getTaskDataAccesses();
		if (accessStruct.decreaseDeletableCount()) {
			if (originator->decreaseRemovalBlockingCount()) {
				hpDependencyData.addDeletableOriginator(originator);

				if (hpDependencyData.fullDeletableOriginators())
					processDeletableOriginators(hpDependencyData);
			}
		}
	}

	static inline ReductionInfo *allocateReductionInfo(
		__unused DataAccessType &dataAccessType, reduction_index_t reductionIndex,
		reduction_type_and_operator_index_t reductionTypeAndOpIndex,
		void *address, const size_t length, const TaskMetadata &task)
	{
		assert(dataAccessType == REDUCTION_ACCESS_TYPE);

		// Retreive the args block and taskinfo of the task
		nanos6_task_info_t *taskInfo = TaskMetadata::getTaskInfo(task.getTaskHandle());
		assert(taskInfo != nullptr);

		// Weakreductions are not supported enclosing a taskiter, but if they were, this may not
		// detect correctly the reinitialize case
		TaskMetadata *parentTask = task.getParent();
		const bool isTaskiterChild = parentTask && parentTask->isTaskiter();
		ReductionInfo *newReductionInfo;

		if (isTaskiterChild) {
			newReductionInfo = ObjectAllocator<TaskiterReductionInfo>::newObject(
				address, length,
				reductionTypeAndOpIndex,
				taskInfo->reduction_initializers[reductionIndex],
				taskInfo->reduction_combiners[reductionIndex],
				true
			);
		} else {
			newReductionInfo = ObjectAllocator<ReductionInfo>::newObject(
				address, length,
				reductionTypeAndOpIndex,
				taskInfo->reduction_initializers[reductionIndex],
				taskInfo->reduction_combiners[reductionIndex],
				false
			);
		}

		return newReductionInfo;
	}

	void combineTaskReductions(TaskMetadata *task, size_t cpuId)
	{
		assert(task != nullptr);

		TaskDataAccesses &accessStruct = task->getTaskDataAccesses();
		assert(!accessStruct.hasBeenDeleted());

		if (!accessStruct.hasDataAccesses())
			return;

		TaskMetadata *parentTask = task->getParent();
		const bool taskiterChild = parentTask && parentTask->isTaskiter();

		accessStruct.forAll([task, cpuId, taskiterChild](void *, DataAccess *access) -> bool {
			// Skip if released
			if (!taskiterChild && access->isReleased())
				return true;

			if (access->getType() == REDUCTION_ACCESS_TYPE && !access->isWeak()) {
				ReductionInfo *reductionInfo = access->getReductionInfo();
				reductionInfo->releaseSlotsInUse(task, cpuId);
			}

			return true;
		});
	}

	void translateReductionAddresses(TaskMetadata *task, size_t cpuId,
		nanos6_address_translation_entry_t *translationTable,
		int totalSymbols)
	{
		assert(task != nullptr);
		assert(translationTable != nullptr);

		// Initialize translationTable
		for (int i = 0; i < totalSymbols; ++i)
			translationTable[i] = {0, 0};

		TaskDataAccesses &accessStruct = task->getTaskDataAccesses();
		assert(!accessStruct.hasBeenDeleted());

		accessStruct.forAll([&](void *address, DataAccess *access) {
			if (access->getType() == REDUCTION_ACCESS_TYPE && !access->isWeak()) {
				ReductionInfo *reductionInfo = access->getReductionInfo();
				assert(reductionInfo != nullptr);

				void *translation = reductionInfo->getFreeSlot(task, cpuId);

				for (int j = 0; j < totalSymbols; ++j) {
					if (access->isInSymbol(j)) {
						translationTable[j] = {(size_t)address, (size_t)translation};
					}
				}
			}

			return true; // Continue iteration
		});
	}

	void releaseAccessRegion(
		TaskMetadata *task,
		void *address,
		DataAccessType accessType,
		bool weak,
		size_t cpuId,
		CPUDependencyData &hpDependencyData)
	{
		assert(task != nullptr);
		assert(hpDependencyData._mailBox.empty());

		TaskDataAccesses &accessStruct = task->getTaskDataAccesses();
		assert(!accessStruct.hasBeenDeleted());

#ifndef NDEBUG
		{
			bool alreadyTaken = false;
			assert(hpDependencyData._inUse.compare_exchange_strong(alreadyTaken, true));
		}
#endif

		// Partial release not supported inside a taskiter construct
		assert(task->getParent() && !task->getParent()->isTaskiter());

		if (accessStruct.hasDataAccesses()) {
			// Release dependencies of all my accesses
			DataAccess *access = accessStruct.findAccess(address);

			// Some unlikely sanity checks
			ErrorHandler::failIf(access == nullptr,
				"Attempt to release an access that was not originally registered in the task");

			ErrorHandler::failIf(access->getType() != accessType || access->isWeak() != weak,
				"It is not possible to partially release a dependence.");

			// Release reduction storage before finalizing, as we might delete the ReductionInfo later
			if (access->getType() == REDUCTION_ACCESS_TYPE && !access->isWeak()) {
				ReductionInfo *reductionInfo = access->getReductionInfo();
				assert(reductionInfo != nullptr);

				reductionInfo->releaseSlotsInUse(task, cpuId);
			}

			finalizeDataAccess(task, access, address, hpDependencyData, true);
		} else {
			ErrorHandler::fail("Attempt to release an access that was not originally registered in the task");
		}

		// Unfortunately, due to the CommutativeSemaphore implementation, we cannot release the commutative mask.
		// This is because it can be aliased between accesses, although if a counter was added for the number of
		// commutative accesses, it would be possible to find out how safe is it to release the mask.
		processSatisfiedOriginators(hpDependencyData, true);
		processDeletableOriginators(hpDependencyData);

#ifndef NDEBUG
		{
			bool alreadyTaken = true;
			assert(hpDependencyData._inUse.compare_exchange_strong(alreadyTaken, false));
		}
#endif
	}

	void releaseTaskwaitFragment(
		__attribute__((unused)) TaskMetadata *task,
		__attribute__((unused)) DataAccessRegion region,
		__attribute__((unused)) size_t cpuId,
		__attribute__((unused)) CPUDependencyData &hpDependencyData)
	{
		assert(false);
	}

	bool supportsDataTracking()
	{
		return true;
	}

} // namespace DataAccessRegistration

#pragma GCC visibility pop
