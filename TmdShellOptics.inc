
SceneSnapshot shellOpticsSnapshot;

// Replace only the transmitted image. The native material draws its lit color
// over this image using the menu coverage immediately afterwards.
void DrawShellTransmission(ID3D11DeviceContext* ctx,UINT count,UINT start,INT base,float bend,int mip,float normalScale=1.f){
    if(bend<=0&&mip<=0)return;
    auto& snapshot=shellOpticsSnapshot;
    V4 info{},area{};
    ComPtr<ID3D11RenderTargetView> target;
    ctx->OMGetRenderTargets(1,&target,nullptr);
    RefractionCamera refractionCamera;
    if(IsMainSceneTarget(target.Get()))refractionCamera.read(ctx);
    const auto* camera=refractionCamera.camera.buffer?&refractionCamera:nullptr;
    const bool scaled=!camera;
    try{if(!snapshot.capture(ctx,info,area,false,true,camera,std::nullopt,scaled))return;}
    catch(const std::exception& e){static bool logged=false;if(!logged){SKSE::log::warn("Shell refraction unavailable: {}",e.what());logged=true;}return;}
    if(mip>0){
        snapshot.blur.invalidate();
        const bool limitViewport=scaled&&(area.x>0||area.y>0||area.z<float(snapshot.width)||area.w<float(snapshot.height));
        try{snapshot.blur.buildUnsafe(ctx,snapshot.colorView.Get(),snapshot.sampledDepth(),snapshot.color.Get(),snapshot.width,snapshot.height,
                                      area,camera,UINT(mip),limitViewport);}
        catch(const std::exception&){mip=0;}
    }
    float normalMode=0.f;
    if(bend>0&&normalScale>0){
        ComPtr<ID3D11ShaderResourceView> normalSrv;
        ctx->PSGetShaderResources(1,1,&normalSrv);
        if(normalSrv){
            D3D11_SHADER_RESOURCE_VIEW_DESC nd{};normalSrv->GetDesc(&nd);
            if(nd.ViewDimension==D3D11_SRV_DIMENSION_TEXTURE2D){
                ComPtr<ID3D11SamplerState> s0,s1;
                ctx->PSGetSamplers(0,1,&s0);ctx->PSGetSamplers(1,1,&s1);
                normalMode=s1?1.f:(s0?2.f:0.f);
            }
        }
    }
    const TmdShellConstants values{{bend,float(mip),snapshot.blur.reverse?-info.y:info.y,info.z},
                                   {area.x,area.y,area.z,area.w},camera?1.f:0.f,normalMode,std::max(0.f,normalScale),0.f};
    ctx->UpdateSubresource(shellOpticsBuffer.Get(),0,nullptr,&values,0,0);
    struct ShellTransmissionGuard {
        ID3D11DeviceContext* ctx;
        ComPtr<ID3D11VertexShader> oldVS;ComPtr<ID3D11PixelShader> oldPS;
        ComPtr<ID3D11InputLayout> oldLayout;ComPtr<ID3D11SamplerState> oldSampler;
        ComPtr<ID3D11DepthStencilState> oldDepth;UINT stencil{};
        ComPtr<ID3D11BlendState> oldBlend;FLOAT factors[4]{};UINT mask{};
        ID3D11ShaderResourceView* resources[3]{};
        OMTargetsGuard om;
        explicit ShellTransmissionGuard(ID3D11DeviceContext* c):ctx(c),om(c){
            ctx->VSGetShader(&oldVS,nullptr,nullptr);ctx->PSGetShader(&oldPS,nullptr,nullptr);
            ctx->IAGetInputLayout(&oldLayout);ctx->PSGetSamplers(15,1,&oldSampler);
            ctx->OMGetDepthStencilState(&oldDepth,&stencil);ctx->OMGetBlendState(&oldBlend,factors,&mask);
            ctx->PSGetShaderResources(13,3,resources);
        }
        ~ShellTransmissionGuard(){
            ID3D11ShaderResourceView* clear[3]{};
            ctx->PSSetShaderResources(13,3,clear);
            om.Restore();
            ctx->PSSetShaderResources(13,3,resources);for(auto* resource:resources)if(resource)resource->Release();
            auto* sampler=oldSampler.Get();ctx->PSSetSamplers(15,1,&sampler);
            ctx->VSSetShader(oldVS.Get(),nullptr,0);ctx->PSSetShader(oldPS.Get(),nullptr,0);ctx->IASetInputLayout(oldLayout.Get());
            ctx->OMSetDepthStencilState(oldDepth.Get(),stencil);ctx->OMSetBlendState(oldBlend.Get(),factors,mask);
        }
    } guard(ctx);
    BottleConstantBinding constants(ctx,nullptr,shellOpticsBuffer.Get());
    RefractionCameraBinding cameraBinding(ctx,camera,false);
    ctx->OMSetRenderTargets(1,guard.om.targets,guard.om.depth.Get());
    ID3D11ShaderResourceView* inputs[]={(mip>0)?snapshot.blur.chainView.Get():nullptr,snapshot.sampledDepth(),snapshot.colorView.Get()};
    auto* sampler=snapshot.sampler.Get();ctx->PSSetShaderResources(13,3,inputs);ctx->PSSetSamplers(15,1,&sampler);
    ctx->IASetInputLayout(layout.Get());ctx->VSSetShader(vs.Get(),nullptr,0);ctx->PSSetShader(shellOpticsPS.Get(),nullptr,0);
    ctx->OMSetDepthStencilState(depth.Get(),0);ctx->OMSetBlendState(nullptr,nullptr,guard.mask);
    {
        dblui::GPUCost timing(ctx,dblui::GPUStage::ShellTransmission);
        oldDraw(ctx,count,start,base);
    }
}
