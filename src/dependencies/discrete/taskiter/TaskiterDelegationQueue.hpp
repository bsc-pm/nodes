/*
	This file is part of NODES and is licensed under the terms contained in the COPYING file.

	Copyright (C) 2024 Barcelona Supercomputing Center (BSC)
*/

#ifndef TASKITER_DELEGATION_QUEUE_HPP
#define TASKITER_DELEGATION_QUEUE_HPP

#include <atomic>
#include <boost/lockfree/spsc_queue.hpp>

#include "common/SpinLock.hpp"

struct TaskMetadata;
struct DataAccess;
class TaskiterGraph;

class TaskiterDelegationQueue {
public:
	enum DelegationRequestType {
		DelegationRequestAddTask,
		DelegationRequestAddAccess,
		DelegationRequestUnroll,
		DelegationRequestProcess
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

	bool processOutstandingRequests();
	bool pollingService();


public:
	TaskiterDelegationQueue(TaskiterGraph *parent);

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

		bool pushSuccessful = _queue.push(req);

		while (!pushSuccessful) {
			// Try to process tasks from the queue to empty it a bit
			if (_processorLock.tryLock()) {
				processOutstandingRequests();
				_processorLock.unlock();
			}

			pushSuccessful = _queue.push(req);
		}
	}
};

#endif // TASKITER_DELEGATION_QUEUE_HPP