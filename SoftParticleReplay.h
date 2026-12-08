#pragma once

#include <d3d11_1.h>
#include <wrl/client.h>
#include <cstring>
#include <string_view>
#include <utility>
#include "BottleGlassDepth.h"

struct SoftParticlePass {
    Microsoft::WRL::ComPtr<ID3D11DepthStencilView> depth;
    std::string_view rejection;
    bool usedRequestedDepthComparison{};
};

inline SoftParticlePass FindSoftParticlePass(
    ID3D11DeviceContext* context, ID3D11RenderTargetView* sceneTarget, ID3D11Texture2D* sceneDepth,
    const D3D11_VIEWPORT& sceneViewport, bool reverseDepth,
    UINT uavSlots)
{
    using Microsoft::WRL::ComPtr;
    ComPtr<ID3D11BlendState> blendState;
    context->OMGetBlendState(&blendState, nullptr, nullptr);
    if (!blendState) return {};
    D3D11_BLEND_DESC blend{};
    blendState->GetDesc(&blend);
    const auto& color = blend.RenderTarget[0];
    constexpr UINT rgb = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
    if (!color.BlendEnable || color.BlendOp != D3D11_BLEND_OP_ADD ||
        (color.SrcBlend != D3D11_BLEND_SRC_ALPHA && color.SrcBlend != D3D11_BLEND_ONE) ||
        color.DestBlend != D3D11_BLEND_INV_SRC_ALPHA ||
        (color.RenderTargetWriteMask & rgb) != rgb) return {};

    // Soft effects bind their depth input at PS t3. Skyrim can bind a copy
    // made during the frame, so identify it by the depth view and texture layout.
    ComPtr<ID3D11ShaderResourceView> softDepth;
    context->PSGetShaderResources(3, 1, &softDepth);
    if (!softDepth) return {};
    D3D11_SHADER_RESOURCE_VIEW_DESC sampledView{};
    softDepth->GetDesc(&sampledView);
    if (sampledView.Format != DXGI_FORMAT_R24_UNORM_X8_TYPELESS && sampledView.Format != DXGI_FORMAT_R32_FLOAT &&
        sampledView.Format != DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS) return {};

    ComPtr<ID3D11DepthStencilState> depthState;
    context->OMGetDepthStencilState(&depthState, nullptr);
    if (!depthState) return {{}, "no depth state"};
    D3D11_DEPTH_STENCIL_DESC depth{};
    depthState->GetDesc(&depth);
    if (!depth.DepthEnable || depth.DepthWriteMask != D3D11_DEPTH_WRITE_MASK_ZERO || depth.StencilEnable ||
        !IsNearDepthComparison(depth.DepthFunc)) return {{}, "depth state"};
    const bool reportsReverse = depth.DepthFunc == D3D11_COMPARISON_GREATER || depth.DepthFunc == D3D11_COMPARISON_GREATER_EQUAL;
    if (reportsReverse && !reverseDepth) return {{}, "depth state"};

    ComPtr<ID3D11RenderTargetView> target;
    ComPtr<ID3D11DepthStencilView> depthView;
    context->OMGetRenderTargets(1, &target, &depthView);
    if (target.Get() != sceneTarget || !depthView) return {{}, "output target"};
    ComPtr<ID3D11Resource> boundDepth;
    depthView->GetResource(&boundDepth);
    if (boundDepth.Get() != sceneDepth) return {{}, "world depth target"};

    // Bottled Shaders can report the game's requested (conventional) depth
    // state while binding its reversed equivalent. Accept that readback only
    // on the verified, named Reverse-Z world depth, including its read-only view.
    const bool usedRequestedDepthComparison = reverseDepth && !reportsReverse;
    if (usedRequestedDepthComparison && IdentifyBottledDepth(*depthView.Get()) == BottledDepthSource::None)
        return {{}, "depth state"};

    D3D11_DEPTH_STENCIL_VIEW_DESC worldView{};
    depthView->GetDesc(&worldView);
    const bool matchingDepthFormat =
        (worldView.Format == DXGI_FORMAT_D24_UNORM_S8_UINT && sampledView.Format == DXGI_FORMAT_R24_UNORM_X8_TYPELESS) ||
        (worldView.Format == DXGI_FORMAT_D32_FLOAT && sampledView.Format == DXGI_FORMAT_R32_FLOAT) ||
        (worldView.Format == DXGI_FORMAT_D32_FLOAT_S8X24_UINT && sampledView.Format == DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS);
    if (!matchingDepthFormat || sampledView.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2D ||
        sampledView.Texture2D.MostDetailedMip != 0) return {{}, "sampled depth view"};
    ComPtr<ID3D11Resource> sampledDepth;
    ComPtr<ID3D11Texture2D> sampledTexture;
    softDepth->GetResource(&sampledDepth);
    if (FAILED(sampledDepth.As(&sampledTexture))) return {{}, "sampled depth texture"};
    D3D11_TEXTURE2D_DESC world{}, sample{};
    sceneDepth->GetDesc(&world);
    sampledTexture->GetDesc(&sample);
    if (!(sample.BindFlags & D3D11_BIND_DEPTH_STENCIL) || sample.Format != world.Format ||
        sample.Width != world.Width || sample.Height != world.Height || sample.SampleDesc.Count != world.SampleDesc.Count ||
        sample.MipLevels != 1 || sample.ArraySize != 1) return {{}, "sampled depth layout"};

    UINT count = 1;
    D3D11_VIEWPORT viewport{};
    context->RSGetViewports(&count, &viewport);
    if (count != 1 || std::memcmp(&viewport, &sceneViewport, sizeof(viewport)) != 0) return {{}, "viewport"};

    // Leave framework effects that use additional shader stages or writable outputs on the late path.
    ComPtr<ID3D11HullShader> hull;
    ComPtr<ID3D11DomainShader> domain;
    context->HSGetShader(&hull, nullptr, nullptr);
    context->DSGetShader(&domain, nullptr, nullptr);
    if (hull || domain) return {{}, "tessellation stages"};
    ID3D11Buffer* streamOutputs[D3D11_SO_BUFFER_SLOT_COUNT]{};
    context->SOGetTargets(D3D11_SO_BUFFER_SLOT_COUNT, streamOutputs);
    ID3D11UnorderedAccessView* uavs[D3D11_1_UAV_SLOT_COUNT]{};
    context->OMGetRenderTargetsAndUnorderedAccessViews(0, nullptr, nullptr, 0, uavSlots, uavs);
    bool hasWritableOutputs = false;
    for (auto* output : streamOutputs) if (output) { hasWritableOutputs = true; output->Release(); }
    for (auto* uav : uavs) if (uav) { hasWritableOutputs = true; uav->Release(); }
    if (hasWritableOutputs) return {{}, "writable shader outputs"};
    return {std::move(depthView), {}, usedRequestedDepthComparison};
}
