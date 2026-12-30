#include "DecoderCommon.h"

#include <algorithm>
#include <cmath>
#include <deque>
#include <vector>

// ============================================================================
// CONSTANTS & CONFIGURATION
// ============================================================================
constexpr uint32_t PIXEL_FORMAT_BGRA = 0;
constexpr uint32_t BYTES_PER_PIXEL = 4;
constexpr int64_t NANOSECONDS_PER_SECOND = 1'000'000'000;

// ============================================================================
// VIDEO DECODER CLASS
// ============================================================================
class VideoDecoder {
    AVPtr<AVFormatContext> formatCtx;
    AVPtr<AVCodecContext> codecCtx;
    AVPtr<SwsContext> swsCtx;
    AVPtr<AVFrame> rawFrame;
    AVPtr<AVFrame> bgraFrame;
    AVPtr<AVPacket> packet;

    AVStream* videoStream{ nullptr };
    int videoStreamIdx{ -1 };
    uint8_t* bgraBuffer{ nullptr };

    uint32_t width{ 0 };
    uint32_t height{ 0 };
    uint32_t dataSize{ 0 };
    double nativeFps{ 0.0 };
    double videoStartTime{ 0.0 };
    float videoDuration{ 0.0f };
    bool hasAudio{ false };
    bool draining{ false };
    int64_t currentAbsoluteFrame{ 0 };
    double framePTS{ 0.0 };
    float framePosition{ 0.0f };
    bool frameHasTimestamp{ false };
    std::string currentVideoPath;

    SharedVideoHeader* header{ nullptr };

public:
    ~VideoDecoder() {
        Cleanup();
    }

    void Cleanup() {
        if (bgraBuffer) {
            av_free(bgraBuffer);
            bgraBuffer = nullptr;
        }
        
        packet.reset();
        bgraFrame.reset();
        rawFrame.reset();
        swsCtx.reset();
        codecCtx.reset();
        formatCtx.reset();
        
        videoStream = nullptr;
        videoStreamIdx = -1;
        width = 0;
        height = 0;
        dataSize = 0;
        videoStartTime = 0.0;
        videoDuration = 0.0f;
        currentVideoPath.clear();
    }

    bool IsInitialized() const { return formatCtx != nullptr; }
    std::string GetCurrentVideoPath() const { return currentVideoPath; }

    bool Initialize(const std::string& videoPath, SharedVideoHeader* h) {
        header = h;
        header->decoderState = STATE_INITIALIZING;

        // Open video file
        AVFormatContext* rawFormatCtx = nullptr;
        int ret = avformat_open_input(&rawFormatCtx, videoPath.c_str(), nullptr, nullptr);
        if (ret < 0) {
            SetError(std::format("Failed to open video file: {}", videoPath), ret);
            return false;
        }
        formatCtx.reset(rawFormatCtx);

        ret = avformat_find_stream_info(formatCtx.get(), nullptr);
        if (ret < 0) {
            SetError("Failed to find stream info", ret);
            return false;
        }

        // Find video stream
        videoStreamIdx = av_find_best_stream(formatCtx.get(), AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
        if (videoStreamIdx < 0) {
            SetError("No video stream found", videoStreamIdx);
            return false;
        }
        videoStream = formatCtx->streams[videoStreamIdx];

        // Check for audio stream
        int audioStreamIdx = av_find_best_stream(formatCtx.get(), AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
        hasAudio = (audioStreamIdx >= 0);
        header->hasAudio = hasAudio ? 1 : 0;

        Logger::Info(std::format("Video has audio: {}", hasAudio ? "YES" : "NO"));

        // Setup decoder
        const AVCodec* decoder = avcodec_find_decoder(videoStream->codecpar->codec_id);
        if (!decoder) {
            SetError("Video decoder not found");
            return false;
        }

        AVCodecContext* rawCodecCtx = avcodec_alloc_context3(decoder);
        if (!rawCodecCtx) {
            SetError("Failed to allocate codec context");
            return false;
        }
        codecCtx.reset(rawCodecCtx);

        ret = avcodec_parameters_to_context(codecCtx.get(), videoStream->codecpar);
        if (ret < 0) {
            SetError("Failed to copy codec parameters", ret);
            return false;
        }

        ret = avcodec_open2(codecCtx.get(), decoder, nullptr);
        if (ret < 0) {
            SetError("Failed to open codec", ret);
            return false;
        }

        // Store video properties
        width = codecCtx->width;
        height = codecCtx->height;
        dataSize = width * height * BYTES_PER_PIXEL;
        nativeFps = av_q2d(videoStream->r_frame_rate);
        const double timeBase = av_q2d(videoStream->time_base);
        if (!std::isfinite(timeBase) || timeBase <= 0.0) {
            SetError("Video stream has an invalid time base");
            return false;
        }
        if (videoStream->start_time != AV_NOPTS_VALUE) {
            videoStartTime = videoStream->start_time * timeBase;
        } else if (formatCtx->start_time != AV_NOPTS_VALUE) {
            videoStartTime = static_cast<double>(formatCtx->start_time) / AV_TIME_BASE;
        }
        if (videoStream->duration != AV_NOPTS_VALUE && videoStream->duration > 0) {
            videoDuration = static_cast<float>(videoStream->duration * timeBase);
        } else if (formatCtx->duration != AV_NOPTS_VALUE && formatCtx->duration > 0) {
            videoDuration = static_cast<float>(static_cast<double>(formatCtx->duration) / AV_TIME_BASE);
        } else {
            Logger::Info("Video duration unavailable; end-of-video fade is disabled");
        }
        if (!std::isfinite(videoDuration) || videoDuration < 0.0f) {
            videoDuration = 0.0f;
            Logger::Info("Video duration invalid; end-of-video fade is disabled");
        }

        // Setup scaler
        SwsContext* rawSwsCtx = sws_getContext(
            width, height, codecCtx->pix_fmt,
            width, height, AV_PIX_FMT_BGRA,
            SWS_BILINEAR, nullptr, nullptr, nullptr);
        if (!rawSwsCtx) {
            SetError("Failed to create scaler");
            return false;
        }
        swsCtx.reset(rawSwsCtx);

        // Allocate frames
        AVFrame* rawRawFrame = av_frame_alloc();
        AVFrame* rawBgraFrame = av_frame_alloc();
        if (!rawRawFrame || !rawBgraFrame) {
            SetError("Failed to allocate frames");
            if (rawRawFrame) av_frame_free(&rawRawFrame);
            if (rawBgraFrame) av_frame_free(&rawBgraFrame);
            return false;
        }
        rawFrame.reset(rawRawFrame);
        bgraFrame.reset(rawBgraFrame);

        // Allocate BGRA buffer
        size_t bufferSize = static_cast<size_t>(width * BYTES_PER_PIXEL) * height;
        bgraBuffer = static_cast<uint8_t*>(av_malloc(bufferSize));
        if (!bgraBuffer) {
            SetError("Failed to allocate BGRA buffer");
            return false;
        }

        av_image_fill_arrays(bgraFrame->data, bgraFrame->linesize, bgraBuffer,
            AV_PIX_FMT_BGRA, width, height, 1);
        bgraFrame->width = width;
        bgraFrame->height = height;
        bgraFrame->format = AV_PIX_FMT_BGRA;

        // Allocate packet
        AVPacket* rawPacket = av_packet_alloc();
        if (!rawPacket) {
            SetError("Failed to allocate packet");
            return false;
        }
        packet.reset(rawPacket);

        currentVideoPath = videoPath;
        currentAbsoluteFrame = 0;

        // Update header with video info
        header->width = width;
        header->height = height;
        header->pixelFormat = PIXEL_FORMAT_BGRA;
        header->dataSize = dataSize;

        Logger::Info(std::format("Decoder initialized: {}x{} @ {} FPS", width, height, nativeFps));
        return true;
    }

    bool SeekToFrame(int64_t frameNumber) {
        if (frameNumber <= 0) {
            return ResetToStart();
        }

        int64_t timestamp = av_rescale_q(frameNumber,
            av_inv_q(videoStream->r_frame_rate), videoStream->time_base);
        timestamp += static_cast<int64_t>(videoStartTime / av_q2d(videoStream->time_base));

        int ret = av_seek_frame(formatCtx.get(), videoStreamIdx, timestamp, AVSEEK_FLAG_BACKWARD);
        if (ret < 0) {
            Logger::Error("Failed to seek to frame " + std::to_string(frameNumber), ret);
            return false;
        }

        avcodec_flush_buffers(codecCtx.get());
        draining = false;
        currentAbsoluteFrame = frameNumber;

        Logger::Debug("Seeked to absolute frame: " + std::to_string(frameNumber));
        return true;
    }

    bool ResetToStart() {
        if (!SeekToTime(0.0)) {
            return false;
        }
        currentAbsoluteFrame = 0;
        return true;
    }

    enum class DecodeResult { Success, NeedMoreData, EndOfFile, Error };

    bool SeekToTime(double seconds) {
        const auto timestamp = static_cast<int64_t>((videoStartTime + seconds) / av_q2d(videoStream->time_base));
        const int ret = av_seek_frame(formatCtx.get(), videoStreamIdx, timestamp, AVSEEK_FLAG_BACKWARD);
        if (ret < 0) {
            SetError("Failed to seek during reverse playback", ret);
            return false;
        }
        avcodec_flush_buffers(codecCtx.get());
        draining = false;
        return true;
    }

    DecodeResult DecodeNextFrame(uint8_t* outputBuffer) {
        int ret = avcodec_receive_frame(codecCtx.get(), rawFrame.get());

        if (ret == 0) {
            sws_scale(swsCtx.get(), rawFrame->data, rawFrame->linesize,
                0, height, bgraFrame->data, bgraFrame->linesize);

            memcpy(outputBuffer, bgraFrame->data[0], dataSize);

            frameHasTimestamp = rawFrame->best_effort_timestamp != AV_NOPTS_VALUE;
            if (frameHasTimestamp) {
                framePTS = rawFrame->best_effort_timestamp * av_q2d(videoStream->time_base);
                framePosition = static_cast<float>((std::max)(0.0, framePTS - videoStartTime));
            } else if (nativeFps > 0.0) {
                framePosition = static_cast<float>(currentAbsoluteFrame / nativeFps);
            }

            currentAbsoluteFrame++;

            av_frame_unref(rawFrame.get());
            return DecodeResult::Success;
        }

        if (ret == AVERROR_EOF) {
            return DecodeResult::EndOfFile;
        }
        if (ret != AVERROR(EAGAIN)) {
            SetError("avcodec_receive_frame failed", ret);
            return DecodeResult::Error;
        }

        // Need to feed more packets
        while (true) {
            ret = av_read_frame(formatCtx.get(), packet.get());

            if (ret == AVERROR_EOF) {
                if (draining) {
                    return DecodeResult::EndOfFile;
                }
                draining = true;
                ret = avcodec_send_packet(codecCtx.get(), nullptr);
                if (ret < 0 && ret != AVERROR_EOF) {
                    SetError("Failed to drain video decoder", ret);
                    return DecodeResult::Error;
                }
                return DecodeResult::NeedMoreData;
            }

            if (ret < 0) {
                SetError("av_read_frame failed", ret);
                return DecodeResult::Error;
            }

            if (packet->stream_index == videoStreamIdx) {
                ret = avcodec_send_packet(codecCtx.get(), packet.get());
                av_packet_unref(packet.get());

                if (ret < 0) {
                    SetError("avcodec_send_packet failed", ret);
                    return DecodeResult::Error;
                }

                return DecodeResult::NeedMoreData;
            }

            av_packet_unref(packet.get());
        }
    }

    uint32_t GetWidth() const { return width; }
    uint32_t GetHeight() const { return height; }
    uint32_t GetDataSize() const { return dataSize; }
    double GetNativeFps() const { return nativeFps; }
    float GetVideoDuration() const { return videoDuration; }
    float GetFramePosition() const { return framePosition; }
    bool FrameHasTimestamp() const { return frameHasTimestamp; }
    void PublishFrameMetadata() {
        header->videoPTS = framePTS;
        header->videoPosition = framePosition;
        header->absoluteFrame = currentAbsoluteFrame;
    }
    void SetFrameMetadata(float position, double pts, int64_t frame) {
        framePosition = position;
        framePTS = pts;
        currentAbsoluteFrame = frame;
    }
    double GetFramePTS() const { return framePTS; }
    bool HasAudio() const { return hasAudio; }

private:
    void SetError(const std::string& message, int code = 0) {
        ReportError(*header, message, code);
    }
};

// ============================================================================
// PLAYBACK LOOP
// ============================================================================
class PlaybackLoop {
    struct ReverseFrame {
        std::vector<uint8_t> pixels;
        float position;
        double pts;
        int64_t frame;
    };

    SharedVideoHeader* header;
    VideoDecoder& decoder;
    HeartbeatMonitor& heartbeat;

    double effectiveFps;
    std::chrono::nanoseconds frameDuration;
    std::chrono::steady_clock::time_point nextFrameTime;
    uint32_t repeatMode;
    bool shouldStop{ false };
    std::vector<uint8_t> reverseScratch;
    std::deque<ReverseFrame> reverseFrames;

public:
    PlaybackLoop(SharedVideoHeader* h, VideoDecoder& d, HeartbeatMonitor& hb, double targetFps, uint32_t repeat)
        : header(h), decoder(d), heartbeat(hb), repeatMode(repeat)
    {
        effectiveFps = (targetFps > 0.0) ? targetFps : decoder.GetNativeFps();
        frameDuration = std::chrono::nanoseconds(static_cast<int64_t>(NANOSECONDS_PER_SECOND / effectiveFps));
        nextFrameTime = std::chrono::steady_clock::now();

        header->videoFPS = effectiveFps;

        Logger::Info(std::format("Playback configured: {} FPS, repeat mode {}", effectiveFps, repeatMode));
    }

    void Stop() { shouldStop = true; }

    bool Run(uint8_t* buffer0, uint8_t* buffer1) {
        header->decoderState = STATE_PLAYING;
        Logger::Info("Starting playback loop");

        uint32_t framesDecoded = 0;
        auto startTime = std::chrono::steady_clock::now();
        shouldStop = false;
        while (!header->shouldExit && !shouldStop) {
            heartbeat.MaybeUpdate();

            // Check for stop command
            if (header->command == CMD_STOP) {
                header->command = CMD_NONE;
                header->commandAck = 1;
                Logger::Info("Stop command received");
                break;
            }

            uint8_t* currentBuffer = (header->writeIndex == 0) ? buffer0 : buffer1;

            auto result = header->reversePlayback
                ? DecodePreviousFrame(currentBuffer)
                : decoder.DecodeNextFrame(currentBuffer);

            switch (result) {
            case VideoDecoder::DecodeResult::Success:
                PublishFrame();
                ThrottleFramerate();
                framesDecoded++;
                break;

            case VideoDecoder::DecodeResult::NeedMoreData:
                heartbeat.MaybeUpdate();
                continue;

            case VideoDecoder::DecodeResult::EndOfFile:
                if (repeatMode == 0 || header->stopAtBoundary) {
                    Logger::Info(std::format("End of video - decoded {} frames", framesDecoded));
                    header->decoderState = STATE_IDLE;
                    return true;  // Natural end
                }
                if (repeatMode == 2 && !header->reversePlayback) {
                    header->reversePlayback = 1;
                } else {
                    header->reversePlayback = 0;
                    if (!decoder.ResetToStart()) {
                        return false;
                    }
                }
                nextFrameTime = std::chrono::steady_clock::now();
                break;

            case VideoDecoder::DecodeResult::Error:
                Logger::Error(std::format("Decode error at frame {}", framesDecoded));
                header->decoderState = STATE_ERROR;
                return false;
            }
        }

        auto endTime = std::chrono::steady_clock::now();
        auto duration = std::chrono::duration_cast<std::chrono::seconds>(endTime - startTime).count();
        Logger::Info(std::format("Playback stopped: {} frames in {}s", framesDecoded, duration));
        header->decoderState = STATE_IDLE;
        return true;
    }

private:
    VideoDecoder::DecodeResult DecodePreviousFrame(uint8_t* outputBuffer) {
        const float current = header->videoPosition;
        if (current <= 0.0f) {
            return VideoDecoder::DecodeResult::EndOfFile;
        }
        const size_t frameSize = decoder.GetDataSize();
        if (frameSize == 0) {
            ReportError(*header, "Reverse playback has an empty video frame");
            return VideoDecoder::DecodeResult::Error;
        }
        const size_t cacheLimit = (std::max)(size_t{ 1 },
            (std::min)(size_t{ 256 }, size_t{ 128 } * 1024 * 1024 / frameSize));
        reverseScratch.resize(frameSize);
        double lookback = (std::max)(2.0, static_cast<double>(cacheLimit)) / effectiveFps;
        while (reverseFrames.empty() && !header->shouldExit && header->command != CMD_STOP) {
            // A keyframe's decode timestamp can precede its presentation timestamp.
            const double seekTime = (std::max)(0.0, static_cast<double>(current) - lookback);
            if (!decoder.SeekToTime(seekTime)) {
                return VideoDecoder::DecodeResult::Error;
            }
            while (!header->shouldExit && header->command != CMD_STOP) {
                heartbeat.MaybeUpdate();
                const auto result = decoder.DecodeNextFrame(reverseScratch.data());
                if (result == VideoDecoder::DecodeResult::NeedMoreData) {
                    continue;
                }
                if (result == VideoDecoder::DecodeResult::Error) {
                    return result;
                }
                if (result == VideoDecoder::DecodeResult::EndOfFile) {
                    break;
                }
                if (!decoder.FrameHasTimestamp()) {
                    ReportError(*header, "Reverse playback requires video frame timestamps");
                    return VideoDecoder::DecodeResult::Error;
                }
                if (decoder.GetFramePosition() >= current - 0.00001f) {
                    break;
                }
                if (reverseFrames.size() == cacheLimit) {
                    reverseFrames.pop_front();
                }
                // The decoder's running count is meaningless after a seek, so derive the number from the position
                reverseFrames.push_back({ reverseScratch, decoder.GetFramePosition(), decoder.GetFramePTS(),
                    static_cast<int64_t>(std::llround(decoder.GetFramePosition() * decoder.GetNativeFps())) + 1 });
            }
            if (!reverseFrames.empty() || seekTime == 0.0) {
                break;
            }
            lookback *= 2.0;
        }
        if (reverseFrames.empty()) {
            return VideoDecoder::DecodeResult::EndOfFile;
        }
        const ReverseFrame& frame = reverseFrames.back();
        memcpy(outputBuffer, frame.pixels.data(), frameSize);
        decoder.SetFrameMetadata(frame.position, frame.pts, frame.frame);
        reverseFrames.pop_back();
        return VideoDecoder::DecodeResult::Success;
    }

    void PublishFrame() {
        decoder.PublishFrameMetadata();
        header->readIndex = header->writeIndex;
        header->writeIndex = 1 - header->writeIndex;
        header->frameIndex++;
        header->isReady = 1;
    }

    void ThrottleFramerate() {
        nextFrameTime += frameDuration;
        auto now = std::chrono::steady_clock::now();

        if (nextFrameTime > now) {
            std::this_thread::sleep_until(nextFrameTime);
        }
        else {
            if ((now - nextFrameTime) > std::chrono::milliseconds(100)) {
                Logger::Debug(std::format("Frame timing reset - was behind by {}ms",
                    std::chrono::duration_cast<std::chrono::milliseconds>(now - nextFrameTime).count()));
                nextFrameTime = now;
            }
        }
    }
};

// ============================================================================
// WARM DECODER MANAGER
// ============================================================================
class WarmDecoderManager {
    SharedVideoHeader* header;
    VideoDecoder decoder;
    HeartbeatMonitor heartbeat;
    std::unique_ptr<PlaybackLoop> currentPlayback;
    
    uint8_t* buffer0{ nullptr };
    uint8_t* buffer1{ nullptr };

public:
    WarmDecoderManager(SharedVideoHeader* h, void* sharedBuffer)
        : header(h), heartbeat(h->lastHeartbeat)
    {
        // Calculate buffer pointers
        uint8_t* baseBuffer = static_cast<uint8_t*>(sharedBuffer) + sizeof(SharedVideoHeader);
        buffer0 = baseBuffer;
        // buffer1 will be set after we know dataSize
    }

    void Run() {
        RunCommandLoop(*header, heartbeat,
            [this] { HandlePlayCommand(); },
            [this] { HandleStopCommand(); },
            [this] { HandleSeekCommand(); });
    }

private:
    void HandlePlayCommand() {
        std::string videoPath = header->videoPath;
        int64_t seekFrame = header->seekFrame;
        uint32_t repeatMode = header->loopEnabled;
        float targetFps = header->targetFPS;

        Logger::Info(std::format("Play command: path='{}', seekFrame={}, loop={}, fps={}",
            videoPath, seekFrame, repeatMode, targetFps));

        // Acknowledge command immediately
        header->command = CMD_NONE;
        header->commandAck = 1;

        // Check if we need to reinitialize with a different video
        const bool initializing = !decoder.IsInitialized() || decoder.GetCurrentVideoPath() != videoPath;
        if (initializing) {
            Logger::Info("Initializing new video");
            
            // Clean up old decoder if exists
            if (decoder.IsInitialized()) {
                decoder.Cleanup();
            }

            if (!decoder.Initialize(videoPath, header)) {
                Logger::Error("Failed to initialize video");
                header->decoderState = STATE_ERROR;
                return;
            }

            // Update buffer1 pointer now that we know dataSize
            buffer1 = buffer0 + header->dataSize;
        }
        else {
            Logger::Info("Reusing existing decoder for same video");
        }

        // Seek if requested
        if (seekFrame > 0) {
            if (!decoder.SeekToFrame(seekFrame)) {
                Logger::Error("Failed to seek to frame, starting from beginning");
                if (!decoder.ResetToStart()) {
                    return;
                }
            }
        }
        else if (!initializing) {
            if (!decoder.ResetToStart()) {
                Logger::Error("Failed to seek to start");
                return;
            }
        }

        // Reset frame counters
        header->frameIndex = 0;
        header->isReady = 0;
        header->videoPosition = 0.0f;
        header->videoDuration = decoder.GetVideoDuration();

        const double playbackFps = targetFps > 0.0f ? targetFps : decoder.GetNativeFps();
        if (!std::isfinite(playbackFps) || playbackFps <= 0.0) {
            ReportError(*header, "Video has an invalid playback frame rate");
            return;
        }

        // Create playback loop and run
        currentPlayback = std::make_unique<PlaybackLoop>(
            header, decoder, heartbeat, 
            static_cast<double>(targetFps), repeatMode
        );

        currentPlayback->Run(buffer0, buffer1);
        currentPlayback.reset();

        Logger::Info("Playback completed, returning to idle");
    }

    void HandleStopCommand() {
        Logger::Info("Stop command received");
        
        if (currentPlayback) {
            currentPlayback->Stop();
        }

        header->command = CMD_NONE;
        header->commandAck = 1;
        header->isReady = 0;
        header->decoderState = STATE_IDLE;
    }

    void HandleSeekCommand() {
        int64_t seekFrame = header->seekFrame;
        Logger::Info(std::format("Seek command: frame={}", seekFrame));

        if (decoder.IsInitialized()) {
            if (decoder.SeekToFrame(seekFrame)) {
                Logger::Info("Seek successful");
            }
            else {
                Logger::Error("Seek failed");
            }
        }
        else {
            Logger::Error("Cannot seek - no video loaded");
        }

        header->command = CMD_NONE;
        header->commandAck = 1;
    }
};

// ============================================================================
// MAIN ENTRY POINT
// ============================================================================
int main(int argc, char* argv[]) {
    return RunDecoderProcess<SharedVideoHeader>(argc, argv, "MediaFramework_VideoDecoder.log",
        [](SharedVideoHeader& header, void* sharedBuffer) {
            header.writeIndex = 0;
            header.readIndex = 1;
            header.frameIndex = 0;
            header.isReady = 0;

            WarmDecoderManager manager(&header, sharedBuffer);
            manager.Run();

            header.isReady = 0;
        });
}
