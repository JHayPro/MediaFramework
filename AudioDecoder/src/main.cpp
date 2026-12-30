#include "DecoderCommon.h"

// ============================================================================
// CONSTANTS & CONFIGURATION
// ============================================================================
constexpr uint32_t AUDIO_BUFFER_COUNT = 6; 
constexpr uint32_t AUDIO_BUFFER_SIZE_MS = 300;

// ============================================================================
// XAUDIO2 VOICE CALLBACK
// ============================================================================
class AudioCallback : public IXAudio2VoiceCallback {
public:
    std::queue<size_t> freeQueue;
    std::mutex freeQueueMutex;
    std::atomic<int> pendingBuffers{ 0 };

    void STDMETHODCALLTYPE OnVoiceProcessingPassStart(UINT32) override {}
    void STDMETHODCALLTYPE OnVoiceProcessingPassEnd() override {}
    void STDMETHODCALLTYPE OnStreamEnd() override {}
    void STDMETHODCALLTYPE OnBufferStart(void*) override {}

    void STDMETHODCALLTYPE OnBufferEnd(void* pContext) override {
        size_t idx = static_cast<size_t>(reinterpret_cast<uintptr_t>(pContext));
        {
            std::lock_guard<std::mutex> lock(freeQueueMutex);
            freeQueue.push(idx);
        }
        pendingBuffers.fetch_sub(1, std::memory_order_relaxed);
    }

    void STDMETHODCALLTYPE OnLoopEnd(void*) override {}
    void STDMETHODCALLTYPE OnVoiceError(void*, HRESULT) override {}
};

// ============================================================================
// AUDIO DECODER CLASS
// ============================================================================
class AudioDecoder {
    AVPtr<AVFormatContext> formatCtx;
    AVPtr<AVCodecContext> codecCtx;
    AVPtr<SwrContext> swrCtx;
    AVPtr<AVFrame> frame;
    AVPtr<AVPacket> packet;

    AVStream* audioStream{ nullptr };
    int audioStreamIdx{ -1 };

    uint32_t sampleRate{ 0 };
    uint32_t channels{ 0 };
    AVSampleFormat targetFormat{ AV_SAMPLE_FMT_FLT };
    std::string currentVideoPath;

    SharedAudioControl* header{ nullptr };

public:
    ~AudioDecoder() {
        Cleanup();
    }

    void Cleanup() {
        packet.reset();
        frame.reset();
        swrCtx.reset();
        codecCtx.reset();
        formatCtx.reset();
        
        audioStream = nullptr;
        audioStreamIdx = -1;
        sampleRate = 0;
        channels = 0;
        currentVideoPath.clear();
    }

    bool IsInitialized() const { return formatCtx != nullptr; }
    std::string GetCurrentVideoPath() const { return currentVideoPath; }

    bool Initialize(const std::string& videoPath, SharedAudioControl* h) {
        header = h;
        header->decoderState = STATE_INITIALIZING;

        AVFormatContext* rawFormatCtx = nullptr;
        AVDictionary* opts = nullptr;
        av_dict_set(&opts, "probesize", "50M", 0);
        av_dict_set(&opts, "analyzeduration", "50M", 0);
        av_dict_set(&opts, "buffer_size", "8192k", 0);
        av_dict_set(&opts, "err_detect", "ignore_err", 0);
        av_dict_set(&opts, "flags", "+ignidx+genpts+discardcorrupt", 0);

        int ret = avformat_open_input(&rawFormatCtx, videoPath.c_str(), nullptr, &opts);
        av_dict_free(&opts);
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

        audioStreamIdx = av_find_best_stream(formatCtx.get(), AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
        if (audioStreamIdx < 0) {
            SetError("No audio stream found in video");
            return false;
        }
        audioStream = formatCtx->streams[audioStreamIdx];

        // Disable non-audio streams
        for (unsigned int i = 0; i < formatCtx->nb_streams; ++i) {
            if (i != static_cast<unsigned int>(audioStreamIdx)) {
                formatCtx->streams[i]->discard = AVDISCARD_ALL;
            }
        }

        const AVCodec* decoder = avcodec_find_decoder(audioStream->codecpar->codec_id);
        if (!decoder) {
            SetError("Audio decoder not found");
            return false;
        }

        AVCodecContext* rawCodecCtx = avcodec_alloc_context3(decoder);
        if (!rawCodecCtx) {
            SetError("Failed to allocate audio codec context");
            return false;
        }
        codecCtx.reset(rawCodecCtx);

        ret = avcodec_parameters_to_context(codecCtx.get(), audioStream->codecpar);
        if (ret < 0) {
            SetError("Failed to copy audio codec parameters", ret);
            return false;
        }

        codecCtx->thread_count = 2;

        ret = avcodec_open2(codecCtx.get(), decoder, nullptr);
        if (ret < 0) {
            SetError("Failed to open audio codec", ret);
            return false;
        }

        sampleRate = codecCtx->sample_rate;
        channels = codecCtx->ch_layout.nb_channels;

        header->sampleRate = sampleRate;
        header->channels = channels;

        SwrContext* rawSwrCtx = swr_alloc();
        if (!rawSwrCtx) {
            SetError("Failed to allocate resampler");
            return false;
        }
        swrCtx.reset(rawSwrCtx);

        av_opt_set_chlayout(swrCtx.get(), "in_chlayout", &codecCtx->ch_layout, 0);
        av_opt_set_chlayout(swrCtx.get(), "out_chlayout", &codecCtx->ch_layout, 0);
        av_opt_set_int(swrCtx.get(), "in_sample_rate", sampleRate, 0);
        av_opt_set_int(swrCtx.get(), "out_sample_rate", sampleRate, 0);
        av_opt_set_sample_fmt(swrCtx.get(), "in_sample_fmt", codecCtx->sample_fmt, 0);
        av_opt_set_sample_fmt(swrCtx.get(), "out_sample_fmt", targetFormat, 0);

        ret = swr_init(swrCtx.get());
        if (ret < 0) {
            SetError("Failed to initialize resampler", ret);
            return false;
        }

        AVFrame* rawFrame = av_frame_alloc();
        AVPacket* rawPacket = av_packet_alloc();
        if (!rawFrame || !rawPacket) {
            SetError("Failed to allocate frame/packet");
            if (rawFrame) av_frame_free(&rawFrame);
            if (rawPacket) av_packet_free(&rawPacket);
            return false;
        }
        frame.reset(rawFrame);
        packet.reset(rawPacket);

        currentVideoPath = videoPath;

        Logger::Info(std::format("Audio decoder initialized: {}Hz, {} channels", sampleRate, channels));
        return true;
    }

    enum class DecodeResult { Success, NeedMoreData, EndOfFile, Error };

    DecodeResult DecodeNextFrame(std::vector<float>& outSamples) {
        int ret = avcodec_receive_frame(codecCtx.get(), frame.get());

        if (ret == 0) {
            if (frame->nb_samples == 0) {
                av_frame_unref(frame.get());
                return DecodeResult::Success;
            }

            const int converted = Resample(outSamples, const_cast<const uint8_t**>(frame->data), frame->nb_samples);
            if (converted < 0) {
                SetError("Failed to convert audio samples", converted);
                return DecodeResult::Error;
            }

            if (frame->pts != AV_NOPTS_VALUE) {
                header->currentAudioPTS = frame->pts * av_q2d(audioStream->time_base);
            }

            av_frame_unref(frame.get());
            return DecodeResult::Success;
        }
        else if (ret == AVERROR_EOF) {
            // Drain whatever the resampler still holds
            return Resample(outSamples, nullptr, 0) > 0 ? DecodeResult::Success : DecodeResult::EndOfFile;
        }
        else if (ret != AVERROR(EAGAIN)) {
            return DecodeResult::NeedMoreData;
        }

        // Read packets
        while (true) {
            ret = av_read_frame(formatCtx.get(), packet.get());

            if (ret == AVERROR(EAGAIN)) {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
                continue;
            }
            else if (ret == AVERROR_EOF) {
                // Flush the codec; the following calls receive the remaining frames, then EOF
                avcodec_send_packet(codecCtx.get(), nullptr);
                return DecodeResult::NeedMoreData;
            }
            else if (ret == AVERROR_INVALIDDATA) {
                av_packet_unref(packet.get());
                continue;
            }
            else if (ret < 0) {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
                return DecodeResult::NeedMoreData;
            }

            if (packet->stream_index == audioStreamIdx) {
                ret = avcodec_send_packet(codecCtx.get(), packet.get());
                if (ret < 0 && ret != AVERROR_INVALIDDATA) {
                    SetError("avcodec_send_packet failed", ret);
                    av_packet_unref(packet.get());
                    return DecodeResult::Error;
                }
                av_packet_unref(packet.get());
                return DecodeResult::NeedMoreData;
            }
            av_packet_unref(packet.get());
        }
    }

    bool SeekToTime(double seconds) {
        int64_t timestamp = static_cast<int64_t>(seconds / av_q2d(audioStream->time_base));
        const int ret = av_seek_frame(formatCtx.get(), audioStreamIdx, timestamp, AVSEEK_FLAG_BACKWARD);
        if (ret < 0) {
            SetError("Failed to seek audio", ret);
            return false;
        }
        avcodec_flush_buffers(codecCtx.get());
        return true;
    }

    uint32_t GetSampleRate() const { return sampleRate; }
    uint32_t GetChannels() const { return channels; }

private:
    // Converts into outSamples (interleaved float) and returns samples per channel, or an FFmpeg error
    int Resample(std::vector<float>& outSamples, const uint8_t** input, int inputSamples) {
        const int capacity = swr_get_out_samples(swrCtx.get(), inputSamples);
        if (capacity < 0) {
            return capacity;
        }

        outSamples.resize(capacity * channels);
        uint8_t* output = reinterpret_cast<uint8_t*>(outSamples.data());
        const int converted = swr_convert(swrCtx.get(), &output, capacity, input, inputSamples);
        outSamples.resize(converted > 0 ? converted * channels : 0);
        return converted;
    }

    void SetError(const std::string& message, int code = 0) {
        ReportError(*header, message, code);
    }
};

// ============================================================================
// 3D AUDIO ENGINE
// ============================================================================
class Audio3DEngine {
    IXAudio2* xaudio{ nullptr };
    IXAudio2MasteringVoice* masterVoice{ nullptr };
    IXAudio2SourceVoice* sourceVoice{ nullptr };
    AudioCallback callback;

    X3DAUDIO_HANDLE x3dInstance{};
    X3DAUDIO_LISTENER listener{};
    X3DAUDIO_EMITTER emitter{};
    X3DAUDIO_DSP_SETTINGS dspSettings{};

    std::vector<float> matrixCoefficients;
    std::vector<float> channelAzimuths;
    uint32_t inputChannels{ 0 };
    uint32_t outputChannels{ 0 };

    SharedAudioControl* header{ nullptr };

    static void Normalize(X3DAUDIO_VECTOR& v, const X3DAUDIO_VECTOR& fallback) {
        const float length = sqrtf(v.x * v.x + v.y * v.y + v.z * v.z);
        if (length > 0.0001f) {
            v.x /= length;
            v.y /= length;
            v.z /= length;
        } else {
            v = fallback;
        }
    }

public:
    ~Audio3DEngine() {
        Cleanup();
        if (masterVoice) {
            masterVoice->DestroyVoice();
            masterVoice = nullptr;
        }
        if (xaudio) {
            xaudio->Release();
            xaudio = nullptr;
        }
    }

    void Cleanup() {
        if (sourceVoice) {
            sourceVoice->DestroyVoice();
            sourceVoice = nullptr;
        }
        inputChannels = 0;
    }

    bool Initialize(uint32_t sampleRate, uint32_t channels, SharedAudioControl* h) {
        header = h;
        inputChannels = channels;

        // Initialize XAudio2 if not already done
        if (!xaudio) {
            HRESULT hr = XAudio2Create(&xaudio, 0, XAUDIO2_DEFAULT_PROCESSOR);
            if (FAILED(hr)) {
                Logger::Error("Failed to create XAudio2 instance", hr);
                return false;
            }

            hr = xaudio->CreateMasteringVoice(&masterVoice);
            if (FAILED(hr)) {
                Logger::Error("Failed to create mastering voice", hr);
                return false;
            }

            XAUDIO2_VOICE_DETAILS details;
            masterVoice->GetVoiceDetails(&details);
            outputChannels = details.InputChannels;

            // Initialize X3DAudio
            DWORD channelMask;
            masterVoice->GetChannelMask(&channelMask);
            X3DAudioInitialize(channelMask, X3DAUDIO_SPEED_OF_SOUND, x3dInstance);

            // Setup listener
            listener.Position = { 0.0f, 0.0f, 0.0f };
            listener.OrientFront = { 0.0f, 0.0f, 1.0f };
            listener.OrientTop = { 0.0f, 1.0f, 0.0f };
            listener.Velocity = { 0.0f, 0.0f, 0.0f };
        }

        // Create source voice for this audio stream
        WAVEFORMATEXTENSIBLE wfx{};
        wfx.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
        wfx.Format.nChannels = static_cast<WORD>(channels);
        wfx.Format.nSamplesPerSec = sampleRate;
        wfx.Format.wBitsPerSample = 32;
        wfx.Format.nBlockAlign = (wfx.Format.nChannels * wfx.Format.wBitsPerSample) / 8;
        wfx.Format.nAvgBytesPerSec = wfx.Format.nSamplesPerSec * wfx.Format.nBlockAlign;
        wfx.Format.cbSize = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
        wfx.Samples.wValidBitsPerSample = 32;
        wfx.SubFormat = KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;
        wfx.dwChannelMask = (channels == 1) ? SPEAKER_FRONT_CENTER : (SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT);

        HRESULT hr = xaudio->CreateSourceVoice(&sourceVoice, reinterpret_cast<WAVEFORMATEX*>(&wfx), 0, 2.0f, &callback);
        if (FAILED(hr)) {
            Logger::Error("Failed to create source voice", hr);
            return false;
        }

        // Setup emitter
        emitter.Position = { 0.0f, 0.0f, 0.0f };
        emitter.OrientFront = { 0.0f, 0.0f, 1.0f };
        emitter.OrientTop = { 0.0f, 1.0f, 0.0f };
        emitter.Velocity = { 0.0f, 0.0f, 0.0f };
        emitter.ChannelCount = channels;
        emitter.CurveDistanceScaler = 1.0f;
        emitter.DopplerScaler = 1.0f;
        emitter.ChannelRadius = 1.0f;

        if (channels > 1) {
            channelAzimuths.resize(channels);
            if (channels == 2) {
                channelAzimuths[0] = -X3DAUDIO_PI / 6.0f;
                channelAzimuths[1] = X3DAUDIO_PI / 6.0f;
            } else {
                for (uint32_t i = 0; i < channels; ++i) {
                    channelAzimuths[i] = (2.0f * X3DAUDIO_PI * i) / channels - X3DAUDIO_PI;
                }
            }
            emitter.pChannelAzimuths = channelAzimuths.data();
        } else {
            emitter.pChannelAzimuths = nullptr;
        }

        // Setup DSP settings
        matrixCoefficients.resize(inputChannels * outputChannels);
        dspSettings.SrcChannelCount = inputChannels;
        dspSettings.DstChannelCount = outputChannels;
        dspSettings.pMatrixCoefficients = matrixCoefficients.data();
        dspSettings.pDelayTimes = nullptr;

        Logger::Info(std::format("3D Audio engine initialized: {} input -> {} output channels", inputChannels, outputChannels));
        return true;
    }

    void UpdatePositions() {
        if (!sourceVoice) return;

        listener.Position.x = header->listenerX;
        listener.Position.y = header->listenerY;
        listener.Position.z = header->listenerZ;
        listener.OrientFront.x = header->listenerFrontX;
        listener.OrientFront.y = header->listenerFrontY;
        listener.OrientFront.z = header->listenerFrontZ;
        listener.OrientTop.x = header->listenerUpX;
        listener.OrientTop.y = header->listenerUpY;
        listener.OrientTop.z = header->listenerUpZ;

        Normalize(listener.OrientFront, { 0.0f, 0.0f, 1.0f });
        Normalize(listener.OrientTop, { 0.0f, 1.0f, 0.0f });

        emitter.Position.x = header->emitterX;
        emitter.Position.y = header->emitterY;
        emitter.Position.z = header->emitterZ;

        DWORD flags = X3DAUDIO_CALCULATE_MATRIX | X3DAUDIO_CALCULATE_DOPPLER;
        X3DAudioCalculate(x3dInstance, &listener, &emitter, flags, &dspSettings);

        float distance = sqrtf(
            powf(emitter.Position.x - listener.Position.x, 2.0f) +
            powf(emitter.Position.y - listener.Position.y, 2.0f) +
            powf(emitter.Position.z - listener.Position.z, 2.0f)
        );

        float attenuation = 1.0f;
        if (distance > header->minDistance) {
            if (distance >= header->maxDistance) {
                attenuation = 0.0f;
            } else {
                attenuation = 1.0f - ((distance - header->minDistance) /
                    (header->maxDistance - header->minDistance));
            }
        }

        float finalVolume = header->volume * attenuation;

        sourceVoice->SetOutputMatrix(nullptr, inputChannels, outputChannels,
            dspSettings.pMatrixCoefficients);
        sourceVoice->SetVolume(finalVolume);
        sourceVoice->SetFrequencyRatio(dspSettings.DopplerFactor);
    }

    bool SubmitBuffer(const std::vector<float>& samples, void* context) {
        if (samples.empty() || !sourceVoice) {
            Logger::Error("Attempted to submit empty audio buffer or no source voice");
            return false;
        }

        XAUDIO2_BUFFER buffer{};
        buffer.AudioBytes = static_cast<UINT32>(samples.size() * sizeof(float));
        buffer.pAudioData = reinterpret_cast<const BYTE*>(samples.data());
        buffer.Flags = 0;
        buffer.pContext = context;

        HRESULT hr = sourceVoice->SubmitSourceBuffer(&buffer);
        if (FAILED(hr)) {
            Logger::Error("Failed to submit audio buffer: HRESULT=0x" +
                std::to_string(hr));
            return false;
        }
        callback.pendingBuffers.fetch_add(1, std::memory_order_relaxed);
        return true;
    }

    void Start() {
        if (sourceVoice) {
            sourceVoice->Start(0);
        }
    }

    void Stop() {
        if (sourceVoice) {
            sourceVoice->Stop(0);
            sourceVoice->FlushSourceBuffers();
        }
    }

    uint32_t GetQueuedBufferCount() const {
        return callback.pendingBuffers.load(std::memory_order_relaxed);
    }

    std::queue<size_t>& FreeQueue() { return callback.freeQueue; }
    std::mutex& FreeQueueMutex() { return callback.freeQueueMutex; }

    void StopAndDrain(std::chrono::milliseconds timeout = std::chrono::milliseconds(500)) {
        Stop();
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (callback.pendingBuffers.load(std::memory_order_acquire) > 0 &&
               std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        if (callback.pendingBuffers.load(std::memory_order_acquire) > 0) {
            Logger::Info("Timed out waiting for XAudio2 to release buffers");
        }
    }
};

// ============================================================================
// AUDIO PLAYBACK LOOP
// ============================================================================
class AudioPlaybackLoop {
    SharedAudioControl* header;
    AudioDecoder& decoder;
    Audio3DEngine& audioEngine;
    HeartbeatMonitor& heartbeat;

    uint32_t samplesPerBuffer;
    bool loop;

    std::vector<std::vector<float>> activeBuffers;
    std::queue<size_t>& freeIndices;
    std::mutex& freeQueueMutex;

    enum class Step { Continue, Finished, Stopped, Reversed, Failed };
    const SharedVideoHeader* videoHeader;

    std::vector<float> decodedSamples;
    std::vector<float> accumulatedSamples;
    uint32_t noProgressCount{ 0 };
    uint32_t buffersSubmitted{ 0 };

    bool HasFreeBuffer() {
        std::lock_guard<std::mutex> lock(freeQueueMutex);
        return !freeIndices.empty();
    }

    // Moves the first `count` accumulated samples into a free buffer and queues it.
    // Only this thread takes buffers, so callers check HasFreeBuffer() first.
    bool SubmitSamples(size_t count) {
        size_t bufIndex;
        {
            std::lock_guard<std::mutex> lock(freeQueueMutex);
            bufIndex = freeIndices.front();
            freeIndices.pop();
        }

        auto& buffer = activeBuffers[bufIndex];
        buffer.assign(accumulatedSamples.begin(), accumulatedSamples.begin() + count);
        accumulatedSamples.erase(accumulatedSamples.begin(), accumulatedSamples.begin() + count);

        if (!audioEngine.SubmitBuffer(buffer, reinterpret_cast<void*>(static_cast<uintptr_t>(bufIndex)))) {
            std::lock_guard<std::mutex> lock(freeQueueMutex);
            freeIndices.push(bufIndex);
            return false;
        }

        buffersSubmitted++;
        return true;
    }

    // Decodes once and queues whatever is ready
    Step DecodeStep() {
        const size_t bufferSize = static_cast<size_t>(samplesPerBuffer) * decoder.GetChannels();
        bool submitted = true;

        switch (decoder.DecodeNextFrame(decodedSamples)) {
        case AudioDecoder::DecodeResult::Success:
            accumulatedSamples.insert(accumulatedSamples.end(), decodedSamples.begin(), decodedSamples.end());
            decodedSamples.clear();
            noProgressCount = 0;

            while (submitted && accumulatedSamples.size() >= bufferSize && HasFreeBuffer()) {
                submitted = SubmitSamples(bufferSize);
            }
            break;

        case AudioDecoder::DecodeResult::NeedMoreData:
            // Don't sit on a partial buffer while the stream stalls
            if (++noProgressCount > 10 && !accumulatedSamples.empty() && HasFreeBuffer()) {
                submitted = SubmitSamples(accumulatedSamples.size());
                noProgressCount = 0;
            }
            break;

        case AudioDecoder::DecodeResult::EndOfFile:
            if (!accumulatedSamples.empty() && HasFreeBuffer()) {
                submitted = SubmitSamples(accumulatedSamples.size());
            }
            if (submitted) {
                if (!loop) {
                    Logger::Info("End of audio - submitted " + std::to_string(buffersSubmitted) + " buffers");
                    return Step::Finished;
                }
                if (!decoder.SeekToTime(0.0)) {
                    return Step::Failed;
                }
                noProgressCount = 0;
                Logger::Debug("Looping audio (buffers: " + std::to_string(buffersSubmitted) + ")");
            }
            break;

        case AudioDecoder::DecodeResult::Error:
            Logger::Error("Audio decode error");
            header->decoderState = STATE_ERROR;
            return Step::Failed;
        }

        if (!submitted) {
            header->decoderState = STATE_ERROR;
            return Step::Failed;
        }
        return Step::Continue;
    }

public:
    AudioPlaybackLoop(SharedAudioControl* h, AudioDecoder& d, Audio3DEngine& ae, HeartbeatMonitor& hb,
        bool loopAudio, const SharedVideoHeader* video = nullptr)
        : header(h), decoder(d), audioEngine(ae), heartbeat(hb), loop(loopAudio),
          freeIndices(ae.FreeQueue()), freeQueueMutex(ae.FreeQueueMutex()), videoHeader(video) {
        audioEngine.StopAndDrain();
        samplesPerBuffer = (decoder.GetSampleRate() * AUDIO_BUFFER_SIZE_MS) / 1000;

        activeBuffers.resize(AUDIO_BUFFER_COUNT * 2);
        for (auto& buf : activeBuffers) {
            buf.reserve(samplesPerBuffer * decoder.GetChannels() * 2);
        }

        {
            std::lock_guard<std::mutex> lock(freeQueueMutex);
            freeIndices = {};
            for (size_t i = 0; i < activeBuffers.size(); ++i) {
                freeIndices.push(i);
            }
        }

        Logger::Info("Audio playback configured: " + std::to_string(samplesPerBuffer) +
            " samples per buffer, Loop: " + (loop ? "YES" : "NO"));
    }

    ~AudioPlaybackLoop() {
        audioEngine.StopAndDrain();
    }

    // Blocks until playback finishes, fails or is stopped
    bool Run(bool* reversed = nullptr) {
        header->decoderState = STATE_PLAYING;
        header->isPlaying = 1;
        Logger::Info("Starting audio playback loop");

        Step step = Step::Continue;
        bool started = false;
        auto lastPositionUpdate = std::chrono::steady_clock::now();
        audioEngine.UpdatePositions();

        while (step == Step::Continue && !header->shouldExit) {
            heartbeat.MaybeUpdate();

            if (header->command == CMD_STOP) {
                header->command = CMD_NONE;
                header->commandAck = 1;
                Logger::Info("Stop command received");
                step = Step::Stopped;
                break;
            }
            if (videoHeader && videoHeader->reversePlayback) {
                step = Step::Reversed;
                break;
            }

            auto now = std::chrono::steady_clock::now();
            if (now - lastPositionUpdate >= std::chrono::milliseconds(16)) {
                audioEngine.UpdatePositions();
                lastPositionUpdate = now;
            }

            // Fill the queue before (and while) the voice plays it
            if (audioEngine.GetQueuedBufferCount() < AUDIO_BUFFER_COUNT && HasFreeBuffer()) {
                step = DecodeStep();
                continue;
            }

            audioEngine.Start();
            started = true;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }

        // Play out what is queued, unless stopped or failed before anything was audible
        if (step == Step::Finished && (started || audioEngine.GetQueuedBufferCount() > 0)) {
            audioEngine.Start();
            while (audioEngine.GetQueuedBufferCount() > 0 && !header->shouldExit) {
                if (header->command == CMD_STOP) {
                    header->command = CMD_NONE;
                    header->commandAck = 1;
                    step = Step::Stopped;
                    break;
                }
                if (videoHeader && videoHeader->reversePlayback) {
                    step = Step::Reversed;
                    break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                heartbeat.MaybeUpdate();
            }
        }

        audioEngine.Stop();
        header->isPlaying = 0;
        if (step != Step::Failed) {
            header->decoderState = STATE_IDLE;
        }
        Logger::Info("Audio playback stopped");
        if (reversed) {
            *reversed = step == Step::Reversed;
        }
        return step == Step::Stopped || step == Step::Failed || header->shouldExit;
    }
};

// ============================================================================
// WARM AUDIO DECODER MANAGER
// ============================================================================
class WarmAudioDecoderManager {
    SharedAudioControl* header;
    const SharedVideoHeader* videoHeader;
    AudioDecoder decoder;
    Audio3DEngine audioEngine;
    HeartbeatMonitor heartbeat;

public:
    WarmAudioDecoderManager(SharedAudioControl* h, const SharedVideoHeader* video)
        : header(h), videoHeader(video), heartbeat(h->lastHeartbeat) {}

    void Run() {
        RunCommandLoop(*header, heartbeat,
            [this] { HandlePlayCommand(); },
            [this] { HandleStopCommand(); },
            [this] { HandleSeekCommand(); });
    }

private:
    void HandlePlayCommand() {
        std::string videoPath = header->audioPath;
        const uint32_t repeatMode = header->loopEnabled;

        Logger::Info(std::format("Play command: path='{}', loop={}",
            videoPath, repeatMode));

        // Acknowledge command immediately
        header->command = CMD_NONE;
        header->commandAck = 1;

        // Check if we need to reinitialize with a different video
        if (!decoder.IsInitialized() || decoder.GetCurrentVideoPath() != videoPath) {
            Logger::Info("Initializing new audio stream");

            // Clean up old decoder if exists
            if (decoder.IsInitialized()) {
                audioEngine.Cleanup();
                decoder.Cleanup();
            }

            if (!decoder.Initialize(videoPath, header)) {
                Logger::Error("Failed to initialize audio - video may have no audio stream");
                header->decoderState = STATE_IDLE;
                return;
            }

            // Initialize audio engine for this stream
            if (!audioEngine.Initialize(decoder.GetSampleRate(), decoder.GetChannels(), header)) {
                Logger::Error("Failed to initialize audio engine");
                header->decoderState = STATE_ERROR;
                return;
            }
        } else {
            Logger::Info("Reusing existing audio decoder for same video");
            if (!decoder.SeekToTime(0.0)) {
                return;
            }
        }

        // Reset state
        header->isPlaying = 0;

        if (repeatMode != 2) {
            AudioPlaybackLoop(header, decoder, audioEngine, heartbeat, repeatMode == 1).Run();
        } else if (!videoHeader) {
            ReportError(*header, "Ping-pong audio requires the video shared memory");
        } else {
            while (!header->shouldExit) {
                bool reversed = false;
                if (AudioPlaybackLoop(header, decoder, audioEngine, heartbeat, false, videoHeader).Run(&reversed)) {
                    break;
                }
                bool sawReverse = reversed || videoHeader->reversePlayback != 0;
                bool stopped = false;
                while (!header->shouldExit) {
                    heartbeat.MaybeUpdate();
                    if (header->command == CMD_STOP) {
                        header->command = CMD_NONE;
                        header->commandAck = 1;
                        stopped = true;
                        break;
                    }
                    if (videoHeader->reversePlayback) {
                        sawReverse = true;
                    } else if (sawReverse) {
                        break;
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
                if (header->shouldExit || stopped) {
                    break;
                }
                if (!decoder.SeekToTime(0.0)) {
                    ReportError(*header, "Failed to restart audio after reverse playback");
                    break;
                }
            }
        }

        Logger::Info("Audio playback completed, returning to idle");
    }

    // Stops during playback are handled by the playback loop; this covers an idle decoder
    void HandleStopCommand() {
        Logger::Info("Stop command received");

        header->command = CMD_NONE;
        header->commandAck = 1;
        header->isPlaying = 0;
        header->decoderState = STATE_IDLE;
    }

    void HandleSeekCommand() {
        float seekTime = header->seekTime;
        Logger::Info(std::format("Seek command: time={}s", seekTime));

        if (decoder.IsInitialized()) {
            if (decoder.SeekToTime(static_cast<double>(seekTime))) {
                Logger::Info("Seek successful");
            }
        } else {
            Logger::Error("Cannot seek - no audio loaded");
        }

        header->command = CMD_NONE;
        header->commandAck = 1;
    }
};

// ============================================================================
// MAIN ENTRY POINT
// ============================================================================
int main(int argc, char* argv[]) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);

    std::unique_ptr<SharedMemoryMap<SharedVideoHeader>> videoMapping;
    if (argc >= 2) {
        const std::string audioName = argv[1];
        const std::string prefix = "Local\\MediaFrameworkAudio_Decoder_";
        if (audioName.starts_with(prefix)) {
            videoMapping = std::make_unique<SharedMemoryMap<SharedVideoHeader>>(
                "Local\\MediaFramework_Decoder_" + audioName.substr(prefix.size()));
        }
    }

    const int result = RunDecoderProcess<SharedAudioControl>(argc, argv, "MediaFramework_AudioDecoder.log",
        [&videoMapping](SharedAudioControl& header, void*) {
            header.isPlaying = 0;

            WarmAudioDecoderManager manager(&header, videoMapping && videoMapping->IsValid() ? videoMapping->GetHeader() : nullptr);
            manager.Run();
        });

    CoUninitialize();
    return result;
}
