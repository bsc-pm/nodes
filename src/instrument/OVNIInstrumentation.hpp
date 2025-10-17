/*
	This file is part of NODES and is licensed under the terms contained in the COPYING and COPYING.LESSER files.

	Copyright (C) 2021-2025 Barcelona Supercomputing Center (BSC)
*/

#ifndef OVNI_INSTRUMENTATION_HPP
#define OVNI_INSTRUMENTATION_HPP

#include <cstdlib>

#ifdef ENABLE_OVNI_INSTRUMENTATION
#include <ovni.h>
#endif

#include "common/EnvironmentVariable.hpp"
#include "config/ConfigVariable.hpp"

class Instrument {

private:
	static inline bool _enabled = false;
	thread_local static inline bool _init = false;

private:
#ifdef ENABLE_OVNI_INSTRUMENTATION
	static inline void emitOvniEvent(const char *mcv)
	{
		if (_enabled) {
			if (!_init) {
				// Thread stream initialized by nOS-V
				ovni_thread_require("nodes", "1.0.0");
				_init = true;
			}

			struct ovni_ev ev = {};

			ovni_ev_set_clock(&ev, ovni_clock_now());
			ovni_ev_set_mcv(&ev, (char *) mcv);

			ovni_ev_emit(&ev);
		}
	}
#else
	static inline void emitOvniEvent(const char *)
	{
	}
#endif

public:

	static inline void initializeOvni()
	{
		ConfigVariable<bool> config("ovni.enabled");
		_enabled = config.getValue();

		// TODO: Delete this in a future release. Currently kept to adhere to semver
		EnvironmentVariable<bool> envvar("NODES_OVNI");
		if (envvar.isPresent()) {
			_enabled = envvar.getValue();
			ErrorHandler::warn("Environment variables 'NODES_OVNI' detected - overriding values from the configuration.");
			ErrorHandler::warn(
				"The use of NODES_OVNI is deprecated and will be removed in future releases. ",
				"Please configure ovni in NODES through the nodes.toml file instead."
			);
		}

#ifndef ENABLE_OVNI_INSTRUMENTATION
		if (_enabled) {
			ErrorHandler::warn(
				"NODES was built without ovni instrumentation support, but ovni is enabled in the configuration. ",
				"Traces will not include events from NODES."
			);
		}
#endif
	}

	static inline void enterRegisterAccesses()
	{
		emitOvniEvent("DR[");
	}

	static inline void exitRegisterAccesses()
	{
		emitOvniEvent("DR]");
	}

	static inline void enterUnregisterAccesses()
	{
		emitOvniEvent("DU[");
	}

	static inline void exitUnregisterAccesses()
	{
		emitOvniEvent("DU]");
	}

	static inline void enterWaitIf0()
	{
		emitOvniEvent("DW[");
	}

	static inline void exitWaitIf0()
	{
		emitOvniEvent("DW]");
	}

	static inline void enterInlineIf0()
	{
		emitOvniEvent("DI[");
	}

	static inline void exitInlineIf0()
	{
		emitOvniEvent("DI]");
	}

	static inline void enterTaskWait()
	{
		emitOvniEvent("DT[");
	}

	static inline void exitTaskWait()
	{
		emitOvniEvent("DT]");
	}

	static inline void enterCreateTask()
	{
		emitOvniEvent("DC[");
	}

	static inline void exitCreateTask()
	{
		emitOvniEvent("DC]");
	}

	static inline void enterSubmitTask()
	{
		emitOvniEvent("DS[");
	}

	static inline void exitSubmitTask()
	{
		emitOvniEvent("DS]");
	}

	static inline void enterSpawnFunction()
	{
		emitOvniEvent("DP[");
	}

	static inline void exitSpawnFunction()
	{
		emitOvniEvent("DP]");
	}

	static inline void enterTaskiterRegisterAccess()
	{
		emitOvniEvent("DEr");
	}

	static inline void exitTaskiterRegisterAccess()
	{
		emitOvniEvent("DER");
	}

	static inline void enterTaskiterRegisterTask()
	{
		emitOvniEvent("DEt");
	}

	static inline void exitTaskiterRegisterTask()
	{
		emitOvniEvent("DET");
	}

	static inline void enterTaskiterOptimize()
	{
		emitOvniEvent("DEp");
	}

	static inline void exitTaskiterOptimize()
	{
		emitOvniEvent("DEP");
	}

	static inline void enterTaskiterTransform()
	{
		emitOvniEvent("DEs");
	}

	static inline void exitTaskiterTransform()
	{
		emitOvniEvent("DES");
	}

};

#endif // OVNI_INSTRUMENTATION_HPP
