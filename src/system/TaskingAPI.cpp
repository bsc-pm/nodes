/*
	This file is part of NODES and is licensed under the terms contained in the COPYING file.

	Copyright (C) 2025 Barcelona Supercomputing Center (BSC)
*/

#include <atomic>
#include <cassert>
#include <mutex>

#include "TaskingAPI.hpp"
#include "TaskCreation.hpp"
#include "common/SpinLock.hpp"
#include "tasks/TaskInfo.hpp"

static nanos6_task_info_t _taskloopTaskinfo;
static nanos6_task_implementation_info_t _taskloopImplementation;
static nanos6_task_invocation_info_t _taskInvocationInfo = { "Internal NODES" };
static std::atomic<bool> _registeredTaskloopInfo;
static SpinLock _registrationLock;
ConfigVariable<bool> TaskingAPI::_enableInternalTasking("runtime.enable_internal_tasking");

struct TaskloopArgs {
	std::function<void(size_t, size_t)> _function;
	std::function<void()> _completionCallback;

	TaskloopArgs() :
		_function(),
		_completionCallback()
	{ }

	TaskloopArgs(const TaskloopArgs &) = default;

	TaskloopArgs(std::function<void(size_t, size_t)> const &f, std::function<void()> const &c) :
		_function(f),
		_completionCallback(c)
	{}

	~TaskloopArgs() = default;
};

static void runTaskLoop(void *args, void *bounds, nanos6_address_translation_entry_t *)
{
	nanos6_loop_bounds_t *loop_bounds = (nanos6_loop_bounds_t *) bounds;
	TaskloopArgs &taskloopArgs = *((TaskloopArgs *) args);
	taskloopArgs._function(loop_bounds->lower_bound, loop_bounds->upper_bound);
}

static void destroyTaskLoop(void *args)
{
	TaskloopArgs *taskloopArgs = (TaskloopArgs *) args;
	taskloopArgs->_completionCallback();
	taskloopArgs->~TaskloopArgs();
}

static void duplicateTaskloopArgsBlock(const void *originalArgsBlock, void **argsBlock)
{
	assert(*argsBlock != nullptr);
	const TaskloopArgs &originalArgs = *((TaskloopArgs *) originalArgsBlock);
	new ((TaskloopArgs *) *argsBlock) TaskloopArgs(originalArgs);
}

static inline void registerTaskloopInfoIfNeeded()
{
	if (_registeredTaskloopInfo.load(std::memory_order_relaxed))
		return;

	{
		std::lock_guard<SpinLock> guard(_registrationLock);

		// Re-check after locking
		if (_registeredTaskloopInfo.load(std::memory_order_relaxed))
				return;

		nanos6_task_info_t &taskInfo = _taskloopTaskinfo;
		// Ensure non-explicitely initialized fields are zeroed
		memset(&taskInfo, 0, sizeof(nanos6_task_info_t));

		// New task info
		taskInfo.implementations = &_taskloopImplementation;

		taskInfo.implementation_count = 1;
		taskInfo.implementations[0].run = runTaskLoop;
		taskInfo.implementations[0].device_type_id = nanos6_device_t::nanos6_host_device;
		taskInfo.register_depinfo = nullptr;
		taskInfo.destroy_args_block = destroyTaskLoop;
		taskInfo.implementations[0].task_type_label = "Spawned Taskloop";
		taskInfo.implementations[0].declaration_source = "Internal NODES";
		taskInfo.implementations[0].get_constraints = nullptr;
		taskInfo.duplicate_args_block = duplicateTaskloopArgsBlock;

		// Register the new task info
		TaskInfo::registerTaskInfo(&taskInfo);

		// Memory order will be given by the lock
		_registeredTaskloopInfo.store(true, std::memory_order_relaxed);
	}
}

void TaskingAPI::taskLoop(
	size_t lowerBound,
	size_t upperBound,
	size_t grainSize,
	const std::function<void(size_t, size_t)> &function,
	const std::function<void()> &completionCallback,
	bool fromUserCode)
{
	if (upperBound == lowerBound)
		return;

	assert(upperBound > lowerBound);

	if (!_enableInternalTasking.getValue() || TaskMetadata::getCurrentTask() == nullptr) {
		// Run sequentially
		function(lowerBound, upperBound);
		completionCallback();
		return;
	}

	registerTaskloopInfoIfNeeded();

	void *task = nullptr;
	TaskloopArgs *args = nullptr;
	nanos6_create_loop(&_taskloopTaskinfo, &_taskInvocationInfo, "Taskloop",
		sizeof(TaskloopArgs), (void **) &args, &task,
		nanos6_taskloop_task, 0,lowerBound, upperBound, grainSize, 0);

	assert(task != nullptr);
	assert(args != nullptr);

	new (args) TaskloopArgs(function, completionCallback);

	// Submit the task
	nanos6_submit_task(task);
}
