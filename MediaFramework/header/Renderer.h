// Renderer.h (MediaFramework)
#pragma once
#include "PCH.h"
#include "Globals.h"

struct SavedStates
{
	ComPtr<ID3D11BlendState> blend;
	float blendFactor[4]{};
	UINT mask{};
	ComPtr<ID3D11RasterizerState> raster;
	ComPtr<ID3D11DepthStencilState> depth;
	UINT stencil{};
	ComPtr<ID3D11ShaderResourceView> srv;
	ComPtr<ID3D11SamplerState> sampler;
	ComPtr<ID3D11VertexShader> vs;
	ComPtr<ID3D11PixelShader> ps;
	ComPtr<ID3D11InputLayout> layout;
	ComPtr<ID3D11Buffer> vb;
	UINT stride{};
	UINT offset{};
	D3D11_PRIMITIVE_TOPOLOGY topo{};
	ComPtr<ID3D11RenderTargetView> rtvs[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT];
	ComPtr<ID3D11DepthStencilView> dsv;
	D3D11_VIEWPORT viewports[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE]{};
	UINT numViewports{ D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE };
	ComPtr<ID3D11Buffer> vsCB;
	ComPtr<ID3D11Buffer> psCB;

	void Save(ID3D11DeviceContext* ctx)
	{
		ctx->OMGetBlendState(blend.GetAddressOf(), blendFactor, &mask);
		ctx->RSGetState(raster.GetAddressOf());
		ctx->OMGetDepthStencilState(depth.GetAddressOf(), &stencil);
		ctx->PSGetShaderResources(0, 1, srv.GetAddressOf());
		ctx->PSGetSamplers(0, 1, sampler.GetAddressOf());
		ctx->VSGetShader(vs.GetAddressOf(), nullptr, nullptr);
		ctx->PSGetShader(ps.GetAddressOf(), nullptr, nullptr);
		ctx->IAGetInputLayout(layout.GetAddressOf());
		ctx->IAGetVertexBuffers(0, 1, vb.GetAddressOf(), &stride, &offset);
		ctx->IAGetPrimitiveTopology(&topo);

		ID3D11RenderTargetView* rawRtvs[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT]{};
		ctx->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, rawRtvs, dsv.GetAddressOf());
		for (UINT i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i) {
			rtvs[i].Attach(rawRtvs[i]);
		}

		numViewports = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
		ctx->RSGetViewports(&numViewports, viewports);

		ctx->VSGetConstantBuffers(0, 1, vsCB.GetAddressOf());
		ctx->PSGetConstantBuffers(0, 1, psCB.GetAddressOf());
	}

	void Restore(ID3D11DeviceContext* ctx)
	{
		ctx->OMSetBlendState(blend.Get(), blendFactor, mask);
		ctx->RSSetState(raster.Get());
		ctx->OMSetDepthStencilState(depth.Get(), stencil);
		ctx->PSSetShaderResources(0, 1, srv.GetAddressOf());
		ctx->PSSetSamplers(0, 1, sampler.GetAddressOf());
		ctx->VSSetShader(vs.Get(), nullptr, 0);
		ctx->PSSetShader(ps.Get(), nullptr, 0);
		ctx->IASetInputLayout(layout.Get());
		ctx->IASetVertexBuffers(0, 1, vb.GetAddressOf(), &stride, &offset);
		ctx->IASetPrimitiveTopology(topo);

		ID3D11RenderTargetView* rawRtvs[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT]{};
		for (UINT i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i) {
			rawRtvs[i] = rtvs[i].Get();
		}
		ctx->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, rawRtvs, dsv.Get());

		ctx->RSSetViewports(numViewports, viewports);

		ctx->VSSetConstantBuffers(0, 1, vsCB.GetAddressOf());
		ctx->PSSetConstantBuffers(0, 1, psCB.GetAddressOf());
	}
};

// Replace DrawVideoQuad signature with:
void RenderVideosAtStage(RenderPipelineStage stage, ID3D11DeviceContext* ctx);

// Keep existing HookedPresent signature
HRESULT __stdcall HookedPresent(IDXGISwapChain* const swapChain, const UINT syncInterval, const UINT flags);