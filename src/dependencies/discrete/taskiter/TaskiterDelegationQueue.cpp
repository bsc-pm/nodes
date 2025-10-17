/*
	This file is part of NODES and is licensed under the terms contained in the COPYING file.

	Copyright (C) 2024-2025 Barcelona Supercomputing Center (BSC)
*/

#include <nodes/blocking.h>

#include "DataAccessRegistration.hpp"
#include "instrument/OVNIInstrumentation.hpp"
#include "TaskiterDelegationQueue.hpp"
#include "TaskiterGraph.hpp"

// UN OFFLOADING SERVICE PER NUMA DOMAIN

ConfigVariable<bool> TaskiterDelegationQueue::_offloadRegistration("taskiter.offload_registration");

bool TaskiterDelegationQueue::processOneRequest(DelegationRequest &req)
{
	switch(req._type) {
		case DelegationRequestAddAccess:
			assert(req._task != nullptr);
			assert(req._access != nullptr);
			Instrument::enterTaskiterRegisterAccess();
			_parent->performTaskAccessRegistration(req._task, req._access);
			Instrument::exitTaskiterRegisterAccess();
			break;
		case DelegationRequestAddTask:
			assert(req._task != nullptr);
			Instrument::enterTaskiterRegisterTask();
			_parent->performTaskRegistration(req._task);
			Instrument::exitTaskiterRegisterTask();
			break;
		case DelegationRequestUnroll:
			assert(req._task != nullptr);
			_parent->performUnrollInsert(req._task);
			break;
		case DelegationRequestProcess:
			_parent->launchOneIteration();

			Instrument::enterTaskiterOptimize();
			_parent->process();
			Instrument::exitTaskiterOptimize();
			Instrument::enterTaskiterTransform();
			_parent->setTaskDegree();
			Instrument::exitTaskiterTransform();
			Instrument::enterTaskiterOptimize();
			_parent->postProcess();
			Instrument::exitTaskiterOptimize();
			return false;
		case DelegationRequestCancel:
			_parent->cleanupSingleIterationTaskiter();
			return false;
	}

	return true;
}

bool TaskiterDelegationQueue::processOutstandingRequests()
{
	DelegationRequest req;

	while (_queue.pop(req)) {
		if (!processOneRequest(req))
			return false;
	}

	return true;
}

bool TaskiterDelegationQueue::pollingService()
{
	std::lock_guard<SpinLock> guard(_processorLock);

	return processOutstandingRequests();
}

TaskiterDelegationQueue::TaskiterDelegationQueue(TaskiterGraph *parent, TaskMetadata *parentTaskiter) :
	_queue(65536),
	_parent(parent)
{
	// Prevent deletion while running
	parentTaskiter->increaseRemovalBlockingCount();

	// Spawn a polling task to process requests
	if (_offloadRegistration.getValue()) {
		parent->spawnLambda([this, parentTaskiter]() {
			while (pollingService()) {
				nanos6_wait_for(100);
			}

			if (parentTaskiter->decreaseRemovalBlockingCount())
				TaskFinalization::disposeTask(parentTaskiter);
		}, [](){}, "Taskiter Offload", true);
	}
}
