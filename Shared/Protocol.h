// Protocol.h
// Shared memory contract between the MediaFramework DLL and the decoder processes.
#pragma once
#include <chrono>
#include <cstdint>

// Decoder states
constexpr uint32_t STATE_INITIALIZING = 0;
constexpr uint32_t STATE_IDLE = 1;
constexpr uint32_t STATE_PLAYING = 2;
constexpr uint32_t STATE_PAUSED = 3;
constexpr uint32_t STATE_ERROR = 4;

// Decoder commands
constexpr uint32_t CMD_NONE = 0;
constexpr uint32_t CMD_PLAY = 1;
constexpr uint32_t CMD_PAUSE = 2;
constexpr uint32_t CMD_STOP = 3;
constexpr uint32_t CMD_SEEK = 4;

inline uint32_t GetTickCountMilliseconds()
{
	return static_cast<uint32_t>(
		std::chrono::duration_cast<std::chrono::milliseconds>(
			std::chrono::steady_clock::now().time_since_epoch())
		.count());
}

/** @brief Shared memory layout for audio decoder. */
struct SharedAudioControl
{
	// Status
	volatile uint32_t isPlaying{ 0 };
	volatile uint32_t shouldExit{ 0 };
	volatile uint32_t lastHeartbeat{ 0 };
	volatile uint32_t decoderState{ 0 };

	// Synchronization with video decoder
	volatile double currentAudioPTS{ 0.0 };
	volatile double targetVideoPTS{ 0.0 };
	volatile int32_t syncDriftMs{ 0 };

	// 3D Position (updated by DLL every frame)
	float listenerX{ 0.0f };
	float listenerY{ 0.0f };
	float listenerZ{ 0.0f };
	float listenerFrontX{ 0.0f };
	float listenerFrontY{ 1.0f };
	float listenerFrontZ{ 0.0f };
	float listenerUpX{ 0.0f };
	float listenerUpY{ 0.0f };
	float listenerUpZ{ 1.0f };

	float emitterX{ 0.0f };
	float emitterY{ 0.0f };
	float emitterZ{ 0.0f };

	// Audio properties
	float volume{ 1.0f };
	float maxDistance{ 30.0f };
	float minDistance{ 1.0f };

	// Audio info
	volatile uint32_t sampleRate{ 0 };
	volatile uint32_t channels{ 0 };

	// Error reporting
	char errorMessage[256]{ 0 };
	volatile uint32_t errorCode{ 0 };

	// Command system (for warm decoder)
	volatile uint32_t command{ CMD_NONE };
	volatile uint32_t commandAck{ 0 };   // Command acknowledged (set by decoder)
	char audioPath[512]{ 0 };            // Path for play command
	volatile uint32_t loopEnabled{ 1 };  // 0 = once, 1 = loop, 2 = ping-pong
	volatile float seekTime{ 0.0f };     // Seek time in seconds

	uint32_t reserved[4]{ 0 };
};

/** @brief Shared memory layout for video decoder; frame buffers follow the header. */
struct SharedVideoHeader
{
	// Video dimensions and format
	volatile uint32_t width{ 0 };
	volatile uint32_t height{ 0 };
	volatile uint32_t pixelFormat{ 0 };
	volatile uint32_t dataSize{ 0 };

	// Frame control
	volatile uint32_t frameIndex{ 0 };    // Frames decoded THIS session
	volatile int64_t absoluteFrame{ 0 };  // Total frames from video start
	volatile uint32_t isReady{ 0 };
	volatile uint32_t writeIndex{ 0 };
	volatile uint32_t readIndex{ 0 };

	// Health monitoring
	volatile uint32_t lastHeartbeat{ 0 };
	volatile uint32_t decoderState{ 0 };
	volatile uint32_t shouldExit{ 0 };

	// Error reporting
	char errorMessage[256]{ 0 };
	volatile uint32_t errorCode{ 0 };

	// Audio sync support
	volatile uint32_t hasAudio{ 0 };
	volatile double videoPTS{ 0.0 };
	volatile double videoFPS{ 0.0 };

	// Command system (for warm decoder)
	volatile uint32_t command{ CMD_NONE };
	volatile uint32_t commandAck{ 0 };   // Command acknowledged (set by decoder)
	char videoPath[512]{ 0 };            // Path for play command
	volatile int64_t seekFrame{ -1 };    // Start/seek frame
	volatile uint32_t loopEnabled{ 1 };  // 0 = once, 1 = loop, 2 = ping-pong
	volatile float targetFPS{ 0.0f };    // Target FPS (0 = native)

	volatile float videoDuration{ 0.0f }; // Video stream duration in seconds; 0 if unknown
	volatile float videoPosition{ 0.0f }; // Published frame's position relative to the stream start
	volatile uint32_t reversePlayback{ 0 };
	volatile uint32_t stopAtBoundary{ 0 };
};
