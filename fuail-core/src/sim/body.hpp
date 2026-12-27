// Sampling a body's distance grid (FR-SIM-03), shared by signed_distance() and the CPU solver,
// and written so the GPU solver (WGSL, float32) can repeat the same arithmetic.
#pragma once

#include "elements.hpp"

#include <fuail/core/avatar.hpp>
#include <fuail/core/measure.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/sim.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <vector>

namespace fuail::sim::detail {

// The built-in body's parameter values for a scene body: body.parameters by name over the
// model's defaults (validate() allows only the model's own names).
[[nodiscard]] std::vector<float> builtin_values(const avatar::BodyModel& model,
                                                const pattern::Body& body);

// The joint rotations of a pose (FR-AVA-05): empty for the A pose, which is the model's rest
// pose; nullopt if the model lacks the pose.
[[nodiscard]] std::optional<std::vector<avatar::Mat3>>
pose_rotations(const avatar::BodyModel& model, pattern::Pose pose);

// The arrangement point frames of the placements that name one (FR-AVA-06), on the scene's
// built-in body as shaped and posed (validate() allows arrangement points on no other body).
// Nullopt, with "sim.error.body_builtin", if the body cannot be read, shaped or posed there.
[[nodiscard]] std::optional<std::map<Uuid, avatar::ArrangementFrame>>
arrangement_frames(const pattern::Scene& scene, Message& error);

// True when the grid's sizes, spacing and samples agree: what build_distance_grid makes.
inline bool valid(const DistanceGrid& g) {
    if (!(g.spacing > 0.0) || !std::isfinite(g.spacing) || g.size[0] < 2 || g.size[1] < 2 ||
        g.size[2] < 2) {
        return false;
    }
    const std::size_t n = std::size_t{g.size[0]} * g.size[1] * g.size[2];
    return n <= max_grid_samples && g.distance.size() == n;
}

struct GridSample {
    double phi = 0.0;
    V3<double> gradient{};
};

// The signed distance and its gradient at p, given relative to the grid's origin, m. Inside the
// grid: trilinear interpolation of the samples, and the exact gradient of that interpolant (which
// is not of unit length). Beyond it: the value at the nearest point of the grid, q, plus |p - q|,
// with gradient (p - q) / |p - q|. The grid must be valid().
inline GridSample sample(const DistanceGrid& g, V3<double> p) {
    const double s = g.spacing;
    const std::array<double, 3> at{p.x / s, p.y / s, p.z / s};
    std::array<double, 3> c{};
    std::array<std::uint32_t, 3> cell{};
    std::array<double, 3> t{};
    for (std::size_t a = 0; a < 3; ++a) {
        const double top = static_cast<double>(g.size[a] - 1);
        c[a] = std::clamp(at[a], 0.0, top);
        cell[a] = std::min(static_cast<std::uint32_t>(c[a]), g.size[a] - 2);
        t[a] = c[a] - cell[a];
    }
    const std::size_t sx = 1;
    const std::size_t sy = g.size[0];
    const std::size_t sz = std::size_t{g.size[0]} * g.size[1];
    const std::size_t base = cell[0] * sx + cell[1] * sy + cell[2] * sz;
    const auto d = [&](std::size_t i, std::size_t j, std::size_t k) {
        return static_cast<double>(g.distance[base + i * sx + j * sy + k * sz]);
    };
    const double c000 = d(0, 0, 0);
    const double c100 = d(1, 0, 0);
    const double c010 = d(0, 1, 0);
    const double c110 = d(1, 1, 0);
    const double c001 = d(0, 0, 1);
    const double c101 = d(1, 0, 1);
    const double c011 = d(0, 1, 1);
    const double c111 = d(1, 1, 1);
    const double tx = t[0];
    const double ty = t[1];
    const double tz = t[2];
    // Along x first, then y, then z.
    const double x00 = c000 + tx * (c100 - c000);
    const double x10 = c010 + tx * (c110 - c010);
    const double x01 = c001 + tx * (c101 - c001);
    const double x11 = c011 + tx * (c111 - c011);
    const double y0 = x00 + ty * (x10 - x00);
    const double y1 = x01 + ty * (x11 - x01);
    GridSample out;
    out.phi = y0 + tz * (y1 - y0);
    const double dx0 = (c100 - c000) + ty * ((c110 - c010) - (c100 - c000));
    const double dx1 = (c101 - c001) + ty * ((c111 - c011) - (c101 - c001));
    out.gradient = {(dx0 + tz * (dx1 - dx0)) / s,
                    ((x10 - x00) + tz * ((x11 - x01) - (x10 - x00))) / s, (y1 - y0) / s};
    // Exactly zero along each axis where p lies within the grid.
    const V3<double> beyond{(at[0] - c[0]) * s, (at[1] - c[1]) * s, (at[2] - c[2]) * s};
    const double gap = length(beyond);
    if (gap > 0.0) {
        out.phi += gap;
        out.gradient = (1.0 / gap) * beyond;
    }
    return out;
}

} // namespace fuail::sim::detail
