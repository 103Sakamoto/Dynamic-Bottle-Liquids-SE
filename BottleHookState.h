#pragma once
#include <d3d11_1.h>
#include <wrl/client.h>
#include "NativeD3D11.h"

inline bool IsGamePresentation(IDXGISwapChain* submitted, IDXGISwapChain* primary, UINT flags,
                               IDXGISwapChain* hooked = nullptr)
{
    return submitted && (submitted == primary || (hooked && submitted == hooked)) &&
           !(flags & DXGI_PRESENT_TEST);
}

inline bool CanEnterForwardBottleRender(bool immediateTargets, bool hdrWorldLayout,
                                        bool reverseWorld, bool mainScene,
                                        bool forwardDrawsEnabled, bool opticalFailed,
                                        bool boundaryMissing) noexcept
{
    if (immediateTargets || hdrWorldLayout || reverseWorld) return true;
    return mainScene && forwardDrawsEnabled && !opticalFailed && !boundaryMissing;
}

class BottleConstantBinding {
    ID3D11DeviceContext* context;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext1> ranged;
    Microsoft::WRL::ComPtr<ID3D11Buffer> previous;
    UINT first = 0, count = 0;
public:
    BottleConstantBinding(ID3D11DeviceContext* ctx, ID3D11DeviceContext1* known, ID3D11Buffer* bottle,
                          UINT sliceFirst = 0, UINT sliceCount = 0)
        : context(ctx)
    {
        if (dbl::native_d3d11::AllowExtendedContext(ctx)) {
            ranged = known;
            if (!ranged) dbl::native_d3d11::QueryExtendedContext(ctx, ranged.ReleaseAndGetAddressOf());
        }
        if (ranged) ranged->PSGetConstantBuffers1(10, 1, &previous, &first, &count);
        else context->PSGetConstantBuffers(10, 1, &previous);
        if (ranged && sliceCount > 0) ranged->PSSetConstantBuffers1(10, 1, &bottle, &sliceFirst, &sliceCount);
        else context->PSSetConstantBuffers(10, 1, &bottle);
    }

    ~BottleConstantBinding()
    {
        auto* buffer = previous.Get();
        if (ranged) ranged->PSSetConstantBuffers1(10, 1, &buffer, &first, &count);
        else context->PSSetConstantBuffers(10, 1, &buffer);
    }
};

struct ExpectedMeshBuffers {
    const void* vertexBuffer = nullptr;
    const void* indexBuffer = nullptr;
    UINT exactIndices = 0;
    bool valid = false;

    bool Matches(ID3D11DeviceContext* ctx, UINT submittedIndices) const noexcept
    {
        if (!valid || !ctx || !vertexBuffer || !indexBuffer || submittedIndices == 0) return false;
        if (exactIndices != 0 && submittedIndices != exactIndices) return false;

        Microsoft::WRL::ComPtr<ID3D11Buffer> vb, ib;
        UINT stride = 0, vbOffset = 0, ibOffset = 0;
        DXGI_FORMAT ibFormat = DXGI_FORMAT_UNKNOWN;
        ctx->IAGetVertexBuffers(0, 1, &vb, &stride, &vbOffset);
        if (vb.Get() != vertexBuffer) return false;
        ctx->IAGetIndexBuffer(&ib, &ibFormat, &ibOffset);
        return ib.Get() == indexBuffer;
    }
};
