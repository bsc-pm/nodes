/*
	This file is part of NODES and is licensed under the terms contained in the COPYING file.

	Copyright (C) 2020-2024 Barcelona Supercomputing Center (BSC)
*/


#include <config.h>

#include "ConfigCentral.hpp"

ConfigCentral::ConfigCentral() :
	_descriptors(),
	_defaults(),
	_listDefaults()
{
	// Taskiter
	registerOption<integer_t>("taskiter.delegated_queue_size", 256);
	registerOption<bool_t>("taskiter.print_graph", false);
	registerOption<bool_t>("taskiter.opt.edge_deduplication", false);
	registerOption<bool_t>("taskiter.opt.transitive_reduction", false);
	registerOption<bool_t>("taskiter.opt.track_critical", false);
	registerOption<bool_t>("taskiter.opt.numa_affinity", false);
	registerOption<bool_t>("taskiter.opt.prioritize_communication", false);
	registerOption<bool_t>("taskiter.opt.smart_immediate_successor", false);
	registerOption<bool_t>("taskiter.opt.bind_last_cpu", false);
	registerOption<bool_t>("taskiter.opt.granularity_tuning", false);
	registerOption<string_t>("taskiter.opt.granularity_tuning_threshold", "1ms");
	registerOption<bool_t>("taskiter.offload_registration", true);

	// General Runtime
	registerOption<bool_t>("runtime.enable_internal_tasking", true);

	// Instrumentation
	registerOption<bool_t>("ovni.enabled", false);
}
