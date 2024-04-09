/*
	This file is part of NODES and is licensed under the terms contained in the COPYING file.

	Copyright (C) 2024 Barcelona Supercomputing Center (BSC)
*/

#include <nodes/blocking.h>

#include "DataAccessRegistration.hpp"
#include "TaskiterDelegationQueue.hpp"
#include "TaskiterGraph.hpp"

bool TaskiterDelegationQueue::processOutstandingRequests()
{
	DelegationRequest req;

	while (_queue.pop(req)) {
		switch(req._type) {
			case DelegationRequestAddAccess:
				assert(req._task != nullptr);
				assert(req._access != nullptr);
				_parent->performTaskAccessRegistration(req._task, req._access);
				break;
			case DelegationRequestAddTask:
				assert(req._task != nullptr);
				_parent->performTaskRegistration(req._task);
				break;
			case DelegationRequestUnroll:
				assert(req._task != nullptr);
				_parent->performUnrollInsert(req._task);
				break;
			case DelegationRequestProcess:
				return false;
		}
	}

	return true;
}

bool TaskiterDelegationQueue::pollingService()
{
	std::lock_guard<SpinLock> guard(_processorLock);

	return processOutstandingRequests();
}

TaskiterDelegationQueue::TaskiterDelegationQueue(TaskiterGraph *parent) :
	_queue(1024),
	_parent(parent)
{
	// Spawn a polling task to process requests
	parent->spawnLambda([this]() {
		while (pollingService()) {
			nanos6_wait_for(100);
		}

		_parent->process();
		_parent->setTaskDegree();
		_parent->postProcess();
	}, [](){}, "Taskiter Offload", true);
}
