// SharedMemoryUtils.cpp (MediaFramework)
#include "SharedMemoryUtils.h"
#include "MediaFrameworkAPI.h"
#include "Globals.h"

namespace
{
    // Creates, maps and zeroes a named mapping
    bool MapSharedMemory(const std::string& name, size_t size, HANDLE& handle, uint8_t*& view)
    {
        handle = CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE,
            0, static_cast<DWORD>(size), name.c_str());
        if (!handle) {
            logger::error("CreateFileMappingA failed for {}: 0x{:X}", name, GetLastError());
            return false;
        }

        view = static_cast<uint8_t*>(MapViewOfFile(handle, FILE_MAP_ALL_ACCESS, 0, 0, size));
        if (!view) {
            logger::error("MapViewOfFile failed for {}: 0x{:X}", name, GetLastError());
            CloseHandle(handle);
            handle = nullptr;
            return false;
        }

        logger::debug("Shared memory mapped: {}", name);
        ZeroMemory(view, size);
        return true;
    }

    void UnmapSharedMemory(HANDLE& handle, uint8_t*& view)
    {
        if (view) {
            UnmapViewOfFile(view);
            view = nullptr;
        }
        if (handle) {
            CloseHandle(handle);
            handle = nullptr;
        }
    }
}

bool CreateDecoderSharedMemory(Decoder& decoder, DecoderComposition decoderComposition)
{
    if (!decoder.videoShmView) {
        if (!MapSharedMemory(decoder.videoShmName, SHM_SIZE, decoder.videoShmHandle, decoder.videoShmView)) {
            return false;
        }
        decoder.videoHeader = reinterpret_cast<SharedVideoHeader*>(decoder.videoShmView);
        decoder.videoHeader->readIndex = 0;
        decoder.videoHeader->writeIndex = 1;
    }
    
    // Continues without audio if this fails
    if (!decoder.audioShmView && decoderComposition.audioType != AudioType::None &&
        MapSharedMemory(decoder.audioShmName, AUDIO_SHM_SIZE, decoder.audioShmHandle, decoder.audioShmView)) {
        decoder.audioHeader = reinterpret_cast<SharedAudioControl*>(decoder.audioShmView);
    }
    
    return true;
}

void CleanupDecoderSharedMemory(Decoder& decoder)
{
    UnmapSharedMemory(decoder.videoShmHandle, decoder.videoShmView);
    decoder.videoHeader = nullptr;
    decoder.frameData0 = nullptr;
    decoder.frameData1 = nullptr;
    
    UnmapSharedMemory(decoder.audioShmHandle, decoder.audioShmView);
    decoder.audioHeader = nullptr;
    
    logger::debug("Shared memory cleaned up for decoder {}", decoder.id);
}
