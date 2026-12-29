// main.cpp (VideoOverlay)
#include "Events.h"
#include "PluginEntry.h"

/** @brief F4SE plugin load entry point. */
F4SE_EXPORT bool F4SEAPI F4SEPlugin_Load(const F4SE::LoadInterface* const a_f4se)
{
    if (!PluginEntry::Init(a_f4se)) {
        return false;
    }

    const auto messaging = F4SE::GetMessagingInterface();
    if (!messaging) {
        logger::critical("Failed to get F4SE messaging interface");
        return false;
    }

    messaging->RegisterListener(MessageHandler);

    logger::info("Plugin loaded successfully");

    return true;
}
