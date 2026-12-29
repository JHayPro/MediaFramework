// OffscreenRenderer.h (MediaFramework)
#include "OffscreenRenderer.h"
#include "VideoQuad.h"

OffscreenRenderer::~OffscreenRenderer()
{
    Cleanup();
}

bool OffscreenRenderer::Ensure(ID3D11Device* device, uint32_t w, uint32_t h)
{
    if (!device || w == 0 || h == 0)
        return false;

    if (offscreenTexture && width == w && height == h)
        return true; // Already correct size

    Cleanup();

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = w;
    desc.Height = h;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;

    if (FAILED(device->CreateTexture2D(&desc, nullptr, offscreenTexture.GetAddressOf())))
    {
        logger::error("OffscreenRenderer: Failed to create offscreen texture");
        return false;
    }

    D3D11_RENDER_TARGET_VIEW_DESC rtvDesc{};
    rtvDesc.Format = desc.Format;
    rtvDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;

    if (FAILED(device->CreateRenderTargetView(offscreenTexture.Get(), &rtvDesc, offscreenRTV.GetAddressOf())))
    {
        logger::error("OffscreenRenderer: Failed to create RTV");
        Cleanup();
        return false;
    }

    D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
    srvDesc.Format = desc.Format;
    srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    srvDesc.Texture2D.MipLevels = 1;

    if (FAILED(device->CreateShaderResourceView(offscreenTexture.Get(), &srvDesc, offscreenSRV.GetAddressOf())))
    {
        logger::error("OffscreenRenderer: Failed to create SRV");
        Cleanup();
        return false;
    }

    width = w;
    height = h;

    logger::debug("OffscreenRenderer: Created {}x{} offscreen target", w, h);
    return true;
}

bool OffscreenRenderer::Render(ID3D11DeviceContext* ctx, const MediaInstance& instance, float targetAspect)
{
    if (!ctx || !offscreenRTV || !instance.srv)
    {
        logger::error("VideoOffscreenRenderer::Render - Invalid state");
        return false;
    }

    SavedStates states;
    states.Save(ctx);

    // Set render target + viewport
    ID3D11RenderTargetView* rtv = offscreenRTV.Get();
    ctx->OMSetRenderTargets(1, &rtv, nullptr);

    D3D11_VIEWPORT vp{};
    vp.Width = static_cast<float>(width);
    vp.Height = static_cast<float>(height);
    vp.MinDepth = 0.0f;
    vp.MaxDepth = 1.0f;
    ctx->RSSetViewports(1, &vp);

    // Clear to black
    float clearColor[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
    ctx->ClearRenderTargetView(offscreenRTV.Get(), clearColor);

    ID3D11Buffer* vertexBufferToUse = instance.quadVB.Get();

    // If no quadVB exists (common in LoadingMenu), create a fullscreen one
    ComPtr<ID3D11Buffer> fullscreenVB;
    if (!vertexBufferToUse)
    {
        Vertex verts[6];
        WriteQuadVertices(verts, kNdcScreen);

        D3D11_BUFFER_DESC bd{};
        bd.Usage = D3D11_USAGE_IMMUTABLE;
        bd.ByteWidth = sizeof(verts);
        bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;

        D3D11_SUBRESOURCE_DATA initData{};
        initData.pSysMem = verts;

        ComPtr<ID3D11Device> device;
        ctx->GetDevice(device.GetAddressOf());

        if (FAILED(device->CreateBuffer(&bd, &initData, fullscreenVB.GetAddressOf())))
        {
            logger::error("VideoOffscreenRenderer: Failed to create fullscreen quad");
            states.Restore(ctx);
            return false;
        }

        vertexBufferToUse = fullscreenVB.Get();
    }

    DrawVideoQuad(ctx, instance, vertexBufferToUse, targetAspect);

    states.Restore(ctx);
    return true;
}

void OffscreenRenderer::Cleanup()
{
    offscreenSRV.Reset();
    offscreenRTV.Reset();
    offscreenTexture.Reset();
    width = 0;
    height = 0;
}