/*
	This file is part of NODES and is licensed under the terms contained in the COPYING file.

	Copyright (C) 2025 Barcelona Supercomputing Center (BSC)
*/

#ifndef INNER_PARALLELISM_HPP
#define INNER_PARALLELISM_HPP

#include <functional>

#include "config/ConfigVariable.hpp"

// Internal parallelism API, set of handlers to use OmpSs-2 from inside NODES
// without needing to pass through the clang compiler.
// IMPORTANT: The synchronization of the tasks spawned from this class to the
// main program is a responsability of the developer, since the tasks WON'T
// get caught by the program's implicit taskwait depending on where they are
// spawned from. Use at your own discretion!
class InnerParallelism {
	static ConfigVariable<bool> _enableInnerParallelism;

public:
	static void initialize();
	static void shutdown();

	static void taskWait();

	static void taskLoop(
		size_t lowerBound,
		size_t upperBound,
		size_t grainSize,
		const std::function<void(size_t, size_t)> &function,
		const std::function<void()> &completionCallback
	);
};

#endif // INNER_PARALLELISM_HPP
