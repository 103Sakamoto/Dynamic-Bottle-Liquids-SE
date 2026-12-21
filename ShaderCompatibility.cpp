#include "ShaderCompatibility.h"

#include <d3d11shader.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <algorithm>
#include <cstdint>
#include <fstream>
#include <initializer_list>
#include <limits>
#include <memory>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ShaderCompatibility {
namespace {
using Microsoft::WRL::ComPtr;
using Reflection = ID3D11ShaderReflection;
using Buffer = ID3D11ShaderReflectionConstantBuffer;
using Type = ID3D11ShaderReflectionType;

// Resolve #include paths through std::filesystem::path so non-ANSI Windows
// install directories never fail D3D_COMPILE_STANDARD_FILE_INCLUDE / ANSI path().string().
class WideFileInclude final : public ID3DInclude {
public:
    explicit WideFileInclude(std::filesystem::path root) : rootDir(std::move(root)) {}

    static bool IsValidUtf8(std::string_view text) noexcept
    {
        std::size_t i = 0;
        while (i < text.size()) {
            const auto c = static_cast<unsigned char>(text[i]);
            std::size_t extra = 0;
            if (c < 0x80) { ++i; continue; }
            if ((c & 0xE0) == 0xC0 && c >= 0xC2) extra = 1;
            else if ((c & 0xF0) == 0xE0) extra = 2;
            else if ((c & 0xF8) == 0xF0 && c <= 0xF4) extra = 3;
            else return false;
            if (i + extra >= text.size()) return false;
            for (std::size_t k = 1; k <= extra; ++k)
                if ((static_cast<unsigned char>(text[i + k]) & 0xC0) != 0x80) return false;
            i += extra + 1;
        }
        return true;
    }

    HRESULT STDMETHODCALLTYPE Open(D3D_INCLUDE_TYPE includeType, LPCSTR fileName,
        LPCVOID parentData, LPCVOID* data, UINT* bytes) noexcept override
    {
        try {
            if (!fileName || !data || !bytes)
                return E_INVALIDARG;
            const std::string_view rawName(fileName);
            const auto relative = IsValidUtf8(rawName)
                ? std::filesystem::path(std::u8string_view(reinterpret_cast<const char8_t*>(rawName.data()), rawName.size()))
                : std::filesystem::path(rawName);
            std::filesystem::path candidate;
            std::error_code ec;
            if (includeType == D3D_INCLUDE_LOCAL && parentData) {
                if (auto it = parents.find(parentData); it != parents.end()) {
                    auto local = it->second / relative;
                    if (std::filesystem::is_regular_file(local, ec))
                        candidate = std::move(local);
                }
            }
            if (candidate.empty()) {
                auto fromRoot = rootDir / relative;
                if (std::filesystem::is_regular_file(fromRoot, ec))
                    candidate = std::move(fromRoot);
                else
                    return E_FAIL;
            }
            std::ifstream input(candidate, std::ios::binary | std::ios::ate);
            if (!input)
                return E_FAIL;
            const auto end = input.tellg();
            if (end < 0 || static_cast<std::uintmax_t>(end) > (std::numeric_limits<UINT>::max)())
                return E_FAIL;
            const auto size = static_cast<size_t>(end);
            auto buffer = std::make_unique<char[]>(size ? size : 1);
            if (size) {
                input.seekg(0, std::ios::beg);
                if (!input.read(buffer.get(), static_cast<std::streamsize>(size)))
                    return E_FAIL;
            }
            const void* key = buffer.get();
            parents.emplace(key, candidate.parent_path());
            buffers.emplace(key, std::move(buffer));
            *data = key;
            *bytes = static_cast<UINT>(size);
            return S_OK;
        } catch (...) {
            return E_FAIL;
        }
    }

    HRESULT STDMETHODCALLTYPE Close(LPCVOID data) noexcept override
    {
        try {
            parents.erase(data);
            buffers.erase(data);
        } catch (...) {}
        return S_OK;
    }

private:
    std::filesystem::path rootDir;
    std::unordered_map<const void*, std::filesystem::path> parents;
    std::unordered_map<const void*, std::unique_ptr<char[]>> buffers;
};

// Compile a small probe from the shader tree visible through the game's Data
// directory, including overrides. Never replace or add to its shader cache.
ComPtr<Reflection> Probe(const std::filesystem::path& shaders, std::string_view source)
{
    std::error_code error;
    const auto root = std::filesystem::absolute(shaders, error);
    if (error)
        return {};
    WideFileInclude include(root);
    ComPtr<ID3DBlob> code;
    if (FAILED(D3DCompile(source.data(), source.size(), "DBLCompatibility.hlsl", nullptr,
            &include, "main", "ps_5_0", 0, 0, &code, nullptr)))
        return {};

    ComPtr<Reflection> shader;
    if (FAILED(D3DReflect(code->GetBufferPointer(), code->GetBufferSize(),
            IID_PPV_ARGS(shader.GetAddressOf()))))
        return {};
    return shader;
}

std::optional<UINT> Binding(Reflection& shader, const char* name, D3D_SHADER_INPUT_TYPE type,
    D3D_SRV_DIMENSION dimension = D3D_SRV_DIMENSION_UNKNOWN)
{
    D3D11_SHADER_INPUT_BIND_DESC bind{};
    if (FAILED(shader.GetResourceBindingDescByName(name, &bind)) || bind.Type != type ||
        bind.BindCount != 1 || bind.Dimension != dimension)
        return {};
    return bind.BindPoint;
}

struct Field {
    const char* name;
    UINT offset;
    D3D_SHADER_VARIABLE_TYPE type;
    UINT columns = 1;
};

bool Matches(Type* type, const Field& field)
{
    D3D11_SHADER_TYPE_DESC desc{};
    return type && SUCCEEDED(type->GetDesc(&desc)) && desc.Type == field.type &&
        desc.Class == (field.columns == 1 ? D3D_SVC_SCALAR : D3D_SVC_VECTOR) &&
        desc.Rows == 1 && desc.Columns == field.columns && desc.Elements == 0;
}

std::optional<UINT> Offset(Buffer& buffer, const Field& field)
{
    auto* value = buffer.GetVariableByName(field.name);
    D3D11_SHADER_VARIABLE_DESC desc{};
    if (!value || FAILED(value->GetDesc(&desc)) || !Matches(value->GetType(), field))
        return {};
    return desc.StartOffset;
}

bool FieldsMatch(Buffer& buffer, UINT base, std::initializer_list<Field> fields)
{
    for (const auto& field : fields)
        if (Offset(buffer, field) != base + field.offset)
            return false;
    return true;
}

bool MembersMatch(Type* type, std::initializer_list<Field> fields)
{
    if (!type)
        return false;
    for (const auto& field : fields) {
        auto* member = type->GetMemberTypeByName(field.name);
        if (!Matches(member, field))
            return false;
        D3D11_SHADER_TYPE_DESC desc{};
        member->GetDesc(&desc);
        if (desc.Offset != field.offset)
            return false;
    }
    return true;
}

Type* StructAt(Buffer& buffer, const char* name, UINT offset, UINT size, UINT elements = 0)
{
    auto* value = buffer.GetVariableByName(name);
    D3D11_SHADER_VARIABLE_DESC var{};
    if (!value || FAILED(value->GetDesc(&var)) || var.StartOffset != offset ||
        (size && var.Size != size))
        return nullptr;
    auto* type = value->GetType();
    D3D11_SHADER_TYPE_DESC desc{};
    return type && SUCCEEDED(type->GetDesc(&desc)) && desc.Class == D3D_SVC_STRUCT &&
        desc.Elements == elements ? type : nullptr;
}

// b9 in GlassSceneColor.hlsli decodes a single 16-register D3D11.1 binding window.
// Both the aligned window base and individual word offsets within that window are reflected dynamically.
constexpr UINT windowBytes = 16 * 16;

SceneColor ProbeExposure(Reflection& shader)
{
    constexpr auto name = "SharedData::SharedData";
    auto slot = Binding(shader, name, D3D_SIT_CBUFFER);
    if (!slot)
        return {};
    auto* cb = shader.GetConstantBufferByName(name);
    if (!cb)
        return {};
    auto& buffer = *cb;
    const auto ownerOff = Offset(buffer, {"SharedData::TonemapOwner", 0, D3D_SVT_UINT});
    const auto expOff = Offset(buffer, {"SharedData::PreExposure", 0, D3D_SVT_FLOAT});
    const auto rcpOff = Offset(buffer, {"SharedData::RcpPreExposure", 0, D3D_SVT_FLOAT});
    if (!ownerOff || !expOff || !rcpOff || (*ownerOff % 4) || (*expOff % 4) || (*rcpOff % 4))
        return {};
    const auto mipOff = Offset(buffer, {"SharedData::MipBias", 0, D3D_SVT_FLOAT});
    UINT minByte = (std::min)({*ownerOff, *expOff, *rcpOff});
    const UINT maxCoreByte = (std::max)({*ownerOff, *expOff, *rcpOff});
    if (mipOff && (*mipOff % 4 == 0)) {
        const UINT withMipBase = ((std::min)(minByte, *mipOff) / windowBytes) * windowBytes;
        if ((std::max)(maxCoreByte, *mipOff) - withMipBase < windowBytes)
            minByte = (std::min)(minByte, *mipOff);
    }
    const UINT base = (minByte / windowBytes) * windowBytes;
    if (*ownerOff < base || *expOff < base || *rcpOff < base ||
        maxCoreByte - base >= windowBytes)
        return {};
    const unsigned ownerWord = (*ownerOff - base) / 4;
    const unsigned expWord = (*expOff - base) / 4;
    const unsigned rcpWord = (*rcpOff - base) / 4;
    unsigned mipWord = ownerWord; // Sentinel (mipWord == ownerWord) disables optional mip bias if out of window.
    UINT maxByte = maxCoreByte;
    if (mipOff && (*mipOff % 4 == 0) && *mipOff >= base && *mipOff - base < windowBytes) {
        mipWord = (*mipOff - base) / 4;
        maxByte = (std::max)(maxByte, *mipOff);
    }
    const unsigned requiredRegs = (maxByte - base) / 16 + 1;
    return {"pre-exposed scene color", *slot, base / 16, requiredRegs, 128,
        SceneColor::PackWords(mipWord, ownerWord, expWord, rcpWord)};
}

SceneColor ProbeOpenLinear(Reflection& shader)
{
    constexpr auto name = "SharedData::FeatureData";
    auto slot = Binding(shader, name, D3D_SIT_CBUFFER);
    if (!slot)
        return {};
    auto* cb = shader.GetConstantBufferByName(name);
    if (!cb)
        return {};
    auto& buffer = *cb;
    constexpr auto settings = "SharedData::linearLightingSettings";
    auto* value = buffer.GetVariableByName(settings);
    D3D11_SHADER_VARIABLE_DESC var{};
    if (!value || FAILED(value->GetDesc(&var)) || (var.StartOffset % 4))
        return {};
    auto* type = StructAt(buffer, settings, var.StartOffset, 0);
    if (!type || !MembersMatch(type, {
            {"enableLinearLighting", 0, D3D_SVT_UINT},
            {"enableACEScg", 4, D3D_SVT_UINT},
            {"diffuseGamma", 16, D3D_SVT_FLOAT},
        }))
        return {};
    const UINT base = (var.StartOffset / windowBytes) * windowBytes;
    if (var.StartOffset - base >= windowBytes)
        return {};
    const unsigned linearWord = (var.StartOffset - base) / 4;
    const unsigned requiredRegs = (var.StartOffset - base) / 16 + 1;
    // Use mipWord=1, ownerWord=0 so packedWords is always non-zero even when linearWord == 0.
    return {"linear scene color", *slot, base / 16, requiredRegs, 256,
        SceneColor::PackWords(1u, 0u, linearWord, linearWord)};
}
}

SceneColor ProbeSceneColor(const std::filesystem::path& shaders)
{
    if (auto exposure = Probe(shaders, R"(
#include "Common/SharedData.hlsli"
float4 main() : SV_Target {
    if (SharedData::TonemapOwnerPostProcessing != 1) return 0;
    return float4(0, SharedData::TonemapOwner,
        SharedData::PreExposure, SharedData::RcpPreExposure);
}
)")) {
        if (auto layout = ProbeExposure(*exposure.Get()); layout.flag)
            return layout;
    }
    if (auto linear = Probe(shaders, R"(
#include "Common/SharedData.hlsli"
float4 main() : SV_Target {
    return SharedData::linearLightingSettings.enableLinearLighting;
}
)"))
        return ProbeOpenLinear(*linear.Get());
    return {};
}

std::optional<ClusteredLighting> ProbeClusteredLighting(const std::filesystem::path& shaders)
{
    // Use the installed declaration, including the point-light flags. Keep the
    // probe independent of settings names that changed after CS 1.9.
    constexpr std::string_view includes = R"(
#define PSHADER 1
#define LIGHT_LIMIT_FIX 1
#define main DBLFrameworkLighting
#include "Lighting.hlsl"
#undef main
)";
    auto reflection = Probe(shaders, std::string(includes) + R"(
float4 main(float4 pixel : SV_Position) : SV_Target {
    if (LightLimitFix::LightFlags::PortalStrict != 1 ||
        LightLimitFix::LightFlags::Shadow != 2 ||
        LightLimitFix::LightFlags::Disabled != 512 ||
        LightLimitFix::LightFlags::InverseSquare != 1024 ||
        LightLimitFix::LightFlags::Linear != 2048) return 0;
    uint index = uint(pixel.x) % 15;
    uint lightIndex = LightLimitFix::lightList[uint(pixel.y)];
    return LightLimitFix::StrictLights[index].color.x + LightLimitFix::lights[lightIndex].color.x
        + LightLimitFix::lightGrid[index].lightCount + SharedData::CameraData.x
        + SharedData::lightLimitFixSettings.ClusterSize.x;
}
)");
    if (!reflection)
        return {};
    auto& shader = *reflection.Get();
    constexpr auto strictName = "LightLimitFix::StrictLightData";
    constexpr auto sharedName = "SharedData::SharedData";
    constexpr auto featuresName = "SharedData::FeatureData";
    const auto strictSlot = Binding(shader, strictName, D3D_SIT_CBUFFER);
    const auto sharedSlot = Binding(shader, sharedName, D3D_SIT_CBUFFER);
    const auto featureSlot = Binding(shader, featuresName, D3D_SIT_CBUFFER);
    const auto lightsSlot = Binding(shader, "LightLimitFix::lights", D3D_SIT_STRUCTURED, D3D_SRV_DIMENSION_BUFFER);
    const auto listSlot = Binding(shader, "LightLimitFix::lightList", D3D_SIT_STRUCTURED, D3D_SRV_DIMENSION_BUFFER);
    const auto gridSlot = Binding(shader, "LightLimitFix::lightGrid", D3D_SIT_STRUCTURED, D3D_SRV_DIMENSION_BUFFER);
    if (!strictSlot || !sharedSlot || !featureSlot || !lightsSlot || !listSlot || !gridSlot)
        return {};

    auto& strict = *shader.GetConstantBufferByName(strictName);
    auto& shared = *shader.GetConstantBufferByName(sharedName);
    auto& features = *shader.GetConstantBufferByName(featuresName);
    auto& lightList = *shader.GetConstantBufferByName("LightLimitFix::lightList");
    auto& lightGrid = *shader.GetConstantBufferByName("LightLimitFix::lightGrid");
    auto& lightTable = *shader.GetConstantBufferByName("LightLimitFix::lights");
    auto* strictLights = strict.GetVariableByName("LightLimitFix::StrictLights");
    D3D11_SHADER_VARIABLE_DESC array{};
    if (!strictLights || FAILED(strictLights->GetDesc(&array)) || array.StartOffset % 16 ||
        (array.Size != 15 * 80 && array.Size != 15 * 96))
        return {};
    const unsigned stride = array.Size / 15;
    const unsigned rows = stride / 16;
    const bool open = rows == 6;

    const auto lightMatches = [open](Type* type) {
        if (!type)
            return false;
        auto* position = type->GetMemberTypeByName("positionWS");
        D3D11_SHADER_TYPE_DESC info{};
        return position && SUCCEEDED(position->GetDesc(&info)) && info.Offset == 32 &&
            info.Type == D3D_SVT_FLOAT && info.Class == D3D_SVC_VECTOR &&
            info.Rows == 1 && info.Columns == 4 && info.Elements == (open ? 2u : 0u) &&
            MembersMatch(type, {
                {"color", 0, D3D_SVT_FLOAT, 3}, {"fade", 12, D3D_SVT_FLOAT},
                {"radius", 16, D3D_SVT_FLOAT}, {"invRadius", 20, D3D_SVT_FLOAT},
                {"fadeZone", 24, D3D_SVT_FLOAT}, {"sizeBias", 28, D3D_SVT_FLOAT},
                {"roomFlags", open ? 64u : 48u, D3D_SVT_UINT, 4},
                {"lightFlags", open ? 80u : 64u, D3D_SVT_UINT},
                {open ? "shadowMapIndex" : "shadowLightIndex", open ? 84u : 68u, D3D_SVT_UINT},
            });
    };
    if (!lightMatches(StructAt(strict, "LightLimitFix::StrictLights", array.StartOffset, array.Size, 15)) ||
        !lightMatches(StructAt(lightTable, "$Element", 0, stride)) ||
        Offset(lightList, {"$Element", 0, D3D_SVT_UINT}) != 0 ||
        !MembersMatch(StructAt(lightGrid, "$Element", 0, 16),
            {{"offset", 0, D3D_SVT_UINT}, {"lightCount", 4, D3D_SVT_UINT}}) ||
        !FieldsMatch(strict, 0, {
            {"LightLimitFix::NumStrictLights", 0, D3D_SVT_UINT},
            {"LightLimitFix::RoomIndex", 4, D3D_SVT_INT},
            {"LightLimitFix::ShadowBitMask", 8, D3D_SVT_UINT},
        }))
        return {};

    ClusteredLighting result;
    result.strictRegisters = (array.StartOffset + array.Size) / 16;
    if (result.strictRegisters > ClusteredLighting::maxStrictRegisters)
        return {};
    result.strictSlot = *strictSlot;
    result.sharedSlot = *sharedSlot;
    result.featureSlot = *featureSlot;
    result.resourceSlots = {*lightsSlot, *listSlot, *gridSlot};
    auto& fields = result.parameters;
    fields.layout[0] = array.StartOffset / 16;
    fields.layout[1] = rows;

    struct Target {
        unsigned& word;
        const char* name;
        D3D_SHADER_VARIABLE_TYPE type = D3D_SVT_FLOAT;
        UINT columns = 1;
    };
    auto recordOffset = [](const Target& target, unsigned offset, unsigned& count) {
        if (offset % 4 || (target.columns == 4 && offset % 16) ||
            offset / 16 >= ClusteredLighting::maxSceneRegisters)
            return false;
        target.word = offset / 4;
        count = (std::max)(count, (offset + target.columns * 4 + 15) / 16);
        return true;
    };
    auto sharedField = [&](const Target& target) {
        auto offset = Offset(shared, {target.name, 0, target.type, target.columns});
        return offset && recordOffset(target, *offset, result.sharedRegisters);
    };
    auto members = [&](const char* name, std::initializer_list<Target> targets) {
        auto* variable = features.GetVariableByName(name);
        D3D11_SHADER_VARIABLE_DESC container{};
        D3D11_SHADER_TYPE_DESC typeInfo{};
        if (!variable || FAILED(variable->GetDesc(&container)) ||
            FAILED(variable->GetType()->GetDesc(&typeInfo)) || typeInfo.Class != D3D_SVC_STRUCT || typeInfo.Elements)
            return false;
        for (const auto& target : targets) {
            auto* member = variable->GetType()->GetMemberTypeByName(target.name);
            D3D11_SHADER_TYPE_DESC info{};
            if (!Matches(member, {target.name, 0, target.type, target.columns}) ||
                FAILED(member->GetDesc(&info)) || info.Offset + target.columns * 4 > container.Size ||
                !recordOffset(target, container.StartOffset + info.Offset, result.featureRegisters))
                return false;
        }
        return true;
    };
    constexpr auto limit = "SharedData::lightLimitFixSettings";
    constexpr auto lighting = "SharedData::linearLightingSettings";
    constexpr auto utility = "SharedData::csUtilitySettings";
    if (!sharedField({fields.scene[0], "SharedData::CameraData", D3D_SVT_FLOAT, 4}) ||
        !sharedField({fields.scene[1], "SharedData::BufferDim", D3D_SVT_FLOAT, 4}) ||
        !sharedField({fields.scene[2], "SharedData::InInterior", D3D_SVT_BOOL}) ||
        !members(limit, {{fields.layout[3], "ClusterSize", D3D_SVT_UINT, 4}}))
        return {};
    fields.scene[0] /= 4;
    fields.scene[1] /= 4;
    fields.layout[3] /= 4;

    if (open) {
        fields.layout[2] = static_cast<unsigned>(LightEncoding::Open);
        if (!members(lighting, {
                {fields.linear[0], "enableLinearLighting", D3D_SVT_UINT},
                {fields.linear[1], "isDirLightLinear", D3D_SVT_UINT},
                {fields.linear[2], "dirLightMult"},
                {fields.linear[3], "enableACEScg", D3D_SVT_UINT},
                {fields.open[0], "ambientMult"},
            }) || !members(utility, {
                {fields.multipliers[0], "pointLightMult"}, {fields.multipliers[1], "directionalLightMult"},
                {fields.multipliers[2], "ambientLightMult"}, {fields.multipliers[3], "linearPointLightMult"},
            }) || !members(limit, {{fields.open[1], "ClusteredLightCount", D3D_SVT_UINT}}))
            return {};
    } else {
        if (!members(lighting, {
                {fields.multipliers[0], "pointLightMult"}, {fields.multipliers[1], "directionalLightMult"},
                {fields.multipliers[2], "ambientMult"},
            }))
            return {};
        const auto savedSharedRegs = result.sharedRegisters;
        if (sharedField({fields.scene[3], "SharedData::TonemapOwner", D3D_SVT_UINT}) &&
            sharedField({fields.open[2], "SharedData::PreExposure", D3D_SVT_FLOAT}) &&
            sharedField({fields.open[3], "SharedData::RcpPreExposure", D3D_SVT_FLOAT})) {
            fields.layout[2] = static_cast<unsigned>(LightEncoding::PreExposed);
        } else {
            result.sharedRegisters = savedSharedRegs;
            fields.scene[3] = fields.open[2] = fields.open[3] = 0;
            fields.layout[2] = static_cast<unsigned>(LightEncoding::Legacy);
            if (!members(lighting, {
                    {fields.linear[0], "enableLinearLighting", D3D_SVT_UINT},
                    {fields.linear[1], "isDirLightLinear", D3D_SVT_UINT},
                    {fields.linear[2], "dirLightMult"},
                    {fields.legacyGamma[0], "ambientGamma"}, {fields.legacyGamma[1], "lightGamma"},
                    {fields.legacyGamma[2], "fogGamma"}, {fields.legacyGamma[3], "fogAlphaGamma"},
                }))
                return {};
        }
    }
    // Shadow data are an independent capability. Older forks can still supply
    // their direct lights if they only expose the legacy receiver mask.
    const bool modern = fields.layout[2] == static_cast<unsigned>(LightEncoding::PreExposed);
    if (open || modern) {
        auto shadow = Probe(shaders, std::string(includes) + (open ? R"(
float main(float4 pixel : SV_Position) : SV_Target {
    uint index = uint(pixel.x);
    return LightLimitFix::Shadows[index].ShadowLightParam.y +
           LightLimitFix::ShadowMaps.Load(int4(0, 0, index, 0)) + LightLimitFix::ShadowAtlasTex.Load(int3(0, 0, 0));
}
)" : R"(
float main(float4 pixel : SV_Position) : SV_Target {
    if (LightLimitFix::LightFlags::LocalShadow != 16) return 0;
    uint index = uint(pixel.x);
    return LightLimitFix::LocalShadows[index].Params.y + LightLimitFix::LocalShadowMaps.Load(int4(0, 0, index, 0));
}
)"));
        if (shadow) {
            const auto dataName = open ? "LightLimitFix::Shadows" : "LightLimitFix::LocalShadows";
            const auto data = Binding(*shadow.Get(), dataName, D3D_SIT_STRUCTURED, D3D_SRV_DIMENSION_BUFFER);
            const auto maps = Binding(*shadow.Get(), open ? "LightLimitFix::ShadowMaps" : "LightLimitFix::LocalShadowMaps",
                D3D_SIT_TEXTURE, D3D_SRV_DIMENSION_TEXTURE2DARRAY);
            const auto atlas = Binding(*shadow.Get(), "LightLimitFix::ShadowAtlasTex", D3D_SIT_TEXTURE, D3D_SRV_DIMENSION_TEXTURE2D);
            const unsigned size = open ? 176 : 112;
            if (data && maps && (!open || atlas)) {
                auto* buffer = shadow->GetConstantBufferByName(dataName);
                auto* type = buffer ? StructAt(*buffer, "$Element", 0, size) : nullptr;
                D3D11_SHADER_TYPE_DESC matrix{};
                auto* projection = type ? type->GetMemberTypeByName("ShadowProj") : nullptr;
                const bool projectionMatches = projection && SUCCEEDED(projection->GetDesc(&matrix)) && matrix.Offset == 0 &&
                    matrix.Type == D3D_SVT_FLOAT && matrix.Class == D3D_SVC_MATRIX_COLUMNS && matrix.Rows == 4 && matrix.Columns == 4;
                const bool fieldsMatch = open ? MembersMatch(type, {
                    {"ShadowLightParam", 128, D3D_SVT_FLOAT, 4}, {"AtlasRect", 144, D3D_SVT_FLOAT, 4}, {"FadeParam", 160, D3D_SVT_FLOAT, 4},
                }) : MembersMatch(type, {
                    {"Params", 64, D3D_SVT_FLOAT, 4}, {"Params2", 80, D3D_SVT_FLOAT, 4}, {"Origin", 96, D3D_SVT_FLOAT, 4},
                });
                if (projectionMatches && fieldsMatch &&
                    (open || (lightMatches(StructAt(lightTable, "$Element", 0, stride)) &&
                        MembersMatch(StructAt(lightTable, "$Element", 0, stride), {{"localShadowIndex", 72, D3D_SVT_UINT}})))) {
                    result.shadowStride = size;
                    result.shadowSlots = {*data, *maps, atlas.value_or(0)};
                }
            }
        }
    }
    return result;
}
std::optional<unsigned> ProbeOpenReceiver(const std::filesystem::path& shaders)
{
    std::error_code error;
    if (!std::filesystem::is_regular_file(shaders / "DBL/OpenShaders225DBL.hlsli", error))
        return {};

    // Reflect the winning receiver shader, including the overlay. A marker
    // alone cannot prove the hook survived load order or that its slots agree.
    auto reflection = Probe(shaders, R"(
#define PSHADER 1
#define LIGHT_LIMIT_FIX 1
#include "Lighting.hlsl"
)");
    if (!reflection)
        return {};
    auto& shader = *reflection.Get();
    if (Binding(shader, "DBLOpenTransmission", D3D_SIT_TEXTURE, D3D_SRV_DIMENSION_TEXTURE2D) != 115 ||
        Binding(shader, "DBLOpenPoint", D3D_SIT_STRUCTURED, D3D_SRV_DIMENSION_BUFFER) != 116)
        return {};
    auto* point = shader.GetConstantBufferByName("DBLOpenPoint");
    if (!point || Offset(*point, {"$Element", 0, D3D_SVT_FLOAT, 4}) != 0)
        return {};
    return Binding(shader, "LightLimitFix::ShadowAtlasTex", D3D_SIT_TEXTURE, D3D_SRV_DIMENSION_TEXTURE2D);
}
}
