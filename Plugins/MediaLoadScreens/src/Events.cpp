// Events.cpp (MediaLoadscreen)
#include "Events.h"

std::filesystem::path parentMediaPath;
std::filesystem::path parentIniPath;
std::array<std::vector<LoadScreenMedia>, 5> mediaQueue;
std::mutex g_mediaQueueMutex;

std::random_device rd;
std::mt19937 gen(rd());

bool QueueMedia(const std::filesystem::path& path, bool recursive, int priority, const LoadScreenMediaArgs& args)
{
	// Heap allocated: MediaDescriptor is too large to keep an array of them on the stack
	std::vector<MediaDescriptor> descs(128);
	uint32_t count = 0;

	if (MF_DiscoverMedia(path.string().c_str(), recursive, descs.data(), static_cast<uint32_t>(descs.size()), &count) != MF_Result::Ok) {
		logger::warn("MF_DiscoverMedia was unsuccessful for {}", path.string());
		return false;
	}

	bool queued = false;
	std::lock_guard<std::mutex> lock(g_mediaQueueMutex);
	for (uint32_t i = 0; i < count; ++i) {
		// Audio without a matching video or image has no primary file and cannot be played
		if (descs[i].primaryPath[0] == '\0') {
			continue;
		}
		queued = true;

		// Scripts queue persistent media again on every save load; a second copy would only skew the rotation
		auto& queue = mediaQueue[priority];
		if (args.persistent && std::any_of(queue.begin(), queue.end(), [&](const LoadScreenMedia& entry) {
				return entry.args.persistent && std::strcmp(entry.mediaDescriptor.primaryPath, descs[i].primaryPath) == 0;
			})) {
			continue;
		}
		queue.emplace_back(LoadScreenMedia{ descs[i], args });
		logger::info("Queued '{}' (priority {}, persistent {})", descs[i].primaryPath, priority, args.persistent);
	}

	if (!queued) {
		logger::warn("No playable media found in {}", path.string());
	}
	return queued;
}

// Guarded by g_mediaQueueMutex. Kept across load screens
static std::string g_lastPlayedPath;

struct QueueChoice
{
	int priority{ -1 };
	std::vector<std::size_t> indices;
	bool newRotation = false;
};

// Caller must hold g_mediaQueueMutex. The highest priority entries that would not repeat the
// last played media; only when everything queued is that media, the highest priority repeat.
// Entries not yet played in this rotation go first
static QueueChoice FindCandidates()
{
	QueueChoice repeat;
	for (int priority = 4; priority >= 0; --priority) {
		const auto& queue = mediaQueue[priority];
		QueueChoice fresh{ priority };
		for (std::size_t i = 0; i < queue.size(); ++i) {
			if (g_lastPlayedPath != queue[i].mediaDescriptor.primaryPath) {
				fresh.indices.push_back(i);
			} else if (repeat.priority < 0 || repeat.priority == priority) {
				repeat.priority = priority;
				repeat.indices.push_back(i);
			}
		}
		if (!fresh.indices.empty()) {
			QueueChoice unplayed{ priority };
			std::copy_if(fresh.indices.begin(), fresh.indices.end(), std::back_inserter(unplayed.indices),
				[&](std::size_t i) { return !queue[i].played; });
			if (!unplayed.indices.empty()) {
				return unplayed;
			}
			fresh.newRotation = true;
			return fresh;
		}
	}
	return repeat;
}

static bool HasQueuedMedia()
{
	std::lock_guard<std::mutex> lock(g_mediaQueueMutex);
	return std::any_of(mediaQueue.begin(), mediaQueue.end(), [](const auto& queue) { return !queue.empty(); });
}

// Path of media that could play next, preferring one that isn't a repeat; empty if nothing is queued
static std::string PeekQueuedMedia()
{
	std::lock_guard<std::mutex> lock(g_mediaQueueMutex);
	const QueueChoice choice = FindCandidates();
	return choice.priority < 0 ? std::string() : mediaQueue[choice.priority][choice.indices.front()].mediaDescriptor.primaryPath;
}

static LoadScreenMedia TakeQueuedMedia()
{
	std::lock_guard<std::mutex> lock(g_mediaQueueMutex);
	const QueueChoice choice = FindCandidates();
	if (choice.priority < 0) {
		return {};
	}

	auto& queue = mediaQueue[choice.priority];
	std::uniform_int_distribution<std::size_t> dis(0, choice.indices.size() - 1);
	const auto index = choice.indices[dis(gen)];
	if (choice.newRotation) {
		for (auto& entry : queue) {
			entry.played = false;
		}
	}
	queue[index].played = true;
	LoadScreenMedia selected = queue[index];
	logger::info("Selected '{}' (priority {}, persistent {})",
		selected.mediaDescriptor.primaryPath, choice.priority, selected.args.persistent);
	if (!selected.args.persistent) {
		std::swap(queue[index], queue.back());
		queue.pop_back();
	}
	g_lastPlayedPath = selected.mediaDescriptor.primaryPath;
	return selected;
}

static bool CreateLoadingMedia(DecoderHandle decoder, const LoadScreenMedia& selected, MediaInstanceHandle& outInstance)
{
	const MediaDescriptor& media = selected.mediaDescriptor;

	// The folder INI is located from this path, so media without its own INI still needs one
	std::string iniPath = media.iniPath;
	if (iniPath.empty()) {
		iniPath = std::filesystem::path(media.primaryPath).replace_extension(".ini").string();
	}

	MediaCommandPacket commands[16]{};
	uint32_t commandCount = 0;
	if (MF_ParseMediaINI(parentIniPath.string().c_str(), iniPath.c_str(), commands, 16, &commandCount) != MF_Result::Ok) {
		logger::error("Failed to parse media INI '{}': {}", iniPath, MF_GetLastParseError());
		return false;
	}

	MediaCreateParams createParams{ sizeof(MediaCreateParams), media.primaryPath, media.mediaComposition };
	if (MF_CreateMediaInstance(decoder, &createParams, commands, commandCount, &outInstance) != MF_Result::Ok) {
		logger::error("Failed to create loading media '{}'", media.primaryPath);
		return false;
	}
	return true;
}

// Worker thread: plays queued media one after another until the loading menu closes
static void PlayLoadScreenMedia()
{
	constexpr auto kNone = static_cast<MediaInstanceHandle>(-1);
	constexpr int kMaxFailures = 5;  // Consecutive, so one bad file doesn't end the load screen's media

	DecoderHandle decoderHandle = -1;
	MediaInstanceHandle instanceHandle = kNone;
	bool triedGlobalFallback = false;
	int failures = 0;

	while (g_menuOpen.load() && failures < kMaxFailures) {
		std::this_thread::sleep_for(std::chrono::milliseconds(20));

		// Global videos are the fallback once nothing else is queued
		if (!HasQueuedMedia() && !triedGlobalFallback) {
			triedGlobalFallback = true;
			QueueMedia(parentMediaPath / "MediaLoadScreens_GlobalVideos", true, 0, LoadScreenMediaArgs{ true, true });
		}

		if (instanceHandle != kNone) {
			bool retired = false;
			if (MF_TryAdvanceLoadingMedia(instanceHandle, PeekQueuedMedia().c_str(), &retired) != MF_Result::Ok) {
				logger::error("Loading media {} failed; selecting the next item", instanceHandle);
				MF_DestroyMediaInstance(instanceHandle);
				instanceHandle = kNone;
				++failures;
				continue;
			}
			if (!retired) {
				continue;
			}
			// Start the next item right away
			logger::info("Loading media {} ended; selecting the next item", instanceHandle);
			instanceHandle = kNone;
			failures = 0;
		}

		if (!HasQueuedMedia()) {
			continue;
		}

		if (decoderHandle == static_cast<DecoderHandle>(-1)) {
			DecoderCreateParams decParams = { sizeof(DecoderCreateParams), DecoderComposition{ DecoderVisualType::Video, AudioType::Enabled } };
			if (MF_CreateDecoder(&decParams, &decoderHandle) != MF_Result::Ok) {
				logger::error("Failed to create decoder");
				return;
			}
			g_decoderHandle = decoderHandle;  // The close handler destroys it after joining us
			if (!g_menuOpen.load()) {
				return;
			}
		}

		triedGlobalFallback = false;
		if (!CreateLoadingMedia(decoderHandle, TakeQueuedMedia(), instanceHandle)) {
			instanceHandle = kNone;
			++failures;
		}
	}

	if (failures >= kMaxFailures) {
		logger::error("Giving up on load screen media after {} consecutive failures", failures);
	}
}

/** @brief Event sink for loading menu open/close. */
class LoadingMenuSink : public RE::BSTEventSink<RE::MenuOpenCloseEvent>
{
public:
	static void Dummy() {}
	RE::BSEventNotifyControl ProcessEvent(const RE::MenuOpenCloseEvent& ev, RE::BSTEventSource<RE::MenuOpenCloseEvent>*) override
	{
		std::string menuName = ev.menuName.c_str();
		if (menuName == "LoadingMenu") {
			if (ev.opening) {
				// Stop any previous worker first; joining it while g_menuOpen is true would hang
				g_menuOpen.store(false);
				if (g_checkThread.joinable()) {
					g_checkThread.join();
				}

				g_decoderHandle = -1;
				g_menuOpen.store(true);

				g_checkThread = std::thread(PlayLoadScreenMedia);
				//            // Get last frame
				//            VideoQueryResult frameRes;
				//            int64_t lastFrame = -1;
				//if (MF_QueryVideo(g_instanceHandle, VideoQueryType::CurrentTime, &frameRes) == MF_Result::Ok) {
				//	lastFrame = frameRes.floatValue;
				//            }
				}
			else {
				g_menuOpen.store(false);
				if (g_checkThread.joinable()) {
					g_checkThread.join();
				}
				if (g_decoderHandle != static_cast<DecoderHandle>(-1)) {
					MF_DestroyDecoder(g_decoderHandle);
					g_decoderHandle = -1;
				}
			}
		}
		return RE::BSEventNotifyControl::kContinue;
	}
};

/** @brief Handles F4SE messages. */
void MessageHandler(F4SE::MessagingInterface::Message* const msg)
{
	if (msg->type == F4SE::MessagingInterface::kGameDataReady) {
		auto ui = RE::UI::GetSingleton();
		if (ui) {
			static LoadingMenuSink sink;
			ui->RegisterSink<RE::MenuOpenCloseEvent>(&sink);
			logger::info("Registered LoadingMenu sink");
		}
		else {
			logger::warn("UI singleton not available in kGameDataReady");
		}
	}
}