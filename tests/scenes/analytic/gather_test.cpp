// FR-SEW-03 and FR-SIM-02 (M2 criterion C11): a 300 mm edge sewn to a 150 mm edge gathers. The
// long top edge of a 300 x 150 mm calico ruffle is sewn, through the normal sewing path, to the
// 150 mm bottom edge of a frozen band; the two sides are matched by arc length, so the ruffle is
// eased in two to one. The ruffle starts flat, tilted 20 degrees out of the band's vertical plane,
// so gravity has a component across the cloth: real cloth never hangs exactly flat, and a sheet
// that starts in the plane gravity acts in has no force out of it and cannot buckle.
//
// Checked, over 30 s of simulated time at the Normal setting:
// - gathers form: along the row of ruffle vertices 30 mm below the seam, the out-of-plane offset
//   (from the least-squares line through the row, so a tilt or bow is not counted) changes sign
//   at least 3 times and peaks at 3 mm or more, at 5 s and still at 30 s;
// - stability: every position finite, and no vertex faster than 50 mm/s from 10 s on (until then
//   the ruffle still swings to rest, and a dimple between two gathers may snap through);
// - at 30 s the gathers do not pass through each other or the band (FR-SIM-04).
#include "../scene_support.hpp"

#include <fuail/core/fabric.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/sim.hpp>
#include <fuail/core/uuid.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <numbers>
#include <vector>

namespace {

struct Gathers {
    int sign_changes = 0;
    double peak_m = 0.0;
};

// The row's out-of-plane offsets (world z) less their least-squares line in world x. A sign change
// counts only between offsets at least noise_m to either side, so ripples of a fraction of a
// millimetre round the line are not gathers.
constexpr double noise_m = 1e-3;

Gathers gathers(const scene::Scene& s, const std::vector<std::uint32_t>& row) {
    const auto x = s.positions();
    const auto n = static_cast<double>(row.size());
    double sx = 0.0;
    double sz = 0.0;
    double sxx = 0.0;
    double sxz = 0.0;
    for (const std::uint32_t v : row) {
        sx += x[v].x;
        sz += x[v].z;
        sxx += static_cast<double>(x[v].x) * x[v].x;
        sxz += static_cast<double>(x[v].x) * x[v].z;
    }
    const double slope = (n * sxz - sx * sz) / (n * sxx - sx * sx);
    const double intercept = (sz - slope * sx) / n;
    Gathers g;
    double previous = 0.0;
    for (const std::uint32_t v : row) {
        const double d = x[v].z - (intercept + slope * x[v].x);
        g.peak_m = std::max(g.peak_m, std::abs(d));
        if (std::abs(d) < noise_m) {
            continue;
        }
        g.sign_changes += previous * d < 0.0 ? 1 : 0;
        previous = d;
    }
    return g;
}

} // namespace

TEST_CASE("FR-SEW-03, FR-SIM-02: a 300 mm edge sewn to 150 mm gathers and stays stable for 30 s") {
    using namespace fuail;
    constexpr double band_mm = 150.0;
    constexpr double long_mm = 300.0;
    constexpr double height_mm = 150.0;
    constexpr double tilt_deg = 20.0;
    constexpr double row_mm = 30.0; // below the seam
    UuidSource ids(53);
    pattern::Project project;
    project.pieces.push_back(scene::rectangle(ids, "Band", 75.0, 0.0, 75.0 + band_mm, 30.0));
    project.pieces.push_back(scene::rectangle(ids, "Ruffle", 0.0, -height_mm, long_mm, 0.0));
    for (pattern::Piece& p : project.pieces) {
        p.grainline = pattern::Grainline{{0.0, 0.0}, {0.0, 1.0}}; // warp vertical
    }
    // The band's bottom edge sewn to the ruffle's top edge (unwelded, the default).
    project.seams.push_back(scene::edge_seam(ids, project.pieces[0], 0, project.pieces[1], 2));
    scene::cut_all_from(ids, project, fabric::default_fabric().parameters); // calico
    // The band upright in the world's x-y plane; the ruffle turned about world x by the tilt, its
    // top edge on the band's bottom edge.
    const double tilt = tilt_deg * std::numbers::pi / 180.0;
    scene::place(project, project.pieces[0].id, {150.0, 15.0, 0.0});
    scene::place(project, project.pieces[1].id,
                 {150.0, -0.5 * height_mm * std::cos(tilt), -0.5 * height_mm * std::sin(tilt)},
                 {tilt_deg, 0.0, 0.0});
    project.scene.frozen.push_back(project.pieces[0].id);

    const sim::QualityPreset normal = sim::quality_preset(pattern::Quality::normal);
    scene::Scene s = scene::make_scene(std::move(project), normal.particle_distance_mm, 8);
    // The mesh row nearest row_mm below the seam, left to right.
    double nearest = 1e9;
    for (auto v = s.sim.mesh.piece_vertex_offset[1]; v < s.sim.mesh.piece_vertex_offset[2]; ++v) {
        nearest = std::min(nearest, std::abs(s.sim.mesh.pattern_mm[v].y + row_mm));
    }
    auto row = s.vertices(
        1, [&](pattern::Vec2 q) { return std::abs(std::abs(q.y + row_mm) - nearest) < 1.0; });
    std::sort(row.begin(), row.end(), [&](std::uint32_t a, std::uint32_t b) {
        return s.sim.mesh.pattern_mm[a].x < s.sim.mesh.pattern_mm[b].x;
    });
    REQUIRE(row.size() >= 10);

    constexpr int fps = 30;
    Gathers at_5s{};
    double fastest = 0.0; // from 10 s on, m/s
    for (int f = 1; f <= 30 * fps; ++f) {
        s.solver->step(1.0F / fps, normal.step);
        if (f > 10 * fps) {
            fastest = std::max(fastest, static_cast<double>(s.solver->stats().max_speed_m_s));
        }
        if (f == 5 * fps) {
            at_5s = gathers(s, row);
        }
    }
    const Gathers at_30s = gathers(s, row);
    bool finite = true;
    for (const sim::Vec3f& q : s.positions()) {
        finite = finite && std::isfinite(q.x) && std::isfinite(q.y) && std::isfinite(q.z);
    }
    const std::size_t crossed =
        scene::crossings(s.sim.mesh, s.positions(), s.sim.constraints.sewing);
    std::printf("gathered seam: %zu row vertices; at 5 s %d sign changes, peak %.2f mm; at 30 s %d "
                "sign changes, peak %.2f mm; fastest vertex from 10 s %.2f mm/s; widest seam "
                "gap %.2f mm; %zu crossings\n",
                row.size(), at_5s.sign_changes, at_5s.peak_m * 1e3, at_30s.sign_changes,
                at_30s.peak_m * 1e3, fastest * 1e3, scene::max_pair_gap(s) * 1e3, crossed);
    CHECK(finite);
    CHECK(crossed == 0U);
    CHECK(at_5s.sign_changes >= 3);
    CHECK(at_5s.peak_m >= 3e-3);
    CHECK(at_30s.sign_changes >= 3);
    CHECK(at_30s.peak_m >= 3e-3);
    CHECK(fastest < 50e-3);
}
