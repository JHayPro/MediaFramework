// DecoderManager.cpp (MediaFramework)
#include "D3DUtils.h"
#include "DecoderManager.h"
#include "Globals.h"
#include "ModuleDirectory.h"
#include "SharedMemoryUtils.h"

namespace
{
    // Starts a decoder exe in warm mode (it waits for commands). Returns nullptr on failure.
    HANDLE LaunchDecoderProcess(const wchar_t* exeName, const std::string& shmName, uint64_t decoderId)
    {
        const auto dir = ModuleDirectory();
        const auto exePath = dir / L"MediaFramework_Decoders" / exeName;
        std::wstring cmdLine = L"\"" + exePath.wstring() + L"\" " + std::wstring(shmName.begin(), shmName.end());

        STARTUPINFOW startupInfo{};
        startupInfo.cb = sizeof(startupInfo);

        PROCESS_INFORMATION processInfo{};
        if (!CreateProcessW(nullptr, cmdLine.data(), nullptr, nullptr,
                FALSE, CREATE_NO_WINDOW, nullptr, dir.c_str(), &startupInfo, &processInfo)) {
            logger::error("Failed to launch decoder {} for {}: 0x{:X}", decoderId, shmName, GetLastError());
            return nullptr;
        }

        if (g_jobHandle) {
            AssignProcessToJobObject(g_jobHandle, processInfo.hProcess);
        }
        CloseHandle(processInfo.hThread);

        logger::info("Decoder process launched for {} with PID: {} (warm mode)",
            shmName, processInfo.dwProcessId);
        return processInfo.hProcess;
    }

    void WaitForProcessExit(HANDLE& process, const char* kind, uint64_t decoderId)
    {
        if (!process) {
            return;
        }
        if (WaitForSingleObject(process, 5000) == WAIT_TIMEOUT) {
            logger::warn("{} decoder for decoder {} did not exit within timeout; terminating", kind, decoderId);
            TerminateProcess(process, 0);
        }
        CloseHandle(process);
        process = nullptr;
    }

    // Returns false if the decoder process did not acknowledge in time
    template <class Header>
    bool SendCommand(Header& header, uint32_t command)
    {
        header.commandAck = 0;
        header.command = command;

        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
        while (header.commandAck == 0) {
            if (std::chrono::steady_clock::now() > deadline) {
                return false;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return true;
    }
}

bool InitializeDecoder(Decoder& decoder, DecoderComposition decoderComposition)
{
    decoder.videoProcess = LaunchDecoderProcess(L"VideoDecoder.exe", decoder.videoShmName, decoder.id);
    if (!decoder.videoProcess) {
        return false;
    }

    // Continues without audio if this fails
    if (decoderComposition.audioType != AudioType::None) {
        decoder.audioProcess = LaunchDecoderProcess(L"AudioDecoder.exe", decoder.audioShmName, decoder.id);
    }
    
    if (decoder.videoHeader) {
        decoder.videoHeader->shouldExit = 0;
        decoder.videoHeader->command = CMD_NONE;
        decoder.videoHeader->commandAck = 0;
        decoder.lastVideoHeartbeat = GetTickCountMilliseconds();
    }
    
    if (decoder.audioHeader) {
        decoder.audioHeader->shouldExit = 0;
        decoder.lastAudioHeartbeat = GetTickCountMilliseconds();
    }
    
    // Wait a moment for decoder to initialize
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    
    return true;
}

void ShutdownDecoder(Decoder& decoder)
{
    // Signal decoders to exit
    if (decoder.videoHeader) {
        decoder.videoHeader->shouldExit = 1;
    }
    if (decoder.audioHeader) {
        decoder.audioHeader->shouldExit = 1;
    }
    
    WaitForProcessExit(decoder.videoProcess, "Video", decoder.id);
    WaitForProcessExit(decoder.audioProcess, "Audio", decoder.id);
    
    logger::info("Decoder {} shut down", decoder.id);
}

bool PlayVideoOnDecoder(Decoder& decoder, MediaInstance& instance)
{
    if (!decoder.videoHeader) {
        logger::error("Decoder {} has no video header", decoder.id);
        return false;
    }
    
    // Stop any currently playing video (wait for it to finish)
    if (decoder.isPlaying.load()) {
        logger::info("Stopping current video on decoder {} before switching", decoder.id);
        StopDecoderPlayback(decoder);
        
        // Brief pause to ensure clean stop
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    
    // Prepare video play command
    strncpy_s(decoder.videoHeader->videoPath, sizeof(decoder.videoHeader->videoPath),
        instance.mediaPath.c_str(), _TRUNCATE);
    decoder.videoHeader->seekFrame = instance.startFrame;
    decoder.videoHeader->loopEnabled = static_cast<uint32_t>(instance.repeatMode);
    decoder.videoHeader->reversePlayback = 0;
    decoder.videoHeader->stopAtBoundary = 0;
    decoder.videoHeader->targetFPS = 0.0f;  // Use native FPS
    
    // Clear previous state
    decoder.videoHeader->isReady = 0;
    decoder.videoHeader->frameIndex = 0;
    decoder.videoHeader->absoluteFrame = instance.startFrame >= 0 ? instance.startFrame : 0;
    decoder.videoHeader->videoDuration = 0.0f;
    decoder.videoHeader->videoPosition = 0.0f;
    decoder.lastFrameIndex = -1;
    // The previous video's error must not be read as this one's while the decoder is still opening it
    decoder.videoHeader->decoderState = STATE_IDLE;
    
    if (!SendCommand(*decoder.videoHeader, CMD_PLAY)) {
        logger::error("Timeout waiting for video play command acknowledgment on decoder {}", decoder.id);
        return false;
    }
    
    logger::info("Decoder {}: Playing video '{}' from frame {} (repeat={})",
        decoder.id, instance.mediaPath, instance.startFrame, static_cast<uint32_t>(instance.repeatMode));
    
    // Mark this instance as active
    decoder.currentInstanceHandle = instance.id;
	instance.vbDirty = true;
    instance.isActive.store(true);
    decoder.isPlaying.store(true);
    instance.startTime = GetTickCountMilliseconds();
    
    // Send audio play command if audio decoder present
    if (decoder.audioHeader && decoder.audioProcess) {
		strncpy_s(decoder.audioHeader->audioPath, sizeof(decoder.audioHeader->audioPath),
            instance.mediaPath.c_str(), _TRUNCATE);
        decoder.audioHeader->loopEnabled = static_cast<uint32_t>(instance.repeatMode);
        decoder.audioHeader->volume = std::clamp(instance.volume, 0.0f, 1.0f);
        if (!SendCommand(*decoder.audioHeader, CMD_PLAY)) {
            logger::warn("Timeout waiting for audio play command acknowledgment on decoder {}", decoder.id);
        }
        
        logger::info("Audio playback started for decoder {}", decoder.id);
    }
    
    decoder.lastVideoHeartbeat = GetTickCountMilliseconds();
    if (decoder.audioHeader) {
        decoder.lastAudioHeartbeat = GetTickCountMilliseconds();
    }
    
    logger::info("Started playback on decoder {} for instance {}", decoder.id, instance.id);
    return true;
}

bool StopDecoderPlayback(Decoder& decoder)
{
    if (!decoder.isPlaying.load()) {
        return true;  // Already stopped
    }
    
    if (!decoder.videoHeader) {
        logger::error("Decoder {} has no video header", decoder.id);
        return false;
    }
    
    if (!SendCommand(*decoder.videoHeader, CMD_STOP)) {
        logger::warn("Timeout waiting for video stop command acknowledgment on decoder {}", decoder.id);
    }
    
    // Send audio stop command if audio decoder present
    if (decoder.audioHeader && decoder.audioProcess) {
        if (!SendCommand(*decoder.audioHeader, CMD_STOP)) {
            logger::warn("Timeout waiting for audio stop command acknowledgment on decoder {}", decoder.id);
        }
        
        logger::info("Audio playback stopped for decoder {}", decoder.id);
    }
    
    decoder.videoHeader->isReady = 0;
    
	{
		auto instIt = g_mediaInstances.find(decoder.currentInstanceHandle);
		if (instIt == g_mediaInstances.end()) {
			logger::info("could not find instance for decoder {}", decoder.id);
			return false;
		}
		instIt->second.pendingClear.store(true);
	}
    
    // Call callback if registered
    if (decoder.currentInstanceHandle != 0) {
        auto it = g_mediaInstances.find(decoder.currentInstanceHandle);
        if (it != g_mediaInstances.end() && it->second.finishedCallback) {
            it->second.finishedCallback(decoder.currentInstanceHandle, it->second.callbackUserData);
        }
        
        // Mark instance as inactive
        if (it != g_mediaInstances.end()) {
            it->second.isActive.store(false);
        }
    }
    
    decoder.currentInstanceHandle = 0;
    decoder.isPlaying.store(false);
    
    logger::info("Stopped playback on decoder {}", decoder.id);
    return true;
}

bool SetDecoderVolume(Decoder& decoder, float volume)
{
    if (!decoder.audioHeader) {
        return false;
    }
    
    decoder.audioHeader->volume = std::clamp(volume, 0.0f, 1.0f);
    logger::debug("Set volume to {} for decoder {}", volume, decoder.id);
    return true;
}


//TODO: Does not seem to be used lmao, should readd
void CheckDecoderHealth(Decoder& decoder)
{
    if (!decoder.isInitialized.load()) {
        return;  // Not initialized, nothing to check
    }
    
    uint32_t currentTime = GetTickCountMilliseconds();
    
    // Check video decoder health
    if (decoder.videoHeader) {
        uint32_t lastBeat = decoder.videoHeader->lastHeartbeat;
        uint32_t timeSinceLastBeat = currentTime - lastBeat;
        
        if (timeSinceLastBeat > HEARTBEAT_TIMEOUT_MS) {
            logger::warn("Video decoder {} appears frozen ({}ms since last beat)",
                decoder.id, timeSinceLastBeat);
            
            if (decoder.videoProcess) {
                DWORD exitCode = STILL_ACTIVE;
				if (GetExitCodeProcess(decoder.videoProcess, &exitCode)) {
                    if (exitCode != STILL_ACTIVE) {
                        logger::error("Video decoder crashed with exit code: {}", exitCode);
                        
                        if (decoder.videoHeader->errorMessage[0]) {
                            logger::error("Decoder error: {}", decoder.videoHeader->errorMessage);
                        }
                        
                        // Mark as not initialized to prevent further use
                        decoder.isInitialized.store(false);
                        decoder.isPlaying.store(false);
                        
                        logger::error("Decoder {} is no longer functional", decoder.id);
                    }
                }
            }
        }
    }
    
    // Check audio decoder health
    if (decoder.audioHeader && decoder.audioProcess) {
        uint32_t lastBeat = decoder.audioHeader->lastHeartbeat;
        uint32_t timeSinceLastBeat = currentTime - lastBeat;
        
        if (timeSinceLastBeat > HEARTBEAT_TIMEOUT_MS) {
            logger::warn("Audio decoder {} appears frozen ({}ms since last beat)",
                decoder.id, timeSinceLastBeat);
            
            DWORD exitCode = STILL_ACTIVE;
            if (GetExitCodeProcess(decoder.audioProcess, &exitCode)) {
                if (exitCode != STILL_ACTIVE) {
                    logger::error("Audio decoder crashed with exit code: {}", exitCode);
                    
                    if (decoder.audioHeader->errorMessage[0]) {
                        logger::error("Audio error: {}", decoder.audioHeader->errorMessage);
                    }
                    
                    // Continue without audio
                    CloseHandle(decoder.audioProcess);
                    decoder.audioProcess = nullptr;
                    logger::warn("Continuing decoder {} without audio", decoder.id);
                }
            }
        }
    }
}

void ClearTextureToBlack(ID3D11DeviceContext* ctx, MediaInstance& instance)
{
	if (!ctx || !instance.mediaTexture) {
        return;
    }
    
    D3D11_MAPPED_SUBRESOURCE mapped{};
	HRESULT hr = ctx->Map(instance.mediaTexture.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
    if (FAILED(hr)) {
		logger::error("Map failed in ClearTextureToBlack for instance {}: 0x{:X}", instance.id, hr);
        return;
    }

    memset(mapped.pData, 0, static_cast<size_t>(mapped.RowPitch) * instance.mediaHeight);
	ctx->Unmap(instance.mediaTexture.Get(), 0);
    
    logger::debug("Texture cleared to black for instance {}", instance.id);
}
