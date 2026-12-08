#pragma once

#include <algorithm>
#include <array>
#include <d3d11_1.h>
#include <iterator>
#include <type_traits>
#include <wrl/client.h>
#include "NativeConstantSlice.h"

// These bindings are captured and replayed on the same immediate context.
// A shader returned by one renderer can be opaque to another renderer's context.
class TmdImmediateReflection {
    template<class T> using Ptr = Microsoft::WRL::ComPtr<T>;

    template<class T, size_t N>
    struct Bindings {
        T* values[N]{};
        Bindings()=default;
        Bindings(const Bindings&)=delete;
        Bindings& operator=(const Bindings&)=delete;
        ~Bindings(){for(auto* value:values)if(value)value->Release();}

        UINT Used() const {
            for(UINT count=UINT(N);count;--count)if(values[count-1])return count;
            return 0;
        }
    };

    template<bool vertex>
    struct Stage {
        using Shader=std::conditional_t<vertex,ID3D11VertexShader,ID3D11PixelShader>;
        Ptr<Shader> shader;
        Bindings<ID3D11Buffer,D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT> constants;
        Bindings<ID3D11ShaderResourceView,D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT> resources;
        Bindings<ID3D11SamplerState,D3D11_COMMONSHADER_SAMPLER_SLOT_COUNT> samplers;
        UINT first[D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT]{};
        UINT counts[D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT]{};
        // This pass has no dynamic linkage. Only query the reported count.
        UINT classCount{};

        void Read(ID3D11DeviceContext* ctx,ID3D11DeviceContext1* ranged){
            const UINT bufferCount=UINT(std::size(constants.values));
            const UINT resourceCount=UINT(std::size(resources.values));
            const UINT samplerCount=UINT(std::size(samplers.values));
            if constexpr(vertex){
                ctx->VSGetShader(&shader,nullptr,&classCount);
                ctx->VSGetShaderResources(0,resourceCount,resources.values);
                ctx->VSGetSamplers(0,samplerCount,samplers.values);
                if(ranged)ranged->VSGetConstantBuffers1(0,bufferCount,constants.values,first,counts);
                else ctx->VSGetConstantBuffers(0,bufferCount,constants.values);
            }else{
                ctx->PSGetShader(&shader,nullptr,&classCount);
                ctx->PSGetShaderResources(0,resourceCount,resources.values);
                ctx->PSGetSamplers(0,samplerCount,samplers.values);
                if(ranged)ranged->PSGetConstantBuffers1(0,bufferCount,constants.values,first,counts);
                else ctx->PSGetConstantBuffers(0,bufferCount,constants.values);
            }
        }

        bool CopyConstants(ID3D11DeviceContext* ctx,ID3D11Device* device,Ptr<ID3D11Buffer>* copies){
            for(UINT slot=0;slot<std::size(constants.values);++slot){
                auto*& value=constants.values[slot];
                if(!value)continue;
                const NativeConstantSlice source{value,first[slot],counts[slot]};
                NativeConstantSlice snapshot{copies[slot]};
                if(!snapshot.Copy(ctx,device,source))return false;
                copies[slot]=snapshot.buffer;
                value->Release();
                value=snapshot.buffer.Detach();
            }
            return true;
        }

        void Bind(ID3D11DeviceContext* ctx,ID3D11DeviceContext1* ranged,const Stage& other) const {
            const auto bufferCount=std::max(constants.Used(),other.constants.Used());
            const auto resourceCount=std::max(resources.Used(),other.resources.Used());
            const auto samplerCount=std::max(samplers.Used(),other.samplers.Used());
            if constexpr(vertex){
                ctx->VSSetShader(shader.Get(),nullptr,0);
                if(resourceCount)ctx->VSSetShaderResources(0,resourceCount,resources.values);
                if(samplerCount)ctx->VSSetSamplers(0,samplerCount,samplers.values);
                if(bufferCount){
                    if(ranged)ranged->VSSetConstantBuffers1(0,bufferCount,constants.values,first,counts);
                    else ctx->VSSetConstantBuffers(0,bufferCount,constants.values);
                }
            }else{
                ctx->PSSetShader(shader.Get(),nullptr,0);
                if(resourceCount)ctx->PSSetShaderResources(0,resourceCount,resources.values);
                if(samplerCount)ctx->PSSetSamplers(0,samplerCount,samplers.values);
                if(bufferCount){
                    if(ranged)ranged->PSSetConstantBuffers1(0,bufferCount,constants.values,first,counts);
                    else ctx->PSSetConstantBuffers(0,bufferCount,constants.values);
                }
            }
        }
    };

    struct State {
        Stage<true> vs;
        Stage<false> ps;
        Bindings<ID3D11Buffer,D3D11_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT> vertices;
        UINT strides[D3D11_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT]{};
        UINT offsets[D3D11_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT]{};
        Ptr<ID3D11Buffer> index;
        DXGI_FORMAT indexFormat{};
        UINT indexOffset{};
        Ptr<ID3D11InputLayout> layout;
        D3D11_PRIMITIVE_TOPOLOGY topology{};
        Ptr<ID3D11BlendState> blend;
        Ptr<ID3D11DepthStencilState> depth;
        FLOAT factors[4]{};
        UINT sampleMask{},stencil{};
        Ptr<ID3D11RasterizerState> raster;
        D3D11_VIEWPORT viewports[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE]{};
        D3D11_RECT scissors[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE]{};
        UINT viewportCount=UINT(std::size(viewports)),scissorCount=UINT(std::size(scissors));

        void Read(ID3D11DeviceContext* ctx,ID3D11DeviceContext1* ranged){
            vs.Read(ctx,ranged);
            ps.Read(ctx,ranged);
            ctx->IAGetVertexBuffers(0,UINT(std::size(vertices.values)),vertices.values,strides,offsets);
            ctx->IAGetIndexBuffer(&index,&indexFormat,&indexOffset);
            ctx->IAGetInputLayout(&layout);
            ctx->IAGetPrimitiveTopology(&topology);
            ctx->OMGetBlendState(&blend,factors,&sampleMask);
            ctx->OMGetDepthStencilState(&depth,&stencil);
            ctx->RSGetState(&raster);
            ctx->RSGetViewports(&viewportCount,viewports);
            ctx->RSGetScissorRects(&scissorCount,scissors);
        }

        void Bind(ID3D11DeviceContext* ctx,ID3D11DeviceContext1* ranged,const State& other) const {
            const auto vertexCount=std::max(vertices.Used(),other.vertices.Used());
            if(vertexCount)ctx->IASetVertexBuffers(0,vertexCount,vertices.values,strides,offsets);
            ctx->IASetIndexBuffer(index.Get(),indexFormat,indexOffset);
            ctx->IASetInputLayout(layout.Get());
            ctx->IASetPrimitiveTopology(topology);
            ctx->OMSetBlendState(blend.Get(),factors,sampleMask);
            ctx->OMSetDepthStencilState(depth.Get(),stencil);
            ctx->RSSetState(raster.Get());
            ctx->RSSetViewports(viewportCount,viewports);
            ctx->RSSetScissorRects(scissorCount,scissors);
            vs.Bind(ctx,ranged,other.vs);
            ps.Bind(ctx,ranged,other.ps);
        }
    };

    State captured;
    Ptr<ID3D11RenderTargetView> colorView;
    Ptr<ID3D11DepthStencilView> depthView;

public:
    using Draw = void (STDMETHODCALLTYPE*)(ID3D11DeviceContext*,UINT,UINT,INT);
    static constexpr auto constantSlots=D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT;

    bool Capture(ID3D11DeviceContext* ctx,ID3D11DeviceContext1* ranged,ID3D11Device* device,
                 ID3D11RenderTargetView* color,ID3D11DepthStencilView* view,
                 ID3D11DepthStencilState* depth,ID3D11BlendState* blend,
                 Ptr<ID3D11Buffer>* copies,NativeConstantSlice& lighting,ID3D11ShaderResourceView* litMask,
                 Draw draw,UINT count,UINT start,INT base){
        captured.Read(ctx,ranged);
        if(!captured.vs.shader||!captured.ps.shader||!captured.index||!captured.layout||
           captured.vs.classCount||captured.ps.classCount)return false;
        if(!captured.vs.CopyConstants(ctx,device,copies)||
           !captured.ps.CopyConstants(ctx,device,copies+constantSlots))return false;
        constexpr UINT lightingSlot=2;
        lighting={captured.ps.constants.values[lightingSlot],captured.ps.first[lightingSlot],
                  ranged?captured.ps.counts[lightingSlot]:D3D11_REQ_CONSTANT_BUFFER_ELEMENT_COUNT};
        constexpr UINT shadowSlot=14;
        if(litMask){
            auto*& stored=captured.ps.resources.values[shadowSlot];
            if(stored)stored->Release();
            stored=litMask;
            stored->AddRef();
        }
        captured.blend=blend;
        captured.depth=depth;
        colorView=color;
        depthView=view;
        nativeDraw=draw;
        indexCount=count;
        startIndex=start;
        baseVertex=base;
        return true;
    }

    bool Replay(ID3D11DeviceContext* ctx,ID3D11DeviceContext1* ranged) const {
        Ptr<ID3D11RenderTargetView> currentColor;
        Ptr<ID3D11DepthStencilView> currentDepth;
        ctx->OMGetRenderTargets(1,&currentColor,&currentDepth);
        if(currentColor!=colorView||currentDepth!=depthView)return false;
        Ptr<ID3D11GeometryShader> gs;
        Ptr<ID3D11HullShader> hs;
        Ptr<ID3D11DomainShader> ds;
        ctx->GSGetShader(&gs,nullptr,nullptr);
        ctx->HSGetShader(&hs,nullptr,nullptr);
        ctx->DSGetShader(&ds,nullptr,nullptr);
        if(gs||hs||ds)return false;

        // Keep the currently bound targets. Only the primary target's RGB write
        // mask is enabled, so alpha and auxiliary outputs stay in engine order.
        State previous;
        previous.Read(ctx,ranged);
        if(previous.vs.classCount||previous.ps.classCount)return false;
        captured.Bind(ctx,ranged,previous);
        nativeDraw(ctx,indexCount,startIndex,baseVertex);
        previous.Bind(ctx,ranged,captured);
        return true;
    }

private:
    Draw nativeDraw{};
    UINT indexCount{},startIndex{};
    INT baseVertex{};
};
