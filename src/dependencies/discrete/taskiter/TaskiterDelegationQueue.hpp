/*
	This file is part of NODES and is licensed under the terms contained in the COPYING file.

	Copyright (C) 2024-2025 Barcelona Supercomputing Center (BSC)
*/

#ifndef TASKITER_DELEGATION_QUEUE_HPP
#define TASKITER_DELEGATION_QUEUE_HPP

#include <atomic>
#include <boost/lockfree/spsc_queue.hpp>

#include "common/SpinLock.hpp"
#include "config/ConfigVariable.hpp"

struct TaskMetadata;
struct DataAccess;
class TaskiterGraph;

class TaskiterDelegationQueue {
public:
	enum DelegationRequestType {
		DelegationRequestAddTask,
		DelegationRequestAddAccess,
		DelegationRequestUnroll,
		DelegationRequestProcess,
		DelegationRequestCancel
	};

private:
	struct DelegationRequest {
		DelegationRequestType _type;
		TaskMetadata *_task;
		DataAccess *_access;
	};

	// Queue of tasks being delegated
	boost::lockfree::spsc_queue<DelegationRequest> _queue;
	SpinLock _processorLock;
	TaskiterGraph *_parent;

	bool processOneRequest(DelegationRequest &req);
	bool processOutstandingRequests();
	bool pollingService();

	static ConfigVariable<bool> _offloadRegistration;

public:
	TaskiterDelegationQueue(TaskiterGraph *parent, TaskMetadata *parentTaskiter);

	inline ~TaskiterDelegationQueue()
	{
	}

	inline void enqueueRequest(DelegationRequestType type, TaskMetadata *t, DataAccess *access)
	{
		DelegationRequest req = {
			._type = type,
			._task = t,
			._access = access
		};

		// It's important to note that, following this code, a creator will never process the request it's trying to push
		// This is intended, since that request may be to "process" the taskiter, which is something we want the pollingService
		// to do, as it will be able to then stop. Otherwise, we'd have to add another mechanism to notify the pollingService
		// that it has to end.
		if (_offloadRegistration.getValue()) {
			bool pushSuccessful = _queue.push(req);

			while (!pushSuccessful) {
				// Try to process tasks from the queue to empty it a bit
				if (_processorLock.tryLock()) {
					processOutstandingRequests();
					_processorLock.unlock();
				}

				pushSuccessful = _queue.push(req);
			}
		} else {
			processOneRequest(req);
		}
	}
};

#endif // TASKITER_DELEGATION_QUEUE_HPP
