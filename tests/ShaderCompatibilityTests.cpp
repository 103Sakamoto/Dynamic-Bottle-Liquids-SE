#include "ShaderCompatibility.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace {
void require(bool condition, const char* message)
{
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void writeFile(const std::filesystem::path& path, std::string_view text)
{
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out.exceptions(std::ios::failbit | std::ios::badbit);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
}

struct TempDir {
    std::filesystem::path path;
    explicit TempDir(std::filesystem::path p) : path(std::move(p))
    {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
        std::filesystem::create_directories(path);
    }
    ~TempDir()
    {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

void testCommunityPreExposedUnicodePath()
{
    // Include non-ASCII characters to verify wide-path ID3DInclude handling.
    TempDir dir(std::filesystem::path(L"compat-fixture-\u30c6\u30b9\u30c8-cs"));
    writeFile(dir.path / "Common/SharedData.hlsli", R"(
namespace SharedData {
    static const uint TonemapOwnerPostProcessing = 1;
    struct LinearLightingSettings {
        float pointLightMult;
        float directionalLightMult;
        float ambientMult;
        float pad;
    };
    struct LightLimitFixSettings {
        uint4 ClusterSize;
    };
    cbuffer SharedData : register(b5) {
        float4 CameraData;
        float4 BufferDim;
        bool InInterior; float3 pad0;
        float4 pad1;
        float3 pad2; float MipBias;
        float3 pad3; uint TonemapOwner;
        float4 pad4[4];
        float PreExposure;
        float RcpPreExposure;
        float2 pad5;
    };
    cbuffer FeatureData : register(b6) {
        LightLimitFixSettings lightLimitFixSettings;
        LinearLightingSettings linearLightingSettings;
    };
}
)");
    writeFile(dir.path / "Lighting.hlsl", R"(
#include "Common/SharedData.hlsli"
namespace LightLimitFix {
    namespace LightFlags {
        static const uint PortalStrict = 1;
        static const uint Shadow = 2;
        static const uint LocalShadow = 16;
        static const uint Disabled = 512;
        static const uint InverseSquare = 1024;
        static const uint Linear = 2048;
    }
    struct Light {
        float3 color; float fade;
        float radius, invRadius, fadeZone, sizeBias;
        float4 positionWS;
        uint4 roomFlags;
        uint lightFlags, shadowLightIndex, localShadowIndex, pad;
    };
    struct LightGrid { uint offset; uint lightCount; uint2 pad; };
    struct LocalShadow {
        column_major float4x4 ShadowProj;
        float4 Params;
        float4 Params2;
        float4 Origin;
    };
    cbuffer StrictLightData : register(b3) {
        uint NumStrictLights;
        int RoomIndex;
        uint ShadowBitMask;
        uint StrictPad;
        Light StrictLights[15];
    };
    StructuredBuffer<Light> lights : register(t35);
    StructuredBuffer<uint> lightList : register(t36);
    StructuredBuffer<LightGrid> lightGrid : register(t37);
    StructuredBuffer<LocalShadow> LocalShadows : register(t40);
    Texture2DArray<float> LocalShadowMaps : register(t42);
}
float4 main(float4 p : SV_Position) : SV_Target { return 0; }
)");

    const auto scene = ShaderCompatibility::ProbeSceneColor(dir.path);
    require(scene.flag == 128 && scene.slot == 5 && scene.firstRegister == 0 && scene.IsDefaultLayout(),
            "Failed to probe CS PreExposed scene color over Unicode path");

    const auto clustered = ShaderCompatibility::ProbeClusteredLighting(dir.path);
    require(clustered.has_value(), "Failed to probe CS PreExposed clustered lighting");
    require(clustered->parameters.layout[2] == static_cast<unsigned>(ShaderCompatibility::LightEncoding::PreExposed),
            "Unexpected CS light encoding");
    require(clustered->shadowStride == 112 && clustered->shadowSlots[0] == 40 && clustered->shadowSlots[1] == 42,
            "Failed to probe CS LocalShadows layout");
}

void testOpenShadersAndDriftedFallback()
{
    TempDir dir(std::filesystem::path(L"compat-fixture-\u30c6\u30b9\u30c8-open"));
    writeFile(dir.path / "Common/SharedData.hlsli", R"(
namespace SharedData {
    struct LinearLightingSettings {
        uint enableLinearLighting;
        uint enableACEScg;
        uint isDirLightLinear;
        float dirLightMult;
        float diffuseGamma;
        float ambientMult;
        float2 pad;
    };
    struct LightLimitFixSettings {
        uint4 ClusterSize;
        uint ClusteredLightCount;
        uint3 pad;
    };
    struct CSUtilitySettings {
        float pointLightMult;
        float directionalLightMult;
        float ambientLightMult;
        float linearPointLightMult;
    };
    cbuffer SharedData : register(b5) {
        float4 CameraData;
        float4 BufferDim;
        bool InInterior; float3 pad0;
    };
    cbuffer FeatureData : register(b6) {
        float4 featurePad0[10];
        LinearLightingSettings linearLightingSettings;
        LightLimitFixSettings lightLimitFixSettings;
        CSUtilitySettings csUtilitySettings;
    };
}
)");
    writeFile(dir.path / "DBL/OpenShaders225DBL.hlsli", R"(
Texture2D<float4> DBLOpenTransmission : register(t115);
StructuredBuffer<float4> DBLOpenPoint : register(t116);
float DBLOpenPointTransmission(float3 pos, float r, int2 px) {
    return DBLOpenTransmission.Load(int3(px, 0)).r + DBLOpenPoint[0].x;
}
)");
    writeFile(dir.path / "Lighting.hlsl", R"(
#include "Common/SharedData.hlsli"
#include "DBL/OpenShaders225DBL.hlsli"
namespace LightLimitFix {
    namespace LightFlags {
        static const uint PortalStrict = 1;
        static const uint Shadow = 2;
        static const uint Disabled = 512;
        static const uint InverseSquare = 1024;
        static const uint Linear = 2048;
    }
    struct Light {
        float3 color; float fade;
        float radius, invRadius, fadeZone, sizeBias;
        float4 positionWS[2];
        uint4 roomFlags;
        uint lightFlags, shadowMapIndex, pad0, pad1;
    };
    struct LightGrid { uint offset; uint lightCount; uint2 pad; };
    struct Shadow {
        column_major float4x4 ShadowProj;
        column_major float4x4 InvShadowProj;
        float4 ShadowLightParam;
        float4 AtlasRect;
        float4 FadeParam;
    };
    cbuffer StrictLightData : register(b3) {
        uint NumStrictLights;
        int RoomIndex;
        uint ShadowBitMask;
        uint StrictPad;
        Light StrictLights[15];
    };
    StructuredBuffer<Light> lights : register(t35);
    StructuredBuffer<uint> lightList : register(t36);
    StructuredBuffer<LightGrid> lightGrid : register(t37);
    StructuredBuffer<Shadow> Shadows : register(t41);
    Texture2DArray<float> ShadowMaps : register(t42);
    Texture2D<float> ShadowAtlasTex : register(t43);
}
float4 main(float4 p : SV_Position) : SV_Target {
    return DBLOpenPointTransmission(0, 1, int2(p.xy)) + LightLimitFix::ShadowAtlasTex.Load(int3(0, 0, 0));
}
)");

    const auto scene = ShaderCompatibility::ProbeSceneColor(dir.path);
    require(scene.flag == 256 && scene.slot == 6 && scene.IsDefaultLayout(),
            "Failed to probe Open Shaders linear scene color");

    const auto clustered = ShaderCompatibility::ProbeClusteredLighting(dir.path);
    require(clustered.has_value(), "Failed to probe Open Shaders clustered lighting");
    require(clustered->parameters.layout[2] == static_cast<unsigned>(ShaderCompatibility::LightEncoding::Open),
            "Unexpected Open Shaders light encoding");
    require(clustered->shadowStride == 176 && clustered->shadowSlots[2] == 43,
            "Failed to probe Open Shaders shadow atlas layout");

    const auto receiver = ShaderCompatibility::ProbeOpenReceiver(dir.path);
    require(receiver.has_value() && *receiver == 43, "Failed to verify Open Shaders 2.25 receiver overlay");

    // Break a struct offset and confirm safe fallback (nullopt).
    writeFile(dir.path / "Lighting.hlsl", R"(
#include "Common/SharedData.hlsli"
namespace LightLimitFix {
    namespace LightFlags {
        static const uint PortalStrict = 1;
        static const uint Shadow = 2;
        static const uint Disabled = 512;
        static const uint InverseSquare = 1024;
        static const uint Linear = 2048;
    }
    struct Light { float4 drifted; float3 color; float fade; };
}
float4 main() : SV_Target { return 0; }
)");
    require(!ShaderCompatibility::ProbeClusteredLighting(dir.path).has_value(),
            "Drifted light struct was not rejected safely");
}

void testShiftedPreExposureAndZeroOffsetOpenLinear()
{
    TempDir dir(std::filesystem::path(L"compat-fixture-shifted-cs2"));
    // Shift SharedData exposure fields into the second 256-byte window and non-160 offsets.
    writeFile(dir.path / "Common/SharedData.hlsli", R"(
namespace SharedData {
    static const uint TonemapOwnerPostProcessing = 1;
    struct LinearLightingSettings {
        float pointLightMult;
        float directionalLightMult;
        float ambientMult;
        float pad;
    };
    struct LightLimitFixSettings {
        uint4 ClusterSize;
    };
    cbuffer SharedData : register(b5) {
        float4 CameraData;
        float4 BufferDim;
        bool InInterior; float3 pad0;
        float4 pad1[14];
        float3 pad2; uint TonemapOwner;
        float4 pad3[2];
        float PreExposure;
        float RcpPreExposure;
        float MipBias;
        float pad4;
    };
    cbuffer FeatureData : register(b6) {
        LightLimitFixSettings lightLimitFixSettings;
        LinearLightingSettings linearLightingSettings;
    };
}
)");
    writeFile(dir.path / "Lighting.hlsl", R"(
#include "Common/SharedData.hlsli"
namespace LightLimitFix {
    namespace LightFlags {
        static const uint PortalStrict = 1;
        static const uint Shadow = 2;
        static const uint LocalShadow = 16;
        static const uint Disabled = 512;
        static const uint InverseSquare = 1024;
        static const uint Linear = 2048;
    }
    struct Light {
        float3 color; float fade;
        float radius, invRadius, fadeZone, sizeBias;
        float4 positionWS;
        uint4 roomFlags;
        uint lightFlags, shadowLightIndex, localShadowIndex, pad;
    };
    struct LightGrid { uint offset; uint lightCount; uint2 pad; };
    cbuffer StrictLightData : register(b3) {
        uint NumStrictLights;
        int RoomIndex;
        uint ShadowBitMask;
        uint StrictPad;
        Light StrictLights[15];
    };
    StructuredBuffer<Light> lights : register(t35);
    StructuredBuffer<uint> lightList : register(t36);
    StructuredBuffer<LightGrid> lightGrid : register(t37);
}
float4 main(float4 p : SV_Position) : SV_Target { return 0; }
)");

    const auto shiftedScene = ShaderCompatibility::ProbeSceneColor(dir.path);
    require(shiftedScene.flag == 128 && shiftedScene.slot == 5 &&
            shiftedScene.firstRegister == 16 && shiftedScene.packedWords != 0 &&
            !shiftedScene.IsDefaultLayout(),
            "Failed to probe shifted CS 2.x SharedData window and word offsets");
    const unsigned mipWord = shiftedScene.packedWords & 63u;
    const unsigned ownerWord = (shiftedScene.packedWords >> 6u) & 63u;
    const unsigned expWord = (shiftedScene.packedWords >> 12u) & 63u;
    const unsigned rcpWord = (shiftedScene.packedWords >> 18u) & 63u;
    require(ownerWord == 7u && expWord == 16u && rcpWord == 17u && mipWord == 18u,
            "Reflected shifted SharedData word offsets did not match expected registers");

    const auto shiftedClustered = ShaderCompatibility::ProbeClusteredLighting(dir.path);
    require(shiftedClustered.has_value() &&
            shiftedClustered->parameters.layout[2] == static_cast<unsigned>(ShaderCompatibility::LightEncoding::PreExposed) &&
            shiftedClustered->parameters.open[2] == 64u + 16u &&
            shiftedClustered->parameters.open[3] == 64u + 17u,
            "Clustered lighting did not capture shifted PreExposure/RcpPreExposure word offsets");

    // Removing RcpPreExposure must disable PreExposed encoding rather than silently mis-scaling.
    writeFile(dir.path / "Common/SharedData.hlsli", R"(
namespace SharedData {
    static const uint TonemapOwnerPostProcessing = 1;
    struct LinearLightingSettings {
        uint enableLinearLighting;
        uint isDirLightLinear;
        float dirLightMult;
        float pointLightMult;
        float directionalLightMult;
        float ambientMult;
        float ambientGamma;
        float lightGamma;
        float fogGamma;
        float fogAlphaGamma;
        float2 pad;
    };
    struct LightLimitFixSettings {
        uint4 ClusterSize;
    };
    cbuffer SharedData : register(b5) {
        float4 CameraData;
        float4 BufferDim;
        bool InInterior; float3 pad0;
        float4 pad1[14];
        float3 pad2; uint TonemapOwner;
        float PreExposure;
        float3 pad3;
    };
    cbuffer FeatureData : register(b6) {
        LightLimitFixSettings lightLimitFixSettings;
        LinearLightingSettings linearLightingSettings;
    };
}
)");
    const auto withoutRcp = ShaderCompatibility::ProbeClusteredLighting(dir.path);
    require(withoutRcp.has_value() &&
            withoutRcp->parameters.layout[2] == static_cast<unsigned>(ShaderCompatibility::LightEncoding::Legacy) &&
            withoutRcp->sharedRegisters == 3u && withoutRcp->parameters.open[2] == 0u,
            "Missing RcpPreExposure did not safely fall back from PreExposed encoding");

    // Open Shaders with linearLightingSettings at byte offset 0 must still produce non-zero packedWords.
    writeFile(dir.path / "Common/SharedData.hlsli", R"(
namespace SharedData {
    struct LinearLightingSettings {
        uint enableLinearLighting;
        uint enableACEScg;
        uint isDirLightLinear;
        float dirLightMult;
        float diffuseGamma;
        float3 pad;
    };
    cbuffer FeatureData : register(b6) {
        LinearLightingSettings linearLightingSettings;
    };
}
)");
    writeFile(dir.path / "Lighting.hlsl", R"(
#include "Common/SharedData.hlsli"
float4 main() : SV_Target { return SharedData::linearLightingSettings.diffuseGamma; }
)");
    const auto zeroOpen = ShaderCompatibility::ProbeSceneColor(dir.path);
    require(zeroOpen.flag == 256 && zeroOpen.slot == 6 && zeroOpen.firstRegister == 0 &&
            zeroOpen.packedWords != 0 && ((zeroOpen.packedWords >> 12u) & 63u) == 0u &&
            !zeroOpen.IsDefaultLayout(),
            "Zero-offset Open Shaders linearLightingSettings produced legacy-fallback packedWords == 0");
}
}

int main() try
{
    testCommunityPreExposedUnicodePath();
    testOpenShadersAndDriftedFallback();
    testShiftedPreExposureAndZeroOffsetOpenLinear();
    std::cout << "PASS: ShaderCompatibility CS PreExposed, shifted CS 2.x offsets, Open Shaders 2.25, Unicode path, and fallback tests\n";
    return 0;
}
catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
