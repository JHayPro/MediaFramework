// ScaleformTextureHelper.cpp (MediaFramework)'
#include "ScaleformTextureHelper.h"

bool ScaleformTextureHelper::Ensure(ID3D11Device* device, uint32_t w, uint32_t h)
{
    if (!device) {
        logger::error("ScaleformTextureHelper::Ensure: null device");
        return false;
    }

    // Reuse if already correct size + ready (exact same logic as both original places)
    if (bsTexture && textureReady &&
        width == w && height == h) {
        return true;
    }

    Cleanup(); // exact same as original CleanupEngineTexture

    if (!CreateBSGraphicsTexture(device, w, h)) {
        return false;
    }

    if (!CreateNiWrapper()) {
        Cleanup();
        return false;
    }

    // Set the name the SWF will use for img://
    if (!textureName.empty()) {
        niTexture->name = textureName.c_str();
    } else {
        niTexture->name = "MediaFrameworkVideo"; // safe fallback
    }

    // Bind via BSScaleformExternalTexture (exact code from both places)
    externalTexture.texturePath = niTexture->name;
    externalTexture.renderTarget = 1;
    externalTexture.SetTexture(niTexture.get());

    if (!externalTexture.gamebryoTexture) {
        logger::error("ScaleformTextureHelper: SetTexture failed - gamebryoTexture is null!");
        Cleanup();
        return false;
    }

    engineTexture = reinterpret_cast<ID3D11Texture2D*>(bsTexture->texture);
    width = w;
    height = h;
    textureReady = true;
    bindPending = true;

    logger::info("ScaleformTextureHelper: Created {}x{} texture named '{}'", w, h, textureName);
    return true;
}

void ScaleformTextureHelper::Update(ID3D11DeviceContext* ctx, ID3D11Texture2D* sourceTexture)
{
    if (!ctx || !engineTexture || !sourceTexture) {
        return;
    }
    ctx->CopyResource(engineTexture.Get(), sourceTexture);
}

void ScaleformTextureHelper::Cleanup()
{
    externalTexture.ReleaseTexture();
    //niTexture.reset();
    if (bsTexture) {
        bsTexture = nullptr; // engine owns it, never delete
    }
    engineTexture.Reset();
    textureReady = false;
    bindPending = false;
    width = 0;
    height = 0;
}

bool ScaleformTextureHelper::CreateBSGraphicsTexture(ID3D11Device* device, uint32_t w, uint32_t h)
{
    RE::BSGraphics::TextureHeader header{};
    header.width = w;
    header.height = h;
    header.mipCount = 1;
    header.format = DXGI_FORMAT_B8G8R8A8_UNORM;
    header.flags = 0;
    header.tilemode = 0;

    bsTexture = RE::BSGraphics::CreateTexture(header, false);
    if (!bsTexture) {
        logger::error("ScaleformTextureHelper: Failed to create BSGraphics::Texture");
        return false;
    }

    // Create the D3D resources directly instead of using RE::BSGraphics::LoadTextureData: that queues to the
    // engine's resource creator thread and waits, but the creator stalls while Present is running and we are
    // called from the Present hook, so the two deadlock. ID3D11Device creation calls are thread safe.
    const std::vector<uint32_t> blackPixels(static_cast<size_t>(w) * h, 0xFF000000);

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = w;
    desc.Height = h;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

    const D3D11_SUBRESOURCE_DATA initData{ blackPixels.data(), w * static_cast<UINT>(sizeof(uint32_t)), 0 };

    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11ShaderResourceView> srView;
    if (FAILED(device->CreateTexture2D(&desc, &initData, texture.GetAddressOf())) ||
        FAILED(device->CreateShaderResourceView(texture.Get(), nullptr, srView.GetAddressOf()))) {
        logger::error("ScaleformTextureHelper: Failed to create {}x{} D3D texture", w, h);
        return false;
    }

    // The engine texture takes over both references
    bsTexture->texture = reinterpret_cast<decltype(bsTexture->texture)>(texture.Detach());
    bsTexture->srView = reinterpret_cast<decltype(bsTexture->srView)>(srView.Detach());
    bsTexture->pad3D[0] = std::byte{ 0 };  // Highest loaded mip, as LoadTextureData would leave it
    return true;
}

bool ScaleformTextureHelper::CreateNiWrapper()
{
	if (!niTexture) {
		// ReaderStream is 0x40 bytes on OG but 0x48 on AE, where the refcount also moves,
		// so CommonLib's definition can't be used. All-zero members are valid for both.
		auto* stream = static_cast<std::uintptr_t*>(RE::calloc(1, 0x48));
		if (!stream) {
			logger::error("ScaleformTextureHelper: Failed to allocate texture stream");
			return false;
		}
		*stream = RE::BSResource::Archive2::ReaderStream::VTABLE[0].address();

		// Hand over the raw pointer so only the engine touches the refcount (NiTexture owns it)
		niTexture = RE::NiPointer<RE::NiTexture>(RE::NiTexture::Create(
			reinterpret_cast<RE::BSTSmartPointer<RE::BSResource::Stream>&>(stream),
			"PAIndicatorLineMask_d.DDS", false, false, false));

		if (!niTexture) {
			logger::error("ScaleformTextureHelper: Failed to create NiTexture wrapper");
			return false;
		}
	}

    niTexture->rendererTexture = bsTexture;
    return true;
}

bool ScaleformTextureHelper::BindAndNotify(Scaleform::GFx::Movie* movie)
{
    if (!movie || holderPath.empty()) return false;
    bindPending = false;

    Scaleform::GFx::Value holder;
    if (movie->GetVariable(&holder, holderPath.c_str())) {
        Scaleform::GFx::Value result;
        bool success = holder.Invoke("onVideoTextureReady", &result, nullptr, 0);
        if (success) {
            logger::info("ScaleformTextureHelper: Notified {}->onVideoTextureReady", holderPath);
            return true;
        } else {
            logger::error("ScaleformTextureHelper: Invoke failed on {}", holderPath);
        }
    }
    return false;
}
