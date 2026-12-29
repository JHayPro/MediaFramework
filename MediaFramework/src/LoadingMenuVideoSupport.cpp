// LoadingMenuVideoSupport.cpp (MediaFramework)
#include "LoadingMenuVideoSupport.h"
#include "LoadScreenHold.h"
#include "D3DUtils.h"
#include "SharedMemoryUtils.h"
#include "Globals.h"
#include "VideoQuad.h"

namespace LoadingMenuVideo
{
    LoadingMenuState& g_loadingMenuState = *new LoadingMenuState();
  
    // Hook targets
    using AdvanceMovie_t = void (*)(RE::IMenu* menu, float a_deltaTime, std::uint64_t a_currentTime);
    AdvanceMovie_t OriginalAdvanceMovie = nullptr;
  
    using AppendShaderFXInfos_t = void (*)(RE::BSGFxShaderFXTarget*, RE::BSTArray<RE::UIShaderFXInfo>& colorFXInfos, RE::BSTArray<RE::UIShaderFXInfo>& backgroundFXInfos);
    AppendShaderFXInfos_t OriginalAppendShaderFXInfos = nullptr;
    // Height of the offscreen target; width follows the screen aspect
    static constexpr uint32_t kOffscreenHeight = 1080;

    // ==============================================
    // Engine Texture Management
    // ==============================================

    static void ReleaseEngineTexture()
    {
        g_loadingMenuState.texture.Cleanup();
        g_loadingMenuState.currentInstanceHandle = 0;
    }

    static bool EnsureEngineTexture(const MediaInstance& instance, ID3D11Device* device)
    {
        auto& s = g_loadingMenuState;
        const uint32_t width = s.offscreenRenderer.GetWidth();
        const uint32_t height = s.offscreenRenderer.GetHeight();
        if (width == 0 || height == 0) {
            logger::error("EnsureEngineTexture: offscreen target not ready");
            return false;
        }

        if (s.texture.textureReady && s.currentInstanceHandle == instance.id &&
            s.texture.width == width && s.texture.height == height) {
            return true;
        }

        ReleaseEngineTexture();

        s.texture.textureName = "LoadingMenuVideo";
        s.texture.holderPath  = "root1.FilterHolder_mc.Menu_mc";

        if (!s.texture.Ensure(device, width, height)) {
            return false;
        }

        s.currentInstanceHandle = instance.id;

        if (s.loadingMenuPtr && s.loadingMenuPtr->uiMovie) {
            s.texture.BindAndNotify(s.loadingMenuPtr->uiMovie.get());
        }

        return true;
    }

    static bool EnsureOffscreenTarget(ID3D11Device* device, float targetAspect)
    {
        const uint32_t width = (std::max)(1u, static_cast<uint32_t>(std::lround(kOffscreenHeight * targetAspect)));
        auto& offscreen = g_loadingMenuState.offscreenRenderer;

        if (offscreen.GetWidth() == width && offscreen.GetHeight() == kOffscreenHeight)
            return true;

        // Rebuilds the target on a resolution/aspect change
        if (!offscreen.Ensure(device, width, kOffscreenHeight))
        {
            logger::error("LoadingMenuVideo: Failed to create offscreen render target");
            return false;
        }

        logger::info("LoadingMenuVideo: Offscreen render target created ({}x{}, aspect {:.3f})",
            width, kOffscreenHeight, targetAspect);
        return true;
    }

    static bool GetBackBufferAspect(IDXGISwapChain* swapChain, float& outAspect)
    {
        DXGI_SWAP_CHAIN_DESC desc{};
        if (!swapChain || FAILED(swapChain->GetDesc(&desc)) ||
            desc.BufferDesc.Width == 0 || desc.BufferDesc.Height == 0) {
            return false;
        }

        outAspect = static_cast<float>(desc.BufferDesc.Width) / static_cast<float>(desc.BufferDesc.Height);
        return true;
    }

    void CleanupEngineTexture()
    {
        g_loadingMenuState.offscreenRenderer.Cleanup();
        ReleaseEngineTexture();
        logger::debug("LoadingMenuVideo: Engine texture cleaned up");
    }

    // Caller must hold g_videoMutex
    static MediaInstance* GetActiveLoadingVideoInstance()
    {
        for (auto& [handle, instance] : g_mediaInstances) {
            if (instance.renderStage == RenderPipelineStage::MenuHook && instance.hookedMenu == HookedMenuName::LoadingMenu && instance.isActive.load()) {
                return &instance;
            }
        }
        return nullptr;
    }
  
    // ==============================================
    // Hooked Functions
    // ==============================================
  
    // LoadingMenu.swf loads img://LoadingMenuVideo into TextureHolder_mc and hardcodes the loader to 1920x1080
    // (LoadingMenu.onTextureLoaded), which overshoots its 1280x720 stage. Scaling the holder clip (the loader's
    // parent) onto the visible stage rect corrects that without touching the SWF.
    static constexpr float kSwfVideoWidth = 1920.0f;
    static constexpr float kSwfVideoHeight = 1080.0f;

    static bool ApplyVideoLayout(Scaleform::GFx::Movie* movie, const LoadingMenuState& s)
    {
        using Scaleform::GFx::Value;

        Value menuClip;
        Value textureHolder;
        if (!movie->GetVariable(&menuClip, "root1.FilterHolder_mc.Menu_mc") ||
            !menuClip.GetMember("TextureHolder_mc", &textureHolder)) {
            logger::warn("LoadingMenuVideo: TextureHolder_mc not found; video layout not applied");
            return false;
        }

        const float scaleX = (s.stageRight - s.stageLeft) / kSwfVideoWidth;
        const float scaleY = (s.stageBottom - s.stageTop) / kSwfVideoHeight;

        textureHolder.SetMember("x", Value(static_cast<double>(s.stageLeft)));
        textureHolder.SetMember("y", Value(static_cast<double>(s.stageTop)));
        textureHolder.SetMember("scaleX", Value(static_cast<double>(scaleX)));
        textureHolder.SetMember("scaleY", Value(static_cast<double>(scaleY)));

        logger::info("LoadingMenuVideo: Applied video layout pos=({:.1f},{:.1f}) scale=({:.3f},{:.3f})",
            s.stageLeft, s.stageTop, scaleX, scaleY);
        return true;
    }

    // Caller must hold g_videoMutex. UI thread only: no D3D work here (see RenderLoadingVideoFrame)
    static void UpdateLoadingVideoFrame(RE::IMenu* menu)
    {
        static uint64_t s_lastInstanceHandle = 0;

        MediaInstance* instance = GetActiveLoadingVideoInstance();

        if (instance && instance->id != s_lastInstanceHandle)
        {
            CleanupEngineTexture();           // Clean up previous video
            // A new movie can reuse the previous movie's address, so the pointer alone can't detect it
            g_loadingMenuState.layoutMovie = nullptr;
            s_lastInstanceHandle = instance->id;
            logger::info("LoadingMenuVideo: New loading video instance detected ({})", instance->id);
        }

        if (instance && instance->isActive.load())
        {
            g_loadingMenuState.loadingMenuPtr = menu;

            // Cache here (menu is alive on the UI thread) so the append hook never touches the movie
            if (menu && menu->uiMovie)
            {
                auto& s = g_loadingMenuState;
                bool rectChanged = false;

                const auto visible = menu->uiMovie->GetVisibleFrameRect();
                if (visible.x2 > visible.x1 && visible.y2 > visible.y1)
                {
                    rectChanged = s.stageLeft != visible.x1 || s.stageTop != visible.y1 ||
                                  s.stageRight != visible.x2 || s.stageBottom != visible.y2;
                    if (rectChanged)
                    {
                        s.stageLeft = visible.x1;
                        s.stageTop = visible.y1;
                        s.stageRight = visible.x2;
                        s.stageBottom = visible.y2;
                        logger::info("LoadingMenuVideo: Visible stage rect ({:.1f},{:.1f})-({:.1f},{:.1f})",
                            visible.x1, visible.y1, visible.x2, visible.y2);
                    }
                }

                // Each loading screen is a new movie; the SWF resets the holder, so re-apply per movie or on resize
                if (rectChanged || s.layoutMovie != menu->uiMovie.get())
                {
                    if (ApplyVideoLayout(menu->uiMovie.get(), s)) {
                        s.layoutMovie = menu->uiMovie.get();
                    }
                }
            }
        }
    }

    // Caller must hold g_videoMutex and be on the render thread (Present hook). This is the only place the
    // immediate context is used for the loading video, so it never races the engine's own draws.
    void RenderLoadingVideoFrame(ID3D11Device* device, ID3D11DeviceContext* ctx, IDXGISwapChain* swapChain)
    {
        if (!device || !ctx) {
            return;
        }

        MediaInstance* instance = GetActiveLoadingVideoInstance();
        if (!instance) {
            return;
        }

        try
        {
            // The quad covers the whole visible stage, which is the whole screen, so the screen aspect is the target aspect
            float targetAspect = 16.0f / 9.0f;
            GetBackBufferAspect(swapChain, targetAspect);

            if (!EnsureOffscreenTarget(device, targetAspect)) {
                return;
            }

            if (instance->mediaComposition.visualType != VisualType::Image) {
                auto decoderIt = g_decoders.find(instance->decoderHandle);
                if (decoderIt == g_decoders.end() ||
                    !decoderIt->second->isPlaying.load() || !decoderIt->second->isInitialized.load()) {
                    return;
                }
            }

            if (!instance->srv) {
                return;
            }

            if (!g_loadingMenuState.offscreenRenderer.Render(ctx, *instance, targetAspect)) {
                return;
            }

            if (EnsureEngineTexture(*instance, device)) {
                g_loadingMenuState.texture.Update(ctx, g_loadingMenuState.offscreenRenderer.GetTexture());
            }
        }
        catch (const std::exception& e)
        {
            logger::error("LoadingMenuVideo: Exception in RenderLoadingVideoFrame: {}", e.what());
        }
    }

    void HookedAdvanceMovie(RE::IMenu* menu, float a_deltaTime, std::uint64_t a_currentTime)
    {
        LoadScreenHold::OnAdvanceMovie(menu);

        {
            std::scoped_lock videoLock(g_videoMutex);
            UpdateLoadingVideoFrame(menu);
        }

        // Call original outside the lock: it re-enters our AppendShaderFXInfos hook
        OriginalAdvanceMovie(menu, a_deltaTime, a_currentTime);
    }
  
    // Also runs for MediaFrameworkMenu's shader target, which calls the base function
    void HookedAppendShaderFXInfos(RE::BSGFxShaderFXTarget* target, RE::BSTArray<RE::UIShaderFXInfo>& colorFXInfos, RE::BSTArray<RE::UIShaderFXInfo>& backgroundFXInfos)
    {
        //TODO: REALLY NEED THIS TO NOT HOOK WHEN NOT IN LOAD SCREEN
        // Call original first
        OriginalAppendShaderFXInfos(target, colorFXInfos, backgroundFXInfos);

        try {
            std::scoped_lock lock(g_videoMutex);

            MediaInstance* instance = GetActiveLoadingVideoInstance();
            if (!instance) {
                return;
            }

            auto decoderIt = g_decoders.find(instance->decoderHandle);
            if (decoderIt == g_decoders.end()) {
                return;
            }

            Decoder& decoder = *decoderIt->second;
            if (!decoder.isPlaying.load() || !decoder.isInitialized.load()) {
                return;
            }

            // TODO: quadVB is only created for TextureSwap/Post, so a MenuHook-only instance never gets the quad
            if (!instance->srv || !instance->quadVB || !instance->mediaTexture) {
                return;
            }

            const auto& s = g_loadingMenuState;
            backgroundFXInfos.push_back(CreateShaderFXQuad(*instance,
                { s.stageLeft, s.stageTop, s.stageRight, s.stageBottom }));

            logger::trace("LoadingMenuVideo: Appended ShaderFX info for decoder {}", decoder.id);

        } catch (const std::exception& e) {
            logger::error("LoadingMenuVideo: Exception in HookedAppendShaderFXInfos: {}", e.what());
        }
    }
  
    // ==============================================
    // Hook Installation
    // ==============================================
  
    bool InstallHooks()
    {
        logger::info("LoadingMenuVideo: Installing hooks...");
      
        // LoadingMenu::AdvanceMovie (LoadingMenu vtable slot 4); IDs are { OG, AE }
		uintptr_t advanceMovieAddr = REL::VariantID{ 618896, 2249218 }.address();
      
        if (!advanceMovieAddr) {
            logger::error("LoadingMenuVideo: Failed to find AdvanceMovie");
            return false;
        }
      
        // Create hook for AdvanceMovie
        if (MH_CreateHook(reinterpret_cast<void*>(advanceMovieAddr),
                         reinterpret_cast<void*>(&HookedAdvanceMovie),
                         reinterpret_cast<void**>(&OriginalAdvanceMovie)) != MH_OK) {
            logger::error("LoadingMenuVideo: Failed to create AdvanceMovie hook");
            return false;
        }
      
        if (MH_EnableHook(reinterpret_cast<void*>(advanceMovieAddr)) != MH_OK) {
            logger::error("LoadingMenuVideo: Failed to enable AdvanceMovie hook");
            return false;
        }
      
        logger::info("LoadingMenuVideo: AdvanceMovie hooked at 0x{:X}", advanceMovieAddr);
      
		uintptr_t appendShaderFXAddr = RE::ID::BSGFxShaderFXTarget::AppendShaderFXInfos.address();
      
        if (!appendShaderFXAddr) {
            logger::error("LoadingMenuVideo: Failed to find AppendShaderFXInfos");
            return false;
        }
      
        // Create hook for AppendShaderFXInfos
        if (MH_CreateHook(reinterpret_cast<void*>(appendShaderFXAddr),
                         reinterpret_cast<void*>(&HookedAppendShaderFXInfos),
                         reinterpret_cast<void**>(&OriginalAppendShaderFXInfos)) != MH_OK) {
            logger::error("LoadingMenuVideo: Failed to create AppendShaderFXInfos hook");
            return false;
        }
      
        if (MH_EnableHook(reinterpret_cast<void*>(appendShaderFXAddr)) != MH_OK) {
            logger::error("LoadingMenuVideo: Failed to enable AppendShaderFXInfos hook");
            return false;
        }
      
        logger::info("LoadingMenuVideo: AppendShaderFXInfos hooked at 0x{:X}", appendShaderFXAddr);
      
        logger::info("LoadingMenuVideo: All hooks installed successfully");
        return true;
    }
}
