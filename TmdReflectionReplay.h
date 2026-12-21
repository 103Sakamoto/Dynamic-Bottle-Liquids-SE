#pragma once
#include <array>
#include <memory>
#include <vector>
#include <wrl/client.h>
#include <d3d11_1.h>
#include <d3d11on12.h>
#include "NativeConstantSlice.h"
#include "BottleGlassDepth.h"
#include "NativeD3D11.h"
#include "TmdImmediateReflection.h"

// Record the original reflection shader and its inputs at the native draw.
// Replaying the command list restores the immediate context's pipeline state.
class TmdReflectionReplay {
    using Draw = void (STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, INT);
    using Execute = void (*)(ID3D11DeviceContext*,ID3D11CommandList*);
    using Buffer = Microsoft::WRL::ComPtr<ID3D11Buffer>;
    static constexpr UINT constantSlots = D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT;
    static constexpr UINT reflectionLights=2;
    struct Entry {
        const void* bottle{};
        Microsoft::WRL::ComPtr<ID3D11Resource> target;
        Microsoft::WRL::ComPtr<ID3D11CommandList> commands;
        std::unique_ptr<TmdImmediateReflection> immediate;
        const void* vertexSetter{};
        const void* pixelSetter{};
        std::array<Buffer, 2 * constantSlots> copies;
        NativeConstantSlice lighting;
        bool shadowMaskBound{};
        bool visible{};
    };

    template<class T, size_t N>
    struct Bindings {
        T* values[N]{};
        ~Bindings(){ for(auto* value:values) if(value)value->Release(); }
        bool Native()const{
            for(auto* value:values)if(value&&!dbl::native_d3d11::OwnsObject(value))return false;
            return true;
        }
    };

    struct ShaderCheck {
        Microsoft::WRL::ComPtr<ID3D11DeviceChild> binding;
        bool native{};
    };

    struct LiveShaderCheck {
        Microsoft::WRL::ComPtr<ID3D11DeviceChild> binding;
        const void* setter{};
        bool sameOwner{};
    };

    static const void* Method(const void* object,std::size_t slot){
        return (*static_cast<const void* const* const*>(object))[slot];
    }

    static HMODULE MethodModule(const void* address){
        HMODULE module{};
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           static_cast<LPCWSTR>(address),&module);
        return module;
    }

    bool CheckLiveShader(ID3D11DeviceChild* shader,const void* setter,LiveShaderCheck& check){
        if(check.binding.Get()!=shader||check.setter!=setter){
            check.binding=shader;
            check.setter=setter;
            const auto owner=MethodModule(Method(shader,0));
            check.sameOwner=owner&&owner==MethodModule(Method(shader,3))&&owner==MethodModule(setter)&&OnDevice(shader);
        }
        return check.sameOwner;
    }

    bool OnDevice(ID3D11DeviceChild* child)const{
        Microsoft::WRL::ComPtr<ID3D11Device> owner;
        Microsoft::WRL::ComPtr<IUnknown> identity;
        child->GetDevice(&owner);
        return deviceIdentity&&owner&&SUCCEEDED(owner.As(&identity))&&identity==deviceIdentity;
    }

    bool CheckShader(ID3D11DeviceChild* shader,ShaderCheck& check){
        if(check.binding.Get()!=shader){
            check.binding=shader;
            check.native=dbl::native_d3d11::OwnsObject(shader)&&OnDevice(shader);
        }
        return check.native;
    }

    bool PrepareContext(ID3D11DeviceContext* immediate){
        if(context.Get()==immediate)return bool(device);
        if(used)return false;
        entries.clear();
        blendSource.Reset();replayBlend.Reset();auxiliaryBlend.Reset();
        reverseDepthSource.Reset();reverseReplayDepth.Reset();fullyLitMask.Reset();
        deferred.Reset();deferred1.Reset();immediate1.Reset();deviceIdentity.Reset();
        vertexCheck={};pixelCheck={};liveVertex={};livePixel={};deferredTried=false;
        context=immediate;
        immediate->GetDevice(device.ReleaseAndGetAddressOf());
        dbl::native_d3d11::QueryExtendedContext(immediate, immediate1.ReleaseAndGetAddressOf());
        if(!device)return false;
        device.As(&deviceIdentity);
        Microsoft::WRL::ComPtr<ID3D11On12Device> on12;
        nativeContext=deviceIdentity&&dbl::native_d3d11::OwnsObject(immediate)&&
            dbl::native_d3d11::OwnsObject(device.Get())&&FAILED(device.As(&on12));
        return true;
    }

    bool PrepareDeferred(){
        // ID3D11DeviceVtbl::CreateDeferredContext on the platform ABI.
        constexpr std::size_t createDeferred=27;
        if(!deferredTried){
            deferredTried=true;
            if(!dbl::native_d3d11::OwnsMethod(device.Get(),createDeferred)||
               FAILED(device->CreateDeferredContext(0,&deferred))||!deferred)return false;
            if(!dbl::native_d3d11::OwnsObject(deferred.Get())||!OnDevice(deferred.Get())){
                deferred.Reset();
                return false;
            }
            deferred.As(&deferred1);
            if(!immediate1||!dbl::native_d3d11::OwnsObject(deferred1.Get()))deferred1.Reset();
        }
        // PSSetShader, VSSetShader and DrawIndexed may be dispatched through a
        // changed vtable when a rendering extension updates its hooks.
        constexpr std::size_t psSetShader=9,vsSetShader=11,drawIndexed=12,executeList=58,finishList=114;
        return dbl::native_d3d11::OwnsMethod(deferred.Get(),psSetShader)&&
            dbl::native_d3d11::OwnsMethod(deferred.Get(),vsSetShader)&&
            dbl::native_d3d11::OwnsMethod(deferred.Get(),drawIndexed)&&
            dbl::native_d3d11::OwnsMethod(deferred.Get(),finishList)&&
            dbl::native_d3d11::OwnsMethod(context.Get(),executeList);
    }

    bool RecordStage(ID3D11DeviceContext* immediate, Entry& entry,bool vertex){
        Bindings<ID3D11Buffer,constantSlots> sources;
        UINT first[constantSlots]{}, counts[constantSlots]{};
        if(immediate1){
            if(vertex) immediate1->VSGetConstantBuffers1(0,constantSlots,sources.values,first,counts);
            else immediate1->PSGetConstantBuffers1(0,constantSlots,sources.values,first,counts);
        }else{
            if(vertex) immediate->VSGetConstantBuffers(0,constantSlots,sources.values);
            else immediate->PSGetConstantBuffers(0,constantSlots,sources.values);
        }
        if(!sources.Native())return false;
        Bindings<ID3D11ShaderResourceView,D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT> resources;
        Bindings<ID3D11SamplerState,D3D11_COMMONSHADER_SAMPLER_SLOT_COUNT> samplers;
        if(vertex){
            immediate->VSGetShaderResources(0,UINT(std::size(resources.values)),resources.values);
            immediate->VSGetSamplers(0,UINT(std::size(samplers.values)),samplers.values);
        }else{
            immediate->PSGetShaderResources(0,UINT(std::size(resources.values)),resources.values);
            immediate->PSGetSamplers(0,UINT(std::size(samplers.values)),samplers.values);
        }
        if(!resources.Native()||!samplers.Native())return false;
        ID3D11Buffer* buffers[constantSlots]{};
        for(UINT slot=0;slot<constantSlots;++slot){
            auto* source=sources.values[slot];
            if(!source)continue;
            D3D11_BUFFER_DESC desc{}, copyDesc{};
            source->GetDesc(&desc);
            auto& copy=entry.copies[(vertex?0:constantSlots)+slot];
            if(copy)copy->GetDesc(&copyDesc);
            if(copyDesc.ByteWidth!=desc.ByteWidth){
                desc.Usage=D3D11_USAGE_DEFAULT;
                desc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
                desc.CPUAccessFlags=desc.MiscFlags=desc.StructureByteStride=0;
                if(FAILED(device->CreateBuffer(&desc,nullptr,copy.ReleaseAndGetAddressOf())))return false;
            }
            immediate->CopyResource(copy.Get(),source);
            buffers[slot]=copy.Get();
        }
        if(vertex){
            if(deferred1)deferred1->VSSetConstantBuffers1(0,constantSlots,buffers,first,counts);
            else deferred->VSSetConstantBuffers(0,constantSlots,buffers);
            deferred->VSSetShaderResources(0,UINT(std::size(resources.values)),resources.values);
            deferred->VSSetSamplers(0,UINT(std::size(samplers.values)),samplers.values);
        }else{
            entry.lighting={entry.copies[constantSlots+reflectionLights],first[reflectionLights],
                            immediate1?counts[reflectionLights]:D3D11_REQ_CONSTANT_BUFFER_ELEMENT_COUNT};
            if(!sources.values[reflectionLights])entry.lighting={};
            if(deferred1)deferred1->PSSetConstantBuffers1(0,constantSlots,buffers,first,counts);
            else deferred->PSSetConstantBuffers(0,constantSlots,buffers);
            deferred->PSSetShaderResources(0,UINT(std::size(resources.values)),resources.values);
            deferred->PSSetSamplers(0,UINT(std::size(samplers.values)),samplers.values);
        }
        return true;
    }

public:
    enum class CaptureResult { NativeDraw, NativeDrawWithLighting, Recorded };

    explicit TmdReflectionReplay(Execute execute=ExecuteNormally):execute(execute){}

    const NativeConstantSlice* Lighting(ID3D11DeviceContext* immediate,const void* bottle,
                                        bool* shadowMaskBound=nullptr) const {
        if(context.Get()!=immediate)return nullptr;
        for(size_t i=0;i<used;++i){
            const auto& entry=entries[i];
            if(entry.bottle==bottle&&entry.lighting.Contains(30)){
                if(shadowMaskBound)*shadowMaskBound=entry.shadowMaskBound;
                return &entry.lighting;
            }
        }
        return nullptr;
    }

    CaptureResult Capture(ID3D11DeviceContext* immediate,const void* bottle,ID3D11Resource* scene,
                 Draw draw,UINT count,UINT start,INT base,ID3D11ShaderResourceView* sceneShadowMask=nullptr,
                 bool visible=true,bool reverseDepth=false){
        using Microsoft::WRL::ComPtr;
        if(!scene||recording||immediate->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return CaptureResult::NativeDraw;
        ComPtr<ID3D11BlendState> blend;
        FLOAT factors[4]{};
        UINT sampleMask{}, stencil{};
        immediate->OMGetBlendState(&blend,factors,&sampleMask);
        if(!blend)return CaptureResult::NativeDraw;
        D3D11_BLEND_DESC blendDesc{};
        blend->GetDesc(&blendDesc);
        const auto& color=blendDesc.RenderTarget[0];
        if(!color.BlendEnable||color.DestBlend!=D3D11_BLEND_ONE||color.BlendOp!=D3D11_BLEND_OP_ADD||
           (color.SrcBlend!=D3D11_BLEND_SRC_ALPHA&&color.SrcBlend!=D3D11_BLEND_ONE)||
           !(color.RenderTargetWriteMask&7))return CaptureResult::NativeDraw;
        ComPtr<ID3D11DepthStencilState> depthState;
        immediate->OMGetDepthStencilState(&depthState,&stencil);
        if(!depthState)return CaptureResult::NativeDraw;
        D3D11_DEPTH_STENCIL_DESC depthDesc{};
        depthState->GetDesc(&depthDesc);
        if(!depthDesc.DepthEnable||depthDesc.DepthWriteMask!=D3D11_DEPTH_WRITE_MASK_ZERO||
           depthDesc.DepthFunc!=D3D11_COMPARISON_LESS_EQUAL||depthDesc.StencilEnable)return CaptureResult::NativeDraw;
        Bindings<ID3D11RenderTargetView,D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT> targets;
        ComPtr<ID3D11DepthStencilView> depth;
        immediate->OMGetRenderTargets(UINT(std::size(targets.values)),targets.values,&depth);
        if(!targets.values[0]||!depth)return CaptureResult::NativeDraw;
        ComPtr<ID3D11Resource> target;
        targets.values[0]->GetResource(&target);
        if(target.Get()!=scene||!PrepareContext(immediate))return CaptureResult::NativeDraw;

        // Skyrim's screen-space mask was resolved against the earlier opaque
        // receivers. A transparent bottle has no matching receiver there.
        // Substitute full light for that mask in the reflection replay only.
        constexpr UINT shadowSlot=14;
        ComPtr<ID3D11ShaderResourceView> boundShadow;
        if(sceneShadowMask)immediate->PSGetShaderResources(shadowSlot,1,&boundShadow);
        const bool needsUnshadowedReflection=sceneShadowMask&&boundShadow.Get()==sceneShadowMask;
        if(used==entries.size())entries.emplace_back();
        auto& entry=entries[used];
        const auto passThrough=[&]{
            // The engine still draws Reflection. Copy only its pixel lighting
            // constants so DBL can light the liquid without a command list.
            entry.commands.Reset();
            entry.immediate.reset();
            NativeConstantSlice source;
            source.Read(immediate,immediate1.Get(),false,reflectionLights);
            entry.lighting={entry.copies[constantSlots+reflectionLights]};
            if(!source.Contains(30)||!OnDevice(source.buffer.Get())||
               !entry.lighting.Copy(immediate,device.Get(),source)){
                entry.lighting={};
                return CaptureResult::NativeDraw;
            }
            entry.copies[constantSlots+reflectionLights]=entry.lighting.buffer;
            entry.bottle=bottle;
            entry.target=target;
            entry.shadowMaskBound=needsUnshadowedReflection;
            ++used;
            return CaptureResult::NativeDrawWithLighting;
        };
        ComPtr<ID3D11VertexShader> vertexShader;
        ComPtr<ID3D11PixelShader> pixelShader;
        ComPtr<ID3D11GeometryShader> geometryShader;
        ComPtr<ID3D11HullShader> hullShader;
        ComPtr<ID3D11DomainShader> domainShader;
        UINT vertexClasses=0,pixelClasses=0;
        immediate->VSGetShader(&vertexShader,nullptr,&vertexClasses);
        immediate->PSGetShader(&pixelShader,nullptr,&pixelClasses);
        immediate->GSGetShader(&geometryShader,nullptr,nullptr);
        immediate->HSGetShader(&hullShader,nullptr,nullptr);
        immediate->DSGetShader(&domainShader,nullptr,nullptr);
        if(!vertexShader||!pixelShader||geometryShader||hullShader||domainShader||vertexClasses||pixelClasses)
            return nativeContext?CaptureResult::NativeDraw:passThrough();
        const bool canDefer=nativeContext&&dbl::native_d3d11::OwnsObject(depthState.Get())&&
            dbl::native_d3d11::OwnsObject(depth.Get())&&targets.Native()&&
            CheckShader(vertexShader.Get(),vertexCheck)&&CheckShader(pixelShader.Get(),pixelCheck)&&PrepareDeferred();
        constexpr std::size_t vsSetShader=11,psSetShader=9;
        const auto* vertexSetter=Method(immediate,vsSetShader);
        const auto* pixelSetter=Method(immediate,psSetShader);
        // The live context can understand a wrapped shader even when the
        // device creates a deferred context in a different wrapper chain.
        if(!canDefer&&(!CheckLiveShader(vertexShader.Get(),vertexSetter,liveVertex)||
                      !CheckLiveShader(pixelShader.Get(),pixelSetter,livePixel)))
            return passThrough();
        if(needsUnshadowedReflection&&!fullyLitMask){
            D3D11_TEXTURE2D_DESC maskDesc{};
            maskDesc.Width=maskDesc.Height=maskDesc.ArraySize=maskDesc.MipLevels=1;
            maskDesc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
            maskDesc.SampleDesc.Count=1;
            maskDesc.Usage=D3D11_USAGE_IMMUTABLE;
            maskDesc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
            const UINT white=0xffffffff;
            D3D11_SUBRESOURCE_DATA pixels{&white,sizeof(white),0};
            ComPtr<ID3D11Texture2D> mask;
            if(FAILED(device->CreateTexture2D(&maskDesc,&pixels,&mask))||
               FAILED(device->CreateShaderResourceView(mask.Get(),nullptr,&fullyLitMask)))return passThrough();
        }
        ComPtr<ID3D11DepthStencilState> replayDepth=depthState;
        if(reverseDepth){
            if(reverseDepthSource!=depthState){
                SetNearDepthComparison(depthDesc,true);
                ComPtr<ID3D11DepthStencilState> next;
                if(FAILED(device->CreateDepthStencilState(&depthDesc,&next)))return passThrough();
                reverseDepthSource=depthState;
                reverseReplayDepth=next;
            }
            replayDepth=reverseReplayDepth;
        }

        // Only replay primary RGB. Alpha and auxiliary outputs stay in their
        // original engine order, including when replay uses the live targets.
        if(blendSource!=blend){
            auto auxiliaryDesc=blendDesc;
            if(!auxiliaryDesc.IndependentBlendEnable){
                for(UINT slot=1;slot<std::size(targets.values);++slot)auxiliaryDesc.RenderTarget[slot]=color;
                auxiliaryDesc.IndependentBlendEnable=TRUE;
            }
            auto replayDesc=auxiliaryDesc;
            replayDesc.RenderTarget[0].RenderTargetWriteMask&=7;
            for(UINT slot=1;slot<std::size(replayDesc.RenderTarget);++slot)
                replayDesc.RenderTarget[slot].RenderTargetWriteMask=0;
            auxiliaryDesc.RenderTarget[0].RenderTargetWriteMask&=D3D11_COLOR_WRITE_ENABLE_ALPHA;
            blendSource.Reset();
            if(FAILED(device->CreateBlendState(&replayDesc,replayBlend.ReleaseAndGetAddressOf()))||
               FAILED(device->CreateBlendState(&auxiliaryDesc,auxiliaryBlend.ReleaseAndGetAddressOf())))return passThrough();
            blendSource=blend;
        }

        const auto finishCapture=[&]{
            entry.bottle=bottle;
            entry.target=target;
            entry.shadowMaskBound=needsUnshadowedReflection;
            entry.visible=visible;
            ++used;
            bool originalOutputs=(color.RenderTargetWriteMask&D3D11_COLOR_WRITE_ENABLE_ALPHA)!=0;
            for(UINT slot=1;slot<std::size(targets.values);++slot){
                const auto& targetBlend=blendDesc.RenderTarget[blendDesc.IndependentBlendEnable?slot:0];
                if(targets.values[slot]&&targetBlend.RenderTargetWriteMask)originalOutputs=true;
            }
            if(visible&&originalOutputs){
                immediate->OMSetBlendState(auxiliaryBlend.Get(),factors,sampleMask);
                draw(immediate,count,start,base);
                immediate->OMSetBlendState(blend.Get(),factors,sampleMask);
            }
            return CaptureResult::Recorded;
        };

        if(!canDefer){
            entry.immediate=std::make_unique<TmdImmediateReflection>();
            // The immediate replay path executes OMSetDepthStencilState on the live
            // context (where Bottled Shaders flips conventional state), so keep the
            // normalized depthState rather than the deferred reverse-Z replayDepth.
            if(!entry.immediate->Capture(immediate,immediate1.Get(),device.Get(),targets.values[0],depth.Get(),
                                         depthState.Get(),replayBlend.Get(),
                                         entry.copies.data(),entry.lighting,needsUnshadowedReflection?fullyLitMask.Get():nullptr,
                                         draw,count,start,base))return passThrough();
            entry.vertexSetter=vertexSetter;
            entry.pixelSetter=pixelSetter;
            return finishCapture();
        }

        Bindings<ID3D11Buffer,D3D11_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT> vertices;
        UINT strides[std::size(vertices.values)]{},offsets[std::size(vertices.values)]{};
        immediate->IAGetVertexBuffers(0,UINT(std::size(vertices.values)),vertices.values,strides,offsets);
        Buffer index;
        DXGI_FORMAT format{};
        UINT offset{};
        immediate->IAGetIndexBuffer(&index,&format,&offset);
        ComPtr<ID3D11InputLayout> layout;
        immediate->IAGetInputLayout(&layout);
        ComPtr<ID3D11RasterizerState> raster;
        immediate->RSGetState(&raster);
        if(!vertices.Native()||!dbl::native_d3d11::OwnsObject(index.Get())||!dbl::native_d3d11::OwnsObject(layout.Get())||
           (raster&&!dbl::native_d3d11::OwnsObject(raster.Get())))return passThrough();

        if(!RecordStage(immediate,entry,true)||!RecordStage(immediate,entry,false)){
            DiscardRecording();
            return passThrough();
        }
        if(needsUnshadowedReflection){
            auto* mask=fullyLitMask.Get();
            deferred->PSSetShaderResources(shadowSlot,1,&mask);
        }

        deferred->IASetVertexBuffers(0,UINT(std::size(vertices.values)),vertices.values,strides,offsets);
        deferred->IASetIndexBuffer(index.Get(),format,offset);
        deferred->IASetInputLayout(layout.Get());
        D3D11_PRIMITIVE_TOPOLOGY topology{};
        immediate->IAGetPrimitiveTopology(&topology);
        deferred->IASetPrimitiveTopology(topology);

        deferred->RSSetState(raster.Get());
        D3D11_VIEWPORT viewports[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE]{};
        D3D11_RECT scissors[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE]{};
        UINT viewportCount=UINT(std::size(viewports)),scissorCount=UINT(std::size(scissors));
        immediate->RSGetViewports(&viewportCount,viewports);
        immediate->RSGetScissorRects(&scissorCount,scissors);
        deferred->RSSetViewports(viewportCount,viewports);
        deferred->RSSetScissorRects(scissorCount,scissors);

        deferred->OMSetRenderTargets(1,targets.values,depth.Get());
        deferred->OMSetDepthStencilState(replayDepth.Get(),stencil);
        deferred->OMSetBlendState(replayBlend.Get(),factors,sampleMask);
        deferred->VSSetShader(vertexShader.Get(),nullptr,0);
        deferred->PSSetShader(pixelShader.Get(),nullptr,0);
        recording=true;
        deferred->DrawIndexed(count,start,base);
        recording=false;
        if(FAILED(deferred->FinishCommandList(FALSE,entry.commands.ReleaseAndGetAddressOf())))return passThrough();

        return finishCapture();
    }

    bool DrawPending(ID3D11DeviceContext* immediate,ID3D11Resource* target,const void* bottle,bool visible=true){
        if(context.Get()!=immediate||!target)return false;
        bool drawn=false;
        for(size_t i=0;i<used;++i){
            auto& entry=entries[i];
            if(entry.target.Get()!=target||(bottle&&entry.bottle!=bottle))continue;
            if(visible&&entry.visible){
                if(entry.commands){
                    execute(immediate,entry.commands.Get());
                    drawn=true;
                }else if(entry.immediate&&Method(immediate,11)==entry.vertexSetter&&Method(immediate,9)==entry.pixelSetter){
                    recording=true;
                    drawn=entry.immediate->Replay(immediate,immediate1.Get())||drawn;
                    recording=false;
                }
            }
            entry.commands.Reset();
            entry.immediate.reset();
            entry.lighting={};
            entry.target.Reset();
        }
        return drawn;
    }

    void Reset(){
        for(size_t i=0;i<used;++i){
            entries[i].commands.Reset();
            entries[i].immediate.reset();
            entries[i].target.Reset();
            entries[i].lighting={};
        }
        used=0;
    }

    bool IsRecording()const{return recording;}

private:
    static void ExecuteNormally(ID3D11DeviceContext* context,ID3D11CommandList* commands){
        context->ExecuteCommandList(commands,TRUE);
    }
    Execute execute;

    void DiscardRecording(){
        Microsoft::WRL::ComPtr<ID3D11CommandList> discarded;
        deferred->FinishCommandList(FALSE,&discarded);
    }

    std::vector<Entry> entries;
    size_t used{};
    bool recording{};
    bool nativeContext{},deferredTried{};
    ShaderCheck vertexCheck,pixelCheck;
    LiveShaderCheck liveVertex,livePixel;
    Microsoft::WRL::ComPtr<ID3D11Device> device;
    Microsoft::WRL::ComPtr<IUnknown> deviceIdentity;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context,deferred;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext1> immediate1,deferred1;
    Microsoft::WRL::ComPtr<ID3D11BlendState> blendSource,replayBlend,auxiliaryBlend;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> reverseDepthSource,reverseReplayDepth;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> fullyLitMask;
};
