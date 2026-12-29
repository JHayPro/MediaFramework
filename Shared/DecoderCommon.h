// DecoderCommon.h
// Process plumbing shared by the video and audio decoders.
#pragma once
#include "Protocol.h"

#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <windows.h>
#include <shlobj.h>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/error.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

// ============================================================================
// LOGGING
// ============================================================================
class Logger {
#ifdef _DEBUG
    static inline std::ofstream debugLog;
    static inline bool initialized{ false };
#endif

public:
    static bool Init([[maybe_unused]] const char* logFileName) {
#ifdef _DEBUG
        if (initialized) return true;

        PWSTR documentsRawPath = nullptr;
        if (FAILED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &documentsRawPath))) {
            return false;
        }

        std::filesystem::path documentsPath = documentsRawPath;
        CoTaskMemFree(documentsRawPath);

        std::filesystem::path logDir = documentsPath / "My Games" / "Fallout4" / "F4SE";

        if (!std::filesystem::exists(logDir)) {
            std::filesystem::create_directories(logDir);
        }

        debugLog.open(logDir / logFileName, std::ios::app);

        if (debugLog.is_open()) {
            auto now = std::chrono::system_clock::now();
            debugLog << std::format("\n========== New Session: {:%F %T} ==========\n", now);
            initialized = true;
        }
        return initialized;
#else
        return true;
#endif
    }

    static void Error(const std::string& msg, int errorCode = 0) {
        std::string line = "ERROR: " + msg;
        if (errorCode != 0) {
            char errBuf[256];
            av_strerror(errorCode, errBuf, sizeof(errBuf));
            line += std::format(" (FFmpeg: {})", errBuf);
        }
        std::cerr << line << std::endl;
        Write(line);
    }

    static void Debug(const std::string& msg) { Write("DEBUG: " + msg); }

    static void Info(const std::string& msg) { Write("INFO: " + msg); }

private:
    static void Write([[maybe_unused]] const std::string& line) {
#ifdef _DEBUG
        if (initialized && debugLog.is_open()) {
            debugLog << line << std::endl;
        }
#endif
    }
};

// Marks the decoder as failed and publishes the reason to the DLL
template<typename Header>
void ReportError(Header& header, const std::string& message, int code = 0) {
    Logger::Error(message, code);
    header.decoderState = STATE_ERROR;
    header.errorCode = (code != 0) ? static_cast<uint32_t>(code) : 1;

    std::string fullMsg = message;
    if (code != 0) {
        char errBuf[128];
        av_strerror(code, errBuf, sizeof(errBuf));
        fullMsg = std::format("{} ({})", message, errBuf);
    }

    strncpy_s(header.errorMessage, sizeof(header.errorMessage), fullMsg.c_str(), _TRUNCATE);
}

// ============================================================================
// RAII WRAPPERS
// ============================================================================
template<typename Header>
class SharedMemoryMap {
    HANDLE mapHandle{ nullptr };
    void* buffer{ nullptr };

public:
    explicit SharedMemoryMap(const std::string& name) {
        mapHandle = OpenFileMappingA(FILE_MAP_ALL_ACCESS, FALSE, name.c_str());
        if (mapHandle) {
            buffer = MapViewOfFile(mapHandle, FILE_MAP_ALL_ACCESS, 0, 0, 0);
            if (!buffer) {
                Logger::Error("Failed to map view of file", GetLastError());
            }
        }
        else {
            Logger::Error("Failed to open shared memory mapping", GetLastError());
        }
    }

    ~SharedMemoryMap() {
        if (buffer) UnmapViewOfFile(buffer);
        if (mapHandle) CloseHandle(mapHandle);
    }

    bool IsValid() const { return buffer != nullptr; }
    void* GetBuffer() const { return buffer; }
    Header* GetHeader() const { return static_cast<Header*>(buffer); }

    SharedMemoryMap(const SharedMemoryMap&) = delete;
    SharedMemoryMap& operator=(const SharedMemoryMap&) = delete;
};

struct AVDeleter {
    void operator()(AVFormatContext* ctx) const { if (ctx) avformat_close_input(&ctx); }
    void operator()(AVCodecContext* ctx) const { if (ctx) avcodec_free_context(&ctx); }
    void operator()(AVFrame* frame) const { if (frame) av_frame_free(&frame); }
    void operator()(AVPacket* packet) const { if (packet) av_packet_free(&packet); }
    void operator()(SwsContext* ctx) const { if (ctx) sws_freeContext(ctx); }
    void operator()(SwrContext* ctx) const { if (ctx) swr_free(&ctx); }
};

template<typename T>
using AVPtr = std::unique_ptr<T, AVDeleter>;

// ============================================================================
// HEARTBEAT MONITOR
// ============================================================================
class HeartbeatMonitor {
    static constexpr std::chrono::milliseconds INTERVAL{ 100 };

    volatile uint32_t& heartbeat;
    std::chrono::steady_clock::time_point lastBeat;

public:
    explicit HeartbeatMonitor(volatile uint32_t& target) : heartbeat(target) {
        lastBeat = std::chrono::steady_clock::now();
        heartbeat = GetTickCountMilliseconds();
    }

    void MaybeUpdate() {
        auto now = std::chrono::steady_clock::now();
        if (now - lastBeat >= INTERVAL) {
            heartbeat = GetTickCountMilliseconds();
            lastBeat = now;
        }
    }
};

// ============================================================================
// COMMAND LOOP
// ============================================================================

// Dispatches DLL commands until asked to exit. The handlers acknowledge their own command.
template<typename Header, typename Play, typename Stop, typename Seek>
void RunCommandLoop(Header& header, HeartbeatMonitor& heartbeat, Play play, Stop stop, Seek seek) {
    header.decoderState = STATE_IDLE;
    Logger::Info("Warm decoder ready - waiting for commands");

    while (!header.shouldExit) {
        heartbeat.MaybeUpdate();

        const uint32_t cmd = header.command;
        switch (cmd) {
        case CMD_NONE:
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            continue;
        case CMD_PLAY:
            play();
            continue;
        case CMD_STOP:
            stop();
            continue;
        case CMD_SEEK:
            seek();
            continue;
        case CMD_PAUSE:
            Logger::Info("Pause command TODO");
            break;
        default:
            Logger::Error(std::format("Unknown command: {}", cmd));
            break;
        }
        header.command = CMD_NONE;
        header.commandAck = 1;
    }

    Logger::Info("Decoder shutting down");
}

// ============================================================================
// PROCESS ENTRY
// ============================================================================

// Opens the shared memory named on the command line, resets the common header fields and runs
// the decoder. `run` receives the header and the mapped base address.
template<typename Header, typename Run>
int RunDecoderProcess(int argc, char* argv[], const char* logFileName, Run run) {
    if (!Logger::Init(logFileName)) {
        std::cerr << "Warning: Failed to initialize debug logging" << std::endl;
    }

    Logger::Info("========== MediaFramework Warm Decoder Starting ==========");

    if (argc < 2) {
        Logger::Error("Usage: <decoder>.exe <shared_mem_name>");
        return 1;
    }

    const std::string sharedMemName = argv[1];

    SharedMemoryMap<Header> sharedMem(sharedMemName);
    if (!sharedMem.IsValid()) {
        Logger::Error(std::format("Failed to open shared memory: {}", sharedMemName));
        return 1;
    }

    auto* header = sharedMem.GetHeader();

    header->shouldExit = 0;
    header->errorCode = 0;
    header->errorMessage[0] = '\0';
    header->decoderState = STATE_INITIALIZING;
    header->command = CMD_NONE;
    header->commandAck = 0;
    header->lastHeartbeat = GetTickCountMilliseconds();

    try {
        run(*header, sharedMem.GetBuffer());
    }
    catch (const std::exception& e) {
        ReportError(*header, e.what());
    }

    Logger::Info("========== MediaFramework Decoder Exiting ==========");
    return 0;
}
