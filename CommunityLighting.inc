// Validate live resources against the layout reflected from the winning shader tree.
// Replay reads the frame's light table while each draw keeps its own strict list.
#include "CommunityPointShadows.inc"

struct CSFrameLighting {
    static constexpr UINT strictSlot=3, sharedSlot=5, featuresSlot=6, layoutSlot=11;
    static constexpr UINT lightSlots[]{35,36,37,39,40,41,42,43,44,45};
    static constexpr UINT constantSlots[]{strictSlot,sharedSlot,featuresSlot,layoutSlot};
    struct Bindings {
        NativeConstantSlice strict, constants[2];
        ComPtr<ID3D11ShaderResourceView> views[std::size(lightSlots)];
    };

    std::optional<ShaderCompatibility::ClusteredLighting> layout;
    ComPtr<ID3D11Buffer> parameters;
    CommunityPointShadows engineShadows;
    Bindings snapshot;
    ComPtr<ID3D11Buffer> lightCopies[3];
    ComPtr<ID3D11ShaderResourceView> lightViews[3];
    ReplayLightBuffers watch;
    ComPtr<ID3D11Buffer> borrowed[2];
    ID3D11DeviceContext* borrowContext{};
    bool replaying=false;
    bool reuseOnUpscaling=false;
    static constexpr bool preferReuse=true;
    bool ready=false;

    void initialize(ID3D11Device* device, std::optional<ShaderCompatibility::ClusteredLighting> reflected){
        if(!reflected)return;
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth=sizeof(reflected->parameters);
        desc.Usage=D3D11_USAGE_IMMUTABLE;
        desc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        D3D11_SUBRESOURCE_DATA data{&reflected->parameters,0,0};
        if(SUCCEEDED(device->CreateBuffer(&desc,&data,&parameters)))layout=std::move(reflected);
    }
    void clear(){
        watch.Disarm();
        for(auto& buffer:borrowed)buffer.Reset();
        borrowContext=nullptr;
        replaying=false;
        ready=false;snapshot.strict={};for(auto& view:snapshot.views)view.Reset();
    }
    void releaseExternal(){
        clear();
        engineShadows.depthView.Reset();
        engineShadows.capturedFrame=~0ull;
        for(auto& entry:liveStructCache)entry={};
        liveDepthCache.Reset();liveDepthOk=false;
        liveAtlasCache.Reset();liveAtlasOk=false;
    }
    void readStrict(ID3D11DeviceContext* c,ID3D11DeviceContext1* ranged,NativeConstantSlice& result)const{
        if(!layout)return;
        result.Read(c,ranged,false,layout->strictSlot);
        if(!result.Contains(layout->strictRegisters))result={};
    }
    static bool structured(ID3D11ShaderResourceView* view,UINT expectedStride,ComPtr<ID3D11Buffer>& buffer,
        D3D11_SHADER_RESOURCE_VIEW_DESC& viewDesc){
        if(!view)return false;
        view->GetDesc(&viewDesc);
        if(viewDesc.ViewDimension!=D3D11_SRV_DIMENSION_BUFFER || !viewDesc.Buffer.NumElements)return false;
        ComPtr<ID3D11Resource> resource;
        view->GetResource(&resource);
        if(FAILED(resource.As(&buffer)))return false;
        D3D11_BUFFER_DESC desc{};
        buffer->GetDesc(&desc);
        const UINT elements=desc.ByteWidth/expectedStride;
        return desc.StructureByteStride==expectedStride && (desc.MiscFlags&D3D11_RESOURCE_MISC_BUFFER_STRUCTURED) &&
            viewDesc.Buffer.FirstElement<=elements && viewDesc.Buffer.NumElements<=elements-viewDesc.Buffer.FirstElement;
    }
    unsigned tableIndex()const{return layout->parameters.layout[1]==6 ? 3 : 0;}
    bool read(ID3D11DeviceContext* c,ID3D11DeviceContext1* ranged,Bindings& result,
        ComPtr<ID3D11Buffer> (&buffers)[3],D3D11_SHADER_RESOURCE_VIEW_DESC (&viewDesc)[3])const{
        result.constants[0].Read(c,ranged,false,layout->sharedSlot);
        result.constants[1].Read(c,ranged,false,layout->featureSlot);
        if(!result.constants[0].Contains(layout->sharedRegisters) || !result.constants[1].Contains(layout->featureRegisters))
            return false;
        const unsigned indexes[]{tableIndex(),1,2};
        const UINT strides[]{layout->parameters.layout[1]*16,4,16};
        for(UINT i=0;i<3;++i){
            auto& view=result.views[indexes[i]];
            c->PSGetShaderResources(layout->resourceSlots[i],1,&view);
            if(!structured(view.Get(),strides[i],buffers[i],viewDesc[i]))return false;
        }
        if(layout->shadowStride){
            const bool open=tableIndex()==3;
            auto& projections=result.views[open?5:4];
            auto& depth=result.views[6];
            auto& atlas=result.views[7];
            c->PSGetShaderResources(layout->shadowSlots[0],1,&projections);
            c->PSGetShaderResources(layout->shadowSlots[1],1,&depth);
            if(open)c->PSGetShaderResources(layout->shadowSlots[2],1,&atlas);
            ComPtr<ID3D11Buffer> shadowBuffer;
            D3D11_SHADER_RESOURCE_VIEW_DESC desc{};
            if(!structured(projections.Get(),layout->shadowStride,shadowBuffer,desc))projections.Reset();
            if(depth)depth->GetDesc(&desc);
            if(!depth || desc.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2DARRAY || desc.Texture2DArray.FirstArraySlice!=0)
                depth.Reset();
            if(atlas){
                atlas->GetDesc(&desc);
                if(desc.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D)atlas.Reset();
            }
        }
        if(layout->parameters.layout[2]==2 && (!result.views[4] || !result.views[6])){
            if(engineShadows.capturedFrame==frame&&engineShadows.depthView){
                result.views[8]=engineShadows.projectionsView;
                result.views[9]=engineShadows.depthView;
            }
        }
        return true;
    }
    struct LiveCache {
        ComPtr<ID3D11ShaderResourceView> srv;
        UINT stride{};
        bool ok=false;
    };
    mutable LiveCache liveStructCache[4]{};
    mutable ComPtr<ID3D11ShaderResourceView> liveDepthCache,liveAtlasCache;
    mutable bool liveDepthOk=false,liveAtlasOk=false;
    bool structuredCached(unsigned slotIndex,ID3D11ShaderResourceView* view,UINT stride)const{
        if(!view)return false;
        auto& entry=liveStructCache[slotIndex];
        if(entry.srv.Get()==view&&entry.stride==stride)return entry.ok;
        ComPtr<ID3D11Buffer> buf;
        D3D11_SHADER_RESOURCE_VIEW_DESC desc{};
        const bool ok=structured(view,stride,buf,desc);
        entry.srv=view;entry.stride=stride;entry.ok=ok;
        return ok;
    }
    bool live(ID3D11DeviceContext* c,ID3D11DeviceContext1* ranged,Bindings& result)const{
        readStrict(c,ranged,result.strict);
        if(!result.strict.buffer)return false;
        result.constants[0].Read(c,ranged,false,layout->sharedSlot);
        result.constants[1].Read(c,ranged,false,layout->featureSlot);
        if(!result.constants[0].Contains(layout->sharedRegisters)||!result.constants[1].Contains(layout->featureRegisters))
            return false;
        const unsigned indexes[]{tableIndex(),1,2};
        const UINT strides[]{layout->parameters.layout[1]*16,4,16};
        for(UINT i=0;i<3;++i){
            auto& view=result.views[indexes[i]];
            c->PSGetShaderResources(layout->resourceSlots[i],1,&view);
            if(!structuredCached(i,view.Get(),strides[i]))return false;
        }
        if(layout->shadowStride){
            const bool open=tableIndex()==3;
            auto& projections=result.views[open?5:4];
            auto& depth=result.views[6];
            auto& atlas=result.views[7];
            c->PSGetShaderResources(layout->shadowSlots[0],1,&projections);
            c->PSGetShaderResources(layout->shadowSlots[1],1,&depth);
            if(open)c->PSGetShaderResources(layout->shadowSlots[2],1,&atlas);
            if(!structuredCached(3,projections.Get(),layout->shadowStride))projections.Reset();
            if(depth){
                if(liveDepthCache.Get()!=depth.Get()){
                    D3D11_SHADER_RESOURCE_VIEW_DESC desc{};depth->GetDesc(&desc);
                    liveDepthCache=depth;
                    liveDepthOk=desc.ViewDimension==D3D11_SRV_DIMENSION_TEXTURE2DARRAY&&desc.Texture2DArray.FirstArraySlice==0;
                }
                if(!liveDepthOk)depth.Reset();
            }
            if(atlas){
                if(liveAtlasCache.Get()!=atlas.Get()){
                    D3D11_SHADER_RESOURCE_VIEW_DESC desc{};atlas->GetDesc(&desc);
                    liveAtlasCache=atlas;
                    liveAtlasOk=desc.ViewDimension==D3D11_SRV_DIMENSION_TEXTURE2D;
                }
                if(!liveAtlasOk)atlas.Reset();
            }
        }
        if(layout->parameters.layout[2]==2&&(!result.views[4]||!result.views[6])){
            if(engineShadows.capturedFrame==frame&&engineShadows.depthView){
                result.views[8]=engineShadows.projectionsView;
                result.views[9]=engineShadows.depthView;
            }
        }
        return true;
    }
    bool canShareGlassColor()const{
        return layout&&(GlassSceneColor::layout.slot==layout->sharedSlot||GlassSceneColor::layout.slot==layout->featureSlot);
    }
    static bool WholePrivateBuffer(const D3D11_BUFFER_DESC& desc,const D3D11_SHADER_RESOURCE_VIEW_DESC& view){
        return desc.Usage==D3D11_USAGE_DEFAULT&&!desc.CPUAccessFlags&&
            desc.MiscFlags==D3D11_RESOURCE_MISC_BUFFER_STRUCTURED&&
            desc.BindFlags==(D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS)&&
            view.Buffer.FirstElement==0&&view.Buffer.NumElements==desc.ByteWidth/desc.StructureByteStride;
    }
    void FreezeBorrowed()noexcept{
        auto* c=borrowContext;
        ComPtr<ID3D11Predicate> predicate;BOOL predicateValue=FALSE;
        c->GetPredication(&predicate,&predicateValue);
        if(predicate)c->SetPredication(nullptr,FALSE);
        for(unsigned i=0;i<2;++i){
            c->CopyResource(lightCopies[i+1].Get(),borrowed[i].Get());
            snapshot.views[i+1]=lightViews[i+1];
            borrowed[i].Reset();
        }
        if(predicate)c->SetPredication(predicate.Get(),predicateValue);
        borrowContext=nullptr;
        if(replaying){
            ID3D11ShaderResourceView* views[]{snapshot.views[1].Get(),snapshot.views[2].Get()};
            c->PSSetShaderResources(lightSlots[1],2,views);
        }
    }
    bool capture(ID3D11DeviceContext* c,ID3D11DeviceContext1* ranged,const NativeConstantSlice* glassSource,
                 NativeConstantSlice& glassReplay){
        if(ready)return true;
        if(!layout)return false;
        const bool guarded=reuseOnUpscaling&&watch.Install(c,ranged);
        if(reuseOnUpscaling){
            static bool reported[2]{};
            if(!reported[guarded]){
                reported[guarded]=true;
                SKSE::log::info("[DBL-light-replay] {}",watch.Status());
            }
        }
        auto locked=watch.Acquire(c);
        Bindings source;
        ComPtr<ID3D11Buffer> buffers[3];
        D3D11_SHADER_RESOURCE_VIEW_DESC viewDesc[3]{};
        if(!read(c,ranged,source,buffers,viewDesc))return false;
        ComPtr<ID3D11Device> device;
        c->GetDevice(&device);
        D3D11_BUFFER_DESC descriptions[3]{};
        for(unsigned i=0;i<3;++i)buffers[i]->GetDesc(&descriptions[i]);
        const bool useBorrowed=guarded&&preferReuse&&WholePrivateBuffer(descriptions[1],viewDesc[1])&&
            WholePrivateBuffer(descriptions[2],viewDesc[2]);
        dblui::GPUCost timing(c,dblui::GPUStage::Prepare);
        for(UINT i=0;i<2;++i)
            if(!snapshot.constants[i].Copy(c,device.Get(),source.constants[i]))return false;
        for(UINT i=0;i<3;++i){
            auto& target=lightCopies[i];
            auto& view=lightViews[i];
            D3D11_BUFFER_DESC desc=descriptions[i],prior{};
            D3D11_SHADER_RESOURCE_VIEW_DESC saved{};
            if(target)target->GetDesc(&prior);
            if(view)view->GetDesc(&saved);
            if(!target || prior.ByteWidth!=desc.ByteWidth || prior.StructureByteStride!=desc.StructureByteStride){
                view.Reset();
                target.Reset();
                desc.Usage=D3D11_USAGE_DEFAULT;
                desc.CPUAccessFlags=0;
                desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
                if(FAILED(device->CreateBuffer(&desc,nullptr,&target)))return false;
            }
            if(!useBorrowed||i==0)c->CopyResource(target.Get(),buffers[i].Get());
            if(!view || saved.Buffer.FirstElement!=viewDesc[i].Buffer.FirstElement ||
                saved.Buffer.NumElements!=viewDesc[i].Buffer.NumElements){
                view.Reset();
                if(FAILED(device->CreateShaderResourceView(target.Get(),&viewDesc[i],&view)))return false;
            }
        }
        for(UINT i=4;i<std::size(lightSlots);++i)snapshot.views[i]=std::move(source.views[i]);
        snapshot.views[tableIndex()]=lightViews[0];
        snapshot.views[1]=lightViews[1];
        snapshot.views[2]=lightViews[2];
        if(useBorrowed){
            // The live pixel SRVs cover both entire buffers, so neither buffer
            // can have a writable binding at the start of the read window.
            for(unsigned i=0;i<2;++i){
                borrowed[i]=std::move(buffers[i+1]);
                snapshot.views[i+1]=std::move(source.views[i+1]);
            }
            borrowContext=c;
            watch.Arm(borrowed[0].Get(),borrowed[1].Get(),this,[](void* client)noexcept{
                static_cast<CSFrameLighting*>(client)->FreezeBorrowed();
            });
        }
        // A shared glass view can use this batch's copy only when both snapshots
        // come from the same draw and the verified native constant-buffer range.
        if(glassSource&&canShareGlassColor()&&!glassReplay.buffer){
            const UINT i=GlassSceneColor::layout.slot==layout->sharedSlot?0u:1u;
            const auto& input=source.constants[i];
            const UINT offset=GlassSceneColor::layout.firstRegister;
            if(input.buffer==glassSource->buffer&&input.first+offset==glassSource->first&&
               input.Contains(offset+GlassSceneColor::layout.requiredRegisters))
                glassReplay={snapshot.constants[i].buffer,glassSource->first,glassSource->count};
        }
        return ready=true;
    }
    void bind(ID3D11DeviceContext* c,ID3D11DeviceContext1* ranged,const Bindings& inputs)const{
        if(inputs.strict.buffer)inputs.strict.Bind(c,ranged,false,strictSlot);
        inputs.constants[0].Bind(c,ranged,false,sharedSlot);
        inputs.constants[1].Bind(c,ranged,false,featuresSlot);
        auto* buffer=parameters.Get();
        c->PSSetConstantBuffers(layoutSlot,1,&buffer);
        ID3D11ShaderResourceView* low[]{inputs.views[0].Get(),inputs.views[1].Get(),inputs.views[2].Get()};
        ID3D11ShaderResourceView* high[]{
            inputs.views[3].Get(),inputs.views[4].Get(),inputs.views[5].Get(),inputs.views[6].Get(),
            inputs.views[7].Get(),inputs.views[8].Get(),inputs.views[9].Get()};
        c->PSSetShaderResources(35,3,low);
        c->PSSetShaderResources(39,7,high);
    }
} communityLighting;

struct CSLightingRestore {
    ID3D11DeviceContext* c;
    ComPtr<ID3D11DeviceContext1> extended;
    NativeConstantSlice buffers[std::size(CSFrameLighting::constantSlots)];
    ID3D11ShaderResourceView* low[3]{};
    ID3D11ShaderResourceView* high[7]{};
    bool active;

    CSLightingRestore(ID3D11DeviceContext* context,bool enabled,ID3D11DeviceContext1* known=nullptr)
        :c(context),extended(known),active(enabled){
        if(!active)return;
        if(!extended)c->QueryInterface(IID_PPV_ARGS(&extended));
        for(UINT i=0;i<std::size(buffers);++i)buffers[i].Read(c,extended.Get(),false,CSFrameLighting::constantSlots[i]);
        c->PSGetShaderResources(35,3,low);
        c->PSGetShaderResources(39,7,high);
    }
    ~CSLightingRestore(){
        if(!active)return;
        for(UINT i=0;i<std::size(buffers);++i)buffers[i].Bind(c,extended.Get(),false,CSFrameLighting::constantSlots[i]);
        c->PSSetShaderResources(35,3,low);
        c->PSSetShaderResources(39,7,high);
        for(auto* view:low)if(view)view->Release();
        for(auto* view:high)if(view)view->Release();
    }
};
