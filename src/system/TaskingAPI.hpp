/*
	This file is part of NODES and is licensed under the terms contained in the COPYING file.

	Copyright (C) 2025 Barcelona Supercomputing Center (BSC)
*/

#ifndef TASKING_API_HPP
#define TASKING_API_HPP

#include <functional>

#include <nodes.h>

#include "config/ConfigVariable.hpp"
#include "tasks/TaskMetadata.hpp"

// Internal tasking API, set of handlers to use OmpSs-2 from inside NODES
// without need to pass though the clang compiler.
// An important note is that the synchronization of the tasks spawned form this APIs to the main
// program is a responsability of the caller, since they won't get caught by the program's
// implicit taskwait depending on where they are spawned from.
class TaskingAPI {
	static ConfigVariable<bool> _enableInternalTasking;

public:
	static void taskLoop(
		size_t lowerBound,
		size_t upperBound,
		size_t grainSize,
		const std::function<void(size_t, size_t)> &function,
		const std::function<void()> &completionCallback,
		bool fromUserCode = false
	);

	static void taskWait()
	{
		if (_enableInternalTasking.getValue() && TaskMetadata::getCurrentTask() != nullptr)
			nanos6_taskwait(nullptr);
	}
};

#endif // TASKING_API_HPP
