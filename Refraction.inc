// Snapshot the current color/depth before each bottle; never sample a bound output.
struct SceneSnapshot {
    static bool reverseDepth(ID3D11DepthStencilState* state){
        if(!state)return false;
        D3D11_DEPTH_STENCIL_DESC desc{};state->GetDesc(&desc);
        return desc.DepthEnable&&(desc.DepthFunc==D3D11_COMPARISON_GREATER||desc.DepthFunc==D3D11_COMPARISON_GREATER_EQUAL);
    }
    static bool reverseDepth(ID3D11DeviceContext* ctx){
        ComPtr<ID3D11DepthStencilState> state;ctx->OMGetDepthStencilState(&state,nullptr);
        return reverseDepth(state.Get());
    }
    uint64_t sharedFrame=~0ull;
    uint64_t captures=0;
    ComPtr<ID3D11RenderTargetView> sharedTarget;
    ComPtr<ID3D11DepthStencilView> sharedDepth;
    D3D11_VIEWPORT sharedViewport{};
    V4 sharedInfo{},sharedArea{};
    bool captureShared(ID3D11DeviceContext* ctx,uint64_t frame,V4& info,V4& area,bool refresh=false,const RefractionCamera* camera=nullptr){
        ComPtr<ID3D11RenderTargetView> rt;ComPtr<ID3D11DepthStencilView> ds;
        ctx->OMGetRenderTargets(1,&rt,&ds);
        UINT count=1;D3D11_VIEWPORT vp{};ctx->RSGetViewports(&count,&vp);
        if(!refresh&&count==1&&bool(camera)==(sharedInfo.x>=3)&&blur.reverse==reverseDepth(ctx)&&sharedFrame==frame&&rt==sharedTarget&&ds==sharedDepth&&memcmp(&vp,&sharedViewport,sizeof(vp))==0){
            // A later bottle may be the first one requesting downsampled color.
            // SharedBlur independently gates actual mip work to once per source/frame.
            ComPtr<ID3D11Resource> resource;rt->GetResource(&resource);ComPtr<ID3D11Texture2D> texture;
            if(SUCCEEDED(resource.As(&texture)))blur.build(ctx,colorView.Get(),sampledDepth(),texture.Get(),width,height,sharedArea,camera);
            info=sharedInfo;area=sharedArea;return true;
        }
        sharedFrame=~0ull;
        // The render target identity stays the same when later effects update its pixels.
        if(refresh)blur.invalidate();
        if(!capture(ctx,info,area,false,false,camera))return false;
        sharedFrame=frame;sharedTarget=rt;sharedDepth=ds;sharedViewport=vp;sharedInfo=info;sharedArea=area;return true;
    }
    SharedBlur blur;
    ComPtr<ID3D11Texture2D> color,depth;
    ComPtr<ID3D11ShaderResourceView> colorView,depthView;
    ComPtr<ID3D11SamplerState> sampler;
    std::string status;
    ComPtr<ID3D11Texture2D> nativeDepth;ComPtr<ID3D11ShaderResourceView> nativeDepthView;
    // A caustic receiver may retain the exact depth image captured on its draw.
    // Rotate the writer only if another capture occurs before the end of the frame.
    bool depthLoaned=false;
    ComPtr<ID3D11Texture2D> spareDepth;
    ComPtr<ID3D11ShaderResourceView> spareDepthView;
    ID3D11ShaderResourceView* LendDepth(){
        if(usingNativeDepth||!depthView)return nullptr;
        depthLoaned=true;
        return depthView.Get();
    }
    bool usingNativeDepth=false;
    UINT width{},height{};DXGI_FORMAT colorFormat{},depthFormat{};
    bool capture(ID3D11DeviceContext* ctx,V4& info,V4& viewport,bool immutableDepth=false,bool skipBlur=false,
                 const RefractionCamera* camera=nullptr,std::optional<bool> reverseTarget=std::nullopt,bool scaledForward=false) {
        info={};ComPtr<ID3D11RenderTargetView> rt;ComPtr<ID3D11DepthStencilView> ds;
        ctx->OMGetRenderTargets(1,&rt,&ds);if(!rt||!ds){status="missing color or depth target";return false;}
        D3D11_RENDER_TARGET_VIEW_DESC rv{};rt->GetDesc(&rv);
        D3D11_DEPTH_STENCIL_VIEW_DESC dv{};ds->GetDesc(&dv);
        if(rv.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2D||rv.Texture2D.MipSlice||dv.ViewDimension!=D3D11_DSV_DIMENSION_TEXTURE2D||dv.Texture2D.MipSlice){status=std::format("view color format={} dimension={} mip={}; depth format={} dimension={} mip={}",int(rv.Format),int(rv.ViewDimension),rv.Texture2D.MipSlice,int(dv.Format),int(dv.ViewDimension),dv.Texture2D.MipSlice);return false;}
        DXGI_FORMAT df=DXGI_FORMAT_UNKNOWN,sf=DXGI_FORMAT_UNKNOWN;
        if(dv.Format==DXGI_FORMAT_D24_UNORM_S8_UINT){df=DXGI_FORMAT_R24G8_TYPELESS;sf=DXGI_FORMAT_R24_UNORM_X8_TYPELESS;}
        if(dv.Format==DXGI_FORMAT_D32_FLOAT){df=DXGI_FORMAT_R32_TYPELESS;sf=DXGI_FORMAT_R32_FLOAT;}
        if(dv.Format==DXGI_FORMAT_D32_FLOAT_S8X24_UINT){df=DXGI_FORMAT_R32G8X24_TYPELESS;sf=DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;}
        if(df==DXGI_FORMAT_UNKNOWN){status=std::format("Unsupported depth format {}",int(dv.Format));return false;}
        ComPtr<ID3D11Resource> cr,dr;rt->GetResource(&cr);ds->GetResource(&dr);
        ComPtr<ID3D11Texture2D> ct,dt;if(FAILED(cr.As(&ct))||FAILED(dr.As(&dt)))return false;
        D3D11_TEXTURE2D_DESC cd{},dd{};ct->GetDesc(&cd);dt->GetDesc(&dd);
        const bool depthSampleable=(dd.BindFlags&D3D11_BIND_SHADER_RESOURCE)!=0;
        if(cd.SampleDesc.Count!=1||dd.SampleDesc.Count!=1||cd.ArraySize!=1||dd.ArraySize!=1||cd.MipLevels!=1||dd.MipLevels!=1||cd.Width!=dd.Width||cd.Height!=dd.Height){status=std::format("textures color={}x{} format={} samples={} array={} mips={}; depth={}x{} format={} samples={} array={} mips={}",cd.Width,cd.Height,int(cd.Format),cd.SampleDesc.Count,cd.ArraySize,cd.MipLevels,dd.Width,dd.Height,int(dd.Format),dd.SampleDesc.Count,dd.ArraySize,dd.MipLevels);return false;}
        UINT count=1;D3D11_VIEWPORT vp{};ctx->RSGetViewports(&count,&vp);
        // Skyrim uses MaxDepth=0.999998. SV_Position.z and sampled scene depth
        // already share the viewport mapping. Accept a render-sized viewport
        // inside a display-sized backing texture.
        if(count!=1||!ViewportFitsTexture(vp,cd.Width,cd.Height)){status=std::format("viewport count={} x={} y={} width={} height={} depth=[{},{}]",count,vp.TopLeftX,vp.TopLeftY,vp.Width,vp.Height,vp.MinDepth,vp.MaxDepth);return false;}
        ComPtr<ID3D11Device> device;ctx->GetDevice(&device);
        if(width!=cd.Width||height!=cd.Height||colorFormat!=rv.Format||depthFormat!=df){
            color.Reset();colorView.Reset();depth.Reset();depthView.Reset();
            spareDepth.Reset();spareDepthView.Reset();depthLoaned=false;
            width=cd.Width;height=cd.Height;colorFormat=rv.Format;depthFormat=df;
        }
        if(!color||!colorView){
            cd.Format=rv.Format;cd.Usage=D3D11_USAGE_DEFAULT;cd.BindFlags=D3D11_BIND_SHADER_RESOURCE;cd.CPUAccessFlags=cd.MiscFlags=0;
            check(device->CreateTexture2D(&cd,nullptr,color.ReleaseAndGetAddressOf()));
            check(device->CreateShaderResourceView(color.Get(),nullptr,colorView.ReleaseAndGetAddressOf()));
        }
        if(depthLoaned){
            depth.Swap(spareDepth);depthView.Swap(spareDepthView);depthLoaned=false;
        }
        if(!depth||!depthView){
            dd.Format=df;dd.Usage=D3D11_USAGE_DEFAULT;dd.BindFlags=D3D11_BIND_SHADER_RESOURCE;dd.CPUAccessFlags=dd.MiscFlags=0;
            check(device->CreateTexture2D(&dd,nullptr,depth.ReleaseAndGetAddressOf()));
            D3D11_SHADER_RESOURCE_VIEW_DESC sd{};sd.Format=sf;sd.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;sd.Texture2D.MipLevels=1;
            check(device->CreateShaderResourceView(depth.Get(),&sd,depthView.ReleaseAndGetAddressOf()));
        }
        if(!sampler){D3D11_SAMPLER_DESC d{};d.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;d.AddressU=d.AddressV=d.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;d.MaxLOD=D3D11_FLOAT32_MAX;check(device->CreateSamplerState(&d,&sampler));}
        // Only the forward HDR resolve may borrow completed scene depth: its draws
        // write a separate nearest-depth target, never this resource.
        usingNativeDepth=false;
        if(immutableDepth&&depthSampleable){
            if(nativeDepth!=dt){nativeDepth=dt;nativeDepthView.Reset();
                D3D11_SHADER_RESOURCE_VIEW_DESC sd{};sd.Format=sf;sd.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;sd.Texture2D.MipLevels=1;
                device->CreateShaderResourceView(dt.Get(),&sd,&nativeDepthView);
            }
            usingNativeDepth=bool(nativeDepthView);
        }
        viewport=ViewportArea(vp);
        // The verified pre-upscale forward shader clamps every scene-color tap
        // to this viewport. Other consumers retain their full scene capture.
        const auto texels=SceneViewportBuffer::texels(viewport);
        const bool copyViewport=scaledForward&&!camera&&cd.Format==rv.Format&&
            (rv.Format==DXGI_FORMAT_R11G11B10_FLOAT||rv.Format==DXGI_FORMAT_R16G16B16A16_FLOAT)&&
            texels[0]>=0&&texels[1]>=0&&texels[2]>=texels[0]&&texels[3]>=texels[1]&&
            unsigned(texels[2])<width&&unsigned(texels[3])<height&&
            4ull*(texels[2]-texels[0]+1)*(texels[3]-texels[1]+1)<=3ull*width*height;
        {dblui::GPUCost timing(ctx,dblui::GPUStage::Prepare);
        if(copyViewport){
            const D3D11_BOX region{UINT(texels[0]),UINT(texels[1]),0,UINT(texels[2]+1),UINT(texels[3]+1),1};
            ctx->CopySubresourceRegion(color.Get(),0,region.left,region.top,0,ct.Get(),0,&region);
            static bool reported=false;
            if(!reported){reported=true;SKSE::log::info("[DBL-refraction-viewport] Copied color {}x{} in {}x{}",
                region.right-region.left,region.bottom-region.top,width,height);}
        }else ctx->CopyResource(color.Get(),ct.Get());
        ++captures;
        if(!usingNativeDepth)ctx->CopyResource(depth.Get(),dt.Get());}
        // A replay knows the depth order at capture. The live state at the
        // post-processing stage may belong to a fullscreen or volumetric pass.
        blur.reverse=reverseTarget?*reverseTarget:reverseDepth(ctx);
        if(!skipBlur)blur.build(ctx,colorView.Get(),sampledDepth(),ct.Get(),width,height,viewport,camera,copyViewport);
        status="active";info={(blur.reverse?2.f:1.f)+(camera?2.f:0.f),float(width),float(height),4};return true;
    }
    ID3D11ShaderResourceView* sampledDepth()const{return usingNativeDepth?nativeDepthView.Get():depthView.Get();}
} sceneSnapshot;
SceneSnapshot nativeGlassSnapshot;

// The menu preview is cleared before the bottle draw. Take the finished game
// image when Inventory3DManager starts drawing, before it can contain the model.
struct InventoryScene {
    ComPtr<ID3D11Texture2D> color;
    ComPtr<ID3D11ShaderResourceView> view;
    ComPtr<ID3D11SamplerState> sampler;
    D3D11_TEXTURE2D_DESC description{};
    UINT mipLevels=1;
    uint64_t capturedFrame=~0ull;

    static bool MatchingEncoding(DXGI_FORMAT a,DXGI_FORMAT b){
        return a==b||
               (a==DXGI_FORMAT_B8G8R8A8_UNORM&&b==DXGI_FORMAT_R8G8B8A8_UNORM)||
               (a==DXGI_FORMAT_R8G8B8A8_UNORM&&b==DXGI_FORMAT_B8G8R8A8_UNORM)||
               (a==DXGI_FORMAT_B8G8R8A8_UNORM_SRGB&&b==DXGI_FORMAT_R8G8B8A8_UNORM_SRGB)||
               (a==DXGI_FORMAT_R8G8B8A8_UNORM_SRGB&&b==DXGI_FORMAT_B8G8R8A8_UNORM_SRGB);
    }

    void Capture(ID3D11DeviceContext* ctx,ID3D11RenderTargetView* framebuffer,ID3D11Resource* framebufferResource,
                 uint64_t currentFrame,ID3D11RenderTargetView* preview=nullptr){
        if(!framebuffer||!framebufferResource||(!preview&&capturedFrame==currentFrame))return;
        ComPtr<ID3D11Resource> source;
        framebuffer->GetResource(&source);
        // HDR compositors can redirect only the framebuffer's RTV to their cleared UI layer.
        if(source.Get()!=framebufferResource)return;
        D3D11_RENDER_TARGET_VIEW_DESC sourceView{};
        framebuffer->GetDesc(&sourceView);
        if(sourceView.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2D||sourceView.Texture2D.MipSlice)return;

        ComPtr<ID3D11RenderTargetView> bound;
        ctx->OMGetRenderTargets(1,&bound,nullptr);
        if(!bound)return;
        ComPtr<ID3D11Resource> output;
        bound->GetResource(&output);
        if(preview?(bound.Get()!=preview||source==output):source!=output)return;

        D3D11_RENDER_TARGET_VIEW_DESC outputView{};
        bound->GetDesc(&outputView);
        if(outputView.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2D||outputView.Texture2D.MipSlice||
           !MatchingEncoding(sourceView.Format,outputView.Format))return;
        ComPtr<ID3D11Texture2D> texture;
        if(FAILED(source.As(&texture)))return;
        D3D11_TEXTURE2D_DESC desc{};
        texture->GetDesc(&desc);
        if(desc.SampleDesc.Count!=1||desc.ArraySize!=1||desc.MipLevels!=1)return;
        desc.Format=sourceView.Format;
        if(!view||description.Width!=desc.Width||description.Height!=desc.Height||description.Format!=desc.Format){
            ComPtr<ID3D11Device> device;
            ctx->GetDevice(&device);
            desc.Usage=D3D11_USAGE_DEFAULT;
            desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
            desc.MiscFlags=desc.CPUAccessFlags=0;
            UINT support{};
            if(SUCCEEDED(device->CheckFormatSupport(desc.Format,&support))&&(support&D3D11_FORMAT_SUPPORT_MIP_AUTOGEN)){
                desc.MipLevels=0;
                desc.BindFlags|=D3D11_BIND_RENDER_TARGET;
                desc.MiscFlags=D3D11_RESOURCE_MISC_GENERATE_MIPS;
            }
            ComPtr<ID3D11Texture2D> copy;
            ComPtr<ID3D11ShaderResourceView> input;
            check(device->CreateTexture2D(&desc,nullptr,&copy));
            check(device->CreateShaderResourceView(copy.Get(),nullptr,&input));
            if(!sampler){
                D3D11_SAMPLER_DESC filter{};
                filter.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
                filter.AddressU=filter.AddressV=filter.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
                filter.MaxLOD=D3D11_FLOAT32_MAX;
                check(device->CreateSamplerState(&filter,&sampler));
            }
            color=std::move(copy);
            view=std::move(input);
            description=desc;
            D3D11_TEXTURE2D_DESC allocated{};
            color->GetDesc(&allocated);
            mipLevels=allocated.MipLevels;
        }
        ctx->CopySubresourceRegion(color.Get(),0,0,0,0,texture.Get(),0,nullptr);
        if(mipLevels>1)ctx->GenerateMips(view.Get());
        capturedFrame=currentFrame;
    }

    bool Bindable(ID3D11DeviceContext* ctx, ID3D11RenderTargetView* target, uint64_t currentFrame, V4& refraction, V4& area)const{
        if(capturedFrame!=currentFrame||!target||!view)return false;
        D3D11_RENDER_TARGET_VIEW_DESC output{};
        target->GetDesc(&output);
        // A different color format can mean the preview and the backbuffer
        // are on opposite sides of the framework's display transform.
        if(!MatchingEncoding(description.Format,output.Format)||output.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2D||output.Texture2D.MipSlice)return false;
        ComPtr<ID3D11Resource> resource;
        ComPtr<ID3D11Texture2D> texture;
        target->GetResource(&resource);
        if(FAILED(resource.As(&texture)))return false;
        D3D11_TEXTURE2D_DESC dest{};
        texture->GetDesc(&dest);
        if(dest.Width!=description.Width||dest.Height!=description.Height||dest.SampleDesc.Count!=1)return false;
        UINT count=1;
        D3D11_VIEWPORT viewport{};
        ctx->RSGetViewports(&count,&viewport);
        if(count!=1||!ViewportFitsTexture(viewport,dest.Width,dest.Height))return false;
        area=ViewportArea(viewport);
        refraction={5.f,float(dest.Width),float(dest.Height),3.f};
        return true;
    }
} inventoryScene;
