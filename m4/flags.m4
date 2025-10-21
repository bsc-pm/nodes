#	This file is part of NODES and is licensed under the terms contained in the COPYING file.
#
#	Copyright (C) 2021-2025 Barcelona Supercomputing Center (BSC)

AC_DEFUN([AX_CHECK_CXX_VERSION], [
	AC_MSG_CHECKING([the ${CXX} version])
	if test x"$CXX" != x"" ; then
		CXX_VERSION=$(${CXX} --version | head -1)
	fi
	AC_MSG_RESULT([$CXX_VERSION])
	AC_SUBST([CXX_VERSION])
])

AC_DEFUN([AX_PREPARE_ASAN_FLAGS], [
	AC_MSG_CHECKING([if we should enable ASAN])

	AC_ARG_ENABLE([asan], [AS_HELP_STRING([--enable-asan],
		[Enables address sanitizing @<:@default=disabled@:>@])])

	AM_CONDITIONAL(USE_ASAN, test x"${enable_asan}" = x"yes")

	AS_IF([test "$enable_asan" = yes],[
		# ASAN enabled
		asan_CPPFLAGS="-fsanitize=address"
		asan_LDFLAGS="-fsanitize=address -lasan"
		asan_CXXFLAGS="-fsanitize=address"
		AC_MSG_RESULT([yes])
	],[
		# ASAN disabled
		asan_CPPFLAGS=""
		asan_LDFLAGS=""
		asan_CXXFLAGS=""
		AC_MSG_RESULT([no])
	])

	AC_SUBST(asan_LDFLAGS)
	AC_SUBST(asan_CPPFLAGS)
	AC_SUBST(asan_CXXFLAGS)
])

AC_DEFUN([AX_COMPILE_FLAGS], [
	AC_ARG_ENABLE(
		[debug],
		[AS_HELP_STRING(
			[--enable-debug],
			[Adds compiler debug flags and enables additional internal debugging mechanisms @<:@default=disabled@:>@]
		)]
	)

	AS_IF([test "$enable_debug" = yes], [
		nodes_CPPFLAGS=""
		nodes_CXXFLAGS="-O0 -g3"
		nodes_CFLAGS="-O0 -g3"
	],[
		nodes_CPPFLAGS="-DNDEBUG"
		nodes_CXXFLAGS="-O3 -g"
		nodes_CFLAGS="-O3 -g"
	])

	AC_SUBST(nodes_CPPFLAGS)
	AC_SUBST(nodes_CXXFLAGS)
	AC_SUBST(nodes_CFLAGS)

	# Disable autoconf default compilation flags
	: ${CPPFLAGS=""}
	: ${CXXFLAGS=""}
	: ${CFLAGS=""}
])
