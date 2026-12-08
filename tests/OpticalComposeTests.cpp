#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <array>
#include <cmath>
#include <cstring>
#include <iostream>
#include <iterator>
#include <stdexcept>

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
    return 0;
}
catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
