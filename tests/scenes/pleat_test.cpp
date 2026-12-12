// The PRD's self-collision test (FR-SIM-04, FR-SEW-07, M3 criterion C10), headless on the CPU
// solver (D22): the sample knife-pleated skirt (fuail-app/samples/pleated_skirt, FR-APP-06) drapes
// on the built-in body from its arranged start for 10 s at its own quality (Normal). At the end:
// - no cloth edge crosses a cloth triangle (scene::crossings, the exact test of C8, with each
//   closed seam's two sides as one line of cloth);
// - the 24 pleat folds keep their order round the waist. Each pleat's outer fold is the right edge
//   of its face piece ("Pleat k face"). Its fold point is the mesh vertex on that edge nearest
//   150 mm below the edge's top, and its angle is taken about the body's vertical axis
//   (x = 0, z = 49 mm, where the skirt's waist is centred). Going from pleat k to pleat k + 1
//   (pleat 24 to pleat 1), the angle must step the same way every time, each step by less than
//   half a turn, and the steps must add up to one turn: the folds are strictly monotonic round the
//   waist, cyclically, none has slipped past its neighbour and the band is not twisted.
// Prints the wall time, the vertex and thread counts and the least and largest step.
#include "scene_support.hpp"

#include <fuail/core/pattern.hpp>
#include <fuail/core/sim.hpp>
#include <fuail/core/uuid.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <numbers>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <string>
#include <vector>

namespace {

using namespace fuail;

constexpr float frame_s = 1.0F / 30.0F;
constexpr int frames = 300; // 10 s
constexpr int pleats = 24;
constexpr double fold_depth_mm = 150.0; // below the top of the fold
constexpr double axis_z_m = 0.049;

// The vertex on the right edge (outline edge 1, from node 1 up to node 2) of piece `index` nearest
// fold_depth_mm below the edge's top, by pattern distance.
std::uint32_t fold_vertex(const scene::Scene& s, std::size_t index) {
    const pattern::Piece& piece = s.project.pieces[index];
    REQUIRE(piece.outline.size() == 4);
    const pattern::Vec2 a = piece.outline[1].position;
    const pattern::Vec2 b = piece.outline[2].position;
    const pattern::Vec2 e = b - a;
    const double length = std::sqrt(dot(e, e));
    const pattern::Vec2 goal = b - (fold_depth_mm / length) * e;
    std::uint32_t best = sim::no_index;
    double best_d = std::numeric_limits<double>::infinity();
    for (auto v = s.sim.mesh.piece_vertex_offset[index];
         v < s.sim.mesh.piece_vertex_offset[index + 1]; ++v) {
        const pattern::Vec2 q = s.sim.mesh.pattern_mm[v];
        if (std::abs(cross(e, q - a)) / length > 1e-6) {
            continue; // not on the edge
        }
        const pattern::Vec2 d = q - goal;
        if (dot(d, d) < best_d) {
            best_d = dot(d, d);
            best = v;
        }
    }
    REQUIRE(best != sim::no_index);
    return best;
}

} // namespace

TEST_CASE("FR-SIM-04, FR-SEW-07: the knife-pleated skirt's 24 pleats stay stacked, in order and "
          "untangled for 10 s on the body (M3 C10)") {
    pattern::Project project = scene::load_sample("pleated_skirt");
    const sim::QualityPreset preset = sim::simulation_settings(project.scene.simulation);
    REQUIRE(project.scene.simulation.quality == pattern::Quality::normal);
    scene::Scene s = scene::make_scene(std::move(project), preset.particle_distance_mm, 0);
    const sim::ColliderSet& body = scene::default_body();
    s.solver->setColliders(body);

    std::vector<std::uint32_t> folds;
    for (int k = 1; k <= pleats; ++k) {
        const std::string name = "Pleat " + std::to_string(k) + " face";
        const auto it = std::find_if(s.project.pieces.begin(), s.project.pieces.end(),
                                     [&](const pattern::Piece& p) { return p.name == name; });
        REQUIRE_MESSAGE(it != s.project.pieces.end(), name);
        folds.push_back(
            fold_vertex(s, static_cast<std::size_t>(std::distance(s.project.pieces.begin(), it))));
    }
    // The steps in angle from each fold to the next, radians, wrapped into (-pi, pi].
    const auto steps = [&](const std::vector<sim::Vec3f>& x) {
        std::vector<double> out;
        for (int k = 0; k < pleats; ++k) {
            const auto angle = [&](int j) {
                const sim::Vec3f p = x[folds[static_cast<std::size_t>(j % pleats)]];
                return std::atan2(static_cast<double>(p.z) - axis_z_m, static_cast<double>(p.x));
            };
            double d = angle(k + 1) - angle(k);
            d -= 2.0 * std::numbers::pi * std::round(d / (2.0 * std::numbers::pi));
            out.push_back(d);
        }
        return out;
    };
    const auto in_order = [&](const std::vector<double>& d) {
        double sum = 0.0;
        for (const double step : d) {
            sum += step;
        }
        const bool one_way = std::all_of(d.begin(), d.end(), [](double v) { return v < 0.0; }) ||
                             std::all_of(d.begin(), d.end(), [](double v) { return v > 0.0; });
        return one_way && std::abs(std::abs(sum) - 2.0 * std::numbers::pi) < 1e-6;
    };

    const std::vector<sim::Vec3f> start = s.positions();
    REQUIRE(scene::crossings(s.sim.mesh, start, s.sim.constraints.sewing) == 0U);
    REQUIRE(in_order(steps(start)));
    REQUIRE(scene::min_distance(s, body) > 0.0);

    const auto started = std::chrono::steady_clock::now();
    for (int f = 1; f <= frames; ++f) {
        s.solver->step(frame_s, preset.step);
    }
    const double wall =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    const std::vector<sim::Vec3f> x = s.positions();
    const std::size_t crossed = scene::crossings(s.sim.mesh, x, s.sim.constraints.sewing);
    const std::vector<double> d = steps(x);
    const auto [least, most] = std::minmax_element(
        d.begin(), d.end(), [](double a, double b) { return std::abs(a) < std::abs(b); });
    std::printf("pleated skirt: %zu vertices on %u threads, 10 s in %.1f s wall time; %zu crossing "
                "edge-triangle pairs; fold steps %.2f to %.2f degrees; least signed distance to "
                "the body %.2f mm\n",
                x.size(), s.solver->stats().threads, wall, crossed,
                *least * 180.0 / std::numbers::pi, *most * 180.0 / std::numbers::pi,
                1e3 * scene::min_distance(s, body));
    CHECK(crossed == 0U);
    CHECK(in_order(d));
}

TEST_CASE("FR-SIM-04, FR-SEW-07: three pleats cut from the knife-pleated skirt stay uncrossed for "
          "40 frames on the body: a quick check of C10's layers and seams (ADR 0008)") {
    // Pleats 1 to 3 of the sample, with the seams and tacks among their eight strips: every kind
    // of join the skirt has (an outer fold, an inner fold, a flat join) between three layers, in
    // about a tenth of its vertices.
    pattern::Project project = scene::load_sample("pleated_skirt");
    const auto kept = [](const std::string& name) {
        for (int k = 1; k <= 3; ++k) {
            const std::string pleat = "Pleat " + std::to_string(k);
            if (name == pleat + " face" || name == pleat + " back" ||
                (k > 1 && name == pleat + " under")) {
                return true;
            }
        }
        return false;
    };
    std::erase_if(project.pieces, [&](const pattern::Piece& p) { return !kept(p.name); });
    const auto in_cut = [&](const Uuid& id) {
        return std::any_of(project.pieces.begin(), project.pieces.end(),
                           [&](const pattern::Piece& p) { return p.id == id; });
    };
    std::erase_if(project.seams, [&](const pattern::Seam& seam) {
        return !in_cut(seam.a.front().piece) || !in_cut(seam.b.front().piece);
    });
    std::erase_if(project.tacks, [&](const pattern::Tack& t) { return !in_cut(t.a.piece); });
    std::erase_if(project.scene.placements,
                  [&](const pattern::Placement& p) { return !in_cut(p.piece); });
    std::erase_if(project.assignments, [&](const auto& entry) { return !in_cut(entry.first); });
    REQUIRE(project.pieces.size() == 8U);
    REQUIRE(project.seams.size() == 7U);
    const sim::QualityPreset preset = sim::simulation_settings(project.scene.simulation);
    scene::Scene s = scene::make_scene(std::move(project), preset.particle_distance_mm, 0);
    s.solver->setColliders(scene::default_body());
    REQUIRE(scene::crossings(s.sim.mesh, s.positions(), s.sim.constraints.sewing) == 0U);
    std::size_t worst = 0;
    for (int f = 0; f < 40; ++f) {
        s.solver->step(frame_s, preset.step);
        worst =
            std::max(worst, scene::crossings(s.sim.mesh, s.positions(), s.sim.constraints.sewing));
    }
    std::printf(
        "three pleats: %zu vertices, at most %zu crossing edge-triangle pairs in 40 frames\n",
        s.positions().size(), worst);
    CHECK(worst == 0U);
}
