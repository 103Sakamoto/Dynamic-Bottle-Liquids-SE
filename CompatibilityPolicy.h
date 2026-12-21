#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace dbl {

enum class CompatibilityMode {
    Auto,
    Safe,
    Full,
};

inline CompatibilityMode ParseCompatibilityMode(std::string_view raw) noexcept {
    while (!raw.empty() && std::isspace(static_cast<unsigned char>(raw.front()))) raw.remove_prefix(1);
    while (!raw.empty() && std::isspace(static_cast<unsigned char>(raw.back()))) raw.remove_suffix(1);
    auto equalsIgnoreCase = [](std::string_view a, std::string_view b) noexcept {
        if (a.size() != b.size()) return false;
        for (size_t i = 0; i < a.size(); ++i) {
            if (std::tolower(static_cast<unsigned char>(a[i])) !=
                std::tolower(static_cast<unsigned char>(b[i])))
                return false;
        }
        return true;
    };
    if (equalsIgnoreCase(raw, "safe")) return CompatibilityMode::Safe;
    if (equalsIgnoreCase(raw, "full")) return CompatibilityMode::Full;
    return CompatibilityMode::Auto;
}

inline const char* CompatibilityModeName(CompatibilityMode mode) noexcept {
    switch (mode) {
        case CompatibilityMode::Safe: return "safe";
        case CompatibilityMode::Full: return "full";
        case CompatibilityMode::Auto:
        default: return "auto";
    }
}

inline bool ResolveSafeMode(CompatibilityMode requested, bool /*wrappedImmediateContext*/) noexcept {
    return requested == CompatibilityMode::Safe;
}

struct RuntimeCompatibilityPolicy {
    CompatibilityMode requested = CompatibilityMode::Auto;
    bool wrappedContext = false;
    bool safeMode = false;

    void Resolve(CompatibilityMode requestedMode, bool isWrappedContext) noexcept {
        requested = requestedMode;
        wrappedContext = isWrappedContext;
        safeMode = ResolveSafeMode(requestedMode, isWrappedContext);
    }

    // Foreign-pass bottle shadows/caustics remain enabled in Auto mode (including
    // ENB, guarded by explicit depth-disabled state and CPU pre-filtering) and can
    // be disabled explicitly via [Compatibility] Mode = safe.
    bool AllowForeignPassProjection() const noexcept { return !safeMode; }
    // Wrapper-sensitive low-level D3D11 optimizations stay off on wrapped contexts
    // (e.g. ENB) and in explicit Safe mode.
    bool AllowPartialColorCopy() const noexcept { return !safeMode && !wrappedContext; }
    bool AllowConstantArena() const noexcept { return !safeMode && !wrappedContext; }
    bool AllowEarlySoftParticleReplay() const noexcept { return !safeMode && !wrappedContext; }
    bool AllowOmUavQuery() const noexcept { return !wrappedContext; }
    bool AllowFrontFaceCulling() const noexcept { return !safeMode && !wrappedContext; }
    bool AllowShaderClassInstanceQueries() const noexcept { return !wrappedContext; }
};

inline bool MatchesNearbyBottleParent(const void* geometryParent,
                                      std::span<const void* const> nearbyBottleParents) noexcept {
    if (!geometryParent || nearbyBottleParents.empty()) return false;
    for (const void* parent : nearbyBottleParents) {
        if (parent && parent == geometryParent) return true;
    }
    return false;
}

// Nearest-N world bottle budget selector. When maxActive == 0, every bottle is
// allowed with zero bookkeeping overhead. When maxActive > 0, the nearest N
// world bottles observed in the previous frame (with held/priority bottles
// pinned first) are allowed full dynamic rendering; farther bottles fall back
// cleanly to native rendering.
class ActiveBottleBudget {
public:
    struct Candidate {
        const void* key{};
        float distance{};
        bool priority{};
    };

    void Reset() {
        observed.clear();
        allowed.clear();
        activeLimit = 0;
        hasSelection = false;
    }

    void Observe(const void* key, float distance, bool priority) {
        if (!key) return;
        for (auto& entry : observed) {
            if (entry.key == key) {
                if (distance < entry.distance) entry.distance = distance;
                entry.priority = entry.priority || priority;
                return;
            }
        }
        observed.push_back({key, distance, priority});
    }

    void CommitFrame(unsigned maxActive) {
        allowed.clear();
        activeLimit = maxActive;
        if (maxActive == 0) {
            observed.clear();
            hasSelection = false;
            return;
        }
        std::sort(observed.begin(), observed.end(), [](const Candidate& a, const Candidate& b) {
            if (a.priority != b.priority) return a.priority > b.priority;
            if (a.distance != b.distance) return a.distance < b.distance;
            return reinterpret_cast<std::uintptr_t>(a.key) < reinterpret_cast<std::uintptr_t>(b.key);
        });
        const size_t keep = std::min<size_t>(maxActive, observed.size());
        allowed.reserve(keep);
        for (size_t i = 0; i < keep; ++i) allowed.insert(observed[i].key);
        observed.clear();
        hasSelection = true;
    }

    bool Allows(const void* key, bool priority, unsigned maxActive) const noexcept {
        if (maxActive == 0 || priority || !key) return true;
        if (!hasSelection || activeLimit != maxActive) return true;
        if (allowed.contains(key)) return true;
        return allowed.size() < maxActive;
    }

    size_t AllowedCount() const noexcept { return allowed.size(); }

private:
    std::vector<Candidate> observed;
    std::unordered_set<const void*> allowed;
    unsigned activeLimit = 0;
    bool hasSelection = false;
};

}  // namespace dbl
