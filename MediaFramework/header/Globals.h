// Globals.h (MediaFramework)
// Global structures and resources.
#pragma once
#include "MediaFrameworkAPI.h"
#include "ScaleformTextureHelper.h"
#include "PCH.h"
#include "Protocol.h"

/** @brief Decoder owns the decoder process and shared memory, can switch between multiple MediaInstances */
struct Decoder
{
	uint64_t id{ 0 };

	HANDLE videoProcess{ nullptr };
	HANDLE audioProcess{ nullptr };

	HANDLE videoShmHandle{ nullptr };
	uint8_t* videoShmView{ nullptr };
	SharedVideoHeader* videoHeader{ nullptr };
	uint8_t* frameData0{ nullptr };
	uint8_t* frameData1{ nullptr };

	HANDLE audioShmHandle{ nullptr };
	uint8_t* audioShmView{ nullptr };
	SharedAudioControl* audioHeader{ nullptr };

	// Shared memory names (consistent for this decoder)
	std::string videoShmName;
	std::string audioShmName;

	// State
	std::atomic<bool> isInitialized{ false };
	std::atomic<bool> isPlaying{ false };
	int64_t lastFrameIndex{ -1 };

	// Currently playing instance (only one at a time)
	MediaInstanceHandle currentInstanceHandle{ 0 };

	// Health monitoring
	uint32_t lastVideoHeartbeat{ 0 };
	uint32_t lastAudioHeartbeat{ 0 };
    
    void Reset()
    {
        isPlaying.store(false);
        isInitialized.store(false);
        lastFrameIndex = -1;
        currentInstanceHandle = 0;
        
        if (videoProcess) {
			CloseHandle(videoProcess);
			videoProcess = nullptr;
        }
        if (audioProcess) {
            CloseHandle(audioProcess);
            audioProcess = nullptr;
        }
        if (videoShmView) {
            UnmapViewOfFile(videoShmView);
            videoShmView = nullptr;
        }
        if (videoShmHandle) {
            CloseHandle(videoShmHandle);
            videoShmHandle = nullptr;
        }
        if (audioShmView) {
            UnmapViewOfFile(audioShmView);
            audioShmView = nullptr;
        }
        if (audioShmHandle) {
            CloseHandle(audioShmHandle);
            audioShmHandle = nullptr;
        }
        
        videoHeader = nullptr;
        audioHeader = nullptr;
        frameData0 = nullptr;
        frameData1 = nullptr;
        lastVideoHeartbeat = 0;
        lastAudioHeartbeat = 0;
    }
};

extern std::unordered_map<uint64_t, std::unique_ptr<Decoder>> g_decoders;
extern std::atomic<uint64_t> g_nextDecoderId;

/** @brief Lightweight media instance - just metadata, decoder does the work */
struct MediaInstance
{
    uint64_t id{ 0 };
    DecoderHandle decoderHandle{ 0 };
    std::string mediaPath;

	MediaComposition mediaComposition { VisualType::None, AudioType::None};
    
    // Playback parameters
	ScaleMode scaleMode{ ScaleMode::Stretch };
    int64_t startFrame{ -1 };
    repeatSetting repeatMode{ repeatSetting::Loop };
    bool repeatConfigured{ false };
    float volume{ 1.0f };

    // Load screen advancing (see MF_TryAdvanceLoadingMedia)
    float maxSeconds{ 0.0f };      // 0 = no limit
    bool endsAtTimeLimit{ false }; // Something else follows the limit, so fade out toward it
    bool blackedOut{ false };      // Ended with nothing to follow

    // Rendering: MODE determines HOW, STAGE determines WHEN, Menu determines WHERE
    RenderMode renderMode{ RenderMode::Fullscreen };
    RenderPipelineStage renderStage{ RenderPipelineStage::Post };
	HookedMenuName hookedMenu{ HookedMenuName::LoadingMenu };
	LoadScreenHoldParams hold{};

    float renderX{ 0.0f };
    float renderY{ 0.0f };
    float renderW{ 1.0f };
    float renderH{ 1.0f };

	FadeParams fadeParams{};
	uint32_t startTime = 0;
	uint32_t duration = 0;

	// GPU resources (instance-owned)
	ComPtr<ID3D11Texture2D> mediaTexture;
	ComPtr<ID3D11ShaderResourceView> srv;
	uint32_t mediaWidth{ 0 };
	uint32_t mediaHeight{ 0 };

	ComPtr<ID3D11Buffer> quadVB;
	bool vbDirty{ true };
    
    // Engine-owned texture the SWF displays (PreUI)
    ScaleformTextureHelper engineTexture;
    
    // State
    std::atomic<bool> isActive{ false };
    std::atomic<bool> pendingClear{ false };

    // Callback
    CallbackFunc finishedCallback{ nullptr };
    void* callbackUserData{ nullptr };
};

extern std::atomic<uint64_t> g_preUIMenuRefCount;
extern std::unordered_map<uint64_t, MediaInstance>& g_mediaInstances;
extern std::atomic<uint64_t> g_nextMediaInstanceId;

/** @brief Global shared resources (shaders, etc.). */
struct VideoResources
{
	ComPtr<ID3D11VertexShader> vs;
	ComPtr<ID3D11PixelShader> ps;
	ComPtr<ID3D11InputLayout> layout;
	ComPtr<ID3D11BlendState> blend;
	ComPtr<ID3D11RasterizerState> raster;
	ComPtr<ID3D11DepthStencilState> depth;
	ComPtr<ID3D11SamplerState> sampler;
	ComPtr<ID3D11Buffer> videoCB;

	using PresentFn = HRESULT(__stdcall*)(IDXGISwapChain*, UINT, UINT);
	PresentFn originalPresent{ nullptr };
	void* presentPtr{ nullptr };

	void Reset()
	{
		vs.Reset();
		ps.Reset();
		layout.Reset();
		blend.Reset();
		raster.Reset();
		depth.Reset();
		sampler.Reset();
		originalPresent = nullptr;
		presentPtr = nullptr;
#ifdef _DEBUG
		logger::debug("Global resources reset");
#endif
	}
};

extern VideoResources g_resources;

extern const char* const kEmbeddedHLSL;

struct Vertex
{
	float pos[4];
	float uv[2];
};

static constexpr size_t SHM_SIZE = 48ULL * 1024ULL * 1024ULL;
static constexpr size_t AUDIO_SHM_SIZE = 4096ULL;  // Small, just control data
static constexpr uint32_t HEARTBEAT_TIMEOUT_MS = 500;

extern std::mutex g_videoMutex;

extern HANDLE g_jobHandle;

// Helper to get decoder from handle
static Decoder* GetDecoder(DecoderHandle handle)
{
	if (auto it = g_decoders.find(handle); it != g_decoders.end())
		return it->second.get();

	return nullptr;
}

// Seconds left before the instance's time limit; FLT_MAX without one
static float TimeLimitRemaining(const MediaInstance& instance)
{
	if (instance.maxSeconds <= 0.0f) {
		return FLT_MAX;
	}
	const float elapsed = static_cast<float>(GetTickCountMilliseconds() - instance.startTime) / 1000.0f;
	return (std::max)(0.0f, instance.maxSeconds - elapsed);
}

// Helper to get media instance from handle
static MediaInstance* GetMediaInstance(MediaInstanceHandle handle)
{
	auto it = g_mediaInstances.find(handle);
	return (it != g_mediaInstances.end()) ? &it->second : nullptr;
}
