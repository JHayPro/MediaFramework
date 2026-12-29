// main.cpp (VideoOverlay)
#include "Version.h"
#include "Events.h"

/** @brief F4SE plugin query entry point. */
F4SE_EXPORT bool F4SEAPI F4SEPlugin_Query(const F4SE::QueryInterface* a_f4se, F4SE::PluginInfo* a_info)
{
	a_info->infoVersion = F4SE::PluginInfo::kVersion;
	a_info->name = Version::PROJECT.data();
	a_info->version = Version::MAJOR;

	if (a_f4se->IsEditor()) {
		logger::critical("loaded in editor");
		return false;
	}

	const auto ver = a_f4se->RuntimeVersion();
	if (ver != F4SE::RUNTIME_1_10_163 && ver != F4SE::RUNTIME_1_11_240) {
		logger::critical("unsupported runtime v{}", ver.string());
		return false;
	}

	logger::info("{}: Query successful", Version::PROJECT);

	return true;
}

/** @brief F4SE plugin load entry point. */
F4SE_EXPORT bool F4SEAPI F4SEPlugin_Load(const F4SE::LoadInterface* const a_f4se)
{
    const auto ver = a_f4se->RuntimeVersion();
    if (a_f4se->IsEditor() || (ver != F4SE::RUNTIME_1_10_163 && ver != F4SE::RUNTIME_1_11_240)) {
        logger::critical("unsupported editor or runtime v{}", ver.string());
        return false;
    }
    F4SE::Init(a_f4se, { .trampoline = true, .trampolineSize = 32 * 8 });

    const auto messaging = F4SE::GetMessagingInterface();
    if (!messaging) {
        logger::critical("Failed to get F4SE messaging interface");
        return false;
    }

    messaging->RegisterListener(MessageHandler);

    logger::info("Plugin loaded successfully");

    return true;
}

F4SE_EXPORT constinit auto F4SEPlugin_Version = []() noexcept {
    F4SE::PluginVersionData data{};

    data.AuthorName(Version::AUTHOR);
    data.PluginName(Version::PROJECT);
    data.PluginVersion(Version::VERSION);

    data.UsesAddressLibrary(true);
    data.IsLayoutDependent(true);
    data.UsesSigScanning(false);
    data.HasNoStructUse(false);

    data.CompatibleVersions({ F4SE::RUNTIME_1_10_163, F4SE::RUNTIME_1_11_240 });

    return data;
}();
