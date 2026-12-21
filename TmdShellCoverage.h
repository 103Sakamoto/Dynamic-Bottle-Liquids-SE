#pragma once
#include "BottleHookState.h"
#include "OMTargetsGuard.h"

struct alignas(16) TmdShellConstants {
    float optical[4]{};
    float viewport[4]{};
    float projectionDepth{};
    float normalMode{};
    float normalScale{};
    float padding{};
};
static_assert(sizeof(TmdShellConstants)==48);

struct TmdShellCoverageCache {
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> source, writing;
    static TmdShellCoverageCache& Instance(){
        static TmdShellCoverageCache instance;
        return instance;
    }
    static void Reset(){
        auto& c=Instance();
        c.source.Reset();
        c.writing.Reset();
    }
};

template<class Draw>
void DrawTmdShellCoverage(ID3D11DeviceContext* ctx, ID3D11Buffer* buffer,
                          ID3D11PixelShader* shader, float opacity,
                          Draw draw, UINT count, UINT start, INT base){
    using Microsoft::WRL::ComPtr;
    ComPtr<ID3D11DepthStencilState> original;
    UINT stencil=0;
    ctx->OMGetDepthStencilState(&original,&stencil);
    if(!original)return;
    D3D11_DEPTH_STENCIL_DESC desc{};
    original->GetDesc(&desc);
    if(!desc.DepthEnable||desc.StencilEnable)return;

    auto& cache=TmdShellCoverageCache::Instance();
    if(cache.source!=original){
        ComPtr<ID3D11Device> device;
        ctx->GetDevice(&device);
        desc.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;
        ComPtr<ID3D11DepthStencilState> next;
        if(FAILED(device->CreateDepthStencilState(&desc,&next)))return;
        cache.source=original;
        cache.writing=next;
    }
    OMTargetsGuard om(ctx);
    if(!om.depth)return;
    const TmdShellConstants values{{opacity,0,0,0}};
    ctx->UpdateSubresource(buffer,0,nullptr,&values,0,0);
    BottleConstantBinding constants(ctx,nullptr,buffer);
    struct CoverageStateGuard {
        ID3D11DeviceContext* ctx;
        ComPtr<ID3D11PixelShader> previousPS;
        ID3D11DepthStencilState* previousDepth;
        UINT previousStencil;
        CoverageStateGuard(ID3D11DeviceContext* c,ID3D11DepthStencilState* depth,UINT st)
            :ctx(c),previousDepth(depth),previousStencil(st){
            ctx->PSGetShader(&previousPS,nullptr,nullptr);
        }
        ~CoverageStateGuard(){
            ctx->PSSetShader(previousPS.Get(),nullptr,0);
            ctx->OMSetDepthStencilState(previousDepth,previousStencil);
        }
    } stateGuard(ctx,original.Get(),stencil);
    ctx->OMSetRenderTargets(0,nullptr,om.depth.Get());
    ctx->OMSetDepthStencilState(cache.writing.Get(),stencil);
    ctx->PSSetShader(shader,nullptr,0);
    draw(ctx,count,start,base);
}
