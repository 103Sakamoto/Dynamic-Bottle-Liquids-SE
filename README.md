# Dynamic Bottle Liquids SE

Dynamic Bottle Liquids SE animates liquid in supported Skyrim Special Edition bottles. Move or tilt a bottle to see the liquid shift, form waves, and carry bubbles to the surface. The simulation also runs when rotating a supported bottle in the inventory preview.

[Download Dynamic Bottle Liquids SE and its compatibility patches on Nexus Mods](https://www.nexusmods.com/games/skyrimspecialedition/mods/199666?tab=files).

## Installation

Version **1.3.1** uses one DLL across Steam and GOG with the matching SKSE and Address Library for your game version.

| Skyrim SE / AE | Store | SKSE |
| --- | --- | --- |
| 1.5.97 | Steam | 2.0.20 |
| 1.6.640 | Steam | 2.2.3 |
| 1.6.659 | GOG | 2.2.3 (GOG) |
| 1.6.1170 | Steam | 2.2.6 |
| 1.6.1179 | GOG | 2.2.6 (GOG) |
| 1.7.104 | Steam | 2.3.1 |

Install the core and replace older DBL cores and shader overrides in your mod manager. The plugin is `SKSE/Plugins/DynamicBottleLiquidsSE.dll`. Move custom JSON layers from the old core’s `profiles.d` folder to `SKSE/Plugins/DynamicBottleLiquidsSE/profiles.d/`.

Install the compatibility patches after the core and the bottle replacers they target. The 1.3.0 (and 1.2) compatibility installer works with 1.3.1. The core contains Assorted Mesh Fixes-based vanilla bottles. Leave **General Potion Replacers** on **Skip** for vanilla, or select **RUSTIC ANIMATED POTIONS and POISONS** when using that replacer.

For Unified Potions PBR, XMead PBR Clear, or Destrier Wine PBR, rerun PG Patcher after installing the DBL patch. Give the DBL meshes priority among PG Patcher’s inputs, then let the generated output overwrite the DBL patch.

With Light Placer and a matching rules pack, select **Emission** for ElSopa or Medieval Potions and **Original glow only** for Skyking. RUSTIC and ElSopa Animated retain their original animated glow. Light placement follows the installed rules and winning models.

## Changes in 1.3.1

- Fixes a shadow-pass CTD in `d3d11.dll` during `BSUtilityShader` / directional shadow rendering by pre-filtering shadow and receiver passes on CPU before touching `ID3D11DeviceContext` and guarding draw hooks to the D3D11 render thread.
- Detects leftover legacy `SkyrimBottlePrototype.dll` installations at `kDataLoaded`, skips conflicting hook installation, logs an explicit conflict error, and shows a one-time in-game warning.
- Adds `CompatibilityMode = auto | safe | full` (in `Data/SKSE/Plugins/DBLPerformance.ini` under `[Compatibility]`) so wrapped D3D11 immediate contexts (such as ENB's `d3d11.dll`) stay strictly on D3D11.0 `ID3D11DeviceContext` via a single `QueryExtendedContext` / `ExtendedContext` path (preventing constant-buffer state-cache desync that caused missing liquid on nearby Skyking bottles, missing bottle shadows, and ENB lighting/overlay desyncs) and automatically disable wrapper-sensitive low-level paths (`MAP_WRITE_NO_OVERWRITE` constant-buffer arena, OM UAV queries, partial backbuffer copies, early soft-particle replay, front-face culling, and shader class-instance queries) while keeping bottle shadows and caustics enabled by default (`Mode = safe` also disables foreign-pass shadow/projection injection for preset troubleshooting).
- Restores `BuildReceiverMask` shadow-receiver pre-filter eligibility for non-TMD bottles when point-light receiver candidates exist, isolates native-glass liquid tracking per pass domain (so auxiliary/reflection passes cannot suppress `kMAIN` world liquid draws on Skyking and other native-glass bottle patches), explicitly binds a depth-disabled state for bottle projection quads, removes unguarded compute-shader class-instance queries in `SharedBlur` and `ForwardCapture` (including a missing null check on release), gates live and replayed Community Shaders clustered lighting on a valid `ID3D11DeviceContext1`, and logs a single startup `[DBL-env]` diagnostic line.
- Adds an optional active world-bottle cap (`[Performance] MaxActiveBottles`, default `0` = unlimited, configurable in INI or SKSE Menu Framework's Performance page) for dense multi-bottle scenes.

## Changes in 1.3.0

- Adds GOG Skyrim Anniversary Edition support (`1.6.659` and `1.6.1179`) alongside Steam `1.5.97`, `1.6.640`, `1.6.1170`, and `1.7.104` in a single DLL.
- Includes bottle surface normal maps in 3D liquid-lens refraction, outer-glass refraction, and native-glass shell transmission, with a **Surface normal refraction** control in **Visual tuning**.
- Fixes a render-thread crash when non-bottle Community Shaders TruePBR or custom materials pass through the draw hook, and validates live D3D11 vertex/index buffers on every hooked draw so stale pass tags cannot affect subsequent `BSEffectShader`, particle, or overlay draws.
- Guards early soft-particle bottle replay against third-party Windows D3D11 context wrappers (such as ENB’s `d3d11.dll`) so wrapped contexts resolve cleanly at the post-processing boundary.
- Unifies deferred and Reverse-Z main-target retention across all forward-rendered bottle profiles (including Vanilla AMF, Medieval Spirits, and Vergi’s bottle patches).
- Improves multi-bottle GPU performance with specialized forward and direct-liquid shader permutations, screen-bounded refraction blur downsampling, batched constant-buffer replay, load-time circular/elliptical cavity polygon collapse, engine-matched front-face culling, and distant liquid texture LOD convergence, while adapting automatically to shifted Community Shaders and Open Shaders constant-buffer layouts.
- Hardens Direct3D 11 pipeline state restoration (including scissor rects, OM/SRV restore ordering, and CS UAV counter preservation), `profiles.d` layer error isolation, and long-session wave phase stability.

## Changes in 1.2.1

- Restores visible bottle liquid with Theo’s Render Pipeline 0.7.7 and Community Shaders by drawing the liquid before the world frame enters post-processing.
- Fixes candle-driven flicker on affected Medieval Spirits glass with Light Limit Fix enabled.
- Restores fireplace lighting on mead by using Skyrim’s point-light shadow maps when Community Shaders’ Local Light Shadows option is disabled.

## Changes in 1.2.0

- Adds moving liquid, glass, and supported refraction to inventory previews.
- Resolves world bottle draws before supported DLSS and FSR 3.1 upscaling passes. Uses the active viewport and draws bottles before smoke when the renderer exposes a compatible soft-particle pass.
- Improves bottle shadows, glass detail, and response to room lighting across supported Community Shaders, Bottled Shaders, Open Shaders, ENB, and ReShade setups.
- Updates the compatibility installer with revised wine and potion profiles, Vergis Open Bar lighting, and the Zerofrost Repaired White Phial fix.

## Optional settings and performance display

Install [SKSE Menu Framework 3](https://www.nexusmods.com/skyrimspecialedition/mods/120352) to use the in-game settings. Hold a supported bottle to select it in **Dynamic Bottle Liquids SE / Visual tuning**. Use **Dynamic Bottle Liquids SE / Performance** for detailed timings and shortcut settings. Ctrl+F8 toggles the compact display by default.

The plugin writes `Dynamic Bottle Liquids SE.log` in the Skyrim Special Edition SKSE log folder.

### Open Shaders point-light receivers

Generate the optional point-light receiver overlay from the active, unmodified Open Shaders `Lighting.hlsl`.

~~~powershell
python package_open_shaders_225.py path/to/Lighting.hlsl DBL-Open-Shaders-Receiver.zip
~~~

Give the generated mod priority over Open Shaders. Regenerate the overlay after changes to the source shader, and disable the overlay when switching shader frameworks. DBL validates the winning shader’s bindings before using its receiver.

## Build and test

Use 64-bit MSVC with C++23, CMake 3.25 or newer, vcpkg, and 64-bit Python on Windows. Run these commands from the source directory.

~~~powershell
cmake -S . -B build -A x64 "-DCMAKE_TOOLCHAIN_FILE=$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake"
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
~~~

CTest runs the CPU regressions and Direct3D 11 WARP checks, and builds the production shaders into `build/shaders/`. To compile just the shaders, run `python compile_shaders.py`. Use `-DBUILD_TESTING=OFF` for a DLL-only CMake build. The DLL is written to `build/Release/` with the Visual Studio generator. Use the matching mesh and profile assets from the core archive when testing a source build.

## License

The runtime and shader source are distributed under the [GNU General Public License, version 3](LICENSE).
