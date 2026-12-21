#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <vector>

namespace {
using Microsoft::WRL::ComPtr;
using Color = std::array<float, 4>;
constexpr UINT width = 8;
constexpr UINT height = 3;
constexpr Color light{.05f, .03f, .11f, 1};
constexpr Color transmission{.4f, .6f, .8f, 1};
constexpr Color blurred{.125f, .5f, .25f, 1};

void check(HRESULT result)
{
    if (FAILED(result)) {
        throw std::runtime_error("Direct3D fixture failed");
    }
}

void expect(const Color& value, const Color& expected, const char* message)
{
    for (size_t i = 0; i < value.size(); ++i) {
        if (!(std::abs(value[i] - expected[i]) < .00001f)) {
            throw std::runtime_error(message);
        }
    }
}

Color blend(const Color& scene, float alpha)
{
    return {light[0] + transmission[0] * scene[0], light[1] + transmission[1] * scene[1],
            light[2] + transmission[2] * scene[2], alpha};
}

D3D11_TEXTURE2D_DESC description(UINT w, UINT h, DXGI_FORMAT format)
{
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = w;
    desc.Height = h;
    desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = format;
    return desc;
}

template<typename Pixel, size_t N>
ComPtr<ID3D11ShaderResourceView> texture(ID3D11Device& device, const std::array<Pixel, N>& values,
                                        UINT w, UINT h, DXGI_FORMAT format)
{
    auto desc = description(w, h, format);
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    const D3D11_SUBRESOURCE_DATA data{values.data(), w * static_cast<UINT>(sizeof(Pixel)), 0};
    ComPtr<ID3D11Texture2D> result;
    ComPtr<ID3D11ShaderResourceView> view;
    check(device.CreateTexture2D(&desc, &data, &result));
    check(device.CreateShaderResourceView(result.Get(), nullptr, &view));
    return view;
}
}

int main() try
{
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    check(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
                            D3D11_SDK_VERSION, &device, nullptr, &context));
    const auto load = [](const wchar_t* path) {
        ComPtr<ID3DBlob> blob;
        check(D3DReadFileToBlob(path, &blob));
        return blob;
    };
    const auto vsCode = load(L"ComposeVertex.cso");
    const auto psCode = load(L"ComposePixel.cso");
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    check(device->CreateVertexShader(vsCode->GetBufferPointer(), vsCode->GetBufferSize(), nullptr, &vs));
    check(device->CreatePixelShader(psCode->GetBufferPointer(), psCode->GetBufferSize(), nullptr, &ps));

    std::array<Color, width * height> background{}, lighting{}, transmissionPixels{}, distortion{};
    std::array<float, width * height> depth{};
    for (UINT y = 0; y < height; ++y) {
        for (UINT x = 0; x < width; ++x) {
            background[y * width + x] = {x / 16.f, y / 8.f, .625f, .5f + x / 32.f};
        }
    }
    lighting.fill(light);
    transmissionPixels.fill(transmission);
    depth.fill(1);
    depth[2] = depth[width + 5] = .25f;
    distortion[1] = {3.5f, .5f, .5f, 1};
    distortion[2] = {4.5f, .5f, .5f, 1};
    distortion[3] = {4.5f, .5f, .5f, 1};
    distortion[4] = {50.f, .5f, .5f, 1};
    distortion[5] = {6.5f, .5f, .5f, 2};
    distortion[6] = {6.5f, .5f, .5f, 5};

    constexpr auto colorFormat = DXGI_FORMAT_R32G32B32A32_FLOAT;
    const auto bgView = texture(*device.Get(), background, width, height, colorFormat);
    const auto lightView = texture(*device.Get(), lighting, width, height, colorFormat);
    const auto transmissionView = texture(*device.Get(), transmissionPixels, width, height, colorFormat);
    const auto distortionView = texture(*device.Get(), distortion, width, height, colorFormat);
    const auto depthView = texture(*device.Get(), depth, width, height, DXGI_FORMAT_R32_FLOAT);
    const std::array<Color, 4> mipPixels{blurred, blurred, blurred, blurred};
    const auto mip = texture(*device.Get(), mipPixels, 2, 2, colorFormat);
    auto blocked = mipPixels;
    for (auto& pixel : blocked) {
        pixel[3] = .25f;
    }
    const auto foregroundMip = texture(*device.Get(), blocked, 2, 2, colorFormat);
    ID3D11ShaderResourceView* inputs[]{bgView.Get(), lightView.Get(), transmissionView.Get(),
                                      distortionView.Get(), depthView.Get()};

    auto desc = description(width, height, colorFormat);
    desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> target, readback;
    ComPtr<ID3D11RenderTargetView> output;
    check(device->CreateTexture2D(&desc, nullptr, &target));
    check(device->CreateRenderTargetView(target.Get(), nullptr, &output));
    desc.BindFlags = 0;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    check(device->CreateTexture2D(&desc, nullptr, &readback));

    constexpr std::array<int, 4> activeTexels{1, 0, width - 2, height - 1};
    D3D11_BUFFER_DESC constantsDesc{};
    constantsDesc.ByteWidth = sizeof(activeTexels);
    constantsDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    const D3D11_SUBRESOURCE_DATA constants{activeTexels.data(), 0, 0};
    ComPtr<ID3D11Buffer> bounds;
    check(device->CreateBuffer(&constantsDesc, &constants, &bounds));

    D3D11_RASTERIZER_DESC rasterDesc{};
    rasterDesc.FillMode = D3D11_FILL_SOLID;
    rasterDesc.CullMode = D3D11_CULL_NONE;
    rasterDesc.DepthClipEnable = true;
    ComPtr<ID3D11RasterizerState> raster;
    check(device->CreateRasterizerState(&rasterDesc, &raster));

    D3D11_SAMPLER_DESC samplerDesc{};
    samplerDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    samplerDesc.AddressU = samplerDesc.AddressV = samplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    samplerDesc.MaxLOD = D3D11_FLOAT32_MAX;
    ComPtr<ID3D11SamplerState> linear;
    check(device->CreateSamplerState(&samplerDesc, &linear));

    const D3D11_VIEWPORT viewport{0, 0, width, height, 0, 1};
    context->RSSetViewports(1, &viewport);
    context->RSSetState(raster.Get());
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(vs.Get(), nullptr, 0);
    context->PSSetShader(ps.Get(), nullptr, 0);
    context->PSSetShaderResources(0, static_cast<UINT>(std::size(inputs)), inputs);
    context->PSSetConstantBuffers(13, 1, bounds.GetAddressOf());
    context->PSSetSamplers(0, 1, linear.GetAddressOf());

    const auto draw = [&](ID3D11ShaderResourceView* mipView) {
        context->PSSetShaderResources(12, 1, &mipView);
        context->OMSetRenderTargets(1, output.GetAddressOf(), nullptr);
        context->Draw(3, 0);
        context->OMSetRenderTargets(0, nullptr, nullptr);
        context->CopyResource(readback.Get(), target.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        check(context->Map(readback.Get(), 0, D3D11_MAP_READ, 0, &mapped));
        std::array<Color, width> colors{};
        std::memcpy(colors.data(), mapped.pData, sizeof(colors));
        context->Unmap(readback.Get(), 0);
        return colors;
    };

    const auto colors = draw(mip.Get());
    expect(colors[0], background[0], "Empty optical pass changed the background");
    expect(colors[1], blend(background[3], background[1][3]), "Visible refraction sampled the wrong scene texel");
    expect(colors[2], background[2], "Bottle drew over an occluding surface");
    expect(colors[3], blend(background[3], background[3][3]), "Shifted refraction leaked a foreground tap");
    expect(colors[4], blend(background[6], background[4][3]), "Refraction escaped the active viewport");
    expect(colors[5], blend(blurred, background[5][3]), "Refraction did not select the mip view");
    expect(colors[6], blend(blurred, background[6][3]), "Refraction mip did not clamp to the available levels");
    expect(draw(foregroundMip.Get())[5], blend(background[6], background[5][3]),
           "Foreground in the blur mip did not fall back to sharp refraction");

    // P0-1 regression: SharedBlurDownLimited clamps to ActiveTexels (preventing NaN bleed from
    // uncopied upscale backing texels) while un-dispatched UAV texels retain sentinel alpha -1e30f.
    {
        const auto csBlob = load(L"SharedBlurDownLimited.cso");
        ComPtr<ID3D11ComputeShader> limitedDown;
        check(device->CreateComputeShader(csBlob->GetBufferPointer(), csBlob->GetBufferSize(), nullptr, &limitedDown));

        constexpr UINT srcW = 16, srcH = 16, dstW = 8, dstH = 8;
        const float qnan = std::numeric_limits<float>::quiet_NaN();
        std::array<Color, srcW * srcH> srcColor{};
        std::array<float, srcW * srcH> srcDepth{};
        for (UINT y = 0; y < srcH; ++y) {
            for (UINT x = 0; x < srcW; ++x) {
                const bool inActive = (x <= 11 && y <= 11);
                srcColor[y * srcW + x] = inActive ? Color{.25f, .5f, .75f, 1.f} : Color{qnan, qnan, qnan, qnan};
                srcDepth[y * srcW + x] = inActive ? .6f : qnan;
            }
        }
        const auto colorSrv = texture(*device.Get(), srcColor, srcW, srcH, colorFormat);
        const auto depthSrv = texture(*device.Get(), srcDepth, srcW, srcH, DXGI_FORMAT_R32_FLOAT);

        auto uavTexDesc = description(dstW, dstH, colorFormat);
        uavTexDesc.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
        ComPtr<ID3D11Texture2D> mipTex, mipStage;
        ComPtr<ID3D11UnorderedAccessView> mipUav;
        check(device->CreateTexture2D(&uavTexDesc, nullptr, &mipTex));
        check(device->CreateUnorderedAccessView(mipTex.Get(), nullptr, &mipUav));
        const FLOAT sentinel[4]{0.f, 0.f, 0.f, -1e30f};
        context->ClearUnorderedAccessViewFloat(mipUav.Get(), sentinel);

        uavTexDesc.BindFlags = 0;
        uavTexDesc.Usage = D3D11_USAGE_STAGING;
        uavTexDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        check(device->CreateTexture2D(&uavTexDesc, nullptr, &mipStage));

        const std::array<int, 8> limitedConstants{0, 0, 11, 11, 2, 2, 6, 6};
        D3D11_BUFFER_DESC cbDesc{};
        cbDesc.ByteWidth = sizeof(limitedConstants);
        cbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        const D3D11_SUBRESOURCE_DATA cbInit{limitedConstants.data(), 0, 0};
        ComPtr<ID3D11Buffer> limitedCb;
        check(device->CreateBuffer(&cbDesc, &cbInit, &limitedCb));

        ID3D11ShaderResourceView* csInputs[]{colorSrv.Get(), depthSrv.Get()};
        ID3D11UnorderedAccessView* csUavs[]{mipUav.Get()};
        context->CSSetShader(limitedDown.Get(), nullptr, 0);
        context->CSSetShaderResources(0, 2, csInputs);
        context->CSSetUnorderedAccessViews(0, 1, csUavs, nullptr);
        context->CSSetConstantBuffers(13, 1, limitedCb.GetAddressOf());
        context->Dispatch(1, 1, 1);

        ID3D11UnorderedAccessView* nullUav[]{nullptr};
        ID3D11ShaderResourceView* nullSrv[]{nullptr, nullptr};
        context->CSSetUnorderedAccessViews(0, 1, nullUav, nullptr);
        context->CSSetShaderResources(0, 2, nullSrv);
        context->CSSetShader(nullptr, nullptr, 0);

        context->CopyResource(mipStage.Get(), mipTex.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        check(context->Map(mipStage.Get(), 0, D3D11_MAP_READ, 0, &mapped));
        for (UINT y = 0; y < dstH; ++y) {
            const auto* row = reinterpret_cast<const Color*>(static_cast<const char*>(mapped.pData) + y * mapped.RowPitch);
            for (UINT x = 0; x < dstW; ++x) {
                const auto& px = row[x];
                if (!std::isfinite(px[0]) || !std::isfinite(px[1]) || !std::isfinite(px[2])) {
                    context->Unmap(mipStage.Get(), 0);
                    throw std::runtime_error("NaN leaked into SharedBlurDownLimited output");
                }
                const bool dispatched = (x >= 2 && x <= 6 && y >= 2 && y <= 6);
                if (dispatched) {
                    expect(px, {.25f, .5f, .75f, .6f}, "SharedBlurDownLimited produced wrong clamped value");
                } else if (!(px[3] <= -1e29f)) {
                    context->Unmap(mipStage.Get(), 0);
                    throw std::runtime_error("Un-dispatched blur texel lost sentinel depth");
                }
            }
        }
        context->Unmap(mipStage.Get(), 0);
    }

    // P0-10 regression: active Hull/Domain shaders and Predication must be clearable for
    // TRIANGLELIST draws and cleanly restorable afterwards.
    {
        const char* tessSrc = R"(
            struct Pt { float4 pos : SV_Position; };
            struct HsConst { float edges[3] : SV_TessFactor; float inside : SV_InsideTessFactor; };
            HsConst patchConst(InputPatch<Pt, 3> ip) {
                HsConst o; o.edges[0]=o.edges[1]=o.edges[2]=o.inside=1.0; return o;
            }
            [domain("tri")][partitioning("integer")][outputtopology("triangle_cw")]
            [outputcontrolpoints(3)][patchconstantfunc("patchConst")]
            Pt hs(InputPatch<Pt, 3> ip, uint i : SV_OutputControlPointID) { return ip[i]; }
            [domain("tri")]
            Pt ds(HsConst c, float3 uvw : SV_DomainLocation, const OutputPatch<Pt, 3> op) {
                Pt o; o.pos = op[0].pos * uvw.x + op[1].pos * uvw.y + op[2].pos * uvw.z; return o;
            }
        )";
        ComPtr<ID3DBlob> hsBlob, dsBlob;
        ComPtr<ID3D11HullShader> hs;
        ComPtr<ID3D11DomainShader> ds;
        check(D3DCompile(tessSrc, std::strlen(tessSrc), nullptr, nullptr, nullptr, "hs", "hs_5_0", 0, 0, &hsBlob, nullptr));
        check(D3DCompile(tessSrc, std::strlen(tessSrc), nullptr, nullptr, nullptr, "ds", "ds_5_0", 0, 0, &dsBlob, nullptr));
        check(device->CreateHullShader(hsBlob->GetBufferPointer(), hsBlob->GetBufferSize(), nullptr, &hs));
        check(device->CreateDomainShader(dsBlob->GetBufferPointer(), dsBlob->GetBufferSize(), nullptr, &ds));

        D3D11_QUERY_DESC predDesc{D3D11_QUERY_OCCLUSION_PREDICATE, 0};
        ComPtr<ID3D11Predicate> pred;
        check(device->CreatePredicate(&predDesc, &pred));

        context->HSSetShader(hs.Get(), nullptr, 0);
        context->DSSetShader(ds.Get(), nullptr, 0);
        context->SetPredication(pred.Get(), TRUE);

        ComPtr<ID3D11HullShader> savedHs;
        ComPtr<ID3D11DomainShader> savedDs;
        ComPtr<ID3D11Predicate> savedPred;
        BOOL savedPredVal = FALSE;
        context->HSGetShader(&savedHs, nullptr, nullptr);
        context->DSGetShader(&savedDs, nullptr, nullptr);
        context->GetPredication(&savedPred, &savedPredVal);

        context->HSSetShader(nullptr, nullptr, 0);
        context->DSSetShader(nullptr, nullptr, 0);
        context->SetPredication(nullptr, FALSE);

        const float clearZero[4]{0.f, 0.f, 0.f, 0.f};
        context->ClearRenderTargetView(output.Get(), clearZero);
        context->PSSetConstantBuffers(13, 1, bounds.GetAddressOf());
        const auto afterClearDraw = draw(mip.Get());
        expect(afterClearDraw[5], blend(blurred, background[5][3]),
               "TRIANGLELIST draw failed after clearing active HS/DS/Predication");

        context->HSSetShader(savedHs.Get(), nullptr, 0);
        context->DSSetShader(savedDs.Get(), nullptr, 0);
        context->SetPredication(savedPred.Get(), savedPredVal);

        ComPtr<ID3D11HullShader> restoredHs;
        ComPtr<ID3D11DomainShader> restoredDs;
        ComPtr<ID3D11Predicate> restoredPred;
        BOOL restoredPredVal = FALSE;
        context->HSGetShader(&restoredHs, nullptr, nullptr);
        context->DSGetShader(&restoredDs, nullptr, nullptr);
        context->GetPredication(&restoredPred, &restoredPredVal);
        if (restoredHs.Get() != hs.Get() || restoredDs.Get() != ds.Get() ||
            restoredPred.Get() != pred.Get() || !restoredPredVal) {
            throw std::runtime_error("HS/DS/Predication state was not restored");
        }
        context->HSSetShader(nullptr, nullptr, 0);
        context->DSSetShader(nullptr, nullptr, 0);
        context->SetPredication(nullptr, FALSE);
    }

    // Surface normal refraction regression on TmdShellOptics.cso:
    // 1) A tilted normal map (normalMode=1, normalScale=1) shifts the refracted scene sample vs normalScale=0.
    // 2) A degenerate mid-gray 0x80808080 placeholder normal texture falls back cleanly to flat (0,0,1).
    {
        const auto shellBlob = load(L"TmdShellOptics.cso");
        ComPtr<ID3D11PixelShader> shellPs;
        check(device->CreatePixelShader(shellBlob->GetBufferPointer(), shellBlob->GetBufferSize(), nullptr, &shellPs));

        const char* shellVsSrc = R"(
            struct Pixel {
                float4 fog : COLOR1;
                float4 position : SV_POSITION;
                float3 local : TEXCOORD0;
                nointerpolation float3 localEye : TEXCOORD1;
                float3 world : TEXCOORD2;
                nointerpolation float3x3 basis : TEXCOORD3;
                float3 normal : TEXCOORD6;
                float2 uv : TEXCOORD7;
                float3 tangent : TEXCOORD8;
                float3 bitangent : TEXCOORD9;
                nointerpolation float3x3 viewBasis : TEXCOORD10;
                nointerpolation float4 clipOrigin : TEXCOORD13;
                nointerpolation float4 clipX : TEXCOORD14;
                nointerpolation float4 clipY : TEXCOORD15;
                nointerpolation float4 clipZ : TEXCOORD16;
            };
            Pixel main(uint vid : SV_VertexID) {
                Pixel o = (Pixel)0;
                float2 p = float2(vid == 1 ? 3.0 : -1.0, vid == 2 ? 3.0 : -1.0);
                o.position = float4(p, 0.5, 1.0);
                o.local = float3(0, 0, 0);
                o.localEye = float3(0, 0, 10);
                o.normal = float3(0, 0, 1);
                o.tangent = float3(1, 0, 0);
                o.bitangent = float3(0, 1, 0);
                o.viewBasis = float3x3(1,0,0, 0,1,0, 0,0,1);
                o.uv = float2(0.5, 0.5);
                return o;
            }
        )";
        ComPtr<ID3DBlob> shellVsBlob;
        ComPtr<ID3D11VertexShader> shellVs;
        check(D3DCompile(shellVsSrc, std::strlen(shellVsSrc), nullptr, nullptr, nullptr, "main", "vs_5_0", 0, 0, &shellVsBlob, nullptr));
        check(device->CreateVertexShader(shellVsBlob->GetBufferPointer(), shellVsBlob->GetBufferSize(), nullptr, &shellVs));

        constexpr UINT sw = 16, sh = 1;
        std::array<Color, sw> gradScene{};
        std::array<float, sw> farDepth{};
        for (UINT i = 0; i < sw; ++i) {
            gradScene[i] = {float(i) / float(sw - 1), 0.25f, 0.5f, 1.f};
            farDepth[i] = 0.9f;
        }
        const auto gradSrv = texture(*device.Get(), gradScene, sw, sh, colorFormat);
        const auto farDepthSrv = texture(*device.Get(), farDepth, sw, sh, DXGI_FORMAT_R32_FLOAT);

        // Tilted tangent-space normal (+X slope: R=230, G=128, B=200) vs degenerate mid-gray (128, 128, 128, 128)
        const std::array<std::uint32_t, 1> tiltedPixel{0x80C880E6u};
        const std::array<std::uint32_t, 1> midGrayPixel{0x80808080u};
        const auto tiltedNormalSrv = texture(*device.Get(), tiltedPixel, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM);
        const auto grayNormalSrv = texture(*device.Get(), midGrayPixel, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM);

        auto shellRtDesc = description(sw, sh, colorFormat);
        shellRtDesc.BindFlags = D3D11_BIND_RENDER_TARGET;
        ComPtr<ID3D11Texture2D> shellRt, shellStage;
        ComPtr<ID3D11RenderTargetView> shellRtv;
        check(device->CreateTexture2D(&shellRtDesc, nullptr, &shellRt));
        check(device->CreateRenderTargetView(shellRt.Get(), nullptr, &shellRtv));
        shellRtDesc.BindFlags = 0;
        shellRtDesc.Usage = D3D11_USAGE_STAGING;
        shellRtDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        check(device->CreateTexture2D(&shellRtDesc, nullptr, &shellStage));

        struct alignas(16) ShellCB {
            float strength[2];
            float size[2];
            float viewport[4];
            float projectionDepth;
            float normalMode;
            float normalScale;
            float pad;
        };

        auto evalShellCenter = [&](ID3D11ShaderResourceView* normalSrv, float normalMode, float normalScale) {
            ShellCB cb{{1.f, 0.f}, {float(sw), float(sh)}, {0.f, 0.f, float(sw), float(sh)}, 0.f, normalMode, normalScale, 0.f};
            D3D11_BUFFER_DESC cbd{};
            cbd.ByteWidth = sizeof(cb);
            cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            D3D11_SUBRESOURCE_DATA init{&cb, 0, 0};
            ComPtr<ID3D11Buffer> b10;
            check(device->CreateBuffer(&cbd, &init, &b10));

            const D3D11_VIEWPORT svp{0, 0, float(sw), float(sh), 0, 1};
            context->RSSetViewports(1, &svp);
            context->VSSetShader(shellVs.Get(), nullptr, 0);
            context->PSSetShader(shellPs.Get(), nullptr, 0);
            context->PSSetConstantBuffers(10, 1, b10.GetAddressOf());
            context->PSSetShaderResources(1, 1, &normalSrv);
            ID3D11ShaderResourceView* hiSrvs[]{nullptr, farDepthSrv.Get(), gradSrv.Get()};
            context->PSSetShaderResources(13, 3, hiSrvs);
            ID3D11SamplerState* samps[]{linear.Get(), linear.Get()};
            context->PSSetSamplers(0, 2, samps);
            context->PSSetSamplers(15, 1, linear.GetAddressOf());
            context->OMSetRenderTargets(1, shellRtv.GetAddressOf(), nullptr);
            context->Draw(3, 0);
            context->OMSetRenderTargets(0, nullptr, nullptr);

            context->CopyResource(shellStage.Get(), shellRt.Get());
            D3D11_MAPPED_SUBRESOURCE mapped{};
            check(context->Map(shellStage.Get(), 0, D3D11_MAP_READ, 0, &mapped));
            std::array<Color, sw> row{};
            std::memcpy(row.data(), mapped.pData, sizeof(row));
            context->Unmap(shellStage.Get(), 0);
            return row[8][0];
        };

        const float smoothR = evalShellCenter(tiltedNormalSrv.Get(), 1.f, 0.f);
        const float bumpedR = evalShellCenter(tiltedNormalSrv.Get(), 1.f, 1.f);
        const float grayR = evalShellCenter(grayNormalSrv.Get(), 1.f, 1.f);
        if (!(bumpedR > smoothR + 0.1f)) {
            throw std::runtime_error("TmdShellOptics normal map failed to shift refracted scene sample");
        }
        if (std::abs(grayR - smoothR) > 1e-4f) {
            throw std::runtime_error("TmdShellOptics failed to reject degenerate 0x80808080 mid-gray normal map");
        }
    }

    // CS clustered light sphere-culling, portal/flag filtering, shadow occlusion, grazing chord recovery,
    // and BottleForwardCS DownsampledTexels mip-0 subregion clamping regressions:
    {
        const auto dirCsBlob = load(L"BottleDirectLiquidOnlyCS.cso");
        const auto fwdCsBlob = load(L"BottleForwardCS.cso");
        ComPtr<ID3D11PixelShader> dirCsPs, fwdCsPs;
        check(device->CreatePixelShader(dirCsBlob->GetBufferPointer(), dirCsBlob->GetBufferSize(), nullptr, &dirCsPs));
        check(device->CreatePixelShader(fwdCsBlob->GetBufferPointer(), fwdCsBlob->GetBufferSize(), nullptr, &fwdCsPs));

        const char* bottleVsSrc = R"(
            cbuffer TestRay : register(b0) { float4 RayLocal; };
            struct Pixel {
                float4 fog : COLOR1;
                float4 position : SV_POSITION;
                float3 local : TEXCOORD0;
                nointerpolation float3 localEye : TEXCOORD1;
                float3 world : TEXCOORD2;
                nointerpolation float3x3 basis : TEXCOORD3;
                float3 normal : TEXCOORD6;
                float2 uv : TEXCOORD7;
                float3 tangent : TEXCOORD8;
                float3 bitangent : TEXCOORD9;
                nointerpolation float3x3 viewBasis : TEXCOORD10;
                nointerpolation float4 clipOrigin : TEXCOORD13;
                nointerpolation float4 clipX : TEXCOORD14;
                nointerpolation float4 clipY : TEXCOORD15;
                nointerpolation float4 clipZ : TEXCOORD16;
                float4 sceneFog : COLOR2;
                nointerpolation float fogFade : TEXCOORD17;
            };
            Pixel main(uint vid : SV_VertexID) {
                Pixel o = (Pixel)0;
                float2 uvs[3] = { float2(0.0, 0.0), float2(2.0, 0.0), float2(0.0, 2.0) };
                float2 u = uvs[vid];
                o.position = float4(u * 2.0 - 1.0, 0.35, 1.0);
                // Smoothly vary local across the triangle so selectFrontShell cross(ddx, ddy) faces -Y (towards localEye)
                o.local = RayLocal.xyz + float3((u.x - 0.5) * 0.2, 0.0, (0.5 - u.y) * 0.2);
                o.localEye = float3(0.0, -40.0, RayLocal.z);
                o.world = o.local;
                o.basis = float3x3(1,0,0, 0,1,0, 0,0,1);
                o.viewBasis = float3x3(1,0,0, 0,0,1, 0,1,0);
                o.normal = normalize(float3(RayLocal.w, -1.0, 0.0));
                o.tangent = float3(1, 0, 0);
                o.bitangent = float3(0, 0, 1);
                o.uv = float2(0.5, 0.5);
                o.clipOrigin = float4(0, 0, 10, 40);
                o.clipX = float4(2.0, 0, 0, 0);
                o.clipY = float4(0, 0, 0.02, 1.0);
                o.clipZ = float4(0, 2.0, 0, 0);
                o.fog = float4(0, 0, 0, 0);
                o.sceneFog = float4(0, 0, 0, 0);
                o.fogFade = 1.0;
                return o;
            }
        )";
        ComPtr<ID3DBlob> bottleVsBlob;
        ComPtr<ID3D11VertexShader> bottleVs;
        check(D3DCompile(bottleVsSrc, std::strlen(bottleVsSrc), nullptr, nullptr, nullptr, "main", "vs_5_0", 0, 0, &bottleVsBlob, nullptr));
        check(device->CreateVertexShader(bottleVsBlob->GetBufferPointer(), bottleVsBlob->GetBufferSize(), nullptr, &bottleVs));

        struct alignas(16) V4 { float x, y, z, w; };
        struct alignas(16) U4 { std::uint32_t x, y, z, w; };
        struct alignas(16) BottleCB {
            V4 Eye, Plane, Wave, Detail, LiquidColor, GlassColor;
            V4 Rings[16];
            V4 Bounds, Refraction, Viewport, BubbleInfo;
            V4 Bubbles[64];
            V4 WetInfo, WetFilm[64], CavityPlanes[16], SurfaceBubbles[64], SurfacePop[16];
            V4 TunedModes[3], TunedInfo, RippleWeights, EffectWeights[5];
            V4 Appearance, ViscousSurface, AuthoredSpec, LiquidMaterial, LiquidTextureRect;
            V4 LiquidAnimation, LiquidEffects, LiquidIndependentAnimation, LiquidTexturePlane;
            V4 FittingPosition, FittingColor, FittingRows[3], EmissionColor, TraceSettings;
            V4 VisualLight, VisualSurface, RusticMapping;
        };
        struct alignas(16) CSLightGPU {
            float color[3]; float fade;
            float radius, invRadius, fadeZone, sizeBias;
            float positionWS[4];
            std::uint32_t roomFlags[4];
            std::uint32_t flags, shadowIndex, localShadowIndex, pad;
        };
        struct alignas(16) CSLocalShadowGPU {
            float projection[16];
            float parameters[4], spot[4], origin[4];
        };

        auto makeConstBuf = [&](const void* data, UINT bytes) {
            D3D11_BUFFER_DESC bd{};
            bd.ByteWidth = (bytes + 15u) & ~15u;
            bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            std::vector<std::uint8_t> zeros;
            D3D11_SUBRESOURCE_DATA sd{};
            if (data) sd.pSysMem = data;
            else { zeros.assign(bd.ByteWidth, 0); sd.pSysMem = zeros.data(); }
            ComPtr<ID3D11Buffer> b;
            check(device->CreateBuffer(&bd, &sd, &b));
            return b;
        };
        auto makeStructSrv = [&](const void* data, UINT stride, UINT count) {
            D3D11_BUFFER_DESC bd{};
            bd.ByteWidth = stride * count;
            bd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
            bd.StructureByteStride = stride;
            D3D11_SUBRESOURCE_DATA sd{data, 0, 0};
            ComPtr<ID3D11Buffer> b;
            check(device->CreateBuffer(&bd, &sd, &b));
            D3D11_SHADER_RESOURCE_VIEW_DESC vd{};
            vd.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
            vd.Buffer.NumElements = count;
            ComPtr<ID3D11ShaderResourceView> srv;
            check(device->CreateShaderResourceView(b.Get(), &vd, &srv));
            return srv;
        };

        constexpr UINT bw = 16, bh = 1;
        auto rtDesc = description(bw, bh, colorFormat);
        rtDesc.BindFlags = D3D11_BIND_RENDER_TARGET;
        ComPtr<ID3D11Texture2D> brt, bstage;
        ComPtr<ID3D11RenderTargetView> brtv;
        check(device->CreateTexture2D(&rtDesc, nullptr, &brt));
        check(device->CreateRenderTargetView(brt.Get(), nullptr, &brtv));
        rtDesc.BindFlags = 0;
        rtDesc.Usage = D3D11_USAGE_STAGING;
        rtDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        check(device->CreateTexture2D(&rtDesc, nullptr, &bstage));

        const std::array<std::uint32_t, 1> whiteTex{0x80FF8080u};
        const auto dummy2dSrv = texture(*device.Get(), whiteTex, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM);

        std::array<std::uint32_t, 64> glassWords{};
        float oneF = 1.f;
        glassWords[23] = 1u;
        std::memcpy(&glassWords[40], &oneF, 4);
        std::memcpy(&glassWords[41], &oneF, 4);
        const auto cbGlass9 = makeConstBuf(glassWords.data(), sizeof(glassWords));

        std::array<std::uint32_t, 1024> csShared{};
        V4 camData{5000.f, 1.f, 0.f, 0.f};
        V4 bufDim{float(bw), float(bh), 1.f / bw, 1.f / bh};
        std::memcpy(&csShared[0], &camData, 16);
        std::memcpy(&csShared[4], &bufDim, 16);
        csShared[11] = 1u; csShared[19] = 1u; csShared[23] = 1u;
        std::memcpy(&csShared[36], &oneF, 4);
        std::memcpy(&csShared[37], &oneF, 4);
        std::memcpy(&csShared[40], &oneF, 4);
        std::memcpy(&csShared[41], &oneF, 4);
        const auto cbShared5 = makeConstBuf(csShared.data(), sizeof(csShared));

        std::array<std::uint32_t, 1024> csFeatures{};
        U4 clusterSize{1, 1, 1, 0};
        std::memcpy(&csFeatures[0], &clusterSize, 16);
        std::memcpy(&csFeatures[4], &oneF, 4);
        std::memcpy(&csFeatures[5], &oneF, 4);
        std::memcpy(&csFeatures[6], &oneF, 4);
        const auto cbFeat6 = makeConstBuf(csFeatures.data(), sizeof(csFeatures));

        struct alignas(16) CSLayoutCB {
            U4 lightLayout, sceneLayout, linearLayout, legacyGamma, mults, openLayout;
        } csLayout{{1, 5, 2, 0}, {0, 1, 11, 19}, {0, 0, 0, 0}, {0, 0, 0, 0}, {4, 5, 6, 0}, {0, 0, 36, 37}};
        const auto cbLayout11 = makeConstBuf(&csLayout, sizeof(csLayout));
        const auto cbZero = makeConstBuf(nullptr, 512);

        std::array<std::uint32_t, 92 * 4> strictWords{};
        strictWords[1] = 5u; // active interior room = 5
        const auto cbStrict3 = makeConstBuf(strictWords.data(), sizeof(strictWords));

        CSLocalShadowGPU localShadow{};
        localShadow.projection[0] = localShadow.projection[5] = localShadow.projection[10] = localShadow.projection[15] = 1.f;
        localShadow.parameters[0] = 2.f; // dual paraboloid
        localShadow.parameters[1] = 300.f;
        localShadow.parameters[2] = 0.001f;
        localShadow.parameters[3] = 1.f;
        localShadow.spot[0] = 1.f;
        localShadow.origin[1] = -20.f;
        localShadow.origin[2] = 8.f;
        const auto srvLocalShadow = makeStructSrv(&localShadow, sizeof(localShadow), 1);

        auto makeShadowDepthArray = [&](float depthVal) {
            D3D11_TEXTURE2D_DESC td{};
            td.Width = 8; td.Height = 16; td.MipLevels = 1; td.ArraySize = 1;
            td.Format = DXGI_FORMAT_R32_FLOAT; td.SampleDesc.Count = 1;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            std::array<float, 8 * 16> vals{};
            vals.fill(depthVal);
            D3D11_SUBRESOURCE_DATA sub{vals.data(), 8 * 4, 0};
            ComPtr<ID3D11Texture2D> tex;
            ComPtr<ID3D11ShaderResourceView> srv;
            check(device->CreateTexture2D(&td, &sub, &tex));
            D3D11_SHADER_RESOURCE_VIEW_DESC vd{};
            vd.Format = td.Format;
            vd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
            vd.Texture2DArray.MipLevels = 1;
            vd.Texture2DArray.ArraySize = 1;
            check(device->CreateShaderResourceView(tex.Get(), &vd, &srv));
            return srv;
        };
        const auto shadowLitSrv = makeShadowDepthArray(0.99f);
        const auto shadowOccSrv = makeShadowDepthArray(0.001f);

        auto makeBaseBottle = [&](bool forward) {
            BottleCB b{};
            b.Eye = {0.f, 0.f, 0.f, float(128u | 4u)};
            b.Plane = {0.f, 0.f, 1.f, 14.f};
            b.LiquidColor = {0.8f, 0.2f, 0.25f, 1.2f};
            b.GlassColor = {0.8f, 0.85f, 0.9f, 1.f};
            b.Rings[0] = {0.f, 3.0f, 0.f, 0.f};
            b.Rings[1] = {12.f, 3.0f, 0.f, 0.f};
            b.Rings[2] = {20.f, 0.45f, 0.f, 0.f}; // narrow neck for grazing chord test
            b.Bounds = {0.f, 20.f, 3.0f, 3.f};
            b.Viewport = {0.f, 0.f, float(bw), float(bh)};
            b.BubbleInfo = {0.f, 0.f, 1.f, 0.f};
            for (int i = 0; i < 5; ++i) b.EffectWeights[i] = {1.f, 1.f, 1.f, 1.f};
            b.AuthoredSpec = {0.5f, 0.5f, 0.5f, 32.f};
            b.LiquidTextureRect = {0.f, 0.f, 1.f, 1.f};
            b.LiquidAnimation = {0.f, 0.f, 1.f, 1.f};
            if (forward) {
                b.Refraction = {1.f, float(bw), float(bh), 24.f};
                b.Appearance = {0.25f, 0.f, 0.f, 1.f}; // disable liquid lens so glass shift drives horizontal tap
                b.TraceSettings = {48.f, 0.f, 0.f, 0.f};
            } else {
                b.Appearance = {0.f, 1.f, 1.f, 1.f};
                b.TraceSettings = {24.f, 0.f, 0.f, 0.f}; // coarseOpaque -> 8 steps
            }
            return b;
        };

        auto evalDirectCS = [&](const std::vector<CSLightGPU>& lightsVec, ID3D11ShaderResourceView* shDepth, V4 rayLocal, const BottleCB* customBottle = nullptr) {
            const auto defaultBottle = makeBaseBottle(false);
            const auto& cbBottle = customBottle ? *customBottle : defaultBottle;
            const auto cb10 = makeConstBuf(&cbBottle, sizeof(cbBottle));
            const auto cbRay0 = makeConstBuf(&rayLocal, sizeof(rayLocal));
            std::vector<std::uint32_t> listIdx(lightsVec.size());
            for (std::size_t i = 0; i < lightsVec.size(); ++i) listIdx[i] = static_cast<std::uint32_t>(i);
            U4 gridCell{0u, static_cast<std::uint32_t>(lightsVec.size()), 0u, 0u};
            const auto s35 = makeStructSrv(lightsVec.data(), sizeof(CSLightGPU), static_cast<UINT>(lightsVec.size()));
            const auto s36 = makeStructSrv(listIdx.data(), 4, static_cast<UINT>(listIdx.size()));
            const auto s37 = makeStructSrv(&gridCell, 16, 1);

            const float clear[4]{0.f, 0.f, 0.f, 0.f};
            context->ClearRenderTargetView(brtv.Get(), clear);
            const D3D11_VIEWPORT bvp{0, 0, float(bw), float(bh), 0, 1};
            context->RSSetViewports(1, &bvp);
            context->RSSetState(raster.Get());
            context->OMSetBlendState(nullptr, nullptr, ~0u);
            context->OMSetDepthStencilState(nullptr, 0);
            context->VSSetShader(bottleVs.Get(), nullptr, 0);
            context->VSSetConstantBuffers(0, 1, cbRay0.GetAddressOf());
            context->PSSetShader(dirCsPs.Get(), nullptr, 0);
            ID3D11Buffer* cbs[12]{
                cbZero.Get(), cbZero.Get(), cbZero.Get(), cbStrict3.Get(),
                cbZero.Get(), cbShared5.Get(), cbFeat6.Get(), cbZero.Get(),
                cbZero.Get(), cbGlass9.Get(), cb10.Get(), cbLayout11.Get()
            };
            context->PSSetConstantBuffers(0, 12, cbs);
            ID3D11ShaderResourceView* lowSrvs[14]{};
            lowSrvs[0] = dummy2dSrv.Get(); lowSrvs[1] = dummy2dSrv.Get(); lowSrvs[13] = dummy2dSrv.Get();
            context->PSSetShaderResources(0, 14, lowSrvs);
            ID3D11ShaderResourceView* csSrvs[3]{s35.Get(), s36.Get(), s37.Get()};
            context->PSSetShaderResources(35, 3, csSrvs);
            context->PSSetShaderResources(40, 1, srvLocalShadow.GetAddressOf());
            context->PSSetShaderResources(42, 1, &shDepth);
            ID3D11SamplerState* samps[16]{};
            for (auto& s : samps) s = linear.Get();
            context->PSSetSamplers(0, 16, samps);
            context->OMSetRenderTargets(1, brtv.GetAddressOf(), nullptr);
            context->Draw(3, 0);
            context->OMSetRenderTargets(0, nullptr, nullptr);

            context->CopyResource(bstage.Get(), brt.Get());
            D3D11_MAPPED_SUBRESOURCE mapped{};
            check(context->Map(bstage.Get(), 0, D3D11_MAP_READ, 0, &mapped));
            std::array<Color, bw> row{};
            std::memcpy(row.data(), mapped.pData, sizeof(row));
            context->Unmap(bstage.Get(), 0);
            return row[8];
        };

        CSLightGPU activeLight{};
        activeLight.color[0] = 2.5f; activeLight.color[1] = 1.8f; activeLight.color[2] = 1.2f;
        activeLight.fade = 1.f;
        activeLight.radius = 220.f; activeLight.invRadius = 1.f / 220.f;
        activeLight.fadeZone = 0.02f; activeLight.sizeBias = 1.f;
        activeLight.positionWS[0] = 0.f; activeLight.positionWS[1] = -20.f; activeLight.positionWS[2] = 8.f; activeLight.positionWS[3] = 1.f;
        activeLight.flags = 16u; activeLight.localShadowIndex = 0u;

        std::vector<CSLightGPU> cleanCluster{activeLight};
        std::vector<CSLightGPU> noisyCluster{activeLight};
        // Add out-of-range shadow casters, disabled in-range light (512), zero-fade light, and portal-culled light (flags=1, roomMask=0)
        for (int k = 0; k < 12; ++k) {
            CSLightGPU out = activeLight;
            out.radius = 60.f; out.invRadius = 1.f / 60.f;
            out.positionWS[0] = 240.f + float(k * 15);
            noisyCluster.push_back(out);
        }
        CSLightGPU disabledInRange = activeLight;
        disabledInRange.flags = 512u;
        noisyCluster.push_back(disabledInRange);
        CSLightGPU zeroFadeInRange = activeLight;
        zeroFadeInRange.fade = 0.f;
        noisyCluster.push_back(zeroFadeInRange);
        CSLightGPU portalRejected = activeLight;
        portalRejected.flags = 1u; // room 5 bit is 0 in roomFlags
        noisyCluster.push_back(portalRejected);

        const Color litClean = evalDirectCS(cleanCluster, shadowLitSrv.Get(), {0.f, -2.9f, 8.f, 0.f});
        const Color litNoisy = evalDirectCS(noisyCluster, shadowLitSrv.Get(), {0.f, -2.9f, 8.f, 0.f});
        const Color occClean = evalDirectCS(cleanCluster, shadowOccSrv.Get(), {0.f, -2.9f, 8.f, 0.f});
        expect(litNoisy, litClean, "Out-of-range/disabled/portal-rejected CS lights changed BottleDirectLiquidOnlyCS output");
        if (!(litClean[0] > occClean[0] + 0.05f && litClean[3] > 0.99f)) {
            throw std::runtime_error("CS local shadow occlusion failed in BottleDirectLiquidOnlyCS");
        }

        // Grazing thin-neck chord recovery under coarseOpaque (8 steps):
        // At z=19.5 neck radius is ~0.60; ray at x=0.46 grazes a chord shorter than one coarse step across the 20-unit sphere.
        const Color grazingNeck = evalDirectCS(cleanCluster, shadowLitSrv.Get(), {0.46f, -0.35f, 12.5f, 0.f});
        if (!(grazingNeck[3] > 0.95f)) {
            throw std::runtime_error("BottleDirectLiquidOnlyCS coarseOpaque failed to recover thin liquid chord");
        }

        // Analytical w=2 ellipse cavity test (X scaled by 0.5 -> half-width 1.5 instead of 3.0):
        {
            auto ellipseBottle = makeBaseBottle(false);
            ellipseBottle.CavityPlanes[0] = {2.0f, 0.0f, 1.0f, 2.0f}; // rx = 0.5 * 3.0 = 1.5
            ellipseBottle.CavityPlanes[1] = {0.0f, 1.0f, 0.0f, 0.0f}; // ry = 1.0 * 3.0 = 3.0
            const Color insideEllipse = evalDirectCS(cleanCluster, shadowLitSrv.Get(), {0.0f, -2.9f, 8.0f, 0.0f}, &ellipseBottle);
            const Color outsideEllipse = evalDirectCS(cleanCluster, shadowLitSrv.Get(), {2.2f, -1.5f, 8.0f, 0.0f}, &ellipseBottle);
            if (!(insideEllipse[3] > 0.99f && outsideEllipse[3] < 0.05f)) {
                throw std::runtime_error("BottleDirectLiquidOnlyCS w=2 analytical ellipse cavity bounds failed");
            }
        }

        // Textured liquid distance weight (effectWeight(12)) & single-chart LOD convergence test:
        {
            auto texBottle = makeBaseBottle(false);
            texBottle.Eye.w = float(128u | 4u | 1u);
            texBottle.LiquidMaterial = {0.f, 1.f, 10.f, 0.f};
            const Color texOn = evalDirectCS(cleanCluster, shadowLitSrv.Get(), {0.0f, -2.9f, 8.0f, 0.0f}, &texBottle);
            texBottle.EffectWeights[3].x = 0.f; // effectWeight(12) == 0 -> pure LiquidColor tint
            const Color texFaded = evalDirectCS(cleanCluster, shadowLitSrv.Get(), {0.0f, -2.9f, 8.0f, 0.0f}, &texBottle);
            expect(texFaded, litClean, "effectWeight(12)=0 textured liquid did not match untextured LiquidColor");
            if (!std::isfinite(texOn[0]) || !(texOn[3] > 0.99f)) {
                throw std::runtime_error("Textured liquid evaluation produced invalid output");
            }
        }

        // BottleForwardCS DownsampledTexels (b13) mip-0 subregion clamping regression:
        {
            std::array<Color, bw> poisonedScene{};
            std::array<float, bw> farSceneDepth{};
            for (UINT x = 0; x < bw; ++x) {
                const bool insideSubregion = (x >= 4 && x <= 11);
                poisonedScene[x] = insideSubregion ? Color{0.25f, 0.45f, 0.65f, 1.f} : Color{500.f, 500.f, 500.f, 1.f};
                farSceneDepth[x] = 0.95f;
            }
            const auto poisonedSceneSrv = texture(*device.Get(), poisonedScene, bw, bh, colorFormat);
            const auto farSceneDepthSrv = texture(*device.Get(), farSceneDepth, bw, bh, DXGI_FORMAT_R32_FLOAT);

            const auto cbFwd = makeBaseBottle(true);
            const auto cb10 = makeConstBuf(&cbFwd, sizeof(cbFwd));
            const V4 tiltedRay{0.f, -2.9f, 16.f, -1.2f}; // dry glass pixel with strong -X normal shift
            const auto cbRay0 = makeConstBuf(&tiltedRay, sizeof(tiltedRay));
            const std::array<int, 4> fullB12{0, 0, int(bw) - 1, 0};
            const std::array<int, 4> subB13{4, 0, 11, 0};
            const auto cb12 = makeConstBuf(fullB12.data(), sizeof(fullB12));
            const auto cb13 = makeConstBuf(subB13.data(), sizeof(subB13));

            U4 emptyGrid{0u, 0u, 0u, 0u};
            std::uint32_t zeroIdx = 0;
            const auto s35 = makeStructSrv(&activeLight, sizeof(CSLightGPU), 1);
            const auto s36 = makeStructSrv(&zeroIdx, 4, 1);
            const auto s37 = makeStructSrv(&emptyGrid, 16, 1);

            const float clear[4]{0.f, 0.f, 0.f, 0.f};
            context->ClearRenderTargetView(brtv.Get(), clear);
            context->VSSetShader(bottleVs.Get(), nullptr, 0);
            context->VSSetConstantBuffers(0, 1, cbRay0.GetAddressOf());
            context->PSSetShader(fwdCsPs.Get(), nullptr, 0);
            ID3D11Buffer* cbs[14]{
                cbZero.Get(), cbZero.Get(), cbZero.Get(), cbStrict3.Get(),
                cbZero.Get(), cbShared5.Get(), cbFeat6.Get(), cbZero.Get(),
                cbZero.Get(), cbGlass9.Get(), cb10.Get(), cbLayout11.Get(),
                cb12.Get(), cb13.Get()
            };
            context->PSSetConstantBuffers(0, 14, cbs);
            ID3D11ShaderResourceView* srvs[16]{};
            srvs[0] = dummy2dSrv.Get(); srvs[1] = dummy2dSrv.Get();
            srvs[12] = poisonedSceneSrv.Get(); srvs[13] = dummy2dSrv.Get();
            srvs[14] = farSceneDepthSrv.Get(); srvs[15] = poisonedSceneSrv.Get();
            context->PSSetShaderResources(0, 16, srvs);
            ID3D11ShaderResourceView* csSrvs[3]{s35.Get(), s36.Get(), s37.Get()};
            context->PSSetShaderResources(35, 3, csSrvs);
            context->OMSetRenderTargets(1, brtv.GetAddressOf(), nullptr);
            context->Draw(3, 0);
            context->OMSetRenderTargets(0, nullptr, nullptr);

            context->CopyResource(bstage.Get(), brt.Get());
            D3D11_MAPPED_SUBRESOURCE mapped{};
            check(context->Map(bstage.Get(), 0, D3D11_MAP_READ, 0, &mapped));
            std::array<Color, bw> row{};
            std::memcpy(row.data(), mapped.pData, sizeof(row));
            context->Unmap(bstage.Get(), 0);
            for (UINT x = 5; x <= 10; ++x) {
                if (!std::isfinite(row[x][0]) || row[x][0] > 5.f || row[x][1] > 5.f || row[x][2] > 5.f) {
                    throw std::runtime_error("BottleForwardCS leaked uncopied mip-0 texel outside DownsampledTexels subregion");
                }
            }
        }

        // BottleDirectLiquidOnlyVanilla (Skyking/direct-liquid path on Vanilla & ENB) vs BottleImmediate parity:
        {
            const auto dirVanillaBlob = load(L"BottleDirectLiquidOnlyVanilla.cso");
            const auto immBlob = load(L"BottleImmediate.cso");
            ComPtr<ID3D11PixelShader> dirVanillaPs, immPs;
            check(device->CreatePixelShader(dirVanillaBlob->GetBufferPointer(), dirVanillaBlob->GetBufferSize(), nullptr, &dirVanillaPs));
            check(device->CreatePixelShader(immBlob->GetBufferPointer(), immBlob->GetBufferSize(), nullptr, &immPs));

            auto skykingBottle = makeBaseBottle(false);
            skykingBottle.Eye = {0.f, 0.f, 0.f, float(1u | 2u | 8u)}; // vanilla/ENB flags (no CS bit 4, no pre-exposed bit 128)
            skykingBottle.Appearance = {0.28f, 1.f, 1.f, 0.f}; // Skyking: glassOpacity=0.28, liquid_only=1, liquid_opacity=1
            skykingBottle.LiquidMaterial = {0.f, 1.f, 13.57f, 16.f}; // textured bulk slosh
            skykingBottle.LiquidEffects = {3.0f, 0.f, 0.f, 0.f}; // Skyking liquid_emission=3.0
            skykingBottle.EmissionColor = {0.61f, 0.f, 0.58f, 1.f};
            skykingBottle.GlassColor = {0.8f, 0.85f, 0.9f, 1.f};

            auto runPs = [&](ID3D11PixelShader* ps) {
                const auto cb10 = makeConstBuf(&skykingBottle, sizeof(skykingBottle));
                const V4 ray{0.f, -2.9f, 8.f, 0.f};
                const auto cbRay0 = makeConstBuf(&ray, sizeof(ray));
                const float clear[4]{0.f, 0.f, 0.f, 0.f};
                context->ClearRenderTargetView(brtv.Get(), clear);
                const D3D11_VIEWPORT bvp{0, 0, float(bw), float(bh), 0, 1};
                context->RSSetViewports(1, &bvp);
                context->RSSetState(raster.Get());
                context->OMSetBlendState(nullptr, nullptr, ~0u);
                context->OMSetDepthStencilState(nullptr, 0);
                context->VSSetShader(bottleVs.Get(), nullptr, 0);
                context->VSSetConstantBuffers(0, 1, cbRay0.GetAddressOf());
                context->PSSetShader(ps, nullptr, 0);
                ID3D11Buffer* cbs[11]{
                    cbZero.Get(), cbZero.Get(), cbZero.Get(), cbZero.Get(),
                    cbZero.Get(), cbZero.Get(), cbZero.Get(), cbZero.Get(),
                    cbZero.Get(), nullptr, cb10.Get()
                };
                context->PSSetConstantBuffers(0, 11, cbs);
                ID3D11ShaderResourceView* srvs[14]{};
                srvs[0] = dummy2dSrv.Get(); srvs[1] = dummy2dSrv.Get(); srvs[13] = dummy2dSrv.Get();
                context->PSSetShaderResources(0, 14, srvs);
                ID3D11SamplerState* samps[14]{};
                for (auto& s : samps) s = linear.Get();
                context->PSSetSamplers(0, 14, samps);
                context->OMSetRenderTargets(1, brtv.GetAddressOf(), nullptr);
                context->Draw(3, 0);
                context->OMSetRenderTargets(0, nullptr, nullptr);
                context->CopyResource(bstage.Get(), brt.Get());
                D3D11_MAPPED_SUBRESOURCE mapped{};
                check(context->Map(bstage.Get(), 0, D3D11_MAP_READ, 0, &mapped));
                std::array<Color, bw> row{};
                std::memcpy(row.data(), mapped.pData, sizeof(row));
                context->Unmap(bstage.Get(), 0);
                return row[8];
            };

            const Color vanOut = runPs(dirVanillaPs.Get());
            const Color immOut = runPs(immPs.Get());
            if (!(vanOut[3] > 0.70f && vanOut[0] > 0.5f)) {
                throw std::runtime_error("BottleDirectLiquidOnlyVanilla produced transparent or dark Skyking liquid");
            }
            expect(vanOut, immOut, "BottleDirectLiquidOnlyVanilla diverged from BottleImmediate for Skyking");
        }
    }
    return 0;
}
catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
