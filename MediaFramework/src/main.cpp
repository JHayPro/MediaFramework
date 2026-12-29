// Main.cpp (MediaFramework)
#include "D3DUtils.h"
#include "DecoderManager.h"
#include "Hooks.h"
#include "SharedMemoryUtils.h"
#include "MediaFrameworkAPI.h"
#include "MediaFrameworkMenu.h"
#include "LoadingMenuVideoSupport.h"
#include "LoadScreenHold.h"
#include "PluginEntry.h"

HANDLE g_jobHandle = NULL;

/** @brief Unload and clean up resources on DLL exit. */
void UnloadResources()
{
	logger::info("MediaFramework loading");
	std::scoped_lock lock(g_videoMutex);
	// Collect and destroy all video instances first
	std::vector<uint64_t> instanceIds;
	for (const auto& pair : g_mediaInstances) {
		instanceIds.push_back(pair.first);
	}
	for (auto id : instanceIds) {
		MF_DestroyMediaInstance(id);
	}
	// Collect and destroy all decoders
	std::vector<uint64_t> decoderIds;
	for (const auto& pair : g_decoders) {
		decoderIds.push_back(pair.first);
	}
	for (auto id : decoderIds) {
		MF_DestroyDecoder(id);
	}
	g_resources.Reset();
	if (MH_DisableHook(g_resources.presentPtr) != MH_OK) {
		logger::warn("Failed to disable Present hook");
	}
	MH_Uninitialize();

    LoadingMenuVideo::CleanupEngineTexture();

	if (g_jobHandle)
		CloseHandle(g_jobHandle);

	logger::info("MediaFramework unloaded");
}

void MessageHandler(F4SE::MessagingInterface::Message* msg)
{
	 switch (msg->type) {
	 case F4SE::MessagingInterface::kGameDataReady:
	 	{
	 		LoadScreenHold::RegisterMenuSink();
	 		auto ui = RE::UI::GetSingleton();
	 		if (ui) {
	 			ui->RegisterMenu(
	 				MediaFrameworkMenu::MENU_NAME,
	 				[](const RE::UIMessage&) -> RE::IMenu* { return new MediaFrameworkMenu(); });
	 			logger::info("MediaFrameworkMenu registered successfully in kGameDataReady");
	 		} else {
	 			logger::warn("UI singleton not available in kGameDataReady - registration skipped");
	 		}
	 		break;
	 	}
	 }
}

/** @brief F4SE plugin load entry point. */
F4SE_EXPORT bool F4SEAPI F4SEPlugin_Load(const F4SE::LoadInterface* const a_f4se)
{
	if (!PluginEntry::Init(a_f4se)) {
		return false;
	}

	g_jobHandle = CreateJobObject(NULL, NULL);
	if (g_jobHandle) {
		JOBOBJECT_EXTENDED_LIMIT_INFORMATION jobInfo = {};
		jobInfo.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
		SetInformationJobObject(g_jobHandle, JobObjectExtendedLimitInformation, &jobInfo, sizeof(jobInfo));
	}
	else {
		logger::error("Failed to create job object");
	}

	const auto messaging = F4SE::GetMessagingInterface();
	if (!messaging || !messaging->RegisterListener(MessageHandler)) {
		logger::critical("Failed to register message listener");
		return false;
	}

    logger::info("MediaFramework loaded - installing hooks");
    if (!InstallD3DHook()) {
        return false;
    }

	if (!LoadingMenuVideo::InstallHooks()) {
		logger::error("Failed to install LoadingMenuVideo hooks");
		return false;
	}

	if (!LoadScreenHold::Install()) {
		return false;
	}

    auto renderer = RE::BSGraphics::GetRendererData();
    if (renderer && renderer->device) {
		ID3D11Device* device = reinterpret_cast<ID3D11Device*>(renderer->device);
        if (!CompileShadersAndInputLayout(device) || !CreateRenderStates(device)) {
            logger::error("Failed to initialize shaders or render states");
            return false;
        }
    }

    std::atexit(UnloadResources);

    return true;
}
