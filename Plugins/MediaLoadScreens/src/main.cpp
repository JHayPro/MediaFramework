// main.cpp (MediaLoadscreen)
#include "MediaLoadScreensAPI.h"
#include "Events.h"

std::filesystem::path GetCurrentDLLPath() {
	HMODULE hm = NULL;
	// Use the address of this current function to find the containing DLL
	if (GetModuleHandleEx(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
		GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
		(LPCSTR)&GetCurrentDLLPath, &hm)) {
		wchar_t path[MAX_PATH];
		GetModuleFileNameW(hm, path, MAX_PATH);
		return std::filesystem::path(path);
	}
	return "";
}

bool QueueGlobalMediaFolder()
{
	auto fullPath = parentMediaPath / "MediaLoadScreens_GlobalVideos";
	if (fullPath.empty()) {
		logger::info("MediaLoadScreens_GlobalVideos: empty path");
	}

	MediaDescriptor descs[128]{};
	uint32_t count = 0;

	if (MF_DiscoverMedia(fullPath.string().c_str(), true, descs, 128, &count) != MF_Result::Ok || count == 0) {
		logger::warn("MF_DiscoverMedia was unsuccessful for {}", fullPath.string());
	}

	std::lock_guard<std::mutex> lock(g_mediaQueueMutex);
	for (uint32_t i = 0; i < count; ++i) 
		mediaQueue[0].emplace_back(LoadScreenMedia{ descs[i], LoadScreenMediaArgs{true , true} });

	return true;
}

bool F4SEAPI Register(RE::BSScript::IVirtualMachine* a_vm)
{
	if (!a_vm) {
		return false;
	}

	const auto obj = "MediaLoadScreens"sv;
	a_vm->BindNativeMethod(obj, "QueueMediaFileOrFolder"sv, MediaLoadScreensPapyrus::QueueMediaFileOrFolder, std::nullopt, false);
	a_vm->BindNativeMethod(obj, "test"sv, MediaLoadScreensPapyrus::test, std::nullopt, false);

	logger::info("Papyrus functions registered");
	return true;
}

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
	if (ver != F4SE::RUNTIME_1_10_163) {
		logger::critical("unsupported runtime v{}", ver.string());
		return false;
	}

	logger::info("{}: Query successful", Version::PROJECT);

	return true;
}

/** @brief F4SE plugin load entry point. */
F4SE_EXPORT bool F4SEAPI F4SEPlugin_Load(const F4SE::LoadInterface* const a_f4se)
{
	if (a_f4se->IsEditor() || a_f4se->RuntimeVersion() != F4SE::RUNTIME_1_10_163) {
		logger::critical("unsupported editor or runtime v{}", a_f4se->RuntimeVersion().string());
		return false;
	}
	F4SE::Init(a_f4se, { .trampoline = true, .trampolineSize = 32 * 8 });

	const auto messaging = F4SE::GetMessagingInterface();
	if (!messaging) {
		logger::critical("Failed to get F4SE messaging interface");
		return false;
	}

	const auto papyrus = F4SE::GetPapyrusInterface();
	if (!papyrus) {
		logger::critical("Failed to get F4SE papyrus interface");
		return false;
	}
	papyrus->Register(Register);

	messaging->RegisterListener(MessageHandler);

	auto fullPath = GetCurrentDLLPath();
	if (!std::filesystem::exists(fullPath)) {
		logger::critical("Failed to get plugin path");
		return false;
	}
	auto dllParentPath = fullPath.parent_path();
	parentIniPath = dllParentPath.string() + "\\" + Version::PROJECT.data() + ".ini";
	parentMediaPath = dllParentPath.string() + "\\MediaFramework_Media\\MediaLoadScreens\\";

	QueueGlobalMediaFolder();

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

	data.CompatibleVersions({ F4SE::RUNTIME_1_10_163 });

	return data;
}();