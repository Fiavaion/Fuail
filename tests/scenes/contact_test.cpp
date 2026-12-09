// Body contact (FR-SIM-03, M2 criterion C7): a sheet dropped on a sphere and a poncho dropped on
// the built-in body's shoulders settle with no vertex inside (signed distance >= 0 everywhere),
// and the sphere drape is bit-reproducible on four threads (NFR-QUAL-03).
#include "scene_support.hpp"

#include <fuail/core/pattern.hpp>
#include <fuail/core/sim.hpp>
#include <fuail/core/uuid.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <numbers>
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
// neck from just above its shoulders (the body's neck is at about y = 0.76 m, z = 0.05 m).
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
    lay_flat(project, {0.0, 765.0, 50.0});
    scene::Scene s = scene::make_scene(project, mesh_h(), threads);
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

// FNV-1a over the bytes of every position.
std::uint64_t hash(const std::vector<sim::Vec3f>& x) {
    std::uint64_t h = 1469598103934665603ULL;
    for (const sim::Vec3f& p : x) {
        for (const float c : {p.x, p.y, p.z}) {
            std::uint32_t bits = 0;
            std::memcpy(&bits, &c, sizeof bits);
            for (int b = 0; b < 4; ++b) {
                h ^= (bits >> (8 * b)) & 0xFFU;
                h *= 1099511628211ULL;
            }
        }
    }
    return h;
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
    const std::uint64_t first = hash(runs[0].positions());
    const std::uint64_t second = hash(runs[1].positions());
    std::printf("contact determinism: %016llx, again %016llx\n",
                static_cast<unsigned long long>(first), static_cast<unsigned long long>(second));
    CHECK(first == second);
}
