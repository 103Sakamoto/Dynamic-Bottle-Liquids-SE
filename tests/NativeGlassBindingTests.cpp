#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <iostream>
#include <stdexcept>
#include <cstring>
using Microsoft::WRL::ComPtr;
#include "NativeGlassBinding.h"
#include "BottleHookState.h"
void check(HRESULT h){if(FAILED(h))throw std::runtime_error("D3D failure");}
void demand(bool v,const char* why){if(!v)throw std::runtime_error(why);}
int main(){try{
    ComPtr<ID3D11Device> d;ComPtr<ID3D11DeviceContext> c;
    check(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c));
    auto* mainChain=reinterpret_cast<IDXGISwapChain*>(1);
    auto* otherChain=reinterpret_cast<IDXGISwapChain*>(2);
    demand(IsGamePresentation(mainChain,mainChain,0) && !IsGamePresentation(otherChain,mainChain,0) &&
           !IsGamePresentation(mainChain,mainChain,DXGI_PRESENT_TEST),"Incorrect game frame boundary");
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
    std::cout<<"PASS: opaque pass preserved; four-target transparent liquid draw; auxiliary buffers/depth untouched; original targets, glass texture and depth state restored; native glass draws afterwards\n";
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
