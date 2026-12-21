#pragma once
#include "core/Simulation.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace dblconfig {

enum class SimplifiedCavityKind {
    Circle,
    Ellipse,
    Polygon
};

// Collapses dense (>= 10-plane) circular or elliptical cavity approximations exported
// from round/oval meshes into exact O(1) analytical circles (w = 0) or 2D ellipses (w = 2),
// while preserving cross-sectional area (fill height) and leaving intentional faceted
// polygons (4/6/8-sided flasks, square vials, asymmetric bottles) untouched.
inline SimplifiedCavityKind SimplifyCavityShape(nuka::Constants& base) noexcept
{
    const int planeCount = std::clamp(int(base.cavityPlanes[0].w), 0, 16);
    if (planeCount < 3) return SimplifiedCavityKind::Circle;

    const float originalBoundScale = base.cavityPlanes[0].z;

    // Mark central symmetry (plane[i + half] == -plane[i]) for polygon fast paths.
    bool symmetric = false;
    if (planeCount >= 4 && (planeCount % 2) == 0) {
        const int half = planeCount >> 1;
        symmetric = true;
        for (int i = 0; i < half; ++i) {
            if (std::abs(base.cavityPlanes[i].x + base.cavityPlanes[i + half].x) > 5e-4f ||
                std::abs(base.cavityPlanes[i].y + base.cavityPlanes[i + half].y) > 5e-4f) {
                symmetric = false;
                break;
            }
        }
        base.cavityPlanes[1].w = symmetric ? 1.f : 0.f;
    }

    // Never collapse low-sided faceted polygons (squares, hexagons, octagons).
    if (planeCount < 10) return SimplifiedCavityKind::Polygon;

    constexpr int kSamples = 256;
    constexpr double kPi = 3.14159265358979323846;
    constexpr double kStep = 2.0 * kPi / double(kSamples);

    std::array<double, kSamples> rSample{};
    std::array<double, kSamples> cosSample{};
    std::array<double, kSamples> sinSample{};
    double area = 0.0;
    double cx = 0.0, cy = 0.0;
    double ixx = 0.0, iyy = 0.0, ixy = 0.0;

    for (int k = 0; k < kSamples; ++k) {
        const double a = double(k) * kStep;
        const double ca = std::cos(a);
        const double sa = std::sin(a);
        cosSample[k] = ca;
        sinSample[k] = sa;

        double sup = -1.0;
        for (int i = 0; i < planeCount; ++i) {
            const double d = ca * double(base.cavityPlanes[i].x) + sa * double(base.cavityPlanes[i].y);
            if (d > sup) sup = d;
        }
        if (!(sup > 1e-4)) {
            return SimplifiedCavityKind::Polygon; // Open or degenerate polygon.
        }
        const double r = 1.0 / sup;
        rSample[k] = r;
        const double r2 = r * r;
        const double r3 = r2 * r;
        const double r4 = r2 * r2;
        area += 0.5 * r2 * kStep;
        cx += (1.0 / 3.0) * r3 * ca * kStep;
        cy += (1.0 / 3.0) * r3 * sa * kStep;
        ixx += 0.25 * r4 * ca * ca * kStep;
        iyy += 0.25 * r4 * sa * sa * kStep;
        ixy += 0.25 * r4 * ca * sa * kStep;
    }

    if (!(area > 1e-8)) return SimplifiedCavityKind::Polygon;
    const double rEq = std::sqrt(area / kPi);
    cx /= area;
    cy /= area;
    if (std::hypot(cx, cy) > 0.02 * rEq) {
        return SimplifiedCavityKind::Polygon; // Off-center / asymmetric section.
    }

    double maxCircleRel = 0.0;
    for (int k = 0; k < kSamples; ++k) {
        const double rel = std::abs(rSample[k] - rEq) / rEq;
        if (rel > maxCircleRel) maxCircleRel = rel;
    }

    // A regular 16-gon has 1.27% max deviation from its area-equivalent circle;
    // a regular 8-gon has >4.1%. 2.2% cleanly captures circular 12..16-gons only.
    if (maxCircleRel <= 0.022) {
        const float scale = float(rEq);
        float maxRadius = 0.f;
        for (int i = 0; i < base.ringCount; ++i) {
            base.rings[i].y *= scale;
            maxRadius = std::max(maxRadius, base.rings[i].y);
        }
        if (base.ringCount > 0) base.rings[0].z = maxRadius;
        for (auto& plane : base.cavityPlanes) plane = {};
        return SimplifiedCavityKind::Circle;
    }

    // Exact 2D solid-area second moments (I_uu = (Area/4)*rx^2, I_vv = (Area/4)*ry^2),
    // invariant to polar-angle sample density on high-aspect rotated ellipses.
    const double theta = 0.5 * std::atan2(2.0 * ixy, ixx - iyy);
    const double ct = std::cos(theta);
    const double st = std::sin(theta);
    const double iuu = ixx * ct * ct + 2.0 * ixy * ct * st + iyy * st * st;
    const double ivv = ixx * st * st - 2.0 * ixy * ct * st + iyy * ct * ct;
    if (!(iuu > 1e-10 && ivv > 1e-10)) return SimplifiedCavityKind::Polygon;

    double rx = 2.0 * std::sqrt(iuu / area);
    double ry = 2.0 * std::sqrt(ivv / area);
    if (!(rx > 1e-4 && ry > 1e-4)) return SimplifiedCavityKind::Polygon;

    const double areaNorm = std::sqrt(area / (kPi * rx * ry));
    rx *= areaNorm;
    ry *= areaNorm;

    double maxEllipseRel = 0.0;
    for (int k = 0; k < kSamples; ++k) {
        const double u = (cosSample[k] * ct + sinSample[k] * st) / rx;
        const double v = (-cosSample[k] * st + sinSample[k] * ct) / ry;
        const double denom = std::sqrt(u * u + v * v);
        if (!(denom > 1e-6)) return SimplifiedCavityKind::Polygon;
        const double rEll = 1.0 / denom;
        const double rel = std::abs(rSample[k] - rEll) / rEll;
        if (rel > maxEllipseRel) maxEllipseRel = rel;
    }

    if (maxEllipseRel <= 0.032) {
        for (auto& plane : base.cavityPlanes) plane = {};
        const float boundScale = std::max({1.f, originalBoundScale, float(rx), float(ry)});
        base.cavityPlanes[0] = {float(ct / rx), float(st / rx), boundScale, 2.f};
        base.cavityPlanes[1] = {float(-st / ry), float(ct / ry), 0.f, 0.f};
        return SimplifiedCavityKind::Ellipse;
    }

    return SimplifiedCavityKind::Polygon;
}

} // namespace dblconfig
