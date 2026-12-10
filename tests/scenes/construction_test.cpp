// Construction in the build (M3 criterion C13, ADR 0007): fold lines (FR-SEW-07), seam stiffness
// (FR-SEW-06) and elastic (FR-SEW-08), each against what it should do on its own. Layers
// (FR-SEW-10) are in collision_test.cpp.
#include "scene_support.hpp"

#include <fuail/core/fabric.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/sim.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <vector>

namespace {

using namespace fuail;

constexpr float frame = 1.0F / 30.0F;

sim::StepSettings weightless() {
    sim::StepSettings step = sim::quality_preset(pattern::Quality::normal).step;
    step.gravity = {0.0F, 0.0F, 0.0F};
    return step;
}

pattern::Node node(UuidSource& ids, pattern::Vec2 p) {
    pattern::Node n;
    n.id = ids.next();
    n.position = p;
    return n;
}

sim::Vec3d mean(const std::vector<sim::Vec3f>& x, const std::vector<std::uint32_t>& vertices) {
    sim::Vec3d sum;
    for (const std::uint32_t v : vertices) {
        sum = {sum.x + x[v].x, sum.y + x[v].y, sum.z + x[v].z};
    }
    const double n = static_cast<double>(vertices.size());
    return {sum.x / n, sum.y / n, sum.z / n};
}

sim::Vec3d minus(sim::Vec3d a, sim::Vec3d b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}

double length(sim::Vec3d a) {
    return std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z);
}

// The tip drop of a cantilever of `ratio` bending lengths whose bending stiffness is `root` times
// the cloth's over its first `band` (same units), as a share of the overhang: the elastica
// (b theta')' = -(ratio - s) cos theta, theta(0) = 0 and no moment at the tip, b = root on the band
// and 1 beyond, shot on the clamp's moment and integrated by RK4 (scene_support's elastica with a
// stiffer root).
double stiff_root_drop(double ratio, double band, double root) {
    constexpr int steps = 4000;
    const double h = ratio / steps;
    const auto shoot = [&](double moment) {
        double th = 0.0;
        double m = moment;
        double z = 0.0;
        for (int i = 0; i < steps; ++i) {
            const double s = i * h;
            const double b = s + 0.5 * h < band ? root : 1.0;
            const auto f = [&](double s_, double th_, double m_) {
                return std::array<double, 3>{m_ / b, -(ratio - s_) * std::cos(th_), std::sin(th_)};
            };
            const auto k1 = f(s, th, m);
            const auto k2 = f(s + h / 2, th + h / 2 * k1[0], m + h / 2 * k1[1]);
            const auto k3 = f(s + h / 2, th + h / 2 * k2[0], m + h / 2 * k2[1]);
            const auto k4 = f(s + h, th + h * k3[0], m + h * k3[1]);
            th += h / 6 * (k1[0] + 2 * k2[0] + 2 * k3[0] + k4[0]);
            m += h / 6 * (k1[1] + 2 * k2[1] + 2 * k3[1] + k4[1]);
            z += h / 6 * (k1[2] + 2 * k2[2] + 2 * k3[2] + k4[2]);
        }
        return std::array<double, 2>{m, z};
    };
    double lo = 0.0;
    double hi = ratio * ratio;
    for (int i = 0; i < 60; ++i) {
        const double mid = 0.5 * (lo + hi);
        (shoot(mid)[0] > 0.0 ? hi : lo) = mid;
    }
    return shoot(0.5 * (lo + hi))[1] / ratio;
}

} // namespace

TEST_CASE("FR-SEW-07: a 90-degree fold line folds a strip to 90 degrees, towards its wrong side "
          "(M3 C13)") {
    UuidSource ids(91);
    pattern::Project project;
    pattern::Piece strip = scene::rectangle(ids, "Strip", 0.0, 0.0, 200.0, 40.0);
    pattern::Path fold;
    fold.id = ids.next();
    fold.kind = pattern::PathKind::fold;
    fold.nodes = {node(ids, {100.0, 0.0}), node(ids, {100.0, 40.0})};
    fold.fold_angle_deg = 90.0;
    strip.internals.push_back(fold);
    project.pieces.push_back(strip);
    scene::cut_all_from(ids, project, fabric::default_fabric().parameters);
    // Unplaced: flat in the world's x-y plane, its right side facing +z.
    scene::Scene s = scene::make_scene(project, 10.0);
    const auto line = s.vertices(0, [](pattern::Vec2 q) { return std::abs(q.x - 100.0) < 1e-6; });
    const auto left = s.vertices(0, [](pattern::Vec2 q) { return q.x < 1e-6; });
    const auto right = s.vertices(0, [](pattern::Vec2 q) { return q.x > 200.0 - 1e-6; });
    REQUIRE(line.size() >= 2);
    const double rest = scene::run_to_rest(s, weightless(), 20.0, 1e-3, [&] {
        const auto x = s.positions();
        return mean(x, left).z + mean(x, right).z;
    });
    CHECK(rest > 0.0);
    const auto x = s.positions();
    const sim::Vec3d f = mean(x, line);
    const sim::Vec3d a = minus(mean(x, left), f);
    const sim::Vec3d b = minus(mean(x, right), f);
    const double opening =
        std::acos((a.x * b.x + a.y * b.y + a.z * b.z) / (length(a) * length(b))) * 180.0 /
        std::numbers::pi;
    const double folded = 180.0 - opening;
    const double ends_z = 0.5 * (a.z + b.z); // the free ends against the fold line
    std::printf("fold line: folded %.1f degrees, the ends %.1f mm %s the fold line\n", folded,
                std::abs(ends_z) * 1e3, ends_z < 0.0 ? "behind" : "in front of");
    CHECK(std::abs(folded - 90.0) < 10.0);
    CHECK(ends_z < -0.01); // towards the wrong side (-z)
}

TEST_CASE("FR-SEW-06: a seam 5 times stiffer at a cantilever's clamp shortens its droop as an "
          "elastica with a stiffer root predicts (M3 C13)") {
    const fabric::Parameters& calico = fabric::default_fabric().parameters;
    const sim::StepSettings normal = sim::quality_preset(pattern::Quality::normal).step;
    for (const double h : {5.0, 10.0}) {
        std::vector<scene::Cantilever> runs;
        runs.push_back(scene::make_cantilever(calico, false, h, scene::Split::none, 1.0));
        runs.push_back(scene::make_cantilever(calico, false, h, scene::Split::none, 5.0));
        const std::vector<double> settled =
            scene::run_all_to_rest(runs, normal, 60.0, 1e-4,
                                   [](const scene::Cantilever& c) { return scene::tip_drop(c); });
        CHECK(settled[0] > 0.0);
        CHECK(settled[1] > 0.0);
        const scene::Cantilever& c = runs[0];
        const double ratio = c.overhang_m / c.bending_length_m;
        // The stiffer band: the hinges with a vertex on the seam line have their edges up to one
        // particle distance into the strip, and each hinge carries the bending of half a particle
        // distance either side of its edge, so the band reaches 1.5 h.
        const double band = 1.5 * h * 1e-3 / c.bending_length_m;
        const double predicted =
            stiff_root_drop(ratio, band, 5.0) / stiff_root_drop(ratio, 0.0, 1.0);
        const double measured = scene::tip_drop(runs[1]) / scene::tip_drop(runs[0]);
        std::printf("seam stiffness at %.0f mm: droop %.2f mm -> %.2f mm, ratio %.3f, the stiffer "
                    "root predicts %.3f\n",
                    h, scene::tip_drop(runs[0]) * 1e3, scene::tip_drop(runs[1]) * 1e3, measured,
                    predicted);
        CHECK(measured < 0.98); // stiffer
        CHECK(std::abs(measured / predicted - 1.0) < 0.15);
    }
}

TEST_CASE("FR-SEW-08: an elastic at ratio 0.7 on a free edge shortens it to 0.7 of its length "
          "(M3 C13)") {
    UuidSource ids(93);
    pattern::Project project;
    project.pieces.push_back(scene::rectangle(ids, "Panel", 0.0, 0.0, 200.0, 100.0));
    const pattern::Piece& panel = project.pieces[0];
    // Along the top edge (edge 2, from (200, 100) to (0, 100)).
    project.elastics.push_back({ids.next(),
                                {panel.id, {panel.outline[2].id, 0.0}, {panel.outline[2].id, 1.0}},
                                0.7,
                                20.0});
    const fabric::Preset* jersey = fabric::find_preset("cotton_jersey");
    REQUIRE(jersey != nullptr);
    scene::cut_all_from(ids, project, jersey->fabric.parameters);
    scene::Scene s = scene::make_scene(project, 10.0);
    REQUIRE_FALSE(s.sim.constraints.elastics.empty());
    std::vector<std::uint32_t> edge =
        s.vertices(0, [](pattern::Vec2 q) { return std::abs(q.y - 100.0) < 1e-6; });
    std::sort(edge.begin(), edge.end(), [&](std::uint32_t a, std::uint32_t b) {
        return s.sim.mesh.pattern_mm[a].x < s.sim.mesh.pattern_mm[b].x;
    });
    const auto edge_length = [&] {
        const auto x = s.positions();
        double sum = 0.0;
        for (std::size_t k = 0; k + 1 < edge.size(); ++k) {
            sum += length(minus({x[edge[k + 1]].x, x[edge[k + 1]].y, x[edge[k + 1]].z},
                                {x[edge[k]].x, x[edge[k]].y, x[edge[k]].z}));
        }
        return sum;
    };
    const double rest = scene::run_to_rest(s, weightless(), 30.0, 1e-3, edge_length);
    CHECK(rest > 0.0);
    const double share = edge_length() / 0.2;
    std::printf("elastic: the 200 mm edge drew up to %.1f mm, %.3f of its length\n",
                edge_length() * 1e3, share);
    CHECK(std::abs(share - 0.7) < 0.05);
}
