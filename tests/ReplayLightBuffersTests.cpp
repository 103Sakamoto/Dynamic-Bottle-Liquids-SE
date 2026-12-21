#include "ReplayLightBuffers.h"
#include <MinHook.h>
#include <d3d11_1.h>
#include <wrl/client.h>
#include <array>
#include <iostream>
#include <stdexcept>

namespace {
using Microsoft::WRL::ComPtr;

void require(bool condition, const char* message)
{
    if (!condition) {
        throw std::runtime_error(message);
    }
}
}

int main() try
{
    require(MH_Initialize() == MH_OK, "MH_Initialize failed");
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    require(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
                                        D3D11_SDK_VERSION, &device, nullptr, &context)),
            "D3D11CreateDevice(WARP) failed");
    ComPtr<ID3D11DeviceContext1> context1;
    require(SUCCEEDED(context.As(&context1)), "ID3D11DeviceContext1 unavailable");

    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth = 64;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    desc.StructureByteStride = 16;
    ComPtr<ID3D11Buffer> listBuf, gridBuf, otherBuf;
    require(SUCCEEDED(device->CreateBuffer(&desc, nullptr, &listBuf)) &&
            SUCCEEDED(device->CreateBuffer(&desc, nullptr, &gridBuf)) &&
            SUCCEEDED(device->CreateBuffer(&desc, nullptr, &otherBuf)),
            "CreateBuffer failed");

    int freezeCount = 0;
    auto onFreeze = [](void* client) noexcept {
        ++(*static_cast<int*>(client));
    };

    {
        ReplayLightBuffers watch;
        const bool installed = watch.Install(context.Get(), context1.Get());
        require(installed && watch.Available(context.Get()), "ReplayLightBuffers failed to install on native WARP context");

        watch.Arm(listBuf.Get(), gridBuf.Get(), &freezeCount, onFreeze);
        require(watch.Borrowed(), "Watch should report Borrowed after Arm");

        // Unrelated buffer write must not trigger freeze.
        std::array<unsigned, 16> zeros{};
        context->UpdateSubresource(otherBuf.Get(), 0, nullptr, zeros.data(), 0, 0);
        require(freezeCount == 0 && watch.Borrowed(), "Unrelated buffer write triggered freeze");

        // Writing to a watched buffer must trigger freeze exactly once and disarm.
        context->UpdateSubresource(listBuf.Get(), 0, nullptr, zeros.data(), 0, 0);
        require(freezeCount == 1 && !watch.Borrowed(), "Watched buffer write did not freeze and disarm");

        // Subsequent writes while disarmed must not trigger freeze.
        context->UpdateSubresource(gridBuf.Get(), 0, nullptr, zeros.data(), 0, 0);
        require(freezeCount == 1, "Disarmed watch triggered spurious freeze");

        // Re-arm and test Disarm().
        watch.Arm(listBuf.Get(), gridBuf.Get(), &freezeCount, onFreeze);
        require(watch.Borrowed(), "Watch failed to re-arm");
        watch.Disarm();
        require(!watch.Borrowed(), "Watch stayed armed after Disarm");
        context->UpdateSubresource(gridBuf.Get(), 0, nullptr, zeros.data(), 0, 0);
        require(freezeCount == 1, "Write after Disarm triggered freeze");

        // Leave armed on scope exit so ~ReplayLightBuffers() must clear Hooks::installed safely.
        watch.Arm(listBuf.Get(), gridBuf.Get(), &freezeCount, onFreeze);
    }

    // D3D11 writes after ReplayLightBuffers destruction must not touch a dangling installed pointer.
    std::array<unsigned, 16> postDestroy{};
    context->UpdateSubresource(listBuf.Get(), 0, nullptr, postDestroy.data(), 0, 0);
    require(freezeCount == 1, "Destroyed ReplayLightBuffers still fired freeze callback");

    std::cout << "PASS: ReplayLightBuffers WARP install, fast-path, freeze trigger, disarm, and destructor cleanup tests\n";
    return 0;
}
catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
