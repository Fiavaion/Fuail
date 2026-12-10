// NFR-PERF-01, indicative: wall time per 1/30 s frame of the GPU and CPU solvers at the Normal
// preset, on a poncho of about 1,000, 10,000 and 30,000 vertices dropped round the built-in body's
// neck, with and without the body. Not in CTest: run fuail-gpu-bench by hand; the results are
// recorded in docs/formats/simulation.md.
#include "scene_support.hpp"

#include <fuail/core/pattern.hpp>
#include <fuail/core/sim.hpp>
#include <fuail/core/uuid.hpp>
#include <fuail/render/gpu.hpp>
#include <fuail/sim/gpu_solver.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <memory>
#include <numbers>
#include <string>
#include <thread>

namespace {

using namespace fuail;

// A width x height mm poncho with a 280 mm neck hole, laid flat at the body's neck.
scene::Scene poncho(double width_mm, double height_mm, double h_mm, unsigned threads) {
    UuidSource ids(41);
    pattern::Project project;
    pattern::Piece piece = scene::rectangle(ids, "Poncho", 0.0, 0.0, width_mm, height_mm);
    pattern::Hole hole;
    hole.id = ids.next();
    constexpr int sides = 32;
    for (int k = 0; k < sides; ++k) {
        const double a = -2.0 * std::numbers::pi * k / sides; // clockwise
        pattern::Node n;
        n.id = ids.next();
        n.position = {(width_mm / 2.0) + (140.0 * std::cos(a)),
                      (height_mm / 2.0) + (140.0 * std::sin(a))};
        hole.nodes.push_back(n);
    }
    piece.holes.push_back(hole);
    project.pieces.push_back(piece);
    scene::place(project, project.pieces[0].id, {0.0, 765.0 + scene::body_lift_mm, 50.0},
                 {-90.0, 0.0, 0.0});
    return scene::make_scene(project, h_mm, threads);
}

// Milliseconds per frame over 30 frames, after 5 to settle the start.
double per_frame_ms(sim::ISolver& solver, const sim::StepSettings& step) {
    constexpr float dt = 1.0F / 30.0F;
    constexpr int warm = 5;
    constexpr int timed = 30;
    for (int f = 0; f < warm; ++f) {
        solver.step(dt, step);
    }
    const auto start = std::chrono::steady_clock::now();
    for (int f = 0; f < timed; ++f) {
        solver.step(dt, step);
    }
    const std::chrono::duration<double, std::milli> wall = std::chrono::steady_clock::now() - start;
    return wall.count() / timed;
}

} // namespace

TEST_CASE("NFR-PERF-01: GPU and CPU frame times at the Normal preset") {
    render::Gpu gpu;
    std::string error;
    REQUIRE_MESSAGE(gpu.init({}, error) == render::GpuStatus::ok, error);
    const unsigned threads = std::max(1U, std::thread::hardware_concurrency());
    const sim::QualityPreset normal = sim::quality_preset(pattern::Quality::normal);
    std::printf("%s; CPU solver on %u threads; Normal preset, %.0f mm\n",
                gpu.adapter_name().c_str(), threads, normal.particle_distance_mm);
    struct Size {
        double width_mm;
        double height_mm;
    };
    for (const Size size : {Size{400.0, 400.0}, Size{1000.0, 900.0}, Size{1750.0, 1550.0}}) {
        for (const bool body : {false, true}) {
            scene::Scene s =
                poncho(size.width_mm, size.height_mm, normal.particle_distance_mm, threads);
            const sim::ColliderSet colliders = body ? scene::default_body() : sim::ColliderSet{};
            s.solver->setColliders(colliders);
            std::unique_ptr<sim::ISolver> on_gpu = sim::make_gpu_solver(gpu.device());
            on_gpu->build(s.sim.mesh, s.sim.params, s.sim.constraints);
            on_gpu->setColliders(colliders);
            const double gpu_ms = per_frame_ms(*on_gpu, normal.step);
            const double cpu_ms = per_frame_ms(*s.solver, normal.step);
            std::printf("%6zu vertices, body %-3s: GPU %7.1f ms/frame, CPU %7.1f ms/frame\n",
                        s.sim.mesh.positions.size(), body ? "yes" : "no", gpu_ms, cpu_ms);
        }
    }
}
