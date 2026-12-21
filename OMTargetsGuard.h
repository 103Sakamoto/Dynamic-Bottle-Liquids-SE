#pragma once

#include <d3d11_1.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include "NativeD3D11.h"

// Saves and restores OM render targets, depth-stencil view, and any bound OM
// unordered access views on scope exit. Calling OMSetRenderTargets implicitly
// unbinds OM UAVs in D3D11, so restoring via OMSetRenderTargetsAndUnorderedAccessViews
// whenever UAVs were present preserves framework compute/pixel outputs.
struct OMTargetsGuard {
    ID3D11DeviceContext* context = nullptr;
    ID3D11RenderTargetView* targets[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT]{};
    Microsoft::WRL::ComPtr<ID3D11DepthStencilView> depth;
    ID3D11UnorderedAccessView* uavs[D3D11_1_UAV_SLOT_COUNT]{};
    UINT uavSlotCount = 0;
    bool hasUavs = false;
    bool active = false;

    static UINT UavSlotLimit(ID3D11DeviceContext* ctx) {
        if (!ctx) return 0;
        Microsoft::WRL::ComPtr<ID3D11Device> device;
        ctx->GetDevice(&device);
        if (!device) return D3D11_PS_CS_UAV_REGISTER_COUNT;
        return device->GetFeatureLevel() >= D3D_FEATURE_LEVEL_11_1
            ? D3D11_1_UAV_SLOT_COUNT
            : D3D11_PS_CS_UAV_REGISTER_COUNT;
    }

    OMTargetsGuard() = default;
    explicit OMTargetsGuard(ID3D11DeviceContext* ctx) { Capture(ctx); }
    OMTargetsGuard(ID3D11DeviceContext* ctx, bool queryUavs) { Capture(ctx, queryUavs); }
    OMTargetsGuard(const OMTargetsGuard&) = delete;
    OMTargetsGuard& operator=(const OMTargetsGuard&) = delete;

    void Capture(ID3D11DeviceContext* ctx) {
        Capture(ctx, !dbl::native_d3d11::IsWrappedImmediateContext(ctx));
    }

    void Capture(ID3D11DeviceContext* ctx, bool queryUavs) {
        ReleaseSaved();
        context = ctx;
        if (!context) return;
        if (!queryUavs) {
            context->OMGetRenderTargets(
                D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, targets, &depth);
            uavSlotCount = 0;
            hasUavs = false;
            active = true;
            return;
        }
        uavSlotCount = UavSlotLimit(context);
        context->OMGetRenderTargetsAndUnorderedAccessViews(
            D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, targets, &depth,
            0, uavSlotCount, uavs);
        for (UINT i = 0; i < uavSlotCount; ++i) {
            if (uavs[i]) {
                hasUavs = true;
                break;
            }
        }
        active = true;
    }

    void Restore() {
        if (!active || !context) return;
        if (!hasUavs) {
            context->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, targets, depth.Get());
        } else {
            UINT rtvCount = 0;
            for (UINT i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i) {
                if (targets[i]) rtvCount = i + 1;
            }
            UINT firstUav = uavSlotCount;
            UINT lastUav = 0;
            for (UINT i = 0; i < uavSlotCount; ++i) {
                if (uavs[i]) {
                    firstUav = std::min(firstUav, i);
                    lastUav = i;
                }
            }
            if (firstUav < uavSlotCount && firstUav >= rtvCount) {
                std::array<UINT, D3D11_1_UAV_SLOT_COUNT> initialCounts;
                initialCounts.fill(D3D11_KEEP_UNORDERED_ACCESS_VIEWS);
                context->OMSetRenderTargetsAndUnorderedAccessViews(
                    rtvCount, rtvCount ? targets : nullptr, depth.Get(),
                    firstUav, lastUav - firstUav + 1, uavs + firstUav, initialCounts.data());
            } else {
                context->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, targets, depth.Get());
            }
        }
        ReleaseSaved();
    }

    void ReleaseSaved() {
        for (auto*& rt : targets) {
            if (rt) {
                rt->Release();
                rt = nullptr;
            }
        }
        depth.Reset();
        for (UINT i = 0; i < uavSlotCount; ++i) {
            if (uavs[i]) {
                uavs[i]->Release();
                uavs[i] = nullptr;
            }
        }
        uavSlotCount = 0;
        hasUavs = false;
        active = false;
    }

    ~OMTargetsGuard() { Restore(); }
};
