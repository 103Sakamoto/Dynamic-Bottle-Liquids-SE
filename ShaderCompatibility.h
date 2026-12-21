#pragma once

#include <array>
#include <filesystem>
#include <optional>

namespace ShaderCompatibility {
struct SceneColor {
    const char* name{};
    unsigned slot{}, firstRegister{}, requiredRegisters{}, flag{};
    unsigned packedWords{}; // 6-bit word offsets in b9: mip | (owner<<6) | (exposure<<12) | (rcp<<18)

    static constexpr unsigned PackWords(unsigned mip, unsigned owner, unsigned exposure, unsigned rcp) noexcept
    {
        return (mip & 63u) | ((owner & 63u) << 6u) | ((exposure & 63u) << 12u) | ((rcp & 63u) << 18u);
    }

    constexpr bool IsDefaultLayout() const noexcept
    {
        return flag == 0 ||
               (flag == 128 && packedWords == PackWords(19u, 23u, 40u, 41u)) ||
               (flag == 256 && packedWords == PackWords(1u, 0u, 40u, 40u));
    }
};

SceneColor ProbeSceneColor(const std::filesystem::path& shaders);

enum class LightEncoding : unsigned { Legacy = 1, PreExposed = 2, Open = 3 };

// The fields mirrored in CommunityLighting.hlsli are register or word
// indices, never pointers into a native buffer. A failed probe leaves them unused.
struct ClusteredLighting {
    static constexpr unsigned maxStrictRegisters = 92;
    static constexpr unsigned maxSceneRegisters = 256;
    struct Parameters {
        std::array<unsigned, 4> layout{};       // strict array start, light stride, encoding, cluster dimensions
        std::array<unsigned, 4> scene{};        // camera row, buffer dimensions row, interior, tonemap owner
        std::array<unsigned, 4> linear{};       // enabled, directional is linear, directional scale, ACEScg
        std::array<unsigned, 4> legacyGamma{};  // ambient, light, fog, fog alpha
        std::array<unsigned, 4> multipliers{};  // point, directional, ambient, already-linear point
        std::array<unsigned, 4> open{};         // ambient scale, cluster light count, fog gamma, fog alpha gamma
    } parameters;
    unsigned strictRegisters{}, sharedRegisters{}, featureRegisters{};
    unsigned strictSlot{}, sharedSlot{}, featureSlot{};
    std::array<unsigned, 3> resourceSlots{};
    unsigned shadowStride{};
    std::array<unsigned, 3> shadowSlots{}; // projection data, depth array, optional atlas
};

std::optional<ClusteredLighting> ProbeClusteredLighting(const std::filesystem::path& shaders);
std::optional<unsigned> ProbeOpenReceiver(const std::filesystem::path& shaders);
}
