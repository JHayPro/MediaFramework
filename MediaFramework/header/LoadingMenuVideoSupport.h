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

        ScaleformTextureHelper texture;
        uint64_t currentInstanceHandle = 0;  // Instance the texture was created for

        OffscreenRenderer offscreenRenderer;

        // Visible stage area in UI coordinates, cached from the menu's movie on the UI thread (guarded by g_videoMutex)
        float stageLeft = 0.0f;
        float stageTop = 0.0f;
        float stageRight = 1920.0f;
        float stageBottom = 1080.0f;
        const void* layoutMovie = nullptr; // Movie whose texture holder was last sized to the stage rect
    };

    extern LoadingMenuState& g_loadingMenuState;

    bool InstallHooks();
    void CleanupEngineTexture();
    void RenderLoadingVideoFrame(ID3D11Device* device, ID3D11DeviceContext* ctx, IDXGISwapChain* swapChain);
}
