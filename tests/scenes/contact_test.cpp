// Body contact (FR-SIM-03, M2 criterion C7): a sheet dropped on a sphere and a poncho dropped on
// the built-in body's shoulders settle with no vertex inside (signed distance >= 0 everywhere),
// and the sphere drape is bit-reproducible on four threads (NFR-QUAL-03). A tack to the body
// (FR-SEW-09, M2 criterion C9) holds its cloth point within 1 mm of the body point.
#include "scene_support.hpp"

#include <fuail/core/avatar.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/sim.hpp>
#include <fuail/core/uuid.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <numbers>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace fuail;

// Settled: no vertex faster than 5 mm/s over 10 frames (M2 criterion C10).
constexpr double rest_speed = 0.005;

sim::StepSettings normal_step() {
    return sim::quality_preset(pattern::Quality::normal).step;
}

// The Draft mesh (20 mm) with the Normal step: a 10 mm mesh costs four times as long, and these
// scenes must stay within the scene suite's time budget.
double mesh_h() {
    return sim::quality_preset(pattern::Quality::draft).particle_distance_mm;
}

// Lays piece 0 flat, right side up, its centre at `centre_mm`.
void lay_flat(pattern::Project& project, pattern::Point3 centre_mm) {
    scene::place(project, project.pieces[0].id, centre_mm, {-90.0, 0.0, 0.0});
}

// A 400 x 400 mm calico sheet 30 mm above a sphere of radius 150 mm at the origin.
constexpr double sphere_radius_m = 0.15;

sim::ColliderSet sphere_colliders() {
    sim::ColliderSet colliders;
    colliders.spheres.push_back({{0.0, 0.0, 0.0}, sphere_radius_m});
    return colliders;
}

scene::Scene sheet_on_sphere(unsigned threads) {
    UuidSource ids(29);
    pattern::Project project;
    project.pieces.push_back(scene::rectangle(ids, "Sheet", 0.0, 0.0, 400.0, 400.0));
    lay_flat(project, {0.0, 180.0, 0.0});
    scene::Scene s = scene::make_scene(project, mesh_h(), threads);
    s.solver->setColliders(sphere_colliders());
    return s;
}

// A 700 x 500 mm calico poncho with a neck hole 280 mm across, dropped round the built-in body's
// neck from just above its shoulders (the body's neck is at about y = 1.58 m, z = 0.05 m).
scene::Scene poncho(unsigned threads) {
    UuidSource ids(31);
    pattern::Project project;
    pattern::Piece piece = scene::rectangle(ids, "Poncho", 0.0, 0.0, 700.0, 500.0);
    pattern::Hole hole;
    hole.id = ids.next();
    constexpr int sides = 32;
    for (int k = 0; k < sides; ++k) {
        const double a = -2.0 * std::numbers::pi * k / sides; // clockwise
        pattern::Node n;
        n.id = ids.next();
        n.position = {350.0 + 140.0 * std::cos(a), 250.0 + 140.0 * std::sin(a)};
        hole.nodes.push_back(n);
    }
    piece.holes.push_back(hole);
    project.pieces.push_back(piece);
    lay_flat(project, {0.0, 765.0 + scene::body_lift_mm, 50.0});
    scene::Scene s = scene::make_scene(project, mesh_h(), threads);
    s.solver->setColliders(scene::default_body());
    return s;
}

// A point just in front of the built-in body's chest, mm in the body's frame: 3 mm forward of the
// vertex of the rest-pose mesh farthest forward within 30 mm of the centre line at a height of
// 0.5 m above Spike C's origin. Off the skin, so the grid's interpolation (a fraction of a
// millimetre) cannot put the point inside the body, where the tack and the contact would pull
// against each other.
pattern::Point3 chest_point() {
    std::string error;
    const std::optional<avatar::BodyModel> model = avatar::BodyModel::builtin(error);
    REQUIRE_MESSAGE(model.has_value(), error);
    const sim::BodyMesh body = sim::rest_body_mesh(*model);
    sim::Vec3f front{0.0F, 0.0F, -1.0F};
    for (const sim::Vec3f& p : body.positions) {
        if (std::abs(p.x) < 0.03F && std::abs(p.y - (0.5F + 1e-3F * scene::body_lift_mm)) < 0.03F &&
            p.z > front.z) {
            front = p;
        }
    }
    REQUIRE(front.z > 0.0F);
    return {1e3 * front.x, 1e3 * front.y, 1e3 * front.z + 3.0};
}

// A 100 x 150 mm calico strip hanging upright 20 mm in front of the body's chest, its top centre
// tacked to the chest point (FR-SEW-09).
scene::Scene tacked_strip(pattern::Point3 chest_mm) {
    UuidSource ids(43);
    pattern::Project project;
    project.pieces.push_back(scene::rectangle(ids, "Strip", 0.0, 0.0, 100.0, 150.0));
    scene::place(project, project.pieces[0].id, {chest_mm.x, chest_mm.y - 75.0, chest_mm.z + 20.0});
    project.tacks.push_back(
        {ids.next(), {project.pieces[0].id, {50.0, 150.0}}, pattern::BodyPoint{chest_mm}});
    scene::Scene s = scene::make_scene(project, mesh_h(), 4);
    s.solver->setColliders(scene::default_body());
    return s;
}

struct Settled {
    double seconds = -1.0; // simulated, to settling; -1 if it did not within the limit
    double least_m = 0.0;  // the least signed distance of any vertex from settling to the end
};

// Steps until no vertex is faster than rest_speed over 10 frames (M2 criterion C10), then for one
// second more, checking every vertex's signed distance at every frame of that second.
Settled settle(scene::Scene& s, const sim::ColliderSet& colliders, double max_seconds) {
    constexpr double dt = 1.0 / 30.0;
    Settled out;
    int calm = 0;
    double t = 0.0;
    while (t < max_seconds && calm < 10) {
        s.solver->step(static_cast<float>(dt), normal_step());
        t += dt;
        calm = s.solver->stats().max_speed_m_s < rest_speed ? calm + 1 : 0;
    }
    if (calm < 10) {
        return out;
    }
    out.seconds = t;
    out.least_m = scene::min_distance(s, colliders);
    for (int f = 0; f < 30; ++f) {
        s.solver->step(static_cast<float>(dt), normal_step());
        out.least_m = std::min(out.least_m, scene::min_distance(s, colliders));
    }
    return out;
}

} // namespace

TEST_CASE("FR-SIM-03: a sheet dropped on a sphere settles with no vertex inside it") {
    scene::Scene s = sheet_on_sphere(4);
    const Settled end = settle(s, sphere_colliders(), 12.0);
    std::printf("sheet on sphere: %zu vertices, settled after %.2f s simulated, least signed "
                "distance %.3f mm over the next second (thickness %.2f mm)\n",
                s.sim.mesh.positions.size(), end.seconds, end.least_m * 1e3,
                s.sim.params.vertices[0].thickness * 1e3);
    CHECK(end.seconds > 0.0);
    CHECK(end.least_m >= 0.0);
}

TEST_CASE("FR-SIM-03: a poncho dropped on the built-in body's shoulders settles with no vertex "
          "inside it") {
    scene::Scene s = poncho(4);
    const sim::ColliderSet& body = scene::default_body();
    REQUIRE(scene::min_distance(s, body) > 0.0); // it starts clear of the body
    const Settled end = settle(s, body, 12.0);
    std::printf("poncho on body: %zu vertices, settled after %.2f s simulated, least signed "
                "distance %.3f mm over the next second (thickness %.2f mm)\n",
                s.sim.mesh.positions.size(), end.seconds, end.least_m * 1e3,
                s.sim.params.vertices[0].thickness * 1e3);
    CHECK(end.seconds > 0.0);
    CHECK(end.least_m >= 0.0);
}

TEST_CASE("FR-SEW-09: a tack to the body holds its cloth point within 1 mm of the body point") {
    const pattern::Point3 chest = chest_point();
    scene::Scene s = tacked_strip(chest);
    REQUIRE(s.sim.constraints.pins.size() == 1); // the tack, as a spring to the body point
    const sim::ColliderSet& body = scene::default_body();
    const Settled end = settle(s, body, 12.0);
    const sim::BaryPoint& at = s.sim.constraints.pins[0].at;
    const std::vector<sim::Vec3f> x = s.positions();
    std::array<double, 3> p{};
    for (std::size_t j = 0; j < 3; ++j) {
        const sim::Vec3f& q = x[s.sim.mesh.triangles[at.triangle][j]];
        p[0] += at.weights[j] * q.x;
        p[1] += at.weights[j] * q.y;
        p[2] += at.weights[j] * q.z;
    }
    const double gap =
        std::hypot(p[0] - 1e-3 * chest.x, p[1] - 1e-3 * chest.y, p[2] - 1e-3 * chest.z);
    std::printf("strip tacked to the body at (%.1f, %.1f, %.1f) mm: settled after %.2f s "
                "simulated, tacked point %.4f mm from the body point, least signed distance "
                "%.3f mm over the next second\n",
                chest.x, chest.y, chest.z, end.seconds, gap * 1e3, end.least_m * 1e3);
    CHECK(end.seconds > 0.0);
    CHECK(gap < 1e-3);
    CHECK(end.least_m >= 0.0);
}

TEST_CASE("FR-SEW-09, FR-MOT-06: tacks to the body go where the body goes") {
    const std::unique_ptr<sim::ISolver> cpu = sim::make_cpu_solver({.threads = 4});
    const double gap = scene::carried_strip_gap(*cpu);
    std::printf("strip on a moving board: tacks at most %.3f mm out\n", gap * 1e3);
    CHECK(gap < 1e-3);
}

TEST_CASE("FR-MOT-06, NFR-QUAL-03: a run gone on with from a saved state repeats the first run "
          "exactly (M6 C8)") {
    const std::unique_ptr<sim::ISolver> first = sim::make_cpu_solver({.threads = 4});
    const std::unique_ptr<sim::ISolver> second = sim::make_cpu_solver({.threads = 4});
    CHECK(scene::resumed_run_gap(*first, *second) == 0.0);
    CHECK_THROWS_AS(first->restoreState(std::vector<std::uint8_t>(7)), std::invalid_argument);
}

TEST_CASE("FR-MOT-06, FR-SIM-03: a body that moves fast near the cloth is given more substeps") {
    UuidSource ids(53);
    pattern::Project project;
    project.pieces.push_back(scene::rectangle(ids, "Strip", 0.0, 0.0, 100.0, 100.0));
    scene::place(project, project.pieces[0].id, {0.0, 1000.0, 0.0});
    const auto board = [](float x, float z) {
        sim::ColliderSet out;
        out.body = std::make_shared<const sim::BodyMesh>(
            sim::BodyMesh{{{x - 0.1F, 0.9F, z}, {x + 0.1F, 0.9F, z}, {x, 1.1F, z}}, {{0, 1, 2}}});
        return out;
    };
    const auto substeps = [&](float x, float move, int iterations) {
        const scene::Scene s = scene::make_scene(project, 20.0, 1);
        s.solver->setColliders(board(x, -0.05F));
        s.solver->setColliders(board(x, -0.05F - move));
        sim::StepSettings settings = normal_step();
        settings.iterations = iterations;
        s.solver->step(1.0F / 30.0F, settings);
        return s.solver->stats().substeps;
    };
    const int asked = normal_step().substeps;
    CHECK(substeps(0.0F, 0.0F, 10) == asked);
    CHECK(substeps(0.0F, 0.00149F * static_cast<float>(asked), 10) == asked);
    CHECK(substeps(0.0F, 0.0299F, 10) == 20);    // 0.15 mm for each iteration at most
    CHECK(substeps(0.0F, 0.1995F, 100) == 20);   // and 10 mm in each substep at most
    CHECK(substeps(1.0F, 0.1995F, 10) == asked); // far from the cloth it does not matter
}

TEST_CASE("NFR-QUAL-03: the sphere drape hashes the same on two runs of four threads") {
    std::array<scene::Scene, 2> runs{sheet_on_sphere(4), sheet_on_sphere(4)};
    {
        std::vector<std::thread> threads;
        for (scene::Scene& s : runs) {
            threads.emplace_back([&s] {
                for (int f = 0; f < 60; ++f) {
                    s.solver->step(1.0F / 30.0F, normal_step());
                }
            });
        }
        for (std::thread& t : threads) {
            t.join();
        }
    }
    const std::uint64_t first = scene::hash(runs[0].positions());
    const std::uint64_t second = scene::hash(runs[1].positions());
    std::printf("contact determinism: %016llx, again %016llx\n",
                static_cast<unsigned long long>(first), static_cast<unsigned long long>(second));
    CHECK(first == second);
}
