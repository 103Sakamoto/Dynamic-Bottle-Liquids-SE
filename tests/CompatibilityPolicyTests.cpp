#include "CompatibilityPolicy.h"
#include "OMTargetsGuard.h"

#include <d3d11_1.h>
#include <wrl/client.h>

#include <array>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

using Microsoft::WRL::ComPtr;

void Require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void TestCompatibilityPolicy() {
    using namespace dbl;

    Require(ParseCompatibilityMode("auto") == CompatibilityMode::Auto, "auto parse failed");
    Require(ParseCompatibilityMode(" SAFE ") == CompatibilityMode::Safe, "safe parse failed");
    Require(ParseCompatibilityMode("\tFull\n") == CompatibilityMode::Full, "full parse failed");
    Require(ParseCompatibilityMode("invalid") == CompatibilityMode::Auto, "fallback parse failed");
    Require(std::string(CompatibilityModeName(CompatibilityMode::Safe)) == "safe", "safe name failed");

    RuntimeCompatibilityPolicy p;

    // Auto on native D3D11 -> full features enabled
    p.Resolve(CompatibilityMode::Auto, false);
    Require(!p.safeMode, "Auto+native should not enable safeMode");
    Require(p.AllowForeignPassProjection(), "Auto+native should allow projection");
    Require(p.AllowPartialColorCopy(), "Auto+native should allow partial copy");
    Require(p.AllowConstantArena(), "Auto+native should allow constant arena");
    Require(p.AllowEarlySoftParticleReplay(), "Auto+native should allow early replay");
    Require(p.AllowOmUavQuery(), "Auto+native should allow OM UAV query");
    Require(p.AllowFrontFaceCulling(), "Auto+native should allow front-face culling");
    Require(p.AllowShaderClassInstanceQueries(), "Auto+native should allow shader class-instance queries");

    // Auto on wrapped D3D11 (ENB) -> keep bottle shadows/caustics on, wrapper-unsafe low-level paths off
    p.Resolve(CompatibilityMode::Auto, true);
    Require(!p.safeMode, "Auto+wrapped should not force explicit safeMode");
    Require(p.AllowForeignPassProjection(), "Auto+wrapped should keep bottle shadows/caustics enabled");
    Require(!p.AllowPartialColorCopy(), "Auto+wrapped should disable partial copy");
    Require(!p.AllowConstantArena(), "Auto+wrapped should disable constant arena");
    Require(!p.AllowEarlySoftParticleReplay(), "Auto+wrapped should disable early replay");
    Require(!p.AllowOmUavQuery(), "Auto+wrapped should disable OM UAV query");
    Require(!p.AllowFrontFaceCulling(), "Auto+wrapped should disable front-face culling");
    Require(!p.AllowShaderClassInstanceQueries(), "Auto+wrapped should disable shader class-instance queries");

    // Safe on native D3D11 -> foreign-pass off, UAV query still preserved for CS/frameworks
    p.Resolve(CompatibilityMode::Safe, false);
    Require(p.safeMode, "Safe+native should enable safeMode");
    Require(!p.AllowForeignPassProjection(), "Safe+native should disable projection");
    Require(!p.AllowPartialColorCopy(), "Safe+native should disable partial copy");
    Require(!p.AllowConstantArena(), "Safe+native should disable constant arena");
    Require(!p.AllowEarlySoftParticleReplay(), "Safe+native should disable early replay");
    Require(p.AllowOmUavQuery(), "Safe+native should preserve OM UAV query");
    Require(!p.AllowFrontFaceCulling(), "Safe+native should disable front-face culling");
    Require(p.AllowShaderClassInstanceQueries(), "Safe+native should preserve shader class-instance queries");

    // Safe on wrapped D3D11 -> foreign-pass projection also off for preset troubleshooting
    p.Resolve(CompatibilityMode::Safe, true);
    Require(p.safeMode, "Safe+wrapped should enable safeMode");
    Require(!p.AllowForeignPassProjection(), "Safe+wrapped should disable projection");
    Require(!p.AllowPartialColorCopy(), "Safe+wrapped should disable partial copy");
    Require(!p.AllowConstantArena(), "Safe+wrapped should disable constant arena");
    Require(!p.AllowEarlySoftParticleReplay(), "Safe+wrapped should disable early replay");
    Require(!p.AllowOmUavQuery(), "Safe+wrapped should disable OM UAV query");
    Require(!p.AllowFrontFaceCulling(), "Safe+wrapped should disable front-face culling");
    Require(!p.AllowShaderClassInstanceQueries(), "Safe+wrapped should disable shader class-instance queries");

    // Full override on wrapped D3D11 -> projection on, wrapper-unsafe low-level paths stay off
    p.Resolve(CompatibilityMode::Full, true);
    Require(!p.safeMode, "Full+wrapped should clear safeMode");
    Require(p.AllowForeignPassProjection(), "Full+wrapped should allow projection");
    Require(!p.AllowPartialColorCopy(), "Full+wrapped should keep partial copy off");
    Require(!p.AllowConstantArena(), "Full+wrapped should keep arena off");
    Require(!p.AllowEarlySoftParticleReplay(), "Full+wrapped should keep early replay off");
    Require(!p.AllowOmUavQuery(), "Full+wrapped should keep OM UAV query off");
    Require(!p.AllowFrontFaceCulling(), "Full+wrapped should keep front-face culling off");
    Require(!p.AllowShaderClassInstanceQueries(), "Full+wrapped should keep shader class-instance queries off");
}

void TestUtilityParentFilter() {
    int parentA = 1, parentB = 2, treeParent = 3;
    std::array<const void*, 2> nearby{&parentA, &parentB};
    Require(dbl::MatchesNearbyBottleParent(&parentA, nearby), "Parent A should match");
    Require(dbl::MatchesNearbyBottleParent(&parentB, nearby), "Parent B should match");
    Require(!dbl::MatchesNearbyBottleParent(&treeParent, nearby), "Unrelated tree parent must not match");
    Require(!dbl::MatchesNearbyBottleParent(nullptr, nearby), "Null parent must not match");
    Require(!dbl::MatchesNearbyBottleParent(&parentA, {}), "Empty nearby list must not match");
}

void TestActiveBottleBudget() {
    dbl::ActiveBottleBudget budget;
    int b1 = 1, b2 = 2, b3 = 3, b4 = 4;

    // Unlimited allows everything
    Require(budget.Allows(&b1, false, 0), "Unlimited should allow b1");

    // Observe 4 bottles: b4 is farthest but held/priority; b2 & b1 are closest
    budget.Observe(&b1, 120.f, false);
    budget.Observe(&b2, 50.f, false);
    budget.Observe(&b3, 240.f, false);
    budget.Observe(&b4, 500.f, true);
    budget.CommitFrame(2);

    Require(budget.AllowedCount() == 2, "Should select exactly 2 bottles");
    Require(budget.Allows(&b4, true, 2), "Held priority bottle must be allowed");
    Require(budget.Allows(&b2, false, 2), "Nearest non-held bottle must be allowed");
    Require(!budget.Allows(&b1, false, 2), "3rd bottle must be capped");
    Require(!budget.Allows(&b3, false, 2), "4th bottle must be capped");

    // Resetting clears selection
    budget.Reset();
    Require(budget.Allows(&b3, false, 2), "Reset budget should allow before first commit");
}

void TestOMTargetsGuardModes() {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> ctx;
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    D3D_FEATURE_LEVEL level{};
    HRESULT hr = D3D11CreateDevice(
        nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0,
        levels, UINT(std::size(levels)), D3D11_SDK_VERSION,
        &device, &level, &ctx);
    Require(SUCCEEDED(hr) && device && ctx, "WARP D3D11CreateDevice failed");

    D3D11_TEXTURE2D_DESC rtDesc{};
    rtDesc.Width = 16;
    rtDesc.Height = 16;
    rtDesc.MipLevels = 1;
    rtDesc.ArraySize = 1;
    rtDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    rtDesc.SampleDesc.Count = 1;
    rtDesc.Usage = D3D11_USAGE_DEFAULT;
    rtDesc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_UNORDERED_ACCESS;

    ComPtr<ID3D11Texture2D> rtTex, uavTex;
    ComPtr<ID3D11RenderTargetView> rtv;
    ComPtr<ID3D11UnorderedAccessView> uav;
    Require(SUCCEEDED(device->CreateTexture2D(&rtDesc, nullptr, &rtTex)), "CreateTexture2D rt failed");
    Require(SUCCEEDED(device->CreateRenderTargetView(rtTex.Get(), nullptr, &rtv)), "CreateRTV failed");
    Require(SUCCEEDED(device->CreateTexture2D(&rtDesc, nullptr, &uavTex)), "CreateTexture2D uav failed");
    Require(SUCCEEDED(device->CreateUnorderedAccessView(uavTex.Get(), nullptr, &uav)), "CreateUAV failed");

    // 1. Native mode (queryUavs = true): preserves both RTV and OM UAV across OMSetRenderTargets
    {
        ID3D11RenderTargetView* rts[] = {rtv.Get()};
        ID3D11UnorderedAccessView* uavs[] = {uav.Get()};
        UINT init = D3D11_KEEP_UNORDERED_ACCESS_VIEWS;
        ctx->OMSetRenderTargetsAndUnorderedAccessViews(1, rts, nullptr, 1, 1, uavs, &init);

        {
            OMTargetsGuard guard(ctx.Get(), true);
            Require(guard.hasUavs, "Native guard must detect bound OM UAV");
            ctx->OMSetRenderTargets(0, nullptr, nullptr);
        }

        ComPtr<ID3D11RenderTargetView> gotRtv;
        ComPtr<ID3D11UnorderedAccessView> gotUav;
        ctx->OMGetRenderTargetsAndUnorderedAccessViews(1, &gotRtv, nullptr, 1, 1, &gotUav);
        Require(gotRtv.Get() == rtv.Get(), "Native guard did not restore RTV");
        Require(gotUav.Get() == uav.Get(), "Native guard did not restore OM UAV");
    }

    // 2. Wrapped mode (queryUavs = false): uses plain OMGetRenderTargets/OMSetRenderTargets and restores RTV
    {
        ID3D11RenderTargetView* rts[] = {rtv.Get()};
        ctx->OMSetRenderTargets(1, rts, nullptr);

        {
            OMTargetsGuard guard(ctx.Get(), false);
            Require(!guard.hasUavs && guard.uavSlotCount == 0, "Wrapped guard must skip UAV query");
            ctx->OMSetRenderTargets(0, nullptr, nullptr);
        }

        ComPtr<ID3D11RenderTargetView> gotRtv;
        ctx->OMGetRenderTargets(1, &gotRtv, nullptr);
        Require(gotRtv.Get() == rtv.Get(), "Wrapped guard did not restore RTV");
    }
}

}  // namespace

int main() {
    try {
        TestCompatibilityPolicy();
        TestUtilityParentFilter();
        TestActiveBottleBudget();
        TestOMTargetsGuardModes();
        std::cout << "CompatibilityPolicyTests passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "CompatibilityPolicyTests failed: " << e.what() << "\n";
        return 1;
    }
}
