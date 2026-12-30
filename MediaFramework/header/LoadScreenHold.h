// LoadScreenHold.h (MediaFramework)
// Keeps LoadingMenu open after the engine asks to close it, for media that requests a hold or a
// fade-out (see LoadScreenHoldParams and FadeParams): wait, fade out, close, fade into the world.
#pragma once

namespace LoadScreenHold
{
    bool Install();

    // kGameDataReady; load screens before this are never held
    void RegisterMenuSink();

    // UI thread, from the LoadingMenu AdvanceMovie hook. Shows the continue prompt
    void OnAdvanceMovie(RE::IMenu* menu);

    // Render thread, every Present, without g_videoMutex held. Polls input and advances the fade
    void Update();

    // Caller must hold g_videoMutex
    bool IsHoldingUntilMediaEnds(std::uint64_t instanceId);

    // Caller must hold g_videoMutex. True while loading and while waiting for the continue key
    bool CanAdvanceMedia();

    // Caller must hold g_videoMutex
    bool IsShowingPrompt();

    // Caller must hold g_videoMutex
    void AwaitNextMedia();

    // Render thread, after all media has been drawn. Caller must hold g_videoMutex
    void DrawFade(ID3D11Device* device, ID3D11DeviceContext* ctx, IDXGISwapChain* swapChain);
}
