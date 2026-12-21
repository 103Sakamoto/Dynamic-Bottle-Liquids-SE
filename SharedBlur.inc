// Five shared scene levels from half through one-thirty-second resolution.
// Legacy SharedBlur names retained only to avoid changing resource bindings.
// Alpha carries conservative nearest depth through the complete filter footprint.
uint64_t downsampleRequestedFrame=~0ull;
UINT downsampleRequestedLevels=0;
struct SharedBlur {
 static constexpr UINT levelCount=dblrefraction::mipCount;
 struct Target {ComPtr<ID3D11Texture2D> texture;ComPtr<ID3D11ShaderResourceView> srv;ComPtr<ID3D11UnorderedAccessView> uav;};
 Target targets[levelCount];ComPtr<ID3D11ShaderResourceView> chainView;ComPtr<ID3D11ComputeShader> shaders[5];UINT width{},height{},builtLevels{};
 bool reverse=false,builtReverse=false,builtFromProjection=false,builtLimited=false;
 bool valid=false,failed=false;
 uint64_t builtFrame=~0ull,builds=0;ComPtr<ID3D11Resource> source;
 SceneViewportBuffer viewportBounds;
 dblrefraction::Texels builtBounds{},builtDispatchBounds{};
 struct LimitedDispatch {
    struct Constants {dblrefraction::Texels viewport,output;};
    std::array<ComPtr<ID3D11ComputeShader>,3> shaders;
    std::array<ComPtr<ID3D11Buffer>,levelCount> buffers;
    dblrefraction::MipRegions regions{};
    dblrefraction::Texels bounds{},dispatchBounds{};
    UINT width{},height{};
    bool unavailable=false;

    bool prepare(ID3D11Device* dev,ID3D11DeviceContext* c,UINT w,UINT h,const dblrefraction::Texels& active,const dblrefraction::Texels& dispatchArea,bool reverse){
        if(unavailable)return false;
        constexpr const wchar_t* names[]={L"SharedBlurDownLimited.cso",L"SharedBlurReverseDownLimited.cso",L"SharedBlurReduceLimited.cso"};
        try{
            for(unsigned i:{unsigned(reverse),2u}){
                if(!shaders[i]){
                    ComPtr<ID3DBlob> code;
                    check(D3DReadFileToBlob((root/names[i]).c_str(),&code));
                    check(dev->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&shaders[i]));
                }
            }
            if(width==w&&height==h&&bounds==active&&dispatchBounds==dispatchArea)return true;
            regions=dblrefraction::ReachableMipTexels(w,h,dispatchArea);
            for(UINT i=0;i<levelCount;++i){
                const Constants data{active,regions[i]};
                if(buffers[i])c->UpdateSubresource(buffers[i].Get(),0,nullptr,&data,0,0);
                else{
                    D3D11_BUFFER_DESC desc{};
                    desc.ByteWidth=sizeof(Constants);
                    desc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
                    D3D11_SUBRESOURCE_DATA initial{&data,0,0};
                    check(dev->CreateBuffer(&desc,&initial,&buffers[i]));
                }
            }
            width=w;height=h;bounds=active;dispatchBounds=dispatchArea;
            return true;
        }catch(const std::exception& e){
            unavailable=true;
            SKSE::log::warn("[DBL-refraction-viewport] Using full refraction mip dispatch: {}",e.what());
            return false;
        }
    }
 } limited;
 void invalidate(){builtFrame=~0ull;builtLevels=0;}
 void releaseExternal(){source.Reset();invalidate();valid=false;}
 void release(){releaseExternal();for(auto& t:targets)t={};chainView.Reset();width=height=0;limited.width=limited.height=0;}
 void buildUnsafe(ID3D11DeviceContext* c,ID3D11ShaderResourceView* color,ID3D11ShaderResourceView* depth,ID3D11Resource* identity,UINT w,UINT h,
                  V4 viewport,const RefractionCamera* camera=nullptr,UINT requestedLevels=levelCount,bool limitViewport=false,const dblrefraction::Texels* dispatchOverride=nullptr){
  requestedLevels=std::clamp(requestedLevels,1u,levelCount);
  const UINT qw=std::max(16u,(w+1)/2),qh=std::max(16u,(h+1)/2);
  const auto bounds=SceneViewportBuffer::texels(viewport);
  const auto dispatchArea=dispatchOverride?*dispatchOverride:bounds;
  const bool sameSource=chainView&&reverse==builtReverse&&bool(camera)==builtFromProjection&&builtFrame==frame&&
      source.Get()==identity&&width==qw&&height==qh&&bounds==builtBounds&&dispatchArea==builtDispatchBounds;
  const bool requestLimited=(limitViewport||dispatchOverride!=nullptr)&&!camera&&!limited.unavailable;
  if(sameSource&&requestLimited==builtLimited&&builtLevels>=requestedLevels)return;
  ComPtr<ID3D11Device> dev;c->GetDevice(&dev);
  const bool useLimited=requestLimited&&limited.prepare(dev.Get(),c,w,h,bounds,dispatchArea,reverse);
  const UINT firstLevel=sameSource&&useLimited==builtLimited?builtLevels:0;
  if(firstLevel>=requestedLevels)return;
  const auto firstShader=camera?(reverse?4:3):(reverse?2:0);
  constexpr const wchar_t* names[]={L"SharedBlurDown.cso",L"SharedBlurReduce.cso",L"SharedBlurReverseDown.cso",
      L"SharedBlurCameraDown.cso",L"SharedBlurCameraReverseDown.cso"};
  if(!useLimited)for(int index:{firstShader,1}){
   if(!shaders[index]){ComPtr<ID3DBlob> b;check(D3DReadFileToBlob((root/names[index]).c_str(),&b));check(dev->CreateComputeShader(b->GetBufferPointer(),b->GetBufferSize(),nullptr,&shaders[index]));}
  }
  if(width!=qw||height!=qh||!targets[0].srv){
   for(auto& t:targets)t={};chainView.Reset();
   D3D11_TEXTURE2D_DESC d{};d.Width=qw;d.Height=qh;d.MipLevels=levelCount;d.ArraySize=1;d.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;d.SampleDesc.Count=1;d.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
   check(dev->CreateTexture2D(&d,nullptr,&targets[0].texture));check(dev->CreateShaderResourceView(targets[0].texture.Get(),nullptr,&chainView));
   const FLOAT sentinelClear[4]{0.f,0.f,0.f,-1e30f};
   for(UINT i=0;i<levelCount;i++){
    targets[i].texture=targets[0].texture;
    D3D11_SHADER_RESOURCE_VIEW_DESC sd{};sd.Format=d.Format;sd.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;sd.Texture2D.MostDetailedMip=i;sd.Texture2D.MipLevels=1;
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};ud.Format=d.Format;ud.ViewDimension=D3D11_UAV_DIMENSION_TEXTURE2D;ud.Texture2D.MipSlice=i;
    check(dev->CreateShaderResourceView(targets[0].texture.Get(),&sd,&targets[i].srv));check(dev->CreateUnorderedAccessView(targets[0].texture.Get(),&ud,&targets[i].uav));
    c->ClearUnorderedAccessViewFloat(targets[i].uav.Get(),sentinelClear);
   }width=qw;height=qh;
  }
  if(!useLimited)viewportBounds.update(c,bounds);
  SceneViewportBinding viewportBinding(c,useLimited?limited.buffers[firstLevel].Get():viewportBounds.buffer.Get(),true);
  struct SharedBlurStateGuard {
   ID3D11DeviceContext* c;
   ComPtr<ID3D11ComputeShader> shader;
   ID3D11ClassInstance* classes[256]{};UINT count=256;
   ID3D11ShaderResourceView* oldSRV[2]{};
   ComPtr<ID3D11UnorderedAccessView> oldUAV;
   OMTargetsGuard om;
   ComPtr<ID3D11ShaderResourceView> oldBlur;
   explicit SharedBlurStateGuard(ID3D11DeviceContext* ctx):c(ctx),om(ctx){
    c->CSGetShader(&shader,classes,&count);
    c->CSGetShaderResources(0,2,oldSRV);c->CSGetUnorderedAccessViews(0,1,&oldUAV);
    c->OMSetRenderTargets(0,nullptr,nullptr);
    // A previous PS read must not overlap the output being regenerated.
    c->PSGetShaderResources(12,1,&oldBlur);ID3D11ShaderResourceView* nil=nullptr;c->PSSetShaderResources(12,1,&nil);
   }
   ~SharedBlurStateGuard(){
    ID3D11UnorderedAccessView* noUAV=nullptr;ID3D11ShaderResourceView* none[2]{};
    c->CSSetUnorderedAccessViews(0,1,&noUAV,nullptr);c->CSSetShaderResources(0,2,none);
    om.Restore();
    auto* previous=oldBlur.Get();c->PSSetShaderResources(12,1,&previous);
    auto* u=oldUAV.Get();UINT keep=~0u;c->CSSetUnorderedAccessViews(0,1,&u,&keep);
    c->CSSetShaderResources(0,2,oldSRV);c->CSSetShader(shader.Get(),classes,count);
    for(auto* p:oldSRV)if(p)p->Release();
    for(UINT i=0;i<count;i++)if(classes[i])classes[i]->Release();
   }
  } stateGuard(c);
  RefractionCameraBinding cameraBinding(c,camera,true);
  for(UINT i=firstLevel;i<requestedLevels;i++){
   ID3D11ShaderResourceView* inputs[]={i?targets[i-1].srv.Get():color,i?nullptr:depth};auto* output=targets[i].uav.Get();
   UINT dispatchWidth=width>>i,dispatchHeight=height>>i;
   auto* program=shaders[i?1:firstShader].Get();
   if(useLimited){
    auto* constants=limited.buffers[i].Get();
    c->CSSetConstantBuffers(SceneViewportBinding::slot,1,&constants);
    program=limited.shaders[i?2:unsigned(reverse)].Get();
    const auto& region=limited.regions[i];
    dispatchWidth=region[2]-region[0]+1;
    dispatchHeight=region[3]-region[1]+1;
   }
   c->CSSetShaderResources(0,2,inputs);c->CSSetUnorderedAccessViews(0,1,&output,nullptr);c->CSSetShader(program,nullptr,0);
   {dblui::GPUCost timing(c,dblui::GPUStage::Prepare);c->Dispatch((dispatchWidth+7)/8,(dispatchHeight+7)/8,1);}
   ID3D11UnorderedAccessView* noUAV=nullptr;ID3D11ShaderResourceView* none[2]{};c->CSSetUnorderedAccessViews(0,1,&noUAV,nullptr);c->CSSetShaderResources(0,2,none);
  }
  builtReverse=reverse;builtFromProjection=bool(camera);builtLimited=useLimited;builtBounds=bounds;builtDispatchBounds=dispatchArea;
  source=identity;builtFrame=frame;builtLevels=requestedLevels;++builds;
  if(useLimited){
   static bool reported=false;
   if(!reported){reported=true;SKSE::log::info("[DBL-refraction-viewport] Limited mip dispatch to {}x{} in {}x{} ({} levels)",
       dispatchArea[2]-dispatchArea[0]+1,dispatchArea[3]-dispatchArea[1]+1,w,h,requestedLevels);}
  }
 }
 void build(ID3D11DeviceContext* c,ID3D11ShaderResourceView* color,ID3D11ShaderResourceView* depth,ID3D11Resource* identity,UINT w,UINT h,V4 viewport,const RefractionCamera* camera=nullptr,bool limitViewport=false,const dblrefraction::Texels* dispatchOverride=nullptr){
  if(downsampleRequestedFrame!=frame){valid=false;return;}
  if(failed)return;
  const UINT levels=downsampleRequestedLevels?std::clamp(downsampleRequestedLevels,1u,levelCount):levelCount;
  try{buildUnsafe(c,color,depth,identity,w,h,viewport,camera,levels,limitViewport,dispatchOverride);valid=true;}
  catch(const std::exception& e){failed=true;valid=false;SKSE::log::warn("[DBL-downsample-fallback] Scene downsample disabled; sharp rendering retained: {}",e.what());}
 }
 ID3D11ShaderResourceView* view()const{return valid?chainView.Get():nullptr;}
};
