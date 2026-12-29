#include "MediaLoadScreensAPI.h"
#include "Events.h"

void MediaLoadScreensPapyrus::test(std::monostate){
	return;
}


bool MediaLoadScreensPapyrus::QueueMediaFileOrFolder(std::monostate, std::optional<RE::BSScript::structure_wrapper<"MediaLoadScreens", "MediaLoadScreensOptions">> options, std::string path, int version, int priority)
{
	if (path.empty()) {
		logger::warn("QueueMediaFile: empty path");
		return false;
	}

	if (priority < 0 || priority >= static_cast<int>(mediaQueue.size())) {
		logger::warn("QueueMediaFile: priority {} is outside 0-{}", priority, mediaQueue.size() - 1);
		return false;
	}

	auto getBool = [&](std::string_view name, bool def) -> bool {
		return options ? options->find<bool>(name).value_or(def) : def;
	};

	bool persistentPerInstance = getBool("persistentPerInstance", false);
	bool persistentCrossInstance = getBool("persistentCrossInstance", false);

	return QueueMedia(parentMediaPath / path, false, priority, LoadScreenMediaArgs{persistentPerInstance , persistentCrossInstance});
}

extern "C" bool QueueMediaFolderALR(const char* folderPath, int priority)
{
	if (!folderPath || std::strlen(folderPath) == 0) {
		return false;
	}

	return true;
}
