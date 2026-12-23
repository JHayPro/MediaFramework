// LoadingMenuVideoSupport.h (MediaFramework)
#pragma once
#include "PCH.h"
#include "Globals.h"
#include "OffscreenRenderer.h"

namespace LoadingMenuVideo
{
    // State tracking for loading menu video
    struct LoadingMenuState
    {
        RE::IMenu* loadingMenuPtr = nullptr;
        RE::BSGFxShaderFXTarget* shaderFXTarget = nullptr;
        
        // Engine texture resources (mirroring MediaFrameworkMenu approach)
		RE::BSScaleformExternalTexture externalTexture;
		RE::NiPointer<RE::NiTexture> niTexture;
		RE::BSGraphics::Texture* bsTexture = nullptr;
        ComPtr<ID3D11Texture2D> engineTexture;
		RE::Scaleform::Ptr<RE::Scaleform::GFx::Movie> currentMenuMovie = nullptr;
        
        ScaleformTextureHelper helper;

        uint64_t currentInstanceHandle = 0;
        bool textureReady = false;

        OffscreenRenderer offscreenRenderer;
        bool offscreenReady = false;

        // Visible stage area in UI coordinates, cached from the menu's movie on the UI thread (guarded by g_videoMutex)
        float stageLeft = 0.0f;
        float stageTop = 0.0f;
        float stageRight = 1920.0f;
        float stageBottom = 1080.0f;
        const void* layoutMovie = nullptr; // Movie whose texture holder was last sized to the stage rect

        void Reset()
        {
            loadingMenuPtr = nullptr;
            shaderFXTarget = nullptr;
			externalTexture.ReleaseTexture();
            //niTexture.reset();
            //bsTexture.reset();
            engineTexture.Reset();
            currentInstanceHandle = 0;
            textureReady = false;
        }
    };
    
    extern LoadingMenuState g_loadingMenuState;
    extern std::mutex g_loadingMenuMutex;
    
    // Hooks
    bool InstallHooks();
    
    // Engine texture management (similar to MediaFrameworkMenu)
    bool EnsureEngineTexture(MediaInstance& instance, ID3D11Device* device);
    bool EnsureOffscreenTarget(ID3D11Device* device, float targetAspect);
    void UpdateEngineTexture(MediaInstance& instance, ID3D11DeviceContext* ctx);
    void CleanupEngineTexture();
    void RenderLoadingVideoFrame(ID3D11Device* device, ID3D11DeviceContext* ctx, IDXGISwapChain* swapChain);

    // Helper to check if we should render video on loading screen
    bool ShouldRenderLoadingVideo();
    MediaInstance* GetActiveLoadingVideoInstance();
}
