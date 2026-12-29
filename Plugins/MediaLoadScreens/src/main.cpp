// main.cpp (MediaLoadscreen)
#include "MediaLoadScreensAPI.h"
#include "Events.h"
#include "ModuleDirectory.h"
#include "PluginEntry.h"

bool F4SEAPI Register(RE::BSScript::IVirtualMachine* a_vm)
{
	if (!a_vm) {
		return false;
	}

	const auto obj = "MediaLoadScreens"sv;
	// Binding looks up the options struct, which only exists if MediaLoadScreens.pex can be loaded
	using Options = RE::BSScript::structure_wrapper<"MediaLoadScreens", "MediaLoadScreensOptions">;
	RE::BSTSmartPointer<RE::BSScript::StructTypeInfo> optionsType;
	if (a_vm->GetScriptStructType(Options::name, optionsType) && optionsType) {
		a_vm->BindNativeMethod(obj, "QueueMediaFileOrFolder"sv, MediaLoadScreensPapyrus::QueueMediaFileOrFolder, std::nullopt, false);
	}
	else {
		logger::error("QueueMediaFileOrFolder not registered: Data\\Scripts\\MediaLoadScreens.pex is missing or outdated");
	}
	a_vm->BindNativeMethod(obj, "test"sv, MediaLoadScreensPapyrus::test, std::nullopt, false);

	logger::info("Papyrus functions registered");
	return true;
}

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

	const auto papyrus = F4SE::GetPapyrusInterface();
	if (!papyrus) {
		logger::critical("Failed to get F4SE papyrus interface");
		return false;
	}
	papyrus->Register(Register);

	messaging->RegisterListener(MessageHandler);

	const auto dllParentPath = ModuleDirectory();
	parentIniPath = dllParentPath.string() + "\\" + Version::PROJECT.data() + ".ini";
	parentMediaPath = dllParentPath.string() + "\\MediaFramework_Media\\MediaLoadScreens\\";

	// Optional folder: the plugin still loads when it is missing or empty
	QueueMedia(parentMediaPath / "MediaLoadScreens_GlobalVideos", true, 0, LoadScreenMediaArgs{ true, true });

	logger::info("Plugin loaded successfully");

	return true;
}