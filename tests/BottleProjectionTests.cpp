#include <d3d11.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;

void check(HRESULT result) {
    if(FAILED(result))throw std::runtime_error("D3D11 call failed");
}
void require(bool success,const char* message) {
    if(!success)throw std::runtime_error(message);
}
std::string readFile(const char* path) {
    std::ifstream input(path,std::ios::binary);
    return {std::istreambuf_iterator<char>(input),{}};
}

int main() try {
    using Color=std::array<float,4>;
    constexpr UINT size=128;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    check(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,
                            &device,nullptr,&context));
    const auto vertexCode=readFile("BottleProjectionVS.cso");
    const auto pixelCode=readFile("BottleProjectionPS.cso");
    ComPtr<ID3D11VertexShader> vertex;
    ComPtr<ID3D11PixelShader> pixel;
    check(device->CreateVertexShader(vertexCode.data(),vertexCode.size(),nullptr,&vertex));
    check(device->CreatePixelShader(pixelCode.data(),pixelCode.size(),nullptr,&pixel));

    auto constant=[&](const auto& values){
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth=sizeof(values);
        desc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        D3D11_SUBRESOURCE_DATA data{values.data()};
        ComPtr<ID3D11Buffer> buffer;
        check(device->CreateBuffer(&desc,&data,&buffer));
        return buffer;
    };

    const std::array<Color,3> world{{{1,0,0,0},{0,1,0,0},{0,0,1,5}}};
    std::array<Color,12> camera{};
    camera[8]={1.2f,0,0,0};camera[9]={0,1.2f,0,0};
    camera[10]={0,0,1.005f,-.1005f};camera[11]={0,0,1,0};
    std::array<Color,30> lights{};
    lights[15]={0,0,1,30};lights[22]={1,1,1,0};lights[29]={1,1,0,0};
    std::array<Color,23> settings{{{0,1,0,0},{1,1,1.05f,0},{0,0,0,0},
                                   {.8f,.68f,0,8},{size,size,0,1},{0,1,0,0},{15,.05f,0,0}}};
    for(int i=0;i<15;++i){
        const float z=(i-7)*.135f;
        settings[7+i]={z,.95f*std::sqrt(1-z*z),0,0};
    }
    auto worldBuffer=constant(world),cameraBuffer=constant(camera),lightBuffer=constant(lights),options=constant(settings);
    auto* worldBinding=worldBuffer.Get();
    auto* cameraBinding=cameraBuffer.Get();
    auto* lightBinding=lightBuffer.Get();
    auto* optionsBinding=options.Get();
    context->VSSetConstantBuffers(0,1,&lightBinding);
    context->VSSetConstantBuffers(2,1,&worldBinding);
    context->VSSetConstantBuffers(10,1,&optionsBinding);
    context->VSSetConstantBuffers(12,1,&cameraBinding);
    context->PSSetConstantBuffers(2,1,&worldBinding);
    context->PSSetConstantBuffers(10,1,&optionsBinding);

    constexpr auto receiverZ=1.005f-.1005f/10;
    constexpr auto foregroundZ=1.005f-.1005f/3;
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width=desc.Height=size;
    desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;
    desc.Format=DXGI_FORMAT_R32_FLOAT;
    desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    std::vector<float> surfaces(size*size,receiverZ);
    D3D11_SUBRESOURCE_DATA depths{surfaces.data(),size*sizeof(float),0};
    ComPtr<ID3D11Texture2D> receiver,current,shadow;
    ComPtr<ID3D11ShaderResourceView> receiverView,currentView,shadowView;
    check(device->CreateTexture2D(&desc,&depths,&receiver));
    check(device->CreateTexture2D(&desc,&depths,&current));
    check(device->CreateShaderResourceView(receiver.Get(),nullptr,&receiverView));
    check(device->CreateShaderResourceView(current.Get(),nullptr,&currentView));
    desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
    std::vector<UINT> mask(size*size,0xffffffff);
    check(device->CreateTexture2D(&desc,nullptr,&shadow));
    check(device->CreateShaderResourceView(shadow.Get(),nullptr,&shadowView));

    desc.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;
    desc.BindFlags=D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> target,staging;
    ComPtr<ID3D11RenderTargetView> targetView;
    check(device->CreateTexture2D(&desc,nullptr,&target));
    check(device->CreateRenderTargetView(target.Get(),nullptr,&targetView));
    desc.BindFlags=0;
    desc.Usage=D3D11_USAGE_STAGING;
    desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    check(device->CreateTexture2D(&desc,nullptr,&staging));
    D3D11_BLEND_DESC blendDesc{};
    auto& blend=blendDesc.RenderTarget[0];
    blend.BlendEnable=TRUE;
    blend.SrcBlend=D3D11_BLEND_ONE;
    blend.DestBlend=D3D11_BLEND_SRC1_COLOR;
    blend.BlendOp=D3D11_BLEND_OP_ADD;
    blend.SrcBlendAlpha=D3D11_BLEND_ZERO;
    blend.DestBlendAlpha=D3D11_BLEND_ONE;
    blend.BlendOpAlpha=D3D11_BLEND_OP_ADD;
    blend.RenderTargetWriteMask=7;
    ComPtr<ID3D11BlendState> state;
    check(device->CreateBlendState(&blendDesc,&state));
    D3D11_RASTERIZER_DESC rasterDesc{};
    rasterDesc.FillMode=D3D11_FILL_SOLID;
    rasterDesc.CullMode=D3D11_CULL_NONE;
    rasterDesc.DepthClipEnable=TRUE;
    ComPtr<ID3D11RasterizerState> raster;
    check(device->CreateRasterizerState(&rasterDesc,&raster));
    auto* output=targetView.Get();
    context->OMSetRenderTargets(1,&output,nullptr);
    context->OMSetBlendState(state.Get(),nullptr,~0u);
    context->RSSetState(raster.Get());
    const D3D11_VIEWPORT viewport{0,0,size,size,0,1};
    context->RSSetViewports(1,&viewport);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    context->VSSetShader(vertex.Get(),nullptr,0);
    context->PSSetShader(pixel.Get(),nullptr,0);
    ID3D11ShaderResourceView* views[]={receiverView.Get(),currentView.Get(),shadowView.Get()};
    context->PSSetShaderResources(0,3,views);

    const Color clear{.4f,.4f,.4f,1};
    const D3D11_QUERY_DESC footprintDesc{D3D11_QUERY_OCCLUSION_PREDICATE,0};
    ComPtr<ID3D11Query> footprint;
    check(device->CreateQuery(&footprintDesc,&footprint));
    BOOL visible=FALSE;
    auto draw=[&](bool clearTarget=true){
        context->UpdateSubresource(options.Get(),0,nullptr,settings.data(),0,0);
        context->UpdateSubresource(shadow.Get(),0,nullptr,mask.data(),size*4,0);
        if(clearTarget)context->ClearRenderTargetView(targetView.Get(),clear.data());
        context->Begin(footprint.Get());
        context->Draw(4,0);
        context->End(footprint.Get());
        context->CopyResource(staging.Get(),target.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        check(context->Map(staging.Get(),0,D3D11_MAP_READ,0,&mapped));
        std::vector<Color> image(size*size);
        for(UINT y=0;y<size;++y){
            const auto* row=reinterpret_cast<const Color*>(static_cast<const char*>(mapped.pData)+y*mapped.RowPitch);
            std::copy_n(row,size,image.data()+y*size);
        }
        context->Unmap(staging.Get(),0);
        require(context->GetData(footprint.Get(),&visible,sizeof(visible),0)==S_OK,
                "The footprint query did not complete with the draw readback");
        return image;
    };

    auto at=[&](const std::vector<Color>& image,int x,int y){return image[y*size+x];};
    auto shadowed=draw();
    require(visible!=FALSE,"Native caster replacement could not see a valid footprint");
    const float center=at(shadowed,64,64)[0];
    float rim=1;
    for(int x=72;x<86;++x)rim=std::min(rim,at(shadowed,x,64)[0]);
    require(rim<center-.018f&&center<clear[0]-.005f,"Round glass did not cast a thicker rim shadow");
    settings[3][0]=.2f;
    const auto lowerOpacity=draw();
    require(at(lowerOpacity,64,64)[0]>center&&at(lowerOpacity,78,64)[0]>at(shadowed,78,64)[0],
            "Reducing glass opacity did not lighten the cast shadow");
    std::cout<<"PASS: round glass rim shadows darker than center ("<<rim<<" vs "<<center<<")\n";

    settings[2]={.22f,.65f,.95f,0};
    const auto wine=draw();
    const auto dry=at(wine,64,56),wet=at(wine,64,72);
    require(wet[0]<dry[0]&&wet[2]<wet[1]&&wet[1]<wet[0],"Filled region did not cast a tinted shadow");
    settings[0]={0,-1,0,0};
    const auto tilted=draw();
    require(at(tilted,64,56)[2]<at(tilted,64,72)[2],"Changing the fill plane did not change the wet shadow");
    std::cout<<"PASS: liquid tint and fill plane contribute to cast transmission\n";

    settings[0]={0,1,0,2};
    settings[2]={.02f,.02f,.02f,0};
    settings[3]={.12f,0,.9f,8};
    settings[2][3]=2; // Last two mesh units on a bottle at 4x scale are eight world units.
    const auto oldSettings=settings;
    settings[3][3]=3;
    require(at(draw(),64,64)==clear,"A caustic reached beyond its receiver limit");
    settings[3][3]=5;
    const auto fadingFocus=at(draw(),64,64)[0];
    settings[3][3]=8;
    require(fadingFocus>clear[0]&&fadingFocus<at(draw(),64,64)[0],"The receiver fade did not soften the cutoff");
    settings=oldSettings;settings[2][3]=0;
    const auto clearFocus=draw();
    require(at(clearFocus,64,64)[0]>.46f,"Clear fill did not focus light");
    ComPtr<ID3D11Buffer> cachedLayout;
    ComPtr<ID3D11ShaderResourceView> cachedOptical;
    ComPtr<ID3D11SamplerState> cachedSampler;
    {
        const auto tileVSCode=readFile("BottleTileVS.cso"),tilePSCode=readFile("BottleTilePS.cso");
        const auto causticCode=readFile("BottleCausticTilePS.cso");
        ComPtr<ID3D11VertexShader> bakeVS;
        ComPtr<ID3D11PixelShader> bakePS,bakeFocus;
        check(device->CreateVertexShader(tileVSCode.data(),tileVSCode.size(),nullptr,&bakeVS));
        check(device->CreatePixelShader(tilePSCode.data(),tilePSCode.size(),nullptr,&bakePS));
        check(device->CreatePixelShader(causticCode.data(),causticCode.size(),nullptr,&bakeFocus));
        const std::array<Color,6> layout{{{0,0,-4,0},{1,0,0,0},{0,1,0,0},{0,0,1,0},
                                         {-.25f,-.25f,2,2},{size,size,0,0}}};
        auto layoutBuffer=constant(layout);
        auto* layoutBinding=layoutBuffer.Get();context->PSSetConstantBuffers(11,1,&layoutBinding);
        D3D11_TEXTURE2D_DESC tileDesc{};
        tileDesc.Width=tileDesc.Height=size;tileDesc.ArraySize=tileDesc.SampleDesc.Count=1;
        tileDesc.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;tileDesc.MipLevels=2;
        tileDesc.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
        tileDesc.MiscFlags=D3D11_RESOURCE_MISC_GENERATE_MIPS;
        ComPtr<ID3D11Texture2D> tile,focus;
        ComPtr<ID3D11RenderTargetView> tileTarget,focusTarget;
        ComPtr<ID3D11ShaderResourceView> tileInput,focusInput;
        check(device->CreateTexture2D(&tileDesc,nullptr,&tile));
        check(device->CreateRenderTargetView(tile.Get(),nullptr,&tileTarget));
        check(device->CreateShaderResourceView(tile.Get(),nullptr,&tileInput));
        tileDesc.Width=tileDesc.Height=size/2;tileDesc.MipLevels=1;tileDesc.MiscFlags=0;
        check(device->CreateTexture2D(&tileDesc,nullptr,&focus));
        check(device->CreateRenderTargetView(focus.Get(),nullptr,&focusTarget));
        check(device->CreateShaderResourceView(focus.Get(),nullptr,&focusInput));
        D3D11_SAMPLER_DESC sd{};
        sd.Filter=D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
        sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;sd.MaxLOD=1;
        ComPtr<ID3D11SamplerState> filter;check(device->CreateSamplerState(&sd,&filter));
        auto* sampler=filter.Get();context->PSSetSamplers(0,1,&sampler);
        auto* rt=tileTarget.Get();context->OMSetRenderTargets(1,&rt,nullptr);
        context->OMSetBlendState(nullptr,nullptr,~0u);context->VSSetShader(bakeVS.Get(),nullptr,0);
        context->PSSetShader(bakePS.Get(),nullptr,0);context->Draw(4,0);
        context->OMSetRenderTargets(0,nullptr,nullptr);context->GenerateMips(tileInput.Get());
        rt=focusTarget.Get();context->OMSetRenderTargets(1,&rt,nullptr);
        const D3D11_VIEWPORT half{0,0,size/2,size/2,0,1};context->RSSetViewports(1,&half);
        auto* srv=tileInput.Get();context->PSSetShaderResources(3,1,&srv);
        context->PSSetShader(bakeFocus.Get(),nullptr,0);context->Draw(4,0);
        context->OMSetRenderTargets(1,&output,nullptr);context->OMSetBlendState(state.Get(),nullptr,~0u);
        context->RSSetViewports(1,&viewport);context->VSSetShader(vertex.Get(),nullptr,0);
        context->PSSetShader(pixel.Get(),nullptr,0);srv=focusInput.Get();context->PSSetShaderResources(4,1,&srv);
        cachedLayout=layoutBuffer;cachedOptical=tileInput;cachedSampler=filter;
        auto prior=settings;
        // Remove the live profile. Only the cached tiles can produce a shadow or focus.
        settings[6][0]=2;settings[8]=settings[7];
        require(at(draw(),64,64)[0]>.46f,"The half-resolution caustic tile did not light the receiver");
        settings[2][3]=2;
        settings[3][3]=3;
        require(at(draw(),64,64)==clear,"Cached focus exceeded its reach");
        settings[3][3]=5;
        const auto cachedFade=at(draw(),64,64)[0];
        settings[3][3]=8;
        require(cachedFade>clear[0]&&cachedFade<at(draw(),64,64)[0],"Cached focus lost its receiver fade");
        std::fill(surfaces.begin(),surfaces.end(),foregroundZ);
        context->UpdateSubresource(current.Get(),0,nullptr,surfaces.data(),size*sizeof(float),0);
        require(at(draw(),64,64)==clear,"Cached focus leaked through foreground depth");
        context->UpdateSubresource(receiver.Get(),0,nullptr,surfaces.data(),size*sizeof(float),0);
        require(at(draw(),64,64)==clear,"Cached focus landed in front of the bottle");
        std::fill(surfaces.begin(),surfaces.end(),receiverZ);
        context->UpdateSubresource(current.Get(),0,nullptr,surfaces.data(),size*sizeof(float),0);
        context->UpdateSubresource(receiver.Get(),0,nullptr,surfaces.data(),size*sizeof(float),0);
        settings[3]={.8f,.68f,0,8};settings[2]={};
        require(std::abs(at(draw(),64,64)[0]-center)<.003f,"Cached transmission disagreed with the reference ray");
        settings=prior;
        ID3D11Buffer* none=nullptr;context->PSSetConstantBuffers(11,1,&none);
        std::cout<<"PASS: native-density optical tile and half-resolution caustic render with live tracing disabled\n";
    }
    settings[2]={2,2,2,0};
    const auto darkFocus=draw();
    require(at(darkFocus,64,64)[0]-clear[0]<(at(clearFocus,64,64)[0]-clear[0])*.35f,
            "Strong absorption retained the clear bottle caustic");
    settings[2]={.02f,.02f,.02f,0};
    std::fill(mask.begin(),mask.end(),0);
    require(draw()[size*64+64]==clear,"An opaque shadow blocker did not occlude the projection");
    std::fill(mask.begin(),mask.end(),0xffffffff);
    std::fill(surfaces.begin(),surfaces.end(),foregroundZ);
    context->UpdateSubresource(current.Get(),0,nullptr,surfaces.data(),size*sizeof(float),0);
    require(draw()[size*64+64]==clear,"The projection leaked onto foreground geometry");
    require(!visible,"A fully invalid receiver would replace the native cast shadow");
    context->UpdateSubresource(receiver.Get(),0,nullptr,surfaces.data(),size*sizeof(float),0);
    require(draw()[size*64+64]==clear,"A receiver in front of the bottle took its caustic");
    std::cout<<"PASS: clear caustic fades with absorption and respects blockers and foreground depth\n";
    // The bottle has no point light. Its receiver supplies a shadowed light
    // in rotated and scaled local coordinates.
    std::fill(surfaces.begin(),surfaces.end(),receiverZ);
    context->UpdateSubresource(receiver.Get(),0,nullptr,surfaces.data(),size*sizeof(float),0);
    context->UpdateSubresource(current.Get(),0,nullptr,surfaces.data(),size*sizeof(float),0);
    const std::array<Color,30> emptyLights{};
    context->UpdateSubresource(lightBuffer.Get(),0,nullptr,emptyLights.data(),0,0);
    const std::array<Color,3> receiverWorld{{{0,0,2,-2},{0,2,0,0},{-2,0,0,3}}};
    lights[2][0]=1;
    lights[15]={1,0,1,15};
    auto donorLightBuffer=constant(lights),donorWorldBuffer=constant(receiverWorld);
    auto* donorLightBinding=donorLightBuffer.Get();
    auto* donorWorldBinding=donorWorldBuffer.Get();
    context->VSSetConstantBuffers(7,1,&donorLightBinding);
    context->VSSetConstantBuffers(8,1,&donorWorldBinding);
    settings[5][3]=1;
    std::fill(mask.begin(),mask.end(),0x0000ff00);
    const auto borrowedFocus=draw();
    require(std::abs(at(borrowedFocus,64,64)[0]-at(clearFocus,64,64)[0])<.002f,
            "A receiver-local light did not match the same light in world space");
    settings[3][2]=0;
    const auto off=draw();
    require(std::all_of(off.begin(),off.end(),[&](const Color& pixel){return pixel==clear;}),
            "The projector affected the image with both controls off");
    settings[3][1]=.68f;
    require(at(draw(),64,64)[0]<clear[0]-.005f,"Enabling the shadow control did not darken the receiver");
    settings[3][1]=0;
    require(draw()==off,"Disabling the shadow control did not restore the original image");
    settings[3][1]=.68f;
    std::fill(mask.begin(),mask.end(),0xff0000ff);
    require(at(draw(),64,64)==clear,"The receiver loan used another light's shadow-mask channel");
    std::cout<<"PASS: receiver-local fireplace light drives shadow and caustic with no bottle light\n";

    // Turn a bottle sideways so its neck casts onto a distinct part of the receiver.
    const std::array<Color,3> sideways{{{0,0,1,0},{0,1,0,0},{-1,0,0,5}}};
    context->UpdateSubresource(worldBuffer.Get(),0,nullptr,sideways.data(),0,0);
    std::fill(mask.begin(),mask.end(),0x0000ff00);
    settings[3]={.8f,.68f,0,8};
    settings[2]={};
    settings[1]={1,1,1.05f,0};
    settings[6]={4,.05f,0,0};
    settings[7]={-.8f,.8f,0,0};
    settings[8]={.3f,.8f,0,0};
    settings[9]={.5f,.23f,0,0};
    settings[10]={.55f,.23f,0,0};
    const auto shortBottle=draw();
    settings[1]={1,1,1.25f,.4f};
    settings[10]={1.6f,.23f,0,0};
    const auto longNeck=draw();
    require(at(shortBottle,87,64)==clear&&at(longNeck,87,64)[0]<clear[0]-.002f,
            "The long neck did not extend the glass shadow beyond the shoulder");
    require(at(longNeck,87,73)==clear,"The neck shadow inherited the width of the body");
    std::cout<<"PASS: the neck extends the shadow with its own narrower silhouette\n";

    // Both placements use the same receiver depth, mask and color target.
    const std::array<Color,3> left{{{1,0,0,-1.3f},{0,1,0,0},{0,0,1,5}}};
    const std::array<Color,3> right{{{1,0,0,1.3f},{0,1,0,0},{0,0,1,5}}};
    context->UpdateSubresource(worldBuffer.Get(),0,nullptr,right.data(),0,0);
    const auto rightShadow=draw();
    context->UpdateSubresource(worldBuffer.Get(),0,nullptr,left.data(),0,0);
    const auto leftShadow=draw();
    context->UpdateSubresource(worldBuffer.Get(),0,nullptr,right.data(),0,0);
    const auto both=draw(false);
    unsigned leftOnly=0,rightOnly=0;
    for(size_t i=0;i<both.size();++i){
        if(leftShadow[i][0]<clear[0]&&rightShadow[i]==clear){
            require(both[i]==leftShadow[i],"The second projection erased the first bottle's shadow");
            ++leftOnly;
        }
        if(rightShadow[i][0]<clear[0]&&leftShadow[i]==clear){
            require(both[i]==rightShadow[i],"The second bottle did not project into the shared scene");
            ++rightOnly;
        }
    }
    require(leftOnly>0&&rightOnly>0,"The two bottle placements did not have distinct shadows");
    std::cout<<"PASS: two bottles project onto the same receiver without erasing each other\n";

    const auto maskVS=readFile("BottleShadowMaskVS.cso"),maskPS=readFile("BottleShadowMaskPS.cso");
    ComPtr<ID3D11VertexShader> maskVertex;
    ComPtr<ID3D11PixelShader> maskPixel;
    check(device->CreateVertexShader(maskVS.data(),maskVS.size(),nullptr,&maskVertex));
    check(device->CreatePixelShader(maskPS.data(),maskPS.size(),nullptr,&maskPixel));
    D3D11_TEXTURE2D_DESC maskDesc{};
    maskDesc.Width=maskDesc.Height=size;
    maskDesc.MipLevels=maskDesc.ArraySize=maskDesc.SampleDesc.Count=1;
    maskDesc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
    maskDesc.BindFlags=D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> nativeMask,readMask;
    ComPtr<ID3D11RenderTargetView> nativeMaskTarget;
    check(device->CreateTexture2D(&maskDesc,nullptr,&nativeMask));
    check(device->CreateRenderTargetView(nativeMask.Get(),nullptr,&nativeMaskTarget));
    maskDesc.BindFlags=0;
    maskDesc.Usage=D3D11_USAGE_STAGING;
    maskDesc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    check(device->CreateTexture2D(&maskDesc,nullptr,&readMask));
    blend.SrcBlend=D3D11_BLEND_ZERO;
    blend.DestBlend=D3D11_BLEND_SRC_COLOR;
    blend.DestBlendAlpha=D3D11_BLEND_SRC_ALPHA;
    blend.RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;
    ComPtr<ID3D11BlendState> maskState;
    check(device->CreateBlendState(&blendDesc,&maskState));
    const std::array<Color,3> relativeCaster{{{1,0,0,2},{0,1,0,0},{0,0,1,2}}};
    auto relativeBuffer=constant(relativeCaster);
    auto* relativeBinding=relativeBuffer.Get();
    context->UpdateSubresource(worldBuffer.Get(),0,nullptr,receiverWorld.data(),0,0);
    context->VSSetConstantBuffers(9,1,&relativeBinding);
    context->PSSetConstantBuffers(9,1,&relativeBinding);
    context->VSSetShader(maskVertex.Get(),nullptr,0);
    context->PSSetShader(maskPixel.Get(),nullptr,0);
    auto* shadowOutput=nativeMaskTarget.Get();
    context->OMSetRenderTargets(1,&shadowOutput,nullptr);
    context->OMSetBlendState(maskState.Get(),nullptr,~0u);
    constexpr UINT originalChannels=0xc371bf53;
    std::fill(mask.begin(),mask.end(),originalChannels);
    settings[2]={.25f,.25f,.25f,0};
    auto drawMask=[&]{
        ID3D11ShaderResourceView* inputs[]{currentView.Get(),nullptr,nullptr};
        context->PSSetShaderResources(0,3,inputs);
        context->UpdateSubresource(nativeMask.Get(),0,nullptr,mask.data(),size*4,0);
        context->Draw(4,0);
        context->CopyResource(readMask.Get(),nativeMask.Get());
        D3D11_MAPPED_SUBRESOURCE result{};
        check(context->Map(readMask.Get(),0,D3D11_MAP_READ,0,&result));
        std::vector<UINT> pixels(size*size);
        for(UINT y=0;y<size;++y)std::memcpy(pixels.data()+y*size,
            static_cast<const char*>(result.pData)+y*result.RowPitch,size*sizeof(UINT));
        context->Unmap(readMask.Get(),0);
        return pixels;
    };
    auto checkMask=[&](bool opaque,bool foreground=false){
        settings[6][3]=opaque?1.f:0.f;
        context->UpdateSubresource(options.Get(),0,nullptr,settings.data(),0,0);
        const auto pixels=drawMask();
        UINT minGreen=255,maxGreen=0,partial=0;
        for(UINT pixel:pixels){
            require((pixel&0xffff00ff)==(originalChannels&0xffff00ff),
                    "The caster changed a different light's shadow-mask channel");
            const UINT green=(pixel>>8)&255;
            if(green>0&&green<191)++partial;
            if(green<191){minGreen=std::min(minGreen,green);maxGreen=std::max(maxGreen,green);}
        }
        if(foreground)require(minGreen==255,"Filtered shadow leaked onto a foreground receiver");
        else if(opaque)require(minGreen==0&&partial>0,"Expected full opaque coverage and a filtered silhouette");
        else require(minGreen>0&&maxGreen>minGreen,"Translucent glass lost its thickness-dependent transmission");
    };
    checkMask(true);
    checkMask(false);
    auto* tileLayout=cachedLayout.Get();context->PSSetConstantBuffers(11,1,&tileLayout);
    auto* optical=cachedOptical.Get();context->PSSetShaderResources(3,1,&optical);
    auto* tileFilter=cachedSampler.Get();context->PSSetSamplers(0,1,&tileFilter);
    settings[6][0]=2;settings[8]=settings[7]; // Only the cached tile can cast now.
    checkMask(true);
    checkMask(false);
    std::fill(surfaces.begin(),surfaces.end(),foregroundZ);
    context->UpdateSubresource(current.Get(),0,nullptr,surfaces.data(),size*sizeof(float),0);
    context->UpdateSubresource(receiver.Get(),0,nullptr,surfaces.data(),size*sizeof(float),0);
    checkMask(true,true);
    std::cout<<"PASS: cached and fallback shadow edges have partial coverage; foreground remains clear\n";
    std::cout<<"PASS: opaque glass blocks only the fireplace channel and translucent glass retains a gradient\n";
    return 0;
} catch(const std::exception& error) {
    std::cerr<<error.what()<<'\n';
    return 1;
}
