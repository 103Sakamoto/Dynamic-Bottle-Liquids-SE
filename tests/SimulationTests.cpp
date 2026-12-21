#include "core/Simulation.h"
#include "core/SceneBubbleBudget.h"
#include "BubbleBudgetRuntime.h"
#include "DistanceTuning.h"
#include "FillHeightTuning.h"
#include "CavityShapeSimplify.h"
#include "ProjectionLightChecks.h"
#include "RefractionViewport.h"
#include "SimulationSchedule.h"
#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>

namespace {
void require(bool condition, const char* message)
{
    if (!condition) {
        throw std::runtime_error(message);
    }
}

nuka::Settings MakeTestBottle(float fill = 0.65f, float viscosity = 0.f)
{
    nuka::Settings s{};
    s.previewTuning = true;
    s.fill = fill;
    s.viscosity = viscosity;
    s.frequency = 1.25f;
    s.damping = 0.11f;
    s.gain = 1.2f;
    s.maxTilt = 0.5f;
    s.waveAmplitude = 0.28f;
    s.mediumWaveAmplitude = 0.16f;
    s.waveFrequency = 0.85f;
    s.settle = 0.7f;
    s.shakingBubbles = 1.f;
    s.foamStrength = 1.f;
    s.intensity = 1.f;
    s.surfaceLifetime = 2.f;
    s.base.ringCount = 4;
    s.base.rings[0] = {0.f, 2.5f, 3.0f, 0.f};
    s.base.rings[1] = {4.f, 3.0f, 0.f, 0.f};
    s.base.rings[2] = {7.f, 2.6f, 0.f, 0.f};
    s.base.rings[3] = {10.f, 1.0f, 0.f, 0.f};
    nuka::MakeSamples(s);
    nuka::BuildCavityEdges(s);
    s.referenceSurface = nuka::MeasureSurface(s, {0, 0, 1}, 0.72f);
    return s;
}

void testRestingPlaneParity()
{
    const auto s = MakeTestBottle(0.62f, 2.f);
    const nuka::Vec tilt = nuka::Normalize({0.35f, -0.2f, 0.9f});

    nuka::Motion fastMotion{};
    fastMotion.lastUp = tilt;
    const auto fast = nuka::Simulate(s, fastMotion, {}, tilt, 0.f, false);

    nuka::Motion fullMotion{};
    fullMotion.lastUp = tilt;
    const auto full = nuka::Simulate(s, fullMotion, {}, tilt, 0.f, true);

    require(fastMotion.sectionBuilds == 0, "Resting flat plane unexpectedly built tuned section");
    require(std::abs(fast.plane.x - full.plane.x) < 1e-6f &&
            std::abs(fast.plane.y - full.plane.y) < 1e-6f &&
            std::abs(fast.plane.z - full.plane.z) < 1e-6f &&
            std::abs(fast.plane.w - full.plane.w) < 1e-6f,
            "Fast resting plane diverged from full solver");
}

void testCavityShapeSimplification()
{
    constexpr double kPi = 3.14159265358979323846;

    // 1. Regular 16-gon exported from a round bottle must collapse to an analytical circle (w = 0)
    //    while preserving upright and tilted fill heights within < 0.2%.
    auto polyCircle = MakeTestBottle(0.62f, 1.f);
    for (int i = 0; i < 16; ++i) {
        const double a = (double(i) + 0.5) * 2.0 * kPi / 16.0;
        const double invR = 1.0 / std::cos(kPi / 16.0);
        polyCircle.base.cavityPlanes[i] = {float(std::cos(a) * invR), float(std::sin(a) * invR), 0.f, 0.f};
    }
    polyCircle.base.cavityPlanes[0].z = 1.f;
    polyCircle.base.cavityPlanes[0].w = 16.f;

    auto collapsedCircle = polyCircle;
    const auto kindCircle = dblconfig::SimplifyCavityShape(collapsedCircle.base);
    require(kindCircle == dblconfig::SimplifiedCavityKind::Circle && collapsedCircle.base.cavityPlanes[0].w == 0.f,
            "Regular 16-gon round bottle did not collapse to analytical circle");

    nuka::MakeSamples(polyCircle);
    nuka::BuildCavityEdges(polyCircle);
    nuka::MakeSamples(collapsedCircle);
    nuka::BuildCavityEdges(collapsedCircle);

    require(std::abs(FillHeightTuning::Height(polyCircle.base, 0.62f) -
                     FillHeightTuning::Height(collapsedCircle.base, 0.62f)) < 1e-6,
            "Circle collapse altered FillHeightTuning::Height");

    nuka::Motion mPoly{}, mCirc{};
    const auto uprightPoly = nuka::Simulate(polyCircle, mPoly, {}, {0, 0, 1}, 0.f, false);
    const auto uprightCirc = nuka::Simulate(collapsedCircle, mCirc, {}, {0, 0, 1}, 0.f, false);
    require(std::abs(uprightPoly.plane.w - uprightCirc.plane.w) < 0.01f,
            "Circle collapse shifted upright resting plane height");

    const nuka::Vec tilt = nuka::Normalize({0.4f, -0.25f, 0.88f});
    mPoly = {}; mPoly.lastUp = tilt;
    mCirc = {}; mCirc.lastUp = tilt;
    const auto tiltedPoly = nuka::Simulate(polyCircle, mPoly, {}, tilt, 0.f, true);
    const auto tiltedCirc = nuka::Simulate(collapsedCircle, mCirc, {}, tilt, 0.f, true);
    require(std::abs(tiltedPoly.plane.w - tiltedCirc.plane.w) < 0.03f,
            "Circle collapse shifted tilted plane height");

    // 2. Rotated 16-plane ellipse (rx = 1.0, ry = 0.72, rotated 30 degrees) must collapse to w = 2
    //    and preserve upright & tilted plane heights.
    auto polyEllipse = MakeTestBottle(0.58f, 1.f);
    const double theta = kPi / 6.0;
    const double ct = std::cos(theta), st = std::sin(theta);
    const double rx = 1.0, ry = 0.72;
    for (int i = 0; i < 16; ++i) {
        const double t = double(i) * 2.0 * kPi / 16.0;
        // Tangent plane to ellipse (u/rx)^2 + (v/ry)^2 = 1 at parameter t has support vector R^T (cos(t)/rx, sin(t)/ry).
        const double gu = std::cos(t) / rx;
        const double gv = std::sin(t) / ry;
        const double px = ct * gu - st * gv;
        const double py = st * gu + ct * gv;
        polyEllipse.base.cavityPlanes[i] = {float(px), float(py), 0.f, 0.f};
    }
    polyEllipse.base.cavityPlanes[0].z = 1.f;
    polyEllipse.base.cavityPlanes[0].w = 16.f;

    auto collapsedEllipse = polyEllipse;
    const auto kindEllipse = dblconfig::SimplifyCavityShape(collapsedEllipse.base);
    require(kindEllipse == dblconfig::SimplifiedCavityKind::Ellipse && collapsedEllipse.base.cavityPlanes[0].w == 2.f,
            "16-plane rotated ellipse did not collapse to w=2 analytical ellipse");

    nuka::MakeSamples(polyEllipse);
    nuka::BuildCavityEdges(polyEllipse);
    nuka::MakeSamples(collapsedEllipse);
    nuka::BuildCavityEdges(collapsedEllipse);

    mPoly = {}; mCirc = {};
    const auto upEllPoly = nuka::Simulate(polyEllipse, mPoly, {}, {0, 0, 1}, 0.f, false);
    const auto upEllAna = nuka::Simulate(collapsedEllipse, mCirc, {}, {0, 0, 1}, 0.f, false);
    require(std::abs(upEllPoly.plane.w - upEllAna.plane.w) < 0.015f,
            "Analytical ellipse collapse shifted upright resting plane height");

    mPoly = {}; mPoly.lastUp = tilt;
    mCirc = {}; mCirc.lastUp = tilt;
    const auto tiltEllPoly = nuka::Simulate(polyEllipse, mPoly, {}, tilt, 0.f, true);
    const auto tiltEllAna = nuka::Simulate(collapsedEllipse, mCirc, {}, tilt, 0.f, true);
    require(std::abs(tiltEllPoly.plane.w - tiltEllAna.plane.w) < 0.04f,
            "Analytical ellipse collapse shifted tilted plane height");

    // 3. Intentional 16-plane square/faceted poison flask must remain a Polygon (w = 16, symmetric = 1).
    auto squareFlask = MakeTestBottle(0.5f, 0.f);
    for (int i = 0; i < 16; ++i) {
        // 4 dominant axis planes + 12 non-binding / chamfered planes describing a faceted square vial.
        const double a = double(i) * 2.0 * kPi / 16.0;
        const double scale = (i % 4 == 0) ? 1.0 : 0.78;
        squareFlask.base.cavityPlanes[i] = {float(std::cos(a) * scale), float(std::sin(a) * scale), 0.f, 0.f};
    }
    squareFlask.base.cavityPlanes[0].z = 1.35f;
    squareFlask.base.cavityPlanes[0].w = 16.f;
    const auto kindSquare = dblconfig::SimplifyCavityShape(squareFlask.base);
    require(kindSquare == dblconfig::SimplifiedCavityKind::Polygon &&
            squareFlask.base.cavityPlanes[0].w == 16.f &&
            squareFlask.base.cavityPlanes[1].w == 1.f,
            "Faceted square flask was wrongly collapsed instead of remaining a symmetric polygon");
}

void testViscousCarbonationTransfer()
{
    auto s = MakeTestBottle(0.6f, 10.f);
    s.baseline = 4.f;
    s.movement = 2.f;
    s.radiusMin = s.radiusMax = nuka::CarbonationRadius(s.viscosity);
    s.rise = 2.f;

    nuka::Motion m{};
    m.lastUp = {0, 0, 1};
    // Seed a carbonation bubble right below the resting liquid plane so it transfers cleanly.
    const auto init = nuka::Simulate(s, m, {}, {0, 0, 1}, 0.f, true);
    nuka::Particle seeded{};
    seeded.position = {0.f, 0.f, init.plane.w - 0.01f};
    seeded.radius = s.radiusMax;
    seeded.baseRadius = s.radiusMax;
    seeded.speed = 1.f;
    seeded.age = 0.5f;
    m.bubbles.push_back(seeded);

    (void)nuka::Simulate(s, m, {}, {0, 0, 1}, 0.016f, true);
    require(m.carbTransfer == 1, "Viscous carbonation bubble did not transfer to foam");
    require(m.carbTiny == 0 && m.carbExpiry == 0,
            "Transferred viscous carbonation bubble was miscounted as tiny or expired");
}

void testNanAndEmptyResilience()
{
    auto s = MakeTestBottle(0.5f, 0.f);
    nuka::Motion m{};
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const auto res = nuka::Simulate(s, m, {nan, 0.f, 0.f}, {nan, 0.f, 1.f}, nan, true);
    require(std::isfinite(res.plane.x) && std::isfinite(res.plane.y) &&
            std::isfinite(res.plane.z) && std::isfinite(res.plane.w),
            "Non-finite inputs poisoned simulated liquid plane");

    s.samples.clear();
    s.baseline = 4.f;
    s.radiusMin = s.radiusMax = 0.05f;
    s.rise = 2.f;
    (void)nuka::Simulate(s, m, {}, {0, 0, 1}, 0.016f, true);

    // Oversized custom bubble limits must never overflow c.bubbles[256].
    auto s2 = MakeTestBottle(0.5f, 0.f);
    nuka::Motion m2{};
    m2.bubbleLimits = {100, 100, 100};
    for (int i = 0; i < 100; ++i) {
        m2.shaking.push_back({{0.f, 0.f, 1.f}, {}, 0.05f, 0.05f, 0.f, 0.f});
        m2.surfaceBubbles.push_back({{0.f, 0.f, 2.f}, 0.05f, 0.f, 0.05f, 2.f});
        m2.bubbles.push_back({{0.f, 0.f, 1.f}, 0.05f, 1.f, 0.f, 0.05f});
    }
    const auto packed = nuka::Simulate(s2, m2, {}, {0, 0, 1}, 0.f, true);
    require(packed.bubbleCount <= 256 &&
            packed.shakingCount + packed.surfaceCount + packed.carbonationCount == packed.bubbleCount,
            "Packed bubble count exceeded 256 or mismatched categories");
}

void testSceneBubbleBudgetAndTuningGuards()
{
    std::vector<nuka::BubbleBudgetRequest> requests;
    std::vector<nuka::BubbleLimits> outputs(20);
    for (size_t i = 0; i < outputs.size(); ++i) {
        requests.push_back({i + 1, 200.f + float(i) * 10.f, 50.f + float(i) * 5.f, i == 3,
                            {64, 64, 32}, {0, 0, 0}, &outputs[i]});
    }
    nuka::AllocateSceneBubbles(requests);
    unsigned total = 0;
    for (const auto& quota : outputs) total += quota.Total();
    require(total <= 1280, "Scene bubble budget exceeded 1280");
    require(outputs[3].Total() == 160, "Held bottle did not receive full priority quota");

    DistanceTuning dist{};
    dist.ranges[0] = {true, 100.f, 100.f};
    require(std::isfinite(dist.Weight(0, 100.f)) && dist.Weight(0, 100.f) == 0.f &&
            dist.Weight(0, 50.f) == 1.f,
            "Degenerate DistanceTuning range produced invalid weight");

    nuka::Constants zeroBottle{};
    zeroBottle.ringCount = 2;
    zeroBottle.rings[0] = {0.f, 0.f, 0.f, 0.f};
    zeroBottle.rings[1] = {5.f, 0.f, 0.f, 0.f};
    require(FillHeightTuning::Adjust(zeroBottle, 0.5f, 0.5, 10.f) == 0.5f,
            "Zero-volume bottle failed FillHeightTuning guard");

    SimulationSchedule schedule{};
    const float nan = std::numeric_limits<float>::quiet_NaN();
    (void)schedule.Tick(nan, 100.f, false, false);
    require(std::isfinite(schedule.phase) && std::isfinite(schedule.elapsed),
            "NaN dt poisoned SimulationSchedule");
}

void testLivePointLightValidation()
{
    int dummyA = 0, dummyB = 0;
    const std::array<LivePointLightEntry, 2> live{{
        {&dummyA, 10.f, 20.f, 30.f, 250.f},
        {&dummyB, -5.f, 15.f, 25.f, 180.f},
    }};
    const auto* garbage1 = reinterpret_cast<const void*>(std::uintptr_t{0xFFFFFFFFu});
    const auto* garbage2 = reinterpret_cast<const void*>(std::uintptr_t{0xBF7B4D33u});
    const auto* garbage3 = reinterpret_cast<const void*>(std::uintptr_t{0xDEADBEEFu});

    // Dangling/garbage pointers must never be dereferenced and must return nullptr.
    const void* onlyGarbage[] = {nullptr, garbage1, garbage2, garbage3};
    require(FindSingleLivePointLight(live, onlyGarbage, std::size(onlyGarbage)) == nullptr,
            "Garbage sceneLights pointers were not rejected");

    // Single live light alongside garbage pointers resolves cleanly with cached origin/radius.
    const void* mixedSingle[] = {garbage1, &dummyA, nullptr, garbage2, &dummyA};
    const auto* matched = FindSingleLivePointLight(live, mixedSingle, std::size(mixedSingle));
    require(matched != nullptr && matched->light == &dummyA && matched->radius == 250.f &&
            matched->x == 10.f && matched->y == 20.f && matched->z == 30.f,
            "Single live light was not matched cleanly");

    // Two distinct live lights must return nullptr.
    const void* twoLive[] = {&dummyA, garbage3, &dummyB};
    require(FindSingleLivePointLight(live, twoLive, std::size(twoLive)) == nullptr,
            "Multiple live lights should not resolve as a single point light");

    // Corrupted numLights (> kMaxProjectionPassLights) must clamp safely at 32.
    std::array<const void*, kMaxProjectionPassLights> capped{};
    capped.fill(garbage1);
    capped[kMaxProjectionPassLights - 1] = &dummyB;
    const auto* clampedMatch = FindSingleLivePointLight(live, capped.data(), 255);
    require(clampedMatch != nullptr && clampedMatch->light == &dummyB && clampedMatch->radius == 180.f,
            "Clamped numLights scan did not match final allowed slot");
}

void testMeniscusFloorAndMipRegions()
{
    auto s = MakeTestBottle(0.5f, 1.f);
    s.base.viscousSurface = {0.f, 0.f, 0.f, -1.f};
    const float wallRadius = s.base.rings[0].y;
    const float h1 = nuka::MeniscusHeight(s.base, {wallRadius, 0.f, s.base.rings[0].x});
    s.base.viscousSurface.w = -2.f;
    const float h2 = nuka::MeniscusHeight(s.base, {wallRadius, 0.f, s.base.rings[0].x});
    require(std::isfinite(h1) && std::isfinite(h2), "Zero/negative meniscus width produced NaN in MeniscusHeight");

    nuka::Motion m{};
    const auto out = nuka::Simulate(s, m, {}, {0.f, 0.f, 1.f}, 0.016f, true);
    for (int i = 0; i < 64; ++i) {
        require(std::isfinite(out.wetFilm[i].x) && std::isfinite(out.wetFilm[i].y) &&
                std::isfinite(out.wetFilm[i].z) && std::isfinite(out.wetFilm[i].w),
                "Zero/negative meniscus width produced NaN in cached wet-film meniscus geometry");
    }

    const dblrefraction::Texels sub{400, 300, 600, 500};
    const auto regions = dblrefraction::ReachableMipTexels(1920, 1080, sub);
    for (unsigned level = 0; level < dblrefraction::mipCount; ++level) {
        const int mw = static_cast<int>((1921u / 2u) >> level);
        const int mh = static_cast<int>((1081u / 2u) >> level);
        const auto& r = regions[level];
        require(r[0] >= 0 && r[1] >= 0 && r[2] < mw && r[3] < mh && r[0] <= r[2] && r[1] <= r[3],
                "ReachableMipTexels produced out-of-range mip bounds");
        const int tapLeft = static_cast<int>(std::floor((sub[0] + 0.5) * mw / 1920.0 - 0.5));
        const int tapRight = static_cast<int>(std::floor((sub[2] + 0.5) * mw / 1920.0 - 0.5)) + 1;
        require(r[0] <= tapLeft && r[2] >= std::min(tapRight, mw - 1),
                "ReachableMipTexels missed bilinear tap margin for subregion");
    }
}

void testLongSessionClockPrecisionAndWaveWrap()
{
    auto s = MakeTestBottle(0.6f, 0.2f);
    s.previewTuning = false;
    nuka::Motion m{};
    m.time = 36000.0; // 10 hours of continuous session uptime
    const double before = m.time;
    const auto out = nuka::Simulate(s, m, {0.2f, 0.f, 0.f}, {0.f, 0.f, 1.f}, 0.0041667f, true);
    require(m.time > before && std::abs((m.time - before) - 0.0041667) < 1e-6,
            "Double-precision simulation clock stalled or lost precision at 10 hours");
    require(std::isfinite(out.wave.z) && std::abs(out.wave.z) <= 10.5f,
            "Legacy wave phase was not wrapped into a bounded period");
}
}

int main() try
{
    testRestingPlaneParity();
    testCavityShapeSimplification();
    testViscousCarbonationTransfer();
    testNanAndEmptyResilience();
    testSceneBubbleBudgetAndTuningGuards();
    testLivePointLightValidation();
    testMeniscusFloorAndMipRegions();
    testLongSessionClockPrecisionAndWaveWrap();
    std::cout << "PASS: simulation, resting plane, cavity simplification, viscous transfer, NaN/bounds, budget, live light, mip region, and 10h clock tests\n";
    return 0;
}
catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
