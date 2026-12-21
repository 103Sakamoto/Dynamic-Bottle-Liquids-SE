#include "LayeredProfiles.h"
#include "ProfileLookup.h"
#include <iostream>
#include <stdexcept>
#include <unordered_map>

namespace {
void require(bool condition, const char* message)
{
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void write(const std::filesystem::path& path, std::string_view json)
{
    std::ofstream out(path);
    out.exceptions(std::ios::failbit | std::ios::badbit);
    out << json;
}
}

int main() try
{
    const std::filesystem::path fixtureRoot = "profile-fixture";
    struct Cleanup {
        std::filesystem::path root;
        ~Cleanup() { std::error_code ec; std::filesystem::remove_all(root, ec); }
    } cleanup{fixtureRoot};
    std::error_code ec;
    std::filesystem::remove_all(fixtureRoot, ec);

    const std::filesystem::path base = fixtureRoot / "profiles.json";
    const auto layers = base.parent_path() / "profiles.d";
    std::filesystem::create_directories(layers);
    write(base, R"([{"name":"DBL_SSE_wine","fill":0.62,"color":[0.2,0.3,0.4]}])");
    write(layers / "30-wine.json", R"([{"name":"DBL_SSE_wine","glass_opacity":0.5}])");
    write(layers / "10-core.json", R"([{"name":"DBL_SSE_wine","glass_opacity":0.3},
                                      {"name":"DBL_SSE_potion","fill":0.76}])");

    const auto profiles = dblconfig::ReadProfiles(base);
    require(profiles.values.size() == 2 && profiles.overrides == 2, "Profile overrides changed the base count");
    const auto& wine = profiles.values.at(0);
    require(wine.at("fill") == 0.62 && wine.at("color") == nlohmann::json::array({0.2, 0.3, 0.4}),
            "A partial layer reset unspecified fields");
    require(wine.at("glass_opacity") == 0.5 &&
            profiles.source.at("DBL_SSE_wine").filename() == "30-wine.json",
            "File order or profile provenance differs");

    const auto partial = dblconfig::ReadLiquidCoverage({{"liquid_opacity", .5f}}, false);
    const auto fixed = dblconfig::ReadLiquidCoverage(
        {{"liquid_opacity", .5f}, {"fixed_liquid_opacity", true}}, false);
    require(partial.alphaOverride == 0 && !partial.explicitCoverage &&
            fixed.alphaOverride == .5f && fixed.explicitCoverage,
            "The distinction between legacy and explicit liquid opacity was lost");

    std::unordered_map<std::string, int, ProfileNameHash, std::equal_to<>> tags{{"DBL_SSE_wine", 1}};
    require(FindBottleProfile(tags, "DBL_SSE_wine") != nullptr &&
            FindBottleProfile(tags, "DBL_SSE_WINE") == nullptr,
            "Mesh tag lookup lost case-sensitive matching");

    write(layers / "30-wine.json", R"([{"name":"DBL_SSE_wine","fill":null}])");
    write(layers / "99-malformed.json", R"([{"name":"DBL_SSE_wine", broken json)");
    const auto isolated = dblconfig::ReadProfiles(base, true);
    require(isolated.values.size() == 2 && isolated.warnings.size() == 2 &&
            isolated.values.at(0).at("glass_opacity") == 0.3 &&
            isolated.values.at(0).at("fill") == 0.62,
            "Isolated profiles.d mode did not skip bad layers while keeping valid layers");
    std::filesystem::remove(layers / "99-malformed.json", ec);

    try {
        dblconfig::ReadProfiles(base);
    } catch (const std::exception& error) {
        require(std::string_view(error.what()).find("30-wine.json") != std::string_view::npos,
                "Invalid layer was reported without its filename");
        return 0;
    }
    throw std::runtime_error("A null override was accepted");
}
catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
