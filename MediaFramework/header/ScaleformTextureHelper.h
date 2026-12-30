// ScaleformTextureHelper.h (MediaFramework)
#pragma once
#include "PCH.h"

struct ScaleformTextureHelper
{
    // All members that were duplicated between MediaFrameworkMenu and LoadingMenuVideoSupport
    RE::BSGraphics::Texture* bsTexture = nullptr;
    RE::NiPointer<RE::NiTexture> niTexture;
    RE::BSScaleformExternalTexture externalTexture;
    ComPtr<ID3D11Texture2D> engineTexture;   // D3D view of bsTexture, the copy target
    uint32_t width = 0;
    uint32_t height = 0;
    bool textureReady = false;
    bool bindPending = false;                // Texture (re)created; the UI thread still has to notify the SWF

    // Caller-configurable (this is the ONLY new thing)
    std::string textureName;   // what img:// will use
    std::string holderPath;    // path to the object that has onVideoTextureReady()

    bool Ensure(ID3D11Device* device, uint32_t w, uint32_t h);
    void Update(ID3D11DeviceContext* ctx, ID3D11Texture2D* sourceTexture);
    void Cleanup();

	bool BindAndNotify(Scaleform::GFx::Movie* movie);  // UI thread only, and only if holderPath is set

private:
    bool CreateBSGraphicsTexture(ID3D11Device* device, uint32_t w, uint32_t h);
    bool CreateNiWrapper();
};
