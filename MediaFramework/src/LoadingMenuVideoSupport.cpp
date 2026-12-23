// LoadingMenuVideoSupport.cpp (MediaFramework)
#include "LoadingMenuVideoSupport.h"
#include "D3DUtils.h"
#include "SharedMemoryUtils.h"
#include "Globals.h"

namespace LoadingMenuVideo
{
    LoadingMenuState g_loadingMenuState;
    std::mutex g_loadingMenuMutex;
  
    // Hook targets
    using AdvanceMovie_t = void (*)(RE::IMenu* menu, float a_deltaTime, std::uint32_t a_currentTime);
    AdvanceMovie_t OriginalAdvanceMovie = nullptr;
  
    using AppendShaderFXInfos_t = void (*)(RE::BSGFxShaderFXTarget*, RE::BSTArray<RE::UIShaderFXInfo>& colorFXInfos, RE::BSTArray<RE::UIShaderFXInfo>& backgroundFXInfos);
    AppendShaderFXInfos_t OriginalAppendShaderFXInfos = nullptr;
    // Height of the offscreen target; width follows the screen aspect
    static constexpr uint32_t kOffscreenHeight = 1080;

    // Caller must hold g_videoMutex
    static RE::NiRect<float> CalculateUIRect(const MediaInstance& instance)
    {
        const auto& s = g_loadingMenuState;
        const float stageW = s.stageRight - s.stageLeft;
        const float stageH = s.stageBottom - s.stageTop;

        if (instance.renderMode == RenderMode::Fullscreen) {
            return RE::NiRect<float>(s.stageLeft, s.stageTop, s.stageRight, s.stageBottom);
        }

        // Normalized coords → logical UI coords
        float left = s.stageLeft + instance.renderX * stageW;
        float top = s.stageTop + instance.renderY * stageH;
        float right = s.stageLeft + (instance.renderX + instance.renderW) * stageW;
        float bottom = s.stageTop + (instance.renderY + instance.renderH) * stageH;

        return RE::NiRect<float>(left, top, right, bottom);
    }
    static RE::UIShaderFXInfo CreateQuadForInstance(const MediaInstance& instance)
    {
        RE::UIShaderFXInfo info{};
        // Position in UI space (1920x1080)
        auto rect = CalculateUIRect(instance);
        info.renderQuad.left = rect.left;
        info.renderQuad.top = rect.top;
        info.renderQuad.right = rect.right;
        info.renderQuad.bottom = rect.bottom;
        // Shader configuration
        info.shaderFX.backgroundQuad.left = 0.0f;
        info.shaderFX.backgroundQuad.top = 0.0f;
        info.shaderFX.backgroundQuad.right = 1.0f;
        info.shaderFX.backgroundQuad.bottom = 1.0f;
        // No tint, full brightness
        info.shaderFX.backgroundColor = RE::NiColorA(1.0f, 1.0f, 1.0f, 1.0f);
        info.shaderFX.colorMultipliers = RE::NiColorA(1.0f, 1.0f, 1.0f, 1.0f);
        info.shaderFX.colorBrightness = 1.0f;
        using Flags = RE::UIShaderColors::Flags;
        info.shaderFX.enabledStates = Flags::kBackgroundQuad;
        return info;
    }
  
    // ==============================================
    // Engine Texture Management (Adapted from MediaFrameworkMenu::EnsureEngineTexture)
    // ==============================================
  
    void ReleaseEngineTextureOnly();

    bool EnsureEngineTexture(MediaInstance& instance, ID3D11Device* device)
    {
        // === ORIGINAL CODE KEPT EXACTLY AS-IS UNTIL HELPER ===
        if (!device) {
            logger::error("EnsureEngineTexture: null device");
            return false;
        }

        const uint32_t width = g_loadingMenuState.offscreenRenderer.GetWidth();
        const uint32_t height = g_loadingMenuState.offscreenRenderer.GetHeight();
        if (width == 0 || height == 0) {
            logger::error("EnsureEngineTexture: offscreen target not ready");
            return false;
        }

        if (g_loadingMenuState.bsTexture && g_loadingMenuState.textureReady &&
            g_loadingMenuState.currentInstanceHandle == instance.id &&
            g_loadingMenuState.bsTexture->header.width == width &&
            g_loadingMenuState.bsTexture->header.height == height) {
            return true;
        }

        ReleaseEngineTextureOnly();

        g_loadingMenuState.helper.textureName = "LoadingMenuVideo";
        g_loadingMenuState.helper.holderPath  = "root1.FilterHolder_mc.Menu_mc";

        if (!g_loadingMenuState.helper.Ensure(device, width, height)) {
            return false;
        }

        g_loadingMenuState.bsTexture = g_loadingMenuState.helper.bsTexture;
        g_loadingMenuState.niTexture = g_loadingMenuState.helper.niTexture;
        g_loadingMenuState.engineTexture = g_loadingMenuState.helper.engineTexture;
        g_loadingMenuState.textureReady = true;
        g_loadingMenuState.currentInstanceHandle = instance.id;

        if (g_loadingMenuState.loadingMenuPtr && g_loadingMenuState.loadingMenuPtr->uiMovie) {
            g_loadingMenuState.helper.BindAndNotify(g_loadingMenuState.loadingMenuPtr->uiMovie.get());
        }

        return true;
    }

    bool EnsureOffscreenTarget(ID3D11Device* device, float targetAspect)
    {
        const uint32_t width = (std::max)(1u, static_cast<uint32_t>(std::lround(kOffscreenHeight * targetAspect)));
        auto& offscreen = g_loadingMenuState.offscreenRenderer;

        // Ensure() is a no-op when the size is unchanged and rebuilds the target on a resolution/aspect change
        if (g_loadingMenuState.offscreenReady && offscreen.GetWidth() == width && offscreen.GetHeight() == kOffscreenHeight)
            return true;

        if (!offscreen.Ensure(device, width, kOffscreenHeight))
        {
            logger::error("LoadingMenuVideo: Failed to create offscreen render target");
            g_loadingMenuState.offscreenReady = false;
            return false;
        }

        g_loadingMenuState.offscreenReady = true;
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
  
    void UpdateEngineTexture(MediaInstance& instance, ID3D11DeviceContext* ctx)
    {
		g_loadingMenuState.helper.Update(ctx, instance.mediaTexture.Get());
    }
  
	void ReleaseEngineTextureOnly()
	{
		g_loadingMenuState.helper.Cleanup();
		g_loadingMenuState.externalTexture.ReleaseTexture(); // Cleanup texture binding
		//g_loadingMenuState.niTexture.reset();
		if (g_loadingMenuState.bsTexture) {
			// Engine owns bsTexture, so don't delete, just release ref if needed
			g_loadingMenuState.bsTexture = nullptr;
		}
		g_loadingMenuState.engineTexture.Reset();
		g_loadingMenuState.textureReady = false;
		g_loadingMenuState.currentInstanceHandle = 0;
	}

	void CleanupEngineTexture()
	{
		// std::scoped_lock lock(g_loadingMenuMutex);
		g_loadingMenuState.offscreenRenderer.Cleanup();
		g_loadingMenuState.offscreenReady = false;

		ReleaseEngineTextureOnly();

		logger::debug("LoadingMenuVideo: Engine texture cleaned up");
	}

	// ==============================================
	// Helper Functions
	// ==============================================

	// Caller must hold g_videoMutex
	bool ShouldRenderLoadingVideo()
	{
		// Check if we have an active loading video instance
		for (auto& [handle, instance] : g_mediaInstances) {
			if (instance.renderStage == RenderPipelineStage::MenuHook && instance.hookedMenu == HookedMenuName::LoadingMenu && instance.isActive.load()) {
				return true;
			}
		}
		return false;
	}

	// Caller must hold g_videoMutex
	MediaInstance* GetActiveLoadingVideoInstance()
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

    static bool ApplyVideoLayout(RE::Scaleform::GFx::Movie* movie, const LoadingMenuState& s)
    {
        using RE::Scaleform::GFx::Value;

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

            if (!g_loadingMenuState.offscreenRenderer.Render(ctx, *instance, targetAspect, instance->scaleMode)) {
                return;
            }

            if (EnsureEngineTexture(*instance, device)) {
                g_loadingMenuState.helper.Update(ctx, g_loadingMenuState.offscreenRenderer.GetTexture());
            }
        }
        catch (const std::exception& e)
        {
            logger::error("LoadingMenuVideo: Exception in RenderLoadingVideoFrame: {}", e.what());
        }
    }

    void HookedAdvanceMovie(RE::IMenu* menu, float a_deltaTime, std::uint32_t a_currentTime)
    {
        {
            std::scoped_lock videoLock(g_videoMutex);
            UpdateLoadingVideoFrame(menu);
        }

        // Call original outside the lock: it re-enters our AppendShaderFXInfos hook
        OriginalAdvanceMovie(menu, a_deltaTime, a_currentTime);
    }
  
    void HookedAppendShaderFXInfos(RE::BSGFxShaderFXTarget* target, RE::BSTArray<RE::UIShaderFXInfo>& colorFXInfos, RE::BSTArray<RE::UIShaderFXInfo>& backgroundFXInfos)
    {
		//TODO: REALLY NEED THIS TO NOT HOOK WHEN NOT IN LOAD SCREEN
        // Call original first
        OriginalAppendShaderFXInfos(target, colorFXInfos, backgroundFXInfos);
      
		// Check if this is the loading menu's target and we should render
		bool isLoadingMenuTarget = false;
		{
			std::scoped_lock lock(g_loadingMenuMutex);
		   // isLoadingMenuTarget = (target->uiMovie.get() == g_loadingMenuState.currentMenuMovie);
			isLoadingMenuTarget = true; // Don't think this is even false, guess we'll see
		}

		if (isLoadingMenuTarget) {
			try {
				std::scoped_lock lock(g_videoMutex);
				if (!ShouldRenderLoadingVideo()) {
					return;
				}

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

				if (!instance->srv || !instance->quadVB || !instance->mediaTexture) {
					return;
				}

				RE::UIShaderFXInfo quadInfo = CreateQuadForInstance(*instance);
				backgroundFXInfos.push_back(quadInfo);

				logger::trace("LoadingMenuVideo: Appended ShaderFX info for decoder {}", decoder.id);

			} catch (const std::exception& e) {
				logger::error("LoadingMenuVideo: Exception in HookedAppendShaderFXInfos: {}", e.what());
			}
		}
	}
  
    // ==============================================
    // Hook Installation
    // ==============================================
  
    bool InstallHooks()
    {
        logger::info("LoadingMenuVideo: Installing hooks...");
      
        // PSEUDO: Get LoadingMenu::AdvanceMovie address (or GameMenuBase::AdvanceMovie if shared)
        // e.g., via pattern scan: "48 8B C4 48 89 58 08 48 89 70 10" or RelocAddr(0x123456)
		uintptr_t advanceMovieAddr = REL::ID(618896).address();
      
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
      
        // PSEUDO: Get BSGFxShaderFXTarget::AppendShaderFXInfos address
        // e.g., from vtable offset (assuming index 0x10 or pattern scan)
		uintptr_t appendShaderFXAddr = REL::ID(544646).address();
      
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
