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
		mediaQueue[priority].emplace_back(LoadScreenMedia{ descs[i], args });
		queued = true;
	}

	if (!queued) {
		logger::warn("No playable media found in {}", path.string());
	}
	return queued;
}

static bool HasQueuedMedia()
{
	std::lock_guard<std::mutex> lock(g_mediaQueueMutex);
	return std::any_of(mediaQueue.begin(), mediaQueue.end(), [](const auto& queue) { return !queue.empty(); });
}

static LoadScreenMedia TakeQueuedMedia()
{
	std::lock_guard<std::mutex> lock(g_mediaQueueMutex);
	for (int priority = 4; priority >= 0; --priority) {
		auto& queue = mediaQueue[priority];
		if (!queue.empty()) {
			std::uniform_int_distribution<std::size_t> dis(0, queue.size() - 1);
			const auto index = dis(gen);
			LoadScreenMedia selected = queue[index];
			if (!selected.args.persistent) {
				std::swap(queue[index], queue.back());
				queue.pop_back();
			}
			return selected;
		}
	}
	return {};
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

				if (!HasQueuedMedia()) {
					return RE::BSEventNotifyControl::kContinue;
				}

				DecoderCreateParams decParams = { sizeof(DecoderCreateParams), DecoderComposition{ DecoderVisualType::Video, AudioType::Enabled } };
				if (MF_CreateDecoder(&decParams, &g_decoderHandle) != MF_Result::Ok) {
					logger::error("Failed to create decoder");
					return RE::BSEventNotifyControl::kContinue;
				}

				g_menuOpen.store(true);

				DecoderHandle decoderHandle = g_decoderHandle;

				g_checkThread = std::thread([decoderHandle]() {
					const LoadScreenMedia selectedLoadScreenMedia = TakeQueuedMedia();
					MediaDescriptor selectedMediaDescriptor = selectedLoadScreenMedia.mediaDescriptor;

					MediaCommandPacket commands[16];
					uint32_t commandCount = 0;

					// The folder INI is located from this path, so media without its own INI still needs one
					std::string iniPath = selectedMediaDescriptor.iniPath;
					if (iniPath.empty()) {
						iniPath = std::filesystem::path(selectedMediaDescriptor.primaryPath).replace_extension(".ini").string();
					}

					MF_Result result = MF_ParseMediaINI(
						parentIniPath.string().c_str(),
						iniPath.c_str(),
						commands,
						16,
						&commandCount);

					MediaCreateParams createParams{ sizeof(MediaCreateParams), selectedMediaDescriptor.primaryPath, selectedMediaDescriptor.mediaComposition };

					MediaInstanceHandle instanceHandle = -1;

					while (g_menuOpen.load()) {
						VideoQueryResult videoQueryResult;
						if (MF_QueryVideo(instanceHandle, VideoQueryType::InstanceValid, &videoQueryResult) == MF_Result::Ok && !videoQueryResult.boolValue) {
							if (MF_CreateMediaInstance(decoderHandle, &createParams, commands, commandCount, &instanceHandle) != MF_Result::Ok) {
								logger::error("Failed to recreate video instance");
								return;
							}
						}
						else if (MF_QueryVideo(instanceHandle, VideoQueryType::IsPlaying, &videoQueryResult) == MF_Result::Ok && !videoQueryResult.boolValue) {
							logger::info("Video instance {} ended during loading, restarting", instanceHandle);
							MF_DestroyMediaInstance(instanceHandle);
							instanceHandle = -1;
							// Play from -1
							//PlayParams playParams{ -1, repeatSetting::None, 1.0f };
							//VideoCommandPacket cmd{ VideoCommandType::Play, &playParams };
							//MF_VideoCommand(instanceHandle, &cmd, 1);
						}
						std::this_thread::sleep_for(std::chrono::milliseconds(20));
					}
					});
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
				MF_DestroyDecoder(g_decoderHandle);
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