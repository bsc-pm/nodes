/*
	This file is part of NODES and is licensed under the terms contained in the COPYING file.

	Copyright (C) 2026 Barcelona Supercomputing Center (BSC)
*/

#include <nodes/debug.h>

#include <cstring>
#include <iostream>


static void printHelp(const char *program)
{
	std::cerr
		<< "\nUsage: " << program << " [OPTION]\n"
		<< "  [No option]    Print the version, copyright, and license of the runtime\n"
		<< "  --version      Print the version string of the runtime\n"
		<< "  --copyright    Print the copyright string of the runtime\n"
		<< "  --license      Print the license string of the runtime\n"
		<< "  --help         Show this help message\n";
}

int main(int argc, char *argv[])
{
	// NOTE: No need to initialize NODES through library mode
	// All the necessary information is statically obtained
	if (argc == 1) {
		std::cout
			<< "NODES version " << nodes_get_runtime_version() << "\n"
			<< nodes_get_runtime_copyright() << "\n"
			<< "Licensed as " << nodes_get_runtime_license() << "\n";
	} else if (argc == 2) {
		const char *option = argv[1];
		if (std::strcmp(option, "--version") == 0) {
			std::cout << nodes_get_runtime_version() << "\n";
		} else if (std::strcmp(option, "--copyright") == 0) {
			std::cout << nodes_get_runtime_copyright() << "\n";
		} else if (std::strcmp(option, "--license") == 0) {
			std::cout << nodes_get_runtime_license() << "\n";
		} else {
			printHelp(argv[0]);
		}
	} else {
		printHelp(argv[0]);
	}

	return 0;
}
