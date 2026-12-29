// Renderer.cpp (MediaFramework)
#include "Renderer.h"
#include "D3DUtils.h"
#include "DecoderManager.h"
#include "SharedMemoryUtils.h"
#include "MediaFrameworkMenu.h"
#include "Globals.h"
#include "LoadingMenuVideoSupport.h"
#include "LoadScreenHold.h"
#include "VideoQuad.h"

/**
 * @brief Render videos at TextureSwap/Post stages ONLY
 * PreUI is handled by ShaderFX pipeline in MediaFrameworkMenu
 */
void RenderVideosAtStage(RenderPipelineStage stage, ID3D11DeviceContext* ctx)
{
    if (!ctx) {
        return;
    }
    
    // PreUI should never reach here
	if (stage == RenderPipelineStage::PreUI || stage == RenderPipelineStage::MenuHook) {
        logger::error("PreUI/LoadingMenu stages should not use direct D3D rendering!");
        return;
    }
    
    // Direct D3D11 rendering for TextureSwap and Post stages
	for (auto& [instanceId, instance] : g_mediaInstances) {
		if (instance.renderStage != stage || !instance.isActive.load()) {
			continue;
		}

		if (!instance.srv || instance.mediaWidth == 0 || instance.mediaHeight == 0) {
			continue;
		}
        
        // Update VB if needed
        if (instance.vbDirty || !instance.quadVB) {
            D3D11_BUFFER_DESC bd{};
            bd.ByteWidth = sizeof(Vertex) * 6;
            bd.Usage = D3D11_USAGE_DYNAMIC;
            bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
            bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

            ComPtr<ID3D11Device> device;
            ctx->GetDevice(device.GetAddressOf());
            if (device && !instance.quadVB) {
                if (FAILED(device->CreateBuffer(&bd, nullptr, instance.quadVB.GetAddressOf()))) {
                    logger::error("Failed to create VB for instance {}", instance.id);
                    continue;
                }
            }

            D3D11_MAPPED_SUBRESOURCE msr{};
            if (SUCCEEDED(ctx->Map(instance.quadVB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &msr))) {
                WriteQuadVertices(static_cast<Vertex*>(msr.pData), GetTargetRect(instance, kNdcScreen));
                ctx->Unmap(instance.quadVB.Get(), 0);
                instance.vbDirty = false;
            }
        }
        
		if (!instance.srv || !instance.quadVB || !instance.mediaTexture) {
            continue;
        }
        
        if (!g_resources.vs || !g_resources.ps || !g_resources.layout) {
            continue;
        }
        
        SavedStates states;
        states.Save(ctx);
        
        constexpr float clearBlend[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        ctx->OMSetBlendState(g_resources.blend.Get(), clearBlend, 0xFFFFFFFF);
        ctx->RSSetState(g_resources.raster.Get());
        ctx->OMSetDepthStencilState(g_resources.depth.Get(), 0);

        // Current viewport (for correct pixel aspect)
        D3D11_VIEWPORT vp{};
        UINT num = 1;
        ctx->RSGetViewports(&num, &vp);
        const float screenW = (vp.Width  > 0.f) ? vp.Width  : 1.f;
        const float screenH = (vp.Height > 0.f) ? vp.Height : 1.f;

        const QuadRect target = GetTargetRect(instance, kNdcScreen);
        const float ndcW = target.right - target.left;
        const float ndcH = target.top - target.bottom;
        const float targetAspect = (ndcW > 0.f && ndcH > 0.f)
            ? (ndcW / ndcH) * (screenW / screenH)
            : 1.f;

        DrawVideoQuad(ctx, instance, instance.quadVB.Get(), targetAspect);

        states.Restore(ctx);
    }
}

HRESULT __stdcall HookedPresent(IDXGISwapChain* swapChain, UINT syncInterval, UINT flags)
{
    try {
        LoadScreenHold::Update();

        ComPtr<ID3D11Device> device;
        if (FAILED(swapChain->GetDevice(__uuidof(ID3D11Device),
                reinterpret_cast<void**>(device.GetAddressOf())))) {
            return g_resources.originalPresent(swapChain, syncInterval, flags);
        }

        ComPtr<ID3D11DeviceContext> ctx;
        device->GetImmediateContext(ctx.GetAddressOf());
        if (!ctx) {
            return g_resources.originalPresent(swapChain, syncInterval, flags);
        }

        std::scoped_lock lock(g_videoMutex);

        if (!g_resources.vs || !g_resources.ps) {
            CompileShadersAndInputLayout(device.Get());
            CreateRenderStates(device.Get());
        }

        // Get menu instance for PreUI texture management
        MediaFrameworkMenu* menu = nullptr;
        if (MediaFrameworkMenu::IsPreUIEnabled()) {
            auto ui = RE::UI::GetSingleton();
            if (ui) {
                auto menuPtr = ui->GetMenu(MediaFrameworkMenu::MENU_NAME);
                if (menuPtr) {
                    menu = static_cast<MediaFrameworkMenu*>(menuPtr.get());
                }
            }
        }

        // Update ALL decoder textures
		for (auto& [id, instance] : g_mediaInstances) {
			if (instance.pendingClear.exchange(false)) {
				ClearTextureToBlack(ctx.Get(), instance);
			}

			// PreUI textures are updated here; MenuHook ones by RenderLoadingVideoFrame
			if (instance.mediaComposition.visualType == VisualType::Image) {
				// Lazy load image texture (only loads once)
				if (!EnsureImageTexture(device.Get(), instance.mediaPath, instance)) {
					logger::warn("Failed to ensure image texture for instance {}", instance.id);
					continue;
				}

				if (menu) {
					menu->UpdateEngineTexture(instance, device.Get(), ctx.Get());
				}
			} else if (instance.mediaComposition.visualType == VisualType::Video) {
				Decoder* decoder = GetDecoder(instance.decoderHandle);
				if (!decoder || !decoder->isPlaying.load() || !decoder->isInitialized.load()) {
					continue;
				}
				if (!decoder->videoHeader) {
					logger::error("Decoder does not have a video header {}", decoder->id);
					continue;
				}

				if (EnsureTexture(device.Get(), *decoder, instance)) {
					UpdateTextureFromShared(ctx.Get(), *decoder, instance);

					MediaInstance* current = GetMediaInstance(decoder->currentInstanceHandle);
					if (menu && current) {
						menu->UpdateEngineTexture(*current, device.Get(), ctx.Get());
					}
				}
			}
		}

        LoadingMenuVideo::RenderLoadingVideoFrame(device.Get(), ctx.Get(), swapChain);

        // Render TextureSwap and Post stages via direct D3D11
        RenderVideosAtStage(RenderPipelineStage::TextureSwap, ctx.Get());
        RenderVideosAtStage(RenderPipelineStage::Post, ctx.Get());

        // Last, so the load screen fade covers the SWF and every render stage
        LoadScreenHold::DrawFade(device.Get(), ctx.Get(), swapChain);
        
        // PreUI renders via ShaderFX: UI::AdvanceMenus → menu->CacheShaderFXQuadsForRenderer_Impl
        // LoadingScreen renders via ShaderFX: LoadingMenu::AdvanceMovie → BSGFxShaderFXTarget::AppendShaderFXInfos

    } catch (const std::exception& e) {
        logger::error("Exception in HookedPresent: {}", e.what());
    } catch (...) {
        logger::error("Unknown exception in HookedPresent");
    }

    return g_resources.originalPresent(swapChain, syncInterval, flags);
}
