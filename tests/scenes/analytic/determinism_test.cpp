// NFR-QUAL-03 (M2 criterion C4): the CPU solver is bit-reproducible. Two sewn pieces, one corner
// pinned, drape onto a tilted plane for 60 frames at the Normal setting; the positions hash the
// same on a second run, and the same again on one thread instead of four.
#include "../scene_support.hpp"

#include <fuail/core/fabric.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/sim.hpp>
#include <fuail/core/uuid.hpp>

#include <doctest/doctest.h>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <numbers>
#include <thread>
#include <vector>

namespace {

// FNV-1a over the bytes of every position.
std::uint64_t hash(const std::vector<fuail::sim::Vec3f>& x) {
    std::uint64_t h = 1469598103934665603ULL;
    for (const fuail::sim::Vec3f& p : x) {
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

scene::Scene drape(unsigned threads) {
    using namespace fuail;
    UuidSource ids(11);
    pattern::Project project;
    project.pieces.push_back(scene::rectangle(ids, "Left", 0.0, 0.0, 200.0, 300.0));
    project.pieces.push_back(scene::rectangle(ids, "Right", 200.0, 0.0, 400.0, 300.0));
    project.seams.push_back(scene::edge_seam(ids, project.pieces[0], 1, project.pieces[1], 3));
    sim::BuildInput input;
    input.welded.push_back(project.seams.back().id);
    for (const pattern::Piece& p : project.pieces) {
        sim::PieceSetup setup;
        setup.piece = p.id;
        setup.fabric = fabric::default_fabric().parameters;
        const pattern::Vec2 centre = 0.5 * (p.outline[0].position + p.outline[2].position);
        // Hung upright, a little apart, so the seam has to close as it falls.
        setup.placement.position_mm = {centre.x + (centre.x < 200.0 ? -5.0 : 5.0), 400.0 + centre.y,
                                       0.0};
        input.pieces.push_back(setup);
    }
    sim::PinSetup pin;
    pin.at = {project.pieces[0].id, {0.0, 300.0}};
    input.pins.push_back(pin);
    const sim::QualityPreset normal = sim::quality_preset(sim::Quality::normal);
    scene::Scene s = scene::make_scene(project, normal.particle_distance_mm, input, threads);
    sim::ColliderSet colliders;
    const double tilt = 20.0 * std::numbers::pi / 180.0;
    sim::Plane plane;
    plane.normal = {static_cast<float>(std::sin(tilt)), static_cast<float>(std::cos(tilt)), 0.0F};
    plane.offset = 0.3;
    colliders.planes.push_back(plane);
    s.solver->setColliders(colliders);
    return s;
}

// 60 frames at the Normal setting.
void run(scene::Scene& s) {
    const fuail::sim::StepSettings step =
        fuail::sim::quality_preset(fuail::sim::Quality::normal).step;
    for (int f = 0; f < 60; ++f) {
        s.solver->step(1.0F / 30.0F, step);
    }
}

} // namespace

TEST_CASE("NFR-QUAL-03: CPU solver positions hash the same run to run and on any thread count") {
    // The three runs are independent and run side by side; each solver has its own threads.
    std::array<scene::Scene, 3> runs{drape(4), drape(4), drape(1)};
    {
        std::vector<std::thread> threads; // Apple's libc++ has no std::jthread
        for (scene::Scene& s : runs) {
            threads.emplace_back([&s] { run(s); });
        }
        for (std::thread& t : threads) {
            t.join();
        }
    }
    std::array<std::uint64_t, 3> hashes{};
    for (std::size_t i = 0; i < runs.size(); ++i) {
        const auto x = runs[i].positions();
        for (const fuail::sim::Vec3f& p : x) {
            REQUIRE(std::isfinite(p.x + p.y + p.z));
        }
        hashes[i] = hash(x);
    }
    const auto [first, second, single] = hashes;
    std::printf("determinism: 4 threads %016llx, again %016llx, 1 thread %016llx\n",
                static_cast<unsigned long long>(first), static_cast<unsigned long long>(second),
                static_cast<unsigned long long>(single));
    CHECK(first == second);
    CHECK(first == single);
}
