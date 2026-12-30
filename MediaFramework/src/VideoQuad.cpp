// VideoQuad.cpp (MediaFramework)
#include "VideoQuad.h"
#include "LoadScreenHold.h"

namespace
{
    // Must match the VideoParams cbuffer in kEmbeddedHLSL
    struct alignas(16) VideoParams
    {
        float    mediaAspect;
        float    targetAspect;
        uint32_t scaleMode;
        float    fadeInSeconds;
        float    fadeColor[4];
        float    fadeOutSeconds;
        float    currentTime;
        float    duration;
        float    fadeOutTime;
    };

    void UpdateVideoParams(ID3D11DeviceContext* ctx, const MediaInstance& instance, float targetAspect)
    {
        VideoParams params{};
        params.mediaAspect = (instance.mediaHeight > 0)
            ? static_cast<float>(instance.mediaWidth) / static_cast<float>(instance.mediaHeight)
            : 1.0f;
        params.targetAspect = targetAspect;
        params.scaleMode = static_cast<uint32_t>(instance.scaleMode);
        params.fadeInSeconds = instance.fadeParams.fadeInSeconds;
        memcpy(params.fadeColor, instance.fadeParams.color, sizeof(params.fadeColor));
        params.fadeOutSeconds = instance.fadeParams.fadeOutSeconds;
        params.currentTime = static_cast<float>(GetTickCountMilliseconds() - instance.startTime) / 1000.0f;
        if (instance.mediaComposition.visualType == VisualType::Video) {
            const Decoder* decoder = GetDecoder(instance.decoderHandle);
            if (decoder && decoder->currentInstanceHandle == instance.id && decoder->videoHeader &&
                decoder->videoHeader->frameIndex > 0) {
                params.duration = decoder->videoHeader->videoDuration;
                const float position = decoder->videoHeader->videoPosition;
                params.fadeOutTime = decoder->videoHeader->reversePlayback
                    ? params.duration - position : position;
                if (params.duration > 0.0f) {
                    params.currentTime = params.fadeOutTime;
                }
            }
        }

        // The time limit is a boundary too, for the fade-out
        if (instance.maxSeconds > 0.0f && instance.endsAtTimeLimit) {
            const float remaining = TimeLimitRemaining(instance);
            if (params.duration <= 0.0f || remaining < params.duration - params.fadeOutTime) {
                params.duration = instance.maxSeconds;
                params.fadeOutTime = instance.maxSeconds - remaining;
            }
        }

        // The hold's own fade covers the whole screen instead
        if (LoadScreenHold::IsHoldingUntilMediaEnds(instance.id)) {
            params.duration = 0.0f;
        }

        if (instance.blackedOut) {
            // A finished fade-out to black
            constexpr float black[4]{ 0.0f, 0.0f, 0.0f, 1.0f };
            memcpy(params.fadeColor, black, sizeof(params.fadeColor));
            params.fadeOutSeconds = params.duration = params.fadeOutTime = 1.0f;
        }

        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (SUCCEEDED(ctx->Map(g_resources.videoCB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
            memcpy(mapped.pData, &params, sizeof(params));
            ctx->Unmap(g_resources.videoCB.Get(), 0);
        }
    }
}

QuadRect GetTargetRect(const MediaInstance& instance, const QuadRect& screen)
{
    if (instance.renderMode != RenderMode::Window) {
        return screen;
    }

    const float width = screen.right - screen.left;
    const float height = screen.bottom - screen.top;  // negative in NDC, where y points up

    return {
        screen.left + instance.renderX * width,
        screen.top + instance.renderY * height,
        screen.left + (instance.renderX + instance.renderW) * width,
        screen.top + (instance.renderY + instance.renderH) * height
    };
}

RE::UIShaderFXInfo CreateShaderFXQuad(const MediaInstance& instance, const QuadRect& screen)
{
    const QuadRect rect = GetTargetRect(instance, screen);

    RE::UIShaderFXInfo info{};
    // NiRect's constructor takes (left, right, top, bottom), so this swaps top and right. Both ShaderFX
    // paths have always done so; the visible video comes from the SWF texture. Revisit with windowing.
    info.renderQuad = RE::NiRect<float>(rect.left, rect.top, rect.right, rect.bottom);

    info.shaderFX.backgroundQuad.left = 0.0f;
    info.shaderFX.backgroundQuad.top = 0.0f;
    info.shaderFX.backgroundQuad.right = 1.0f;
    info.shaderFX.backgroundQuad.bottom = 1.0f;

    // No tint, full brightness
    info.shaderFX.backgroundColor = RE::NiColorA(1.0f, 1.0f, 1.0f, 1.0f);
    info.shaderFX.colorMultipliers = RE::NiColorA(1.0f, 1.0f, 1.0f, 1.0f);
    info.shaderFX.colorBrightness = 1.0f;
    info.shaderFX.enabledStates = RE::UIShaderColors::Flags::kBackgroundQuad;

    return info;
}

void WriteQuadVertices(Vertex* verts, const QuadRect& rect)
{
    // Always the full rectangle and UV 0-1: Fit / Fill / Stretch live in the shader
    verts[0] = { { rect.left,  rect.top,    0.0f, 1.0f }, { 0.0f, 0.0f } };
    verts[1] = { { rect.right, rect.top,    0.0f, 1.0f }, { 1.0f, 0.0f } };
    verts[2] = { { rect.left,  rect.bottom, 0.0f, 1.0f }, { 0.0f, 1.0f } };
    verts[3] = verts[2];
    verts[4] = verts[1];
    verts[5] = { { rect.right, rect.bottom, 0.0f, 1.0f }, { 1.0f, 1.0f } };
}

void DrawVideoQuad(ID3D11DeviceContext* ctx, const MediaInstance& instance, ID3D11Buffer* vertexBuffer, float targetAspect)
{
    ctx->VSSetShader(g_resources.vs.Get(), nullptr, 0);
    ctx->PSSetShader(g_resources.ps.Get(), nullptr, 0);
    ctx->IASetInputLayout(g_resources.layout.Get());

    constexpr UINT stride = sizeof(Vertex);
    constexpr UINT offset = 0;
    ctx->IASetVertexBuffers(0, 1, &vertexBuffer, &stride, &offset);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

    ctx->PSSetShaderResources(0, 1, instance.srv.GetAddressOf());
    ctx->PSSetSamplers(0, 1, g_resources.sampler.GetAddressOf());

    if (g_resources.videoCB) {
        UpdateVideoParams(ctx, instance, targetAspect);
        ctx->VSSetConstantBuffers(0, 1, g_resources.videoCB.GetAddressOf());
        ctx->PSSetConstantBuffers(0, 1, g_resources.videoCB.GetAddressOf());
    }

    ctx->Draw(6, 0);
}
