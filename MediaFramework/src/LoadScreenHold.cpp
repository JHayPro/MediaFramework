// LoadScreenHold.cpp (MediaFramework)
#include "LoadScreenHold.h"
#include "Globals.h"
#include "PlaybackFade.h"
#include "Renderer.h"

#include <Scaleform/G/GFx_ASMovieRootBase.h>
#include <Xinput.h>

namespace LoadScreenHold
{
    namespace
    {
        constexpr std::size_t PROCESS_MESSAGE_INDEX = 3;
        constexpr std::uint64_t REVEAL_MS = 1000;
        constexpr std::uint64_t CLOSE_TIMEOUT_MS = 3000;
        constexpr std::uint32_t DEAD_DECODER_MS = 5000;

        using ProcessMessage_t = RE::UI_MESSAGE_RESULTS (*)(RE::IMenu*, RE::UIMessage&);
        ProcessMessage_t OriginalProcessMessage = nullptr;

        enum class Phase
        {
            Idle,       // No load screen to act on
            Armed,      // Loading; the engine has not asked to close yet
            Holding,    // Close refused, waiting for the player or the media
            FadingOut,  // Covering the load screen with the fade color
            Closing,    // Close posted, waiting for the menu to go
            Revealing,  // Fading from the fade color into the world
        };

        struct Session
        {
            Phase phase{ Phase::Idle };
            std::uint64_t phaseStart{ 0 };
            std::uint64_t firstInstanceId{ 0 };  // Media created before this load screen is ignored
            std::uint64_t holdCount{ 0 };        // Identifies the hold a prompt was made for

            std::uint64_t instanceId{ 0 };
            LoadScreenHoldMode mode{ LoadScreenHoldMode::Off };
            std::uint32_t continueKey{ VK_RETURN };
            std::string prompt;
            float fadeSeconds{ 0.0f };
            float color[4]{ 0.0f, 0.0f, 0.0f, 1.0f };

            std::vector<std::pair<std::uint64_t, float>> volumes;  // Decoder id, volume before the fade
            bool wasDown{ true };
            bool fadeAtMediaEnd{ false };
            bool awaitingMedia{ false };
            std::uint64_t nextInstanceId{ 0 };
        };

        // Guarded by g_videoMutex
        Session g_session;

        std::atomic<bool> g_gameDataReady{ false };
        std::atomic<bool> g_mainMenuOpen{ false };

        void SetPhase(Phase phase)
        {
            g_session.phase = phase;
            g_session.phaseStart = GetTickCount64();
        }

        void SetFadeVolume(float scale)
        {
            for (const auto& [decoderId, volume] : g_session.volumes) {
                if (Decoder* decoder = GetDecoder(decoderId); decoder && decoder->audioHeader) {
                    decoder->audioHeader->volume = volume * scale;
                }
            }
        }

        void BeginFade(bool fadeAtMediaEnd = false)
        {
            g_session.fadeAtMediaEnd = fadeAtMediaEnd;
            g_session.volumes.clear();
            for (const auto& [id, instance] : g_mediaInstances) {
                if (id < g_session.firstInstanceId) {
                    continue;
                }
                if (Decoder* decoder = GetDecoder(instance.decoderHandle);
                    decoder && decoder->audioHeader && decoder->currentInstanceHandle == id) {
                    g_session.volumes.emplace_back(decoder->id, decoder->audioHeader->volume);
                }
            }
            SetPhase(Phase::FadingOut);
        }

        // The newest media on this load screen that asked for a hold or a fade-out
        const MediaInstance* FindHoldMedia()
        {
            const MediaInstance* found = nullptr;
            for (const auto& [id, instance] : g_mediaInstances) {
                if (id < g_session.firstInstanceId || !instance.isActive.load()) {
                    continue;
                }
                if (instance.hold.mode == LoadScreenHoldMode::Off && instance.fadeParams.fadeOutSeconds <= 0.0f) {
                    continue;
                }
                if (!found || id > found->id) {
                    found = &instance;
                }
            }
            return found;
        }

        bool BeginHold()
        {
            const MediaInstance* media = FindHoldMedia();
            if (!media) {
                return false;
            }

            auto& s = g_session;
            s.instanceId = media->id;
            s.mode = media->hold.mode;
            s.continueKey = s.mode == LoadScreenHoldMode::Off ? VK_RETURN : media->hold.continueKey;
            s.prompt = s.mode == LoadScreenHoldMode::UntilKey ? media->hold.prompt : "";
            s.fadeSeconds = media->fadeParams.fadeOutSeconds;
            if (media->fadeParams.size == sizeof(FadeParams)) {
                std::copy_n(media->fadeParams.color, 4, s.color);
            } else {
                constexpr float black[4]{ 0.0f, 0.0f, 0.0f, 1.0f };
                std::copy_n(black, 4, s.color);
            }
            s.volumes.clear();
            s.wasDown = true;  // A key already down when the hold starts does not count
            ++s.holdCount;

            logger::info("LoadScreenHold: holding for instance {} (mode {}, fade out {}s)",
                s.instanceId, static_cast<std::uint32_t>(s.mode), s.fadeSeconds);

            if (s.mode == LoadScreenHoldMode::Off) {
                BeginFade();
            } else {
                if (s.mode == LoadScreenHoldMode::UntilMediaEnds) {
                    if (Decoder* decoder = GetDecoder(media->decoderHandle);
                        decoder && decoder->currentInstanceHandle == media->id && decoder->videoHeader) {
                        decoder->videoHeader->stopAtBoundary = 1;
                    }
                }
                SetPhase(Phase::Holding);
            }
            return true;
        }

        RE::UI_MESSAGE_RESULTS HookedProcessMessage(RE::IMenu* menu, RE::UIMessage& message)
        {
            switch (*message.type) {
            case RE::UI_MESSAGE_TYPE::kShow:
            case RE::UI_MESSAGE_TYPE::kReshow: {
                std::scoped_lock lock(g_videoMutex);
                const auto phase = g_session.phase;
                if (phase == Phase::Holding || phase == Phase::FadingOut) {
                    SetFadeVolume(1.0f);
                } else if (phase != Phase::Armed) {
                    g_session.firstInstanceId = g_nextMediaInstanceId.load();
                }
                // The boot loading screen must close normally: held, it stays open behind the main menu
                // and the next load reuses it, so plugins never see LoadingMenu open
                SetPhase(g_gameDataReady.load() ? Phase::Armed : Phase::Idle);
                g_session.awaitingMedia = false;
                break;
            }
            case RE::UI_MESSAGE_TYPE::kHide: {
                std::scoped_lock lock(g_videoMutex);
                if (g_session.phase == Phase::Holding || g_session.phase == Phase::FadingOut) {
                    return RE::UI_MESSAGE_RESULTS::kIgnore;
                }
                // Without the Present hook nothing could ever release the hold
                if (g_session.phase == Phase::Armed && !g_mainMenuOpen.load() && g_resources.originalPresent && BeginHold()) {
                    return RE::UI_MESSAGE_RESULTS::kIgnore;
                }
                if (g_session.phase == Phase::Armed) {
                    SetPhase(Phase::Idle);
                }
                break;
            }
            case RE::UI_MESSAGE_TYPE::kForceHide: {
                std::scoped_lock lock(g_videoMutex);
                g_session.awaitingMedia = false;
                SetPhase(Phase::Idle);
                break;
            }
            default:
                break;
            }

            return OriginalProcessMessage(menu, message);
        }

        bool IsReleaseInputDown(std::uint32_t continueKey)
        {
            DWORD foregroundProcess = 0;
            GetWindowThreadProcessId(GetForegroundWindow(), &foregroundProcess);
            if (foregroundProcess != GetCurrentProcessId()) {
                return false;
            }

            if ((GetAsyncKeyState(static_cast<int>(continueKey)) | GetAsyncKeyState(VK_ESCAPE)) & 0x8000) {
                return true;
            }

            XINPUT_STATE pad{};
            return XInputGetState(0, &pad) == ERROR_SUCCESS && (pad.Gamepad.wButtons & XINPUT_GAMEPAD_A) != 0;
        }

        bool WasReleasePressed()
        {
            const bool down = IsReleaseInputDown(g_session.continueKey);
            const bool pressed = down && !g_session.wasDown;
            g_session.wasDown = down;
            return pressed;
        }

        bool HasMediaEnded(std::uint64_t instanceId)
        {
            const MediaInstance* instance = GetMediaInstance(instanceId);
            if (!instance || !instance->isActive.load() || TimeLimitRemaining(*instance) <= 0.0f) {
                return true;
            }
            // An image only has an end when it has a time limit
            if (instance->mediaComposition.visualType == VisualType::Image) {
                return instance->maxSeconds <= 0.0f;
            }

            const Decoder* decoder = GetDecoder(instance->decoderHandle);
            if (!decoder || decoder->currentInstanceHandle != instanceId || !decoder->videoHeader) {
                return true;
            }

            const SharedVideoHeader& header = *decoder->videoHeader;
            const std::uint32_t lastBeat = header.lastHeartbeat;
            if (header.decoderState == STATE_ERROR || GetTickCountMilliseconds() - lastBeat > DEAD_DECODER_MS) {
                return true;
            }

            // Idle before the first frame means the play command is still being picked up
            return header.command == CMD_NONE && header.decoderState == STATE_IDLE && header.frameIndex > 0;
        }

        bool GetTimeToMediaBoundary(std::uint64_t instanceId, float& remaining)
        {
            const MediaInstance* instance = GetMediaInstance(instanceId);
            if (!instance || !instance->isActive.load()) {
                return false;
            }
            if (instance->mediaComposition.visualType != VisualType::Video) {
                remaining = TimeLimitRemaining(*instance);
                return instance->maxSeconds > 0.0f;
            }
            const Decoder* decoder = GetDecoder(instance->decoderHandle);
            if (!decoder || decoder->currentInstanceHandle != instanceId || !decoder->videoHeader) {
                return false;
            }
            const SharedVideoHeader& header = *decoder->videoHeader;
            const float duration = header.videoDuration;
            if (header.decoderState != STATE_PLAYING || header.frameIndex == 0 || duration <= 0.0f) {
                return false;
            }
            const float position = header.videoPosition;
            const double fps = header.videoFPS;
            remaining = (std::min)(TimeLimitRemaining(*instance),
                PlaybackFade::TimeToBoundary(duration, position, fps, header.reversePlayback != 0));
            return true;
        }

        class MenuSink : public RE::BSTEventSink<RE::MenuOpenCloseEvent>
        {
        public:
            RE::BSEventNotifyControl ProcessEvent(const RE::MenuOpenCloseEvent& event, RE::BSTEventSource<RE::MenuOpenCloseEvent>*) override
            {
                if (event.menuName == "MainMenu") {
                    g_mainMenuOpen.store(event.opening);
                } else if (event.menuName == "LoadingMenu" && !event.opening) {
                    std::scoped_lock lock(g_videoMutex);
                    g_session.awaitingMedia = false;
                    SetPhase(g_session.phase == Phase::Closing ? Phase::Revealing : Phase::Idle);
                }
                return RE::BSEventNotifyControl::kContinue;
            }
        };

        // Caller must be the UI thread
        bool AddPromptText(Scaleform::GFx::Movie* movie, const std::string& prompt)
        {
            using Scaleform::GFx::Value;

            Value root;
            const auto visible = movie->GetVisibleFrameRect();
            if (!movie->asMovieRoot || !movie->GetVariable(&root, "root1") || visible.x2 <= visible.x1 || visible.y2 <= visible.y1) {
                return false;
            }

            const double width = static_cast<double>(visible.x2) - visible.x1;
            const double height = static_cast<double>(visible.y2) - visible.y1;
            const double fontSize = std::round(width * 0.022);

            const auto addField = [&](std::uint32_t color, double offset) {
                Value format;
                Value field;
                movie->asMovieRoot->CreateObject(&format, "flash.text.TextFormat");
                movie->asMovieRoot->CreateObject(&field, "flash.text.TextField");
                if (!format.IsObject() || !field.IsDisplayObject()) {
                    return false;
                }

                format.SetMember("font", Value("$MAIN_Font"));
                format.SetMember("size", Value(fontSize));
                format.SetMember("color", Value(static_cast<double>(color)));
                format.SetMember("align", Value("center"));

                field.SetMember("defaultTextFormat", format);
                field.SetMember("selectable", Value(false));
                field.SetMember("mouseEnabled", Value(false));
                field.SetMember("x", Value(visible.x1 + offset));
                field.SetMember("y", Value(visible.y1 + height * 0.87 + offset));
                field.SetMember("width", Value(width));
                field.SetMember("height", Value(fontSize * 2.0));
                field.SetMember("text", Value(prompt.c_str()));
                return root.Invoke("addChild", nullptr, &field, 1);
            };

            // A dark copy behind the text keeps it readable over bright media
            return addField(0x000000, 2.0) && addField(0xFFFFFF, 0.0);
        }

        struct FadeResources
        {
            ComPtr<ID3D11VertexShader> vs;
            ComPtr<ID3D11PixelShader> ps;
            ComPtr<ID3D11BlendState> blend;
            ComPtr<ID3D11Buffer> color;
        };

        constexpr const char* FADE_HLSL = R"(
cbuffer Fade : register(b0) { float4 color; };
float4 VSMain(uint id : SV_VertexID) : SV_Position
{
    // One triangle covering the screen
    return float4(id == 2 ? 3.0f : -1.0f, id == 1 ? 3.0f : -1.0f, 0.0f, 1.0f);
}
float4 PSMain() : SV_Target { return color; }
)";

        bool EnsureFadeResources(ID3D11Device* device, FadeResources& fade)
        {
            if (fade.color) {
                return true;
            }

            ComPtr<ID3DBlob> vsBlob;
            ComPtr<ID3DBlob> psBlob;
            if (FAILED(D3DCompile(FADE_HLSL, strlen(FADE_HLSL), nullptr, nullptr, nullptr, "VSMain", "vs_5_0", 0, 0, vsBlob.GetAddressOf(), nullptr)) ||
                FAILED(D3DCompile(FADE_HLSL, strlen(FADE_HLSL), nullptr, nullptr, nullptr, "PSMain", "ps_5_0", 0, 0, psBlob.GetAddressOf(), nullptr))) {
                return false;
            }

            D3D11_BLEND_DESC blend{};
            blend.RenderTarget[0].BlendEnable = TRUE;
            blend.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
            blend.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
            blend.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
            blend.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO;
            blend.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
            blend.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
            blend.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;

            D3D11_BUFFER_DESC buffer{};
            buffer.ByteWidth = sizeof(float) * 4;
            buffer.BindFlags = D3D11_BIND_CONSTANT_BUFFER;

            return SUCCEEDED(device->CreateVertexShader(vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(), nullptr, fade.vs.ReleaseAndGetAddressOf())) &&
                SUCCEEDED(device->CreatePixelShader(psBlob->GetBufferPointer(), psBlob->GetBufferSize(), nullptr, fade.ps.ReleaseAndGetAddressOf())) &&
                SUCCEEDED(device->CreateBlendState(&blend, fade.blend.ReleaseAndGetAddressOf())) &&
                SUCCEEDED(device->CreateBuffer(&buffer, nullptr, fade.color.ReleaseAndGetAddressOf()));
        }

        // Caller must hold g_videoMutex
        float GetFadeAlpha()
        {
            const auto& s = g_session;
            const auto elapsed = static_cast<float>(GetTickCount64() - s.phaseStart);
            switch (s.phase) {
            case Phase::FadingOut:
                if (s.fadeAtMediaEnd) {
                    if (HasMediaEnded(s.instanceId)) {
                        return 1.0f;
                    }
                    float remaining = 0.0f;
                    if (GetTimeToMediaBoundary(s.instanceId, remaining)) {
                        return PlaybackFade::Alpha(remaining, s.fadeSeconds);
                    }
                    return 0.0f;
                }
                return s.fadeSeconds > 0.0f ? (std::min)(1.0f, elapsed / (s.fadeSeconds * 1000.0f)) : 1.0f;
            case Phase::Closing:
                return 1.0f;
            case Phase::Revealing:
                return (std::max)(0.0f, 1.0f - elapsed / REVEAL_MS);
            default:
                return 0.0f;
            }
        }
    }

    bool Install()
    {
        REL::Relocation<std::uintptr_t> vtable{ RE::VTABLE::LoadingMenu[0] };
        OriginalProcessMessage = reinterpret_cast<ProcessMessage_t>(
            vtable.write_vfunc(PROCESS_MESSAGE_INDEX, reinterpret_cast<std::uintptr_t>(&HookedProcessMessage)));
        if (!OriginalProcessMessage) {
            logger::error("LoadScreenHold: failed to hook LoadingMenu::ProcessMessage");
            return false;
        }
        logger::info("LoadScreenHold: LoadingMenu::ProcessMessage hooked");
        return true;
    }

    void RegisterMenuSink()
    {
        if (auto ui = RE::UI::GetSingleton()) {
            static MenuSink sink;
            ui->RegisterSink<RE::MenuOpenCloseEvent>(&sink);
            // The main menu can already be up by the time the sink is registered
            g_mainMenuOpen.store(ui->GetMenuOpen("MainMenu"));
            g_gameDataReady.store(true);
        }
    }

    void OnAdvanceMovie(RE::IMenu* menu)
    {
        static std::uint64_t s_promptedHold = 0;

        std::string prompt;
        {
            std::scoped_lock lock(g_videoMutex);
            if (g_session.phase != Phase::Holding || g_session.holdCount == s_promptedHold || g_session.prompt.empty()) {
                return;
            }
            s_promptedHold = g_session.holdCount;
            prompt = g_session.prompt;
        }

        // Outside the lock: Scaleform can re-enter the other LoadingMenu hooks
        if (menu && menu->uiMovie && !AddPromptText(menu->uiMovie.get(), prompt)) {
            logger::warn("LoadScreenHold: could not add the continue prompt to the loading menu");
        }
    }

    void Update()
    {
        bool close = false;
        {
            std::scoped_lock lock(g_videoMutex);
            auto& s = g_session;
            const auto elapsed = GetTickCount64() - s.phaseStart;

            switch (s.phase) {
            case Phase::Holding: {
                float remaining = 0.0f;
                if (WasReleasePressed() ||
                    (s.mode == LoadScreenHoldMode::UntilMediaEnds && HasMediaEnded(s.instanceId))) {
                    BeginFade();
                } else if (s.mode == LoadScreenHoldMode::UntilMediaEnds && s.fadeSeconds > 0.0f &&
                    GetTimeToMediaBoundary(s.instanceId, remaining) && remaining <= s.fadeSeconds) {
                    BeginFade(true);
                }
                break;
            }
            case Phase::FadingOut: {
                const float alpha = GetFadeAlpha();
                SetFadeVolume(1.0f - alpha);
                // A second press skips the rest of the fade
                if (WasReleasePressed() || (alpha >= 1.0f &&
                    (!s.fadeAtMediaEnd || HasMediaEnded(s.instanceId)))) {
                    SetFadeVolume(0.0f);
                    SetPhase(Phase::Closing);
                    close = true;
                }
                break;
            }
            case Phase::Closing:
                if (elapsed > CLOSE_TIMEOUT_MS) {
                    logger::warn("LoadScreenHold: the load screen did not report closing");
                    SetPhase(Phase::Revealing);
                }
                break;
            case Phase::Revealing:
                if (elapsed >= REVEAL_MS) {
                    SetPhase(Phase::Idle);
                }
                break;
            default:
                break;
            }
        }

        if (close) {
            if (auto queue = RE::UIMessageQueue::GetSingleton()) {
                queue->AddMessage("LoadingMenu", RE::UI_MESSAGE_TYPE::kHide);
            }
        }
    }

    bool IsHoldingUntilMediaEnds(std::uint64_t instanceId)
    {
        return g_session.instanceId == instanceId && g_session.mode == LoadScreenHoldMode::UntilMediaEnds &&
            (g_session.phase == Phase::Holding || g_session.phase == Phase::FadingOut || g_session.phase == Phase::Closing);
    }

    bool CanAdvanceMedia()
    {
        return g_session.phase == Phase::Armed ||
            (g_session.phase == Phase::Holding && g_session.mode == LoadScreenHoldMode::UntilKey);
    }

    bool IsShowingPrompt()
    {
        return g_session.phase == Phase::Holding && !g_session.prompt.empty();
    }

    void AwaitNextMedia()
    {
        g_session.awaitingMedia = true;
        g_session.nextInstanceId = g_nextMediaInstanceId.load();
    }

    void DrawFade(ID3D11Device* device, ID3D11DeviceContext* ctx, IDXGISwapChain* swapChain)
    {
        bool black = g_session.awaitingMedia && (CanAdvanceMedia() || g_session.phase == Phase::Idle);
        if (black && g_session.phase != Phase::Idle) {
            for (const auto& [id, instance] : g_mediaInstances) {
                if (id >= g_session.nextInstanceId && instance.isActive.load() && instance.srv) {
                    if (instance.mediaComposition.visualType == VisualType::Image) {
                        black = false;
                    } else if (const Decoder* decoder = GetDecoder(instance.decoderHandle);
                        decoder && decoder->currentInstanceHandle == id && decoder->videoHeader &&
                        decoder->videoHeader->frameIndex > 0) {
                        black = false;
                    }
                    if (!black) {
                        g_session.awaitingMedia = false;
                        break;
                    }
                }
            }
        }
        const float alpha = black ? 1.0f : GetFadeAlpha() * g_session.color[3];
        if (alpha <= 0.0f) {
            return;
        }

        // Never destroyed: releasing D3D objects during process exit is unsafe
        static auto& fade = *new FadeResources();

        ComPtr<ID3D11Texture2D> backBuffer;
        ComPtr<ID3D11RenderTargetView> target;
        if (!EnsureFadeResources(device, fade) ||
            FAILED(swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(backBuffer.GetAddressOf()))) ||
            FAILED(device->CreateRenderTargetView(backBuffer.Get(), nullptr, target.GetAddressOf()))) {
            return;
        }

        D3D11_TEXTURE2D_DESC desc{};
        backBuffer->GetDesc(&desc);
        const D3D11_VIEWPORT viewport{ 0.0f, 0.0f, static_cast<float>(desc.Width), static_cast<float>(desc.Height), 0.0f, 1.0f };
        const float color[4]{
            black ? 0.0f : g_session.color[0], black ? 0.0f : g_session.color[1],
            black ? 0.0f : g_session.color[2], alpha
        };

        SavedStates states;
        states.Save(ctx);

        ctx->UpdateSubresource(fade.color.Get(), 0, nullptr, color, 0, 0);
        ctx->OMSetRenderTargets(1, target.GetAddressOf(), nullptr);
        ctx->OMSetBlendState(fade.blend.Get(), nullptr, 0xFFFFFFFF);
        ctx->OMSetDepthStencilState(g_resources.depth.Get(), 0);
        ctx->RSSetState(g_resources.raster.Get());
        ctx->RSSetViewports(1, &viewport);
        ctx->IASetInputLayout(nullptr);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(fade.vs.Get(), nullptr, 0);
        ctx->PSSetShader(fade.ps.Get(), nullptr, 0);
        ctx->PSSetConstantBuffers(0, 1, fade.color.GetAddressOf());
        ctx->Draw(3, 0);

        states.Restore(ctx);
    }
}
