#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <iostream>
#include <stdexcept>
#include <cstring>
using Microsoft::WRL::ComPtr;
#include "NativeGlassBinding.h"
#include "BottleHookState.h"
#include "TmdShellCoverage.h"
#include "NativeD3D11.h"

struct FakeWrappedContext {
    int qiCalls = 0;
    virtual HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void**) { ++qiCalls; return E_NOINTERFACE; }
    virtual ULONG STDMETHODCALLTYPE AddRef() { return 1; }
    virtual ULONG STDMETHODCALLTYPE Release() { return 1; }
};
void check(HRESULT h){if(FAILED(h))throw std::runtime_error("D3D failure");}
void demand(bool v,const char* why){if(!v)throw std::runtime_error(why);}
int main(){try{
    ComPtr<ID3D11Device> d;ComPtr<ID3D11DeviceContext> c;
    check(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c));
    auto* mainChain=reinterpret_cast<IDXGISwapChain*>(1);
    auto* otherChain=reinterpret_cast<IDXGISwapChain*>(2);
    auto* hookedProxyChain=reinterpret_cast<IDXGISwapChain*>(3);
    demand(IsGamePresentation(mainChain,mainChain,0) && !IsGamePresentation(otherChain,mainChain,0) &&
           IsGamePresentation(hookedProxyChain,mainChain,0,hookedProxyChain) &&
           !IsGamePresentation(otherChain,mainChain,0,hookedProxyChain) &&
           !IsGamePresentation(mainChain,mainChain,DXGI_PRESENT_TEST),"Incorrect game frame boundary");
    demand(CanEnterForwardBottleRender(true,false,false,false,false,true,true) &&
           CanEnterForwardBottleRender(false,true,false,true,false,false,true) &&
           CanEnterForwardBottleRender(false,false,true,true,true,false,true) &&
           CanEnterForwardBottleRender(false,false,false,true,true,false,false) &&
           !CanEnterForwardBottleRender(false,false,false,true,true,false,true) &&
           !CanEnterForwardBottleRender(false,false,false,true,true,true,false) &&
           !CanEnterForwardBottleRender(false,false,false,false,true,false,false),
           "Unified forward bottle target retention predicate failed");
    ComPtr<ID3D11DeviceContext1> ranged;check(c.As(&ranged));
    D3D11_BUFFER_DESC desc{};desc.ByteWidth=1024;desc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    ComPtr<ID3D11Buffer> engine,bottle;check(d->CreateBuffer(&desc,nullptr,&engine));check(d->CreateBuffer(&desc,nullptr,&bottle));
    auto* engineBuffer=engine.Get();UINT first=16,length=16;
    ranged->PSSetConstantBuffers1(10,1,&engineBuffer,&first,&length);
    { BottleConstantBinding binding(c.Get(),ranged.Get(),bottle.Get()); }
    ComPtr<ID3D11Buffer> restoredBuffer;ranged->PSGetConstantBuffers1(10,1,&restoredBuffer,&first,&length);
    demand(restoredBuffer==engine && first==16 && length==16,"Pixel constant range lost");
    ComPtr<ID3D11Texture2D> textures[4];ComPtr<ID3D11RenderTargetView> views[4];ID3D11RenderTargetView* rt[4];
    // The four formats in the user's Test153 trace.
    DXGI_FORMAT formats[]={DXGI_FORMAT_R11G11B10_FLOAT,DXGI_FORMAT_R16G16_FLOAT,DXGI_FORMAT_R8G8B8A8_UNORM,DXGI_FORMAT_R8G8_UNORM};
    for(int i=0;i<4;++i){D3D11_TEXTURE2D_DESC t{};t.Width=t.Height=4;t.MipLevels=t.ArraySize=1;t.SampleDesc.Count=1;t.Format=formats[i];t.BindFlags=D3D11_BIND_RENDER_TARGET;
        check(d->CreateTexture2D(&t,nullptr,&textures[i]));check(d->CreateRenderTargetView(textures[i].Get(),nullptr,&views[i]));rt[i]=views[i].Get();
        float clear[]={.25f,.5f,.75f,1};c->ClearRenderTargetView(rt[i],clear);}
    D3D11_TEXTURE2D_DESC td{};td.Width=td.Height=4;td.MipLevels=td.ArraySize=1;td.SampleDesc.Count=1;td.Format=DXGI_FORMAT_D32_FLOAT;td.BindFlags=D3D11_BIND_DEPTH_STENCIL;
    ComPtr<ID3D11Texture2D> z;ComPtr<ID3D11DepthStencilView> zv;check(d->CreateTexture2D(&td,nullptr,&z));check(d->CreateDepthStencilView(z.Get(),nullptr,&zv));c->ClearDepthStencilView(zv.Get(),D3D11_CLEAR_DEPTH,.6f,0);
    c->OMSetRenderTargets(4,rt,zv.Get());
    D3D11_DEPTH_STENCIL_DESC dd{};dd.DepthEnable=TRUE;dd.DepthFunc=D3D11_COMPARISON_LESS_EQUAL;dd.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ZERO;
    ComPtr<ID3D11DepthStencilState> ds;check(d->CreateDepthStencilState(&dd,&ds));c->OMSetDepthStencilState(ds.Get(),0);
    D3D11_BLEND_DESC bd{};bd.RenderTarget[0].RenderTargetWriteMask=15;
    ComPtr<ID3D11BlendState> opaque,alpha;check(d->CreateBlendState(&bd,&opaque));c->OMSetBlendState(opaque.Get(),nullptr,~0u);
    D3D11_RENDER_TARGET_VIEW_DESC target{};demand(!NativeGlassBinding::Eligible(c.Get(),target),"Opaque/depth pass was not preserved");
    bd.RenderTarget[0].BlendEnable=TRUE;bd.RenderTarget[0].SrcBlend=D3D11_BLEND_SRC_ALPHA;bd.RenderTarget[0].DestBlend=D3D11_BLEND_INV_SRC_ALPHA;bd.RenderTarget[0].BlendOp=D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].SrcBlendAlpha=D3D11_BLEND_ONE;bd.RenderTarget[0].DestBlendAlpha=D3D11_BLEND_ZERO;bd.RenderTarget[0].BlendOpAlpha=D3D11_BLEND_OP_ADD;
    check(d->CreateBlendState(&bd,&alpha));c->OMSetBlendState(alpha.Get(),nullptr,~0u);
    demand(NativeGlassBinding::Eligible(c.Get(),target),"Transparent color pass rejected with auxiliary targets");
    ComPtr<ID3D11ShaderResourceView> tex[2];
    for(int i=0;i<2;++i){td.Width=td.Height=1;td.Format=DXGI_FORMAT_R8G8B8A8_UNORM;td.BindFlags=D3D11_BIND_SHADER_RESOURCE;UINT pixel=i?0xff0000ff:0xff00ff00;D3D11_SUBRESOURCE_DATA data{&pixel,4,4};ComPtr<ID3D11Texture2D> t;check(d->CreateTexture2D(&td,&data,&t));check(d->CreateShaderResourceView(t.Get(),nullptr,&tex[i]));}
    auto* original=tex[0].Get();c->PSSetShaderResources(0,1,&original);
    const char* shader="Texture2D<float4> T:register(t0); float4 vs(uint id:SV_VertexID):SV_Position{return float4(id==2?3:-1,id==1?3:-1,.2,1);} float4 ps(float4 p:SV_Position):SV_Target{return T.Load(int3(0,0,0));}";
    ComPtr<ID3DBlob> code;ComPtr<ID3D11VertexShader> vs;ComPtr<ID3D11PixelShader> ps;
    check(D3DCompile(shader,strlen(shader),nullptr,nullptr,nullptr,"vs","vs_5_0",0,0,&code,nullptr));check(d->CreateVertexShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&vs));code.Reset();
    check(D3DCompile(shader,strlen(shader),nullptr,nullptr,nullptr,"ps","ps_5_0",0,0,&code,nullptr));check(d->CreatePixelShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&ps));
    c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(ps.Get(),nullptr,0);c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);D3D11_VIEWPORT vp{0,0,4,4,0,1};c->RSSetViewports(1,&vp);
    auto bytes=[&](ID3D11Texture2D* t){D3D11_TEXTURE2D_DESC desc{};t->GetDesc(&desc);desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;desc.BindFlags=0;ComPtr<ID3D11Texture2D> copy;check(d->CreateTexture2D(&desc,nullptr,&copy));c->CopyResource(copy.Get(),t);D3D11_MAPPED_SUBRESOURCE m{};check(c->Map(copy.Get(),0,D3D11_MAP_READ,0,&m));std::string result;UINT size=desc.Format==DXGI_FORMAT_R8G8_UNORM?8:16;for(UINT row=0;row<4;++row)result.append(static_cast<char*>(m.pData)+row*m.RowPitch,size);c->Unmap(copy.Get(),0);return result;};
    std::string before[4];for(int i=0;i<4;++i)before[i]=bytes(textures[i].Get());auto depthBefore=bytes(z.Get());
    {NativeGlassBinding binding(c.Get());binding.Bind(tex[1].Get());
        ID3D11RenderTargetView* current[4]{};ComPtr<ID3D11DepthStencilView> depth;c->OMGetRenderTargets(4,current,&depth);
        demand(current[0]==rt[0]&&!current[1]&&!current[2]&&!current[3]&&depth.Get()==zv.Get(),"Liquid touched native auxiliary targets");current[0]->Release();
        c->Draw(3,0);
    }
    demand(bytes(textures[0].Get())!=before[0],"Liquid did not draw");for(int i=1;i<4;++i)demand(bytes(textures[i].Get())==before[i],"Auxiliary target was modified");demand(bytes(z.Get())==depthBefore,"Native depth was modified");
    ID3D11RenderTargetView* restored[4]{};ComPtr<ID3D11DepthStencilView> restoredDepth;c->OMGetRenderTargets(4,restored,&restoredDepth);
    for(int i=0;i<4;++i){demand(restored[i]==rt[i],"Native target not restored");restored[i]->Release();}demand(restoredDepth.Get()==zv.Get(),"Depth binding not restored");
    ComPtr<ID3D11ShaderResourceView> restoredTexture;c->PSGetShaderResources(0,1,&restoredTexture);demand(restoredTexture.Get()==original,"Glass texture not restored");
    ComPtr<ID3D11DepthStencilState> restoredState;UINT stencil;c->OMGetDepthStencilState(&restoredState,&stencil);demand(restoredState.Get()==ds.Get(),"Native depth state changed");
    auto liquid=bytes(textures[0].Get());c->OMSetRenderTargets(1,rt,zv.Get());c->Draw(3,0);demand(bytes(textures[0].Get())!=liquid,"Original glass could not draw after liquid");

    // Verify OMTargetsGuard, NativeGlassBinding, and DrawTmdShellCoverage preserve OM UAVs and survive exceptions.
    D3D11_TEXTURE2D_DESC uavTexDesc{};
    uavTexDesc.Width=uavTexDesc.Height=4;uavTexDesc.MipLevels=uavTexDesc.ArraySize=1;
    uavTexDesc.SampleDesc.Count=1;uavTexDesc.Format=DXGI_FORMAT_R32_UINT;
    uavTexDesc.BindFlags=D3D11_BIND_UNORDERED_ACCESS;
    ComPtr<ID3D11Texture2D> uavTex;ComPtr<ID3D11UnorderedAccessView> uav;
    check(d->CreateTexture2D(&uavTexDesc,nullptr,&uavTex));
    check(d->CreateUnorderedAccessView(uavTex.Get(),nullptr,&uav));
    ID3D11UnorderedAccessView* boundUav=uav.Get();
    UINT keepCount=D3D11_KEEP_UNORDERED_ACCESS_VIEWS;
    c->OMSetRenderTargetsAndUnorderedAccessViews(1,rt,zv.Get(),4,1,&boundUav,&keepCount);
    auto assertRtvAndUav=[&](const char* why){
        ID3D11RenderTargetView* curRt[2]{};ComPtr<ID3D11DepthStencilView> curDs;
        ID3D11UnorderedAccessView* curUav[8]{};
        c->OMGetRenderTargetsAndUnorderedAccessViews(2,curRt,&curDs,0,8,curUav);
        const bool ok=curRt[0]==rt[0] && !curRt[1] && curDs.Get()==zv.Get() && curUav[4]==uav.Get();
        for(auto* p:curRt)if(p)p->Release();
        for(auto* p:curUav)if(p)p->Release();
        demand(ok,why);
    };
    try{
        OMTargetsGuard guard(c.Get());
        c->OMSetRenderTargets(0,nullptr,nullptr);
        throw std::runtime_error("simulated render error");
    }catch(const std::runtime_error&){}
    assertRtvAndUav("OMTargetsGuard failed to restore RTV/DSV/OM-UAV after exception");
    {
        NativeGlassBinding binding(c.Get());
        binding.Bind(tex[1].Get());
    }
    assertRtvAndUav("NativeGlassBinding failed to restore OM-UAV");

    D3D11_BUFFER_DESC shellCbDesc{};shellCbDesc.ByteWidth=sizeof(TmdShellConstants);shellCbDesc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    ComPtr<ID3D11Buffer> shellCb;check(d->CreateBuffer(&shellCbDesc,nullptr,&shellCb));
    try{
        DrawTmdShellCoverage(c.Get(),shellCb.Get(),ps.Get(),0.5f,
            [](ID3D11DeviceContext*,UINT,UINT,INT){throw std::runtime_error("simulated shell throw");},3,0,0);
    }catch(const std::runtime_error&){}
    assertRtvAndUav("DrawTmdShellCoverage failed to restore RTV/DSV/OM-UAV after exception");
    ComPtr<ID3D11DepthStencilState> afterShellDs;UINT afterShellStencil=0;
    c->OMGetDepthStencilState(&afterShellDs,&afterShellStencil);
    demand(afterShellDs.Get()==ds.Get(),"DrawTmdShellCoverage leaked depth-stencil state after exception");
    ComPtr<ID3D11PixelShader> afterShellPs;c->PSGetShader(&afterShellPs,nullptr,nullptr);
    demand(afterShellPs.Get()==ps.Get(),"DrawTmdShellCoverage leaked pixel shader after exception");
    TmdShellCoverageCache::Reset();

    // Verify ExpectedMeshBuffers guards pass tags against stale setup tags on unrelated IA draws.
    D3D11_BUFFER_DESC vbDesc{};vbDesc.ByteWidth=320;vbDesc.BindFlags=D3D11_BIND_VERTEX_BUFFER;
    D3D11_BUFFER_DESC ibDesc{};ibDesc.ByteWidth=120;ibDesc.BindFlags=D3D11_BIND_INDEX_BUFFER;
    ComPtr<ID3D11Buffer> bottleVB,bottleIB,otherVB,otherIB;
    check(d->CreateBuffer(&vbDesc,nullptr,&bottleVB));
    check(d->CreateBuffer(&ibDesc,nullptr,&bottleIB));
    check(d->CreateBuffer(&vbDesc,nullptr,&otherVB));
    check(d->CreateBuffer(&ibDesc,nullptr,&otherIB));
    UINT vbStride=32,vbOffset=0;
    ID3D11Buffer* rawVB=bottleVB.Get();
    c->IASetVertexBuffers(0,1,&rawVB,&vbStride,&vbOffset);
    c->IASetIndexBuffer(bottleIB.Get(),DXGI_FORMAT_R16_UINT,0);
    const ExpectedMeshBuffers bottleTag{bottleVB.Get(),bottleIB.Get(),1536u,true};
    const ExpectedMeshBuffers landscapeReceiverTag{bottleVB.Get(),bottleIB.Get(),0u,true};
    demand(bottleTag.Matches(c.Get(),1536u),"Matching bottle VB/IB/count rejected");
    demand(!bottleTag.Matches(c.Get(),768u),"Mismatched index count accepted on TriShape tag");
    demand(landscapeReceiverTag.Matches(c.Get(),768u),"Sub-range receiver draw rejected");
    demand(!landscapeReceiverTag.Matches(c.Get(),0u),"Zero-index draw accepted");
    rawVB=otherVB.Get();
    c->IASetVertexBuffers(0,1,&rawVB,&vbStride,&vbOffset);
    demand(!bottleTag.Matches(c.Get(),1536u),"Stale tag accepted unrelated vertex buffer with colliding index count");
    rawVB=bottleVB.Get();
    c->IASetVertexBuffers(0,1,&rawVB,&vbStride,&vbOffset);
    c->IASetIndexBuffer(otherIB.Get(),DXGI_FORMAT_R16_UINT,0);
    demand(!bottleTag.Matches(c.Get(),1536u),"Stale tag accepted unrelated index buffer with colliding index count");
    demand(!(ExpectedMeshBuffers{}.Matches(c.Get(),1536u)),"Invalid ExpectedMeshBuffers tag accepted");

    // Verify native vs wrapped D3D11 context detection (ENB wrapper guard for replayBeforeSoftParticles).
    FakeWrappedContext wrappedCtx;
    if(!dbl::native_d3d11::IsWineOrProton()){
        demand(dbl::native_d3d11::OwnsObject(c.Get()),"Native WARP context rejected by OwnsObject");
        demand(!dbl::native_d3d11::IsWrappedImmediateContext(c.Get()),"Native WARP context misclassified as wrapped");
        demand(dbl::native_d3d11::IsWrappedImmediateContext(&wrappedCtx),"Third-party wrapped context not detected");
    }
    demand(!dbl::native_d3d11::IsWrappedImmediateContext(nullptr),"Null context misclassified as wrapped");

    // Verify scissor rect save/restore pattern used by OpticalState.
    const D3D11_RECT expectedScissors[2]{{4,8,120,240},{16,32,64,96}};
    c->RSSetScissorRects(2,expectedScissors);
    UINT savedScissorCount=16;D3D11_RECT savedScissors[16]{};
    c->RSGetScissorRects(&savedScissorCount,savedScissors);
    const D3D11_RECT clobberScissor{0,0,4,4};
    c->RSSetScissorRects(1,&clobberScissor);
    c->RSSetScissorRects(savedScissorCount,savedScissors);
    UINT checkScissorCount=16;D3D11_RECT checkScissors[16]{};
    c->RSGetScissorRects(&checkScissorCount,checkScissors);
    demand(checkScissorCount==2&&std::memcmp(checkScissors,expectedScissors,sizeof(expectedScissors))==0,
           "Scissor rects were not preserved");

    // Verify CS UAV initial-count preservation (keep = ~0u) across UAV swap/restore.
    D3D11_BUFFER_DESC appendDesc{};
    appendDesc.ByteWidth=64;appendDesc.Usage=D3D11_USAGE_DEFAULT;
    appendDesc.BindFlags=D3D11_BIND_UNORDERED_ACCESS;
    appendDesc.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    appendDesc.StructureByteStride=4;
    ComPtr<ID3D11Buffer> appendBuf,tempUavBuf,countStage;
    check(d->CreateBuffer(&appendDesc,nullptr,&appendBuf));
    check(d->CreateBuffer(&appendDesc,nullptr,&tempUavBuf));
    D3D11_BUFFER_DESC stageDesc{};stageDesc.ByteWidth=4;stageDesc.Usage=D3D11_USAGE_STAGING;stageDesc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    check(d->CreateBuffer(&stageDesc,nullptr,&countStage));
    D3D11_UNORDERED_ACCESS_VIEW_DESC appendUavDesc{};
    appendUavDesc.Format=DXGI_FORMAT_UNKNOWN;appendUavDesc.ViewDimension=D3D11_UAV_DIMENSION_BUFFER;
    appendUavDesc.Buffer.NumElements=16;appendUavDesc.Buffer.Flags=D3D11_BUFFER_UAV_FLAG_APPEND;
    ComPtr<ID3D11UnorderedAccessView> appendUav,tempUav;
    check(d->CreateUnorderedAccessView(appendBuf.Get(),&appendUavDesc,&appendUav));
    appendUavDesc.Buffer.Flags=0;
    check(d->CreateUnorderedAccessView(tempUavBuf.Get(),&appendUavDesc,&tempUav));
    const UINT initialCount=7;
    ID3D11UnorderedAccessView* rawAppend=appendUav.Get();
    c->CSSetUnorderedAccessViews(0,1,&rawAppend,&initialCount);
    ComPtr<ID3D11UnorderedAccessView> prevCsUav;
    c->CSGetUnorderedAccessViews(0,1,&prevCsUav);
    ID3D11UnorderedAccessView* rawTemp=tempUav.Get();
    c->CSSetUnorderedAccessViews(0,1,&rawTemp,nullptr);
    UINT keepCounter=~0u;
    ID3D11UnorderedAccessView* restoredCsUav=prevCsUav.Get();
    c->CSSetUnorderedAccessViews(0,1,&restoredCsUav,&keepCounter);
    c->CopyStructureCount(countStage.Get(),0,appendUav.Get());
    D3D11_MAPPED_SUBRESOURCE mappedCount{};
    check(c->Map(countStage.Get(),0,D3D11_MAP_READ,0,&mappedCount));
    const UINT readCount=*static_cast<const UINT*>(mappedCount.pData);
    c->Unmap(countStage.Get(),0);
    demand(readCount==7u,"CS AppendStructuredBuffer hidden counter was clobbered across UAV swap/restore");

    // Verify om.Restore() before PSSetShaderResources prevents D3D11 hazard-stripping when SRV aliases temporary RTV.
    D3D11_TEXTURE2D_DESC dualDesc{};
    dualDesc.Width=dualDesc.Height=4;dualDesc.MipLevels=dualDesc.ArraySize=1;dualDesc.SampleDesc.Count=1;
    dualDesc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;dualDesc.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
    ComPtr<ID3D11Texture2D> dualTex;ComPtr<ID3D11RenderTargetView> dualRtv;ComPtr<ID3D11ShaderResourceView> dualSrv;
    check(d->CreateTexture2D(&dualDesc,nullptr,&dualTex));
    check(d->CreateRenderTargetView(dualTex.Get(),nullptr,&dualRtv));
    check(d->CreateShaderResourceView(dualTex.Get(),nullptr,&dualSrv));
    c->OMSetRenderTargets(1,rt,zv.Get());
    ID3D11ShaderResourceView* slot15=dualSrv.Get();
    c->PSSetShaderResources(15,1,&slot15);
    {
        OMTargetsGuard omGuard(c.Get());
        ID3D11ShaderResourceView* saved15=nullptr;
        c->PSGetShaderResources(15,1,&saved15);
        ID3D11ShaderResourceView* nul=nullptr;
        c->PSSetShaderResources(15,1,&nul);
        ID3D11RenderTargetView* tempRtv=dualRtv.Get();
        c->OMSetRenderTargets(1,&tempRtv,nullptr);
        omGuard.Restore();
        c->PSSetShaderResources(15,1,&saved15);
        if(saved15)saved15->Release();
    }
    ComPtr<ID3D11ShaderResourceView> afterDualSrv;
    c->PSGetShaderResources(15,1,&afterDualSrv);
    demand(afterDualSrv.Get()==dualSrv.Get(),"SRV at slot 15 was hazard-stripped during RTV/SRV restore");

    FakeWrappedContext fakeWrapped{};
    demand(dbl::native_d3d11::AllowExtendedContext(c.Get()),"Native immediate context should allow ID3D11DeviceContext1");
    demand(!dbl::native_d3d11::AllowExtendedContext(&fakeWrapped),"Wrapped immediate context must stay on D3D11.0 ID3D11DeviceContext");
    ComPtr<ID3D11DeviceContext1> queriedNative,queriedWrapped;
    dbl::native_d3d11::QueryExtendedContext(c.Get(),queriedNative.ReleaseAndGetAddressOf());
    dbl::native_d3d11::QueryExtendedContext(&fakeWrapped,queriedWrapped.ReleaseAndGetAddressOf());
    demand(queriedNative!=nullptr,"QueryExtendedContext should return ID3D11DeviceContext1 for native context");
    demand(queriedWrapped==nullptr&&fakeWrapped.qiCalls==0,"QueryExtendedContext must skip QueryInterface on wrapped context");

    std::cout<<"PASS: opaque pass preserved; four-target transparent liquid draw; auxiliary buffers/depth untouched; original targets, glass texture, depth state, OM UAVs, live IA tags, wrapped context guard, scissors, CS UAV counter, and SRV/RTV order verified\n";
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
