// Engine state changed by the producer/compositor is restored on every exit.
struct OpticalState {
    ID3D11DeviceContext* c;
    OMTargetsGuard om;
    ID3D11ShaderResourceView* resources[16]{};ComPtr<ID3D11SamplerState> sampler;
    ComPtr<ID3D11VertexShader> vertex;ComPtr<ID3D11PixelShader> pixel;ComPtr<ID3D11GeometryShader> geometry;
    ComPtr<ID3D11HullShader> hull;ComPtr<ID3D11DomainShader> domain;
    ID3D11ClassInstance* vertexClasses[D3D11_SHADER_MAX_INTERFACES]{},*pixelClasses[D3D11_SHADER_MAX_INTERFACES]{},*geometryClasses[D3D11_SHADER_MAX_INTERFACES]{};
    ID3D11ClassInstance* hullClasses[D3D11_SHADER_MAX_INTERFACES]{},*domainClasses[D3D11_SHADER_MAX_INTERFACES]{};
    UINT vertexCount=D3D11_SHADER_MAX_INTERFACES,pixelCount=D3D11_SHADER_MAX_INTERFACES,geometryCount=D3D11_SHADER_MAX_INTERFACES;
    UINT hullCount=D3D11_SHADER_MAX_INTERFACES,domainCount=D3D11_SHADER_MAX_INTERFACES;
    bool queryClasses=true;
    ComPtr<ID3D11Predicate> predicate;BOOL predicateValue=FALSE;
    ComPtr<ID3D11InputLayout> input;D3D11_PRIMITIVE_TOPOLOGY topology=D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    ComPtr<ID3D11BlendState> blendState;ComPtr<ID3D11DepthStencilState> depthState;ComPtr<ID3D11RasterizerState> rasterState;
    FLOAT factors[4]{};UINT mask{},stencil{},viewportCount=16,scissorCount=16;
    D3D11_VIEWPORT viewports[16]{};D3D11_RECT scissors[16]{};
    explicit OpticalState(ID3D11DeviceContext* ctx):c(ctx),om(ctx),queryClasses(!dbl::native_d3d11::IsWrappedImmediateContext(ctx)){
        c->PSGetShaderResources(0,16,resources);c->PSGetSamplers(0,1,&sampler);
        auto sanitize=[](ID3D11ClassInstance* const* arr,UINT& n){
            if(n>D3D11_SHADER_MAX_INTERFACES||(n&&!arr[0]))n=0;
        };
        if(queryClasses){
            c->VSGetShader(&vertex,vertexClasses,&vertexCount);c->PSGetShader(&pixel,pixelClasses,&pixelCount);c->GSGetShader(&geometry,geometryClasses,&geometryCount);
            c->HSGetShader(&hull,hullClasses,&hullCount);c->DSGetShader(&domain,domainClasses,&domainCount);
            sanitize(vertexClasses,vertexCount);sanitize(pixelClasses,pixelCount);sanitize(geometryClasses,geometryCount);
            sanitize(hullClasses,hullCount);sanitize(domainClasses,domainCount);
        }else{
            vertexCount=pixelCount=geometryCount=hullCount=domainCount=0;
            c->VSGetShader(&vertex,nullptr,nullptr);c->PSGetShader(&pixel,nullptr,nullptr);c->GSGetShader(&geometry,nullptr,nullptr);
            c->HSGetShader(&hull,nullptr,nullptr);c->DSGetShader(&domain,nullptr,nullptr);
        }
        c->GetPredication(&predicate,&predicateValue);
        c->IAGetInputLayout(&input);c->IAGetPrimitiveTopology(&topology);
        c->RSGetViewports(&viewportCount,viewports);c->RSGetScissorRects(&scissorCount,scissors);
        c->OMGetBlendState(&blendState,factors,&mask);c->OMGetDepthStencilState(&depthState,&stencil);c->RSGetState(&rasterState);
        if(hull)c->HSSetShader(nullptr,nullptr,0);
        if(domain)c->DSSetShader(nullptr,nullptr,0);
        if(predicate)c->SetPredication(nullptr,FALSE);
    }
    ~OpticalState(){
        ID3D11ShaderResourceView* none[16]{};c->PSSetShaderResources(0,16,none);om.Restore();
        c->PSSetShaderResources(0,16,resources);auto* s=sampler.Get();c->PSSetSamplers(0,1,&s);
        c->VSSetShader(vertex.Get(),vertexCount?vertexClasses:nullptr,vertexCount);
        c->PSSetShader(pixel.Get(),pixelCount?pixelClasses:nullptr,pixelCount);
        c->GSSetShader(geometry.Get(),geometryCount?geometryClasses:nullptr,geometryCount);
        c->HSSetShader(hull.Get(),hullCount?hullClasses:nullptr,hullCount);
        c->DSSetShader(domain.Get(),domainCount?domainClasses:nullptr,domainCount);
        c->SetPredication(predicate.Get(),predicateValue);
        c->IASetInputLayout(input.Get());
        if(topology!=D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED)c->IASetPrimitiveTopology(topology);
        c->RSSetViewports(viewportCount,viewports);c->RSSetScissorRects(scissorCount,scissors);
        c->OMSetBlendState(blendState.Get(),factors,mask);c->OMSetDepthStencilState(depthState.Get(),stencil);c->RSSetState(rasterState.Get());
        for(auto* r:resources)if(r)r->Release();
        for(UINT i=0;i<vertexCount;++i)if(vertexClasses[i])vertexClasses[i]->Release();
        for(UINT i=0;i<pixelCount;++i)if(pixelClasses[i])pixelClasses[i]->Release();
        for(UINT i=0;i<geometryCount;++i)if(geometryClasses[i])geometryClasses[i]->Release();
        for(UINT i=0;i<hullCount;++i)if(hullClasses[i])hullClasses[i]->Release();
        for(UINT i=0;i<domainCount;++i)if(domainClasses[i])domainClasses[i]->Release();
    }
};
// Producer changes only OM targets/blend/depth and PS. Preserve all PS SRVs
// because rebinding targets can implicitly unbind overlapping input resources.
struct OpticalProducerState {
    ID3D11DeviceContext* c;
    OMTargetsGuard om;
    ID3D11ShaderResourceView* resources[16]{};
    ComPtr<ID3D11PixelShader> pixel;ComPtr<ID3D11BlendState> blend;
    ComPtr<ID3D11DepthStencilState> depth;FLOAT factors[4]{};UINT mask{},stencil{};
    explicit OpticalProducerState(ID3D11DeviceContext* ctx):c(ctx),om(ctx){
        c->PSGetShaderResources(0,16,resources);
        c->PSGetShader(&pixel,nullptr,nullptr);c->OMGetBlendState(&blend,factors,&mask);
        c->OMGetDepthStencilState(&depth,&stencil);
    }
    ~OpticalProducerState(){
        om.Restore();c->PSSetShaderResources(0,16,resources);
        c->PSSetShader(pixel.Get(),nullptr,0);c->OMSetBlendState(blend.Get(),factors,mask);
        c->OMSetDepthStencilState(depth.Get(),stencil);
        for(auto* r:resources)if(r)r->Release();
    }
};
#include "ForwardDraw.inc"
struct OpticalBuffers {
    struct Target {ComPtr<ID3D11Texture2D> texture;ComPtr<ID3D11RenderTargetView> rt;ComPtr<ID3D11ShaderResourceView> srv;};
    Target light,transmission,distortion,output;SharedBlur blur;
    ComPtr<ID3D11Texture2D> privateDepth,sourceColor,sourceDepth;
    ComPtr<ID3D11DepthStencilView> nearestDS;
    ComPtr<ID3D11ShaderResourceView> background,finalDepth;
    ComPtr<ID3D11PixelShader> producer,composePS;ComPtr<ID3D11VertexShader> composeVS;
    ComPtr<ID3D11BlendState> opaque;ComPtr<ID3D11DepthStencilState> nearest,reverseNearest,noDepth;
    ComPtr<ID3D11RasterizerState> screenRaster;ComPtr<ID3D11SamplerState> linear;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11RenderTargetView> preparedRT;ComPtr<ID3D11DepthStencilView> preparedDS;
    UINT width{},height{};DXGI_FORMAT format{};uint64_t prepared=~0ull,composed=~0ull;unsigned draws{};bool failed=false,boundaryMissing=false;
    bool preparedReverse=false;
    bool particleReplayFailed=false;
    unsigned particleProbes{},particleBatches{},particleDraws{},particleRequestedDepthBatches{};
    std::string_view particleRejection;
    D3D11_VIEWPORT producerViewport{};
    bool preparedScaled=false;
    SceneViewportBuffer composeBounds;
    unsigned hdrAttempts{},hdrVerified{},hdrBoundMismatch{};
    void initialize(ID3D11Device* device){
        forwardDraws.packing.initialize(device);
        auto code=LoadPrecompiledShader(L"BottleOptical.cso");
        check(device->CreatePixelShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&producer));
        code=LoadPrecompiledShader(L"BottleForward.cso");
        check(device->CreatePixelShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&forwardDraws.shader));
        auto loadOptionalForward=[&](const wchar_t* name,ComPtr<ID3D11PixelShader>& out){
            try{
                auto blob=LoadPrecompiledShader(name);
                check(device->CreatePixelShader(blob->GetBufferPointer(),blob->GetBufferSize(),nullptr,&out));
            }catch(const std::exception&){out=forwardDraws.shader;}
        };
        loadOptionalForward(L"BottleForwardCS.cso",forwardDraws.shaderCS);
        loadOptionalForward(L"BottleForwardOpen.cso",forwardDraws.shaderOpen);
        loadOptionalForward(L"BottleForwardVanilla.cso",forwardDraws.shaderVanilla);
        code=LoadPrecompiledShader(L"ComposeVertex.cso");
        check(device->CreateVertexShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&composeVS));
        code=LoadPrecompiledShader(L"ComposePixel.cso");
        check(device->CreatePixelShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&composePS));
        D3D11_BLEND_DESC bd{};for(auto& t:bd.RenderTarget)t.RenderTargetWriteMask=15;check(device->CreateBlendState(&bd,&opaque));
        D3D11_DEPTH_STENCIL_DESC dd{};dd.DepthEnable=true;dd.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;dd.DepthFunc=D3D11_COMPARISON_LESS_EQUAL;check(device->CreateDepthStencilState(&dd,&nearest));
        dd.DepthFunc=D3D11_COMPARISON_GREATER_EQUAL;check(device->CreateDepthStencilState(&dd,&reverseNearest));
        dd.DepthEnable=false;dd.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ZERO;check(device->CreateDepthStencilState(&dd,&noDepth));
        D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=true;check(device->CreateRasterizerState(&rd,&screenRaster));
        D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;sd.MaxLOD=D3D11_FLOAT32_MAX;check(device->CreateSamplerState(&sd,&linear));
    }
    bool prepare(ID3D11DeviceContext* ctx,ID3D11RenderTargetView* verifiedMain,uint64_t currentFrame,V4& info,V4& viewport,
                 bool reverseTarget=false,bool replayNow=false,bool beforeUpscaling=false,bool allowHdr16=false){
        // The caller verifies MAIN by resource identity. Bindings still have to
        // match that verified view when this draw enters the queue.
        if(!verifiedMain||failed||boundaryMissing!=replayNow||!producer||composed==currentFrame||
           ctx->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return false;
        if(replayNow&&(!reverseTarget||!forwardDraws.optimized))return false;
        if((reverseTarget&&!forwardDraws.enabled)||(prepared==currentFrame&&preparedReverse!=reverseTarget))return false;
        ComPtr<ID3D11RenderTargetView> rt;ComPtr<ID3D11DepthStencilView> ds;
        ctx->OMGetRenderTargets(1,&rt,&ds);if(rt.Get()!=verifiedMain||!ds)return false;
        UINT count=1;
        D3D11_VIEWPORT vp{};
        ctx->RSGetViewports(&count,&vp);
        if(count!=1)return false;
        const auto setViewport=[&]{
            info={reverseTarget?2.f:1.f,float(width),float(height),4};
            viewport=ViewportArea(vp);
        };
        // Views are immutable. Retain references so pointer identity cannot be reused.
        // The queue shares one scene texture pair and one viewport.
        if(prepared==currentFrame&&context.Get()==ctx&&preparedRT==rt&&preparedDS==ds){
            if(std::memcmp(&producerViewport,&vp,sizeof(vp))!=0)return false;
            setViewport();
            return true;
        }
        D3D11_RENDER_TARGET_VIEW_DESC rv{};rt->GetDesc(&rv);
        D3D11_DEPTH_STENCIL_VIEW_DESC dv{};ds->GetDesc(&dv);
        const bool hdrColor=rv.Format==DXGI_FORMAT_R11G11B10_FLOAT||
            ((reverseTarget||beforeUpscaling||allowHdr16)&&rv.Format==DXGI_FORMAT_R16G16B16A16_FLOAT);
        if(!hdrColor||rv.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2D||rv.Texture2D.MipSlice||dv.ViewDimension!=D3D11_DSV_DIMENSION_TEXTURE2D||dv.Texture2D.MipSlice)return false;
        DXGI_FORMAT depthFormat=DXGI_FORMAT_UNKNOWN;
        if(reverseTarget){
            if(dv.Format==DXGI_FORMAT_D32_FLOAT_S8X24_UINT)depthFormat=DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
        }else{
            if(dv.Format==DXGI_FORMAT_D24_UNORM_S8_UINT)depthFormat=DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
            if(dv.Format==DXGI_FORMAT_D32_FLOAT)depthFormat=DXGI_FORMAT_R32_FLOAT;
            if(dv.Format==DXGI_FORMAT_D32_FLOAT_S8X24_UINT)depthFormat=DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
        }
        if(depthFormat==DXGI_FORMAT_UNKNOWN)return false;
        ComPtr<ID3D11Resource> cr,dr;rt->GetResource(&cr);ds->GetResource(&dr);
        ComPtr<ID3D11Texture2D> ct,dt;if(FAILED(cr.As(&ct))||FAILED(dr.As(&dt)))return false;
        D3D11_TEXTURE2D_DESC cd{},dd{};ct->GetDesc(&cd);dt->GetDesc(&dd);
        if(cd.SampleDesc.Count!=1||dd.SampleDesc.Count!=1||cd.ArraySize!=1||dd.ArraySize!=1||cd.MipLevels!=1||dd.MipLevels!=1||cd.Width!=dd.Width||cd.Height!=dd.Height)return false;
        if(vp.TopLeftX!=0||vp.TopLeftY!=0||!ViewportFitsTexture(vp,cd.Width,cd.Height))return false;
        const bool scaled=vp.Width!=cd.Width||vp.Height!=cd.Height;
        if(scaled&&!beforeUpscaling)return false;
        if(prepared==currentFrame&&(context.Get()!=ctx||sourceColor!=ct||sourceDepth!=dt||
                                    std::memcmp(&producerViewport,&vp,sizeof(vp))!=0))return false;
        ComPtr<ID3D11Device> device;ctx->GetDevice(&device);
        if(!forwardDraws.enabled&&(sourceColor!=ct||!background)){background.Reset();check(device->CreateShaderResourceView(ct.Get(),nullptr,&background));}
        if(!forwardDraws.enabled&&(sourceDepth!=dt||!finalDepth)){finalDepth.Reset();D3D11_SHADER_RESOURCE_VIEW_DESC sd{};sd.Format=depthFormat;sd.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;sd.Texture2D.MipLevels=1;check(device->CreateShaderResourceView(dt.Get(),&sd,&finalDepth));}
        if(width!=cd.Width||height!=cd.Height||format!=cd.Format||!nearestDS||(!forwardDraws.enabled&&(!output.rt||!light.rt||!transmission.rt||!distortion.rt))){
            width=cd.Width;height=cd.Height;format=cd.Format;
            auto make=[&](Target& t,DXGI_FORMAT f){t={};D3D11_TEXTURE2D_DESC d{};d.Width=width;d.Height=height;d.MipLevels=d.ArraySize=1;d.Format=f;d.SampleDesc.Count=1;d.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;check(device->CreateTexture2D(&d,nullptr,&t.texture));check(device->CreateRenderTargetView(t.texture.Get(),nullptr,&t.rt));check(device->CreateShaderResourceView(t.texture.Get(),nullptr,&t.srv));};
            if(!forwardDraws.enabled){make(light,DXGI_FORMAT_R16G16B16A16_FLOAT);make(transmission,DXGI_FORMAT_R16G16B16A16_FLOAT);make(distortion,DXGI_FORMAT_R32G32B32A32_FLOAT);make(output,format);}
            else {light={};transmission={};distortion={};output={};background.Reset();finalDepth.Reset();}
            privateDepth.Reset();nearestDS.Reset();D3D11_TEXTURE2D_DESC d{};d.Width=width;d.Height=height;d.MipLevels=d.ArraySize=1;d.Format=DXGI_FORMAT_D32_FLOAT;d.SampleDesc.Count=1;d.BindFlags=D3D11_BIND_DEPTH_STENCIL;check(device->CreateTexture2D(&d,nullptr,&privateDepth));check(device->CreateDepthStencilView(privateDepth.Get(),nullptr,&nearestDS));
        }
        sourceColor=ct;sourceDepth=dt;context=ctx;preparedRT=rt;preparedDS=ds;
        if(prepared!=currentFrame){{dblui::GPUCost timing(ctx,dblui::GPUStage::Prepare);float zero[4]{};if(!forwardDraws.enabled){ctx->ClearRenderTargetView(light.rt.Get(),zero);ctx->ClearRenderTargetView(transmission.rt.Get(),zero);ctx->ClearRenderTargetView(distortion.rt.Get(),zero);}ctx->ClearDepthStencilView(nearestDS.Get(),D3D11_CLEAR_DEPTH,reverseTarget?0.f:1.f,0);}prepared=currentFrame;preparedReverse=reverseTarget;hdrAttempts=hdrVerified=hdrBoundMismatch=0;particleProbes=particleBatches=particleDraws=particleRequestedDepthBatches=0;particleRejection={};draws=0;forwardDraws.clear();producerViewport=vp;}
        preparedScaled=scaled;
        setViewport();
        return true;
    }
    void produce(ID3D11DeviceContext* ctx,DrawFn draw,UINT count,UINT start,INT base,const GPU* bottleData=nullptr,const char* name=nullptr,uintptr_t instance=0){
        if(forwardDraws.enabled){forwardDraws.capture(ctx,count,start,base,bottleData,nullptr,name,instance);++draws;return;}
        OpticalProducerState saved(ctx);
        ID3D11RenderTargetView* targets[]={light.rt.Get(),transmission.rt.Get(),distortion.rt.Get()};
        ctx->OMSetRenderTargets(3,targets,nearestDS.Get());ctx->PSSetShader(producer.Get(),nullptr,0);
        ctx->OMSetBlendState(opaque.Get(),nullptr,~0u);ctx->OMSetDepthStencilState(nearest.Get(),0);
        {dblui::GPUCost timing(ctx,dblui::GPUStage::Draw);dblui::LabelDraw(timing.token,name,instance);draw(ctx,count,start,base);}++draws;
    }
    void replayPreparedForward(ID3D11DepthStencilView* sceneDepth=nullptr,bool allowPartialCopy=true){
        // Each batch snapshots MAIN again. Particles can change it between batches.
        forwardDraws.snapshot.blur.invalidate();
        auto* depthState=preparedReverse?reverseNearest.Get():nearest.Get();
        forwardDraws.draw(context.Get(),oldDraw,preparedRT.Get(),sceneDepth?sceneDepth:preparedDS.Get(),nearestDS.Get(),opaque.Get(),
                         depthState,producerViewport,preparedReverse,preparedScaled,allowPartialCopy);
        forwardDraws.clear();
        draws=0;
    }
    void replayBeforeSoftParticles(ID3D11DeviceContext* ctx,uint64_t currentFrame,bool allowEarlyReplay=true,bool allowPartialCopy=true){
        if(!draws||prepared!=currentFrame||composed==currentFrame||
           failed||boundaryMissing||particleReplayFailed||!forwardDraws.enabled||!forwardDraws.device)return;
        if(ctx!=context.Get()){particleRejection="draw context";return;}
        if(!allowEarlyReplay){
            particleRejection="compatibility mode";
            return;
        }
        // Third-party D3D11 context wrappers (e.g. ENB) track active render passes
        // across DrawIndexed. Replaying into nearestDS mid-transparent-pass disturbs
        // wrapper pass state; resolve cleanly at the post-processing boundary instead.
        if(dbl::native_d3d11::IsWrappedImmediateContext(ctx)){
            particleRejection="wrapped context";
            return;
        }
        auto* renderer=RE::BSGraphics::Renderer::GetRendererData();
        if(!renderer||renderer->renderTargets[RE::RENDER_TARGET::kMAIN].texture!=sourceColor.Get()){
            particleRejection="MAIN resource";
            return;
        }
        const UINT uavSlots=forwardDraws.device->GetFeatureLevel()>=D3D_FEATURE_LEVEL_11_1?
            D3D11_1_UAV_SLOT_COUNT:D3D11_PS_CS_UAV_REGISTER_COUNT;
        ++particleProbes;
        auto pass=FindSoftParticlePass(ctx,preparedRT.Get(),sourceDepth.Get(),producerViewport,preparedReverse,uavSlots);
        if(!pass.depth){
            if(!pass.rejection.empty())particleRejection=pass.rejection;
            return;
        }
        try{
            dblui::CPUCost compositionCPU(dblui::CPUStage::Compose);
            const auto count=draws;
            // Consume this batch only. Later bottle draws can still use the normal post-processing hook.
            replayPreparedForward(pass.depth.Get(),allowPartialCopy);
            ++particleBatches;
            particleDraws+=count;
            if(pass.usedRequestedDepthComparison)++particleRequestedDepthBatches;
            static bool reported=false;
            if(!reported){
                reported=true;
                SKSE::log::info("[DBL-smoke] Replayed {} bottle draws before soft particles in MAIN at {}x{}",
                    count,producerViewport.Width,producerViewport.Height);
            }
        }catch(const std::exception& e){
            particleReplayFailed=true;
            SKSE::log::warn("[DBL-smoke] Early replay failed; retaining post-processing replay: {}",e.what());
        }
    }
    bool compose(uint64_t currentFrame,ID3D11Resource* verifiedScene,bool beforeUpscaling,bool allowPartialCopy=true){
        if(prepared!=currentFrame||!draws||composed==currentFrame||!context)return false;
        // After an upscaler runs, MAIN can have the same texture identity but
        // hold display-resolution pixels and depth. Do not replay scaled draws there.
        if(preparedScaled&&!beforeUpscaling)return false;
        auto* ctx=context.Get();ComPtr<ID3D11RenderTargetView> bound;ctx->OMGetRenderTargets(1,&bound,nullptr);
        ComPtr<ID3D11Resource> resource;if(bound)bound->GetResource(&resource);
        ++hdrAttempts;
        if(verifiedScene)++hdrVerified;
        if(resource.Get()!=sourceColor.Get())++hdrBoundMismatch;
        // HDR's declared scene is authoritative even when OM still contains a
        // previous pass's output. Replay explicitly targets preparedRT and restores
        // OM state. An explicitly different scene must never authorize replay.
        if(verifiedScene ? verifiedScene!=sourceColor.Get() : resource.Get()!=sourceColor.Get())return false;
        if(forwardDraws.enabled){
            replayPreparedForward(nullptr,allowPartialCopy);
            composed=currentFrame;return true;
        }
        const auto area=ViewportArea(producerViewport);
        composeBounds.update(ctx,SceneViewportBuffer::texels(area));
        OpticalState saved(ctx);
        SceneViewportBinding viewportBounds(ctx,composeBounds.buffer.Get(),false);
        blur.build(ctx,background.Get(),finalDepth.Get(),sourceColor.Get(),width,height,area);
        ID3D11ShaderResourceView* none[16]{};ctx->PSSetShaderResources(0,16,none);
        auto* target=output.rt.Get();ctx->OMSetRenderTargets(1,&target,nullptr);
        ctx->VSSetShader(composeVS.Get(),nullptr,0);ctx->PSSetShader(composePS.Get(),nullptr,0);ctx->GSSetShader(nullptr,nullptr,0);
        ctx->IASetInputLayout(nullptr);ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->OMSetBlendState(opaque.Get(),nullptr,~0u);ctx->OMSetDepthStencilState(noDepth.Get(),0);ctx->RSSetState(screenRaster.Get());
        D3D11_VIEWPORT vp{0,0,float(width),float(height),0,1};ctx->RSSetViewports(1,&vp);
        ID3D11ShaderResourceView* resources[]={background.Get(),light.srv.Get(),transmission.srv.Get(),distortion.srv.Get(),finalDepth.Get()};ctx->PSSetShaderResources(0,5,resources);auto* blurred=blur.view();ctx->PSSetShaderResources(12,1,&blurred);
        auto* sampler=linear.Get();ctx->PSSetSamplers(0,1,&sampler);{dblui::GPUCost timing(ctx,dblui::GPUStage::Compose);ctx->Draw(3,0);}
        ctx->PSSetShaderResources(0,16,none);ctx->OMSetRenderTargets(0,nullptr,nullptr);
        {dblui::GPUCost timing(ctx,dblui::GPUStage::Compose);ctx->CopyResource(sourceColor.Get(),output.texture.Get());}composed=currentFrame;return true;
    }
    bool finishFrame(uint64_t currentFrame){
        if(prepared==currentFrame&&!draws){forwardDraws.clear();return false;}
        if(prepared!=currentFrame||!draws||composed==currentFrame)return false;
        // No matching boundary means queued draws were never displayed. Do not
        // keep accepting and discarding every subsequent frame (Test96).
        // Use immediate rendering until a verified MAIN HDR boundary returns.
        boundaryMissing=true;reset();return true;
    }
    bool observeHDRBoundary(uint64_t currentFrame,bool verifiedMain){
        if(failed||!boundaryMissing||!verifiedMain)return false;
        boundaryMissing=false;composed=currentFrame;return true;
    }
    void reset(){prepared=composed=~0ull;draws=0;forwardDraws.clear();}
    void releaseExternal(){
        reset();
        sourceColor.Reset();sourceDepth.Reset();preparedRT.Reset();preparedDS.Reset();
        background.Reset();finalDepth.Reset();
        blur.releaseExternal();
        forwardDraws.snapshot.releaseExternal();
    }
    void releaseTargets(){
        releaseExternal();
        light={};transmission={};distortion={};output={};
        privateDepth.Reset();nearestDS.Reset();
        blur.release();
        forwardDraws.snapshot.resetAll();
        width=height=0;format=DXGI_FORMAT_UNKNOWN;
    }
} opticalBuffers;
