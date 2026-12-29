#include "PluginEntry.h"

F4SE_EXPORT bool F4SEAPI F4SEPlugin_Load(const F4SE::LoadInterface* a_f4se)
{
	if (!PluginEntry::Init(a_f4se)) {
		return false;
	}

	logger::info("Plugin loaded successfully");

	return true;
}