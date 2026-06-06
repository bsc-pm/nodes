/*
	This file is part of NODES and is licensed under the terms contained in the COPYING file.

	Copyright (C) 2026 Barcelona Supercomputing Center (BSC)
*/

#include <config.h>

#include <nodes/debug.h>

extern "C" char const *nodes_get_runtime_version(void)
{
	return PACKAGE_VERSION " " GIT_DATE " " GIT_COMMIT;
}

extern "C" char const *nodes_get_runtime_copyright(void)
{
	return "Copyright (C) 2021-2026 Barcelona Supercomputing Center (BSC)";
}

extern "C" char const *nodes_get_runtime_license(void)
{
	return "GPL3";
}
