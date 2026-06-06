#	This file is part of NODES and is licensed under the terms contained in the COPYING file.
#
#	Copyright (C) 2026 Barcelona Supercomputing Center (BSC)

bin_PROGRAMS = nodes-info

nodes_info_SOURCES = nodes-info.cpp
nodes_info_CPPFLAGS = $(nodes_CPPFLAGS) -I$(top_srcdir)/api
nodes_info_CXXFLAGS = $(nodes_CXXFLAGS) $(PTHREAD_CFLAGS)
nodes_info_LDFLAGS = -Wl,-z,lazy
nodes_info_LDADD = $(top_builddir)/libnodes.la

