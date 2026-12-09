// NFR-QUAL-04 (M2 criterion C5): the GPU solver agrees with the CPU reference. Each scene is built
// once, run to rest on both solvers side by side, and the settled positions compared: mean and
// largest vertex distance, each against the scene's stated tolerance (docs/formats/simulation.md).
// Without a WebGPU adapter every case prints "SKIP:", which CTest reports as skipped; on a
// software adapter so do the drape and poncho, naming it.
#include "scene_support.hpp"

#include <fuail/core/fabric.hpp>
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
#include <limits>
#include <memory>
#include <numbers>
#include <string>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>
#include <webgpu/webgpu_cpp.h>

namespace {

using namespace fuail;

// The first adapter Dawn offers; a software adapter (WARP, SwiftShader) is accepted, so CI runners
// without a GPU still run the small scenes. Every test prints the adapter, its backend and whether
// it is software, so a CI log shows what ran. No device when there is none.
struct Adapter {
    const wgpu::Device* device = nullptr;
    bool software = false;
    std::string name{};
};

const Adapter& adapter() {
    static render::Gpu gpu;
    static const Adapter found = [] {
        Adapter out;
        std::string error;
        render::GpuOptions options;
        options.allow_fallback_adapter = true;
        if (gpu.init(options, error) != render::GpuStatus::ok) {
            std::printf("SKIP: no WebGPU adapter: %s\n", error.c_str());
            return out;
        }
        wgpu::AdapterInfo info;
        out.software = gpu.adapter().GetInfo(&info) == wgpu::Status::Success &&
                       info.adapterType == wgpu::AdapterType::CPU;
        out.device = &gpu.device();
        out.name = gpu.adapter_name();
        std::printf("GPU solver on %s, a %s adapter\n", out.name.c_str(),
                    out.software ? "software" : "hardware");
        return out;
    }();
    return found;
}

const wgpu::Device* device() {
    return adapter().device;
}

// The drape and poncho scenes run hundreds of frames to rest, too slow on a software adapter:
// there they are skipped, naming it.
bool software_skip() {
    if (!adapter().software) {
        return false;
    }
    std::printf("SKIP: %s is a software adapter; this parity scene needs a hardware GPU to finish "
                "in reasonable time\n",
                adapter().name.c_str());
    return true;
}

// Settled: no vertex faster than rest_speed for 10 frames running (M2 criterion C10).
double settle(sim::ISolver& solver, const sim::StepSettings& step, double rest_speed,
              double max_seconds) {
    constexpr float dt = 1.0F / 30.0F;
    int calm = 0;
    double t = 0.0;
    while (t < max_seconds && calm < 10) {
        solver.step(dt, step);
        t += dt;
        calm = solver.stats().max_speed_m_s < rest_speed ? calm + 1 : 0;
    }
    return calm < 10 ? -1.0 : t;
}

struct Parity {
    double cpu_settled_s = 0.0;
    double gpu_settled_s = 0.0;
    double mean_m = 0.0; // GPU against CPU
    double max_m = 0.0;
    double cpu_mean_m = 0.0; // CPU against CPU started one float32 step away
    double cpu_max_m = 0.0;
    double height_m = 0.0;     // the GPU's mean height less the CPU's
    double cpu_height_m = 0.0; // likewise for the nudged CPU run
};

double mean_height(const std::vector<sim::Vec3f>& x) {
    double sum = 0.0;
    for (const sim::Vec3f& p : x) {
        sum += p.y;
    }
    return sum / static_cast<double>(x.size());
}

std::pair<double, double> distance(const std::vector<sim::Vec3f>& a,
                                   const std::vector<sim::Vec3f>& b) {
    double sum = 0.0;
    double largest = 0.0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        const double d = std::hypot(a[i].x - b[i].x, a[i].y - b[i].y, a[i].z - b[i].z);
        REQUIRE(std::isfinite(d));
        sum += d;
        largest = std::max(largest, d);
    }
    return {sum / static_cast<double>(a.size()), largest};
}

std::vector<sim::Vec3f> positions(sim::ISolver& solver, std::size_t count) {
    std::vector<sim::Vec3f> x(count);
    solver.readPositions(x);
    return x;
}

// Runs the scene to rest three ways side by side: on s's CPU solver, on the GPU solver, and on a
// second CPU solver whose start is moved by one float32 step in x at every vertex. The last is the
// yardstick: how far rounding alone moves the settled cloth, which the GPU's float32 arithmetic
// cannot beat.
Parity run_all(scene::Scene& s, const sim::ColliderSet& colliders, const sim::StepSettings& step,
               double rest_speed, double max_seconds) {
    const std::size_t n = s.sim.mesh.positions.size();
    std::unique_ptr<sim::ISolver> gpu = sim::make_gpu_solver(*device());
    std::unique_ptr<sim::ISolver> nudged = sim::make_cpu_solver({.threads = 1});
    for (sim::ISolver* solver : {gpu.get(), nudged.get(), s.solver.get()}) {
        solver->build(s.sim.mesh, s.sim.params, s.sim.constraints);
        solver->setColliders(colliders);
    }
    std::vector<sim::Vec3f> start = positions(*nudged, n);
    for (sim::Vec3f& p : start) {
        p.x = std::nextafter(p.x, std::numeric_limits<float>::max());
    }
    nudged->writePositions(start);
    Parity p;
    std::thread cpu_run(
        [&] { p.cpu_settled_s = settle(*s.solver, step, rest_speed, max_seconds); });
    std::thread nudged_run([&] { settle(*nudged, step, rest_speed, max_seconds); });
    p.gpu_settled_s = settle(*gpu, step, rest_speed, max_seconds);
    cpu_run.join();
    nudged_run.join();
    const std::vector<sim::Vec3f> cpu = positions(*s.solver, n);
    const std::vector<sim::Vec3f> on_gpu = positions(*gpu, n);
    const std::vector<sim::Vec3f> on_nudged = positions(*nudged, n);
    std::tie(p.mean_m, p.max_m) = distance(cpu, on_gpu);
    std::tie(p.cpu_mean_m, p.cpu_max_m) = distance(cpu, on_nudged);
    p.height_m = mean_height(on_gpu) - mean_height(cpu);
    p.cpu_height_m = mean_height(on_nudged) - mean_height(cpu);
    return p;
}

// Tolerances, in metres: mean and largest vertex distance, and the mean height difference.
struct Tolerance {
    double mean_m = 0.0;
    double max_m = 0.0;
    double height_m = 0.0;
};

void check(const char* name, const Parity& p, std::size_t vertices, const Tolerance& tolerance) {
    std::printf("parity %-10s %5zu vertices, settled CPU %5.2f s GPU %5.2f s; GPU-CPU mean "
                "%7.3f mm (tolerance %6.2f) max %7.3f mm (tolerance %6.2f); CPU nudged one "
                "float32 step: mean %7.3f max %7.3f mm\n",
                name, vertices, p.cpu_settled_s, p.gpu_settled_s, p.mean_m * 1e3,
                tolerance.mean_m * 1e3, p.max_m * 1e3, tolerance.max_m * 1e3, p.cpu_mean_m * 1e3,
                p.cpu_max_m * 1e3);
    std::printf("parity %-10s mean height GPU-CPU %+.3f mm, nudged CPU-CPU %+.3f mm\n", name,
                p.height_m * 1e3, p.cpu_height_m * 1e3);
    CHECK_MESSAGE(p.cpu_settled_s > 0.0, name << ": the CPU run did not come to rest");
    CHECK_MESSAGE(p.gpu_settled_s > 0.0, name << ": the GPU run did not come to rest");
    CHECK(p.mean_m < tolerance.mean_m);
    CHECK(p.max_m < tolerance.max_m);
    CHECK(std::abs(p.height_m) < tolerance.height_m);
}

sim::StepSettings normal_step() {
    return sim::quality_preset(pattern::Quality::normal).step;
}

// The Draft mesh with the Normal step, as the contact scenes (contact_test.cpp).
double draft_h() {
    return sim::quality_preset(pattern::Quality::draft).particle_distance_mm;
}

void lay_flat(pattern::Project& project, pattern::Point3 centre_mm) {
    scene::place(project, project.pieces[0].id, centre_mm, {-90.0, 0.0, 0.0});
}

} // namespace

TEST_CASE("NFR-QUAL-04: GPU and CPU agree on a sheet draped over a sphere") {
    if (device() == nullptr || software_skip()) {
        return;
    }
    // As contact_test.cpp: 400 x 400 mm of calico 30 mm above a sphere of radius 150 mm.
    UuidSource ids(29);
    pattern::Project project;
    project.pieces.push_back(scene::rectangle(ids, "Sheet", 0.0, 0.0, 400.0, 400.0));
    lay_flat(project, {0.0, 180.0, 0.0});
    scene::Scene s = scene::make_scene(project, draft_h());
    sim::ColliderSet colliders;
    colliders.spheres.push_back({{0.0, 0.0, 0.0}, 0.15});
    const Parity p = run_all(s, colliders, normal_step(), 0.005, 12.0);
    // Chaotic: one-ulp nudges of the CPU start alone move folds by 9 to 20 mm on average, 62 to
    // 104 mm at most and the mean height by up to 4.3 mm (six nudges, docs/formats/simulation.md),
    // so the tolerances bound that spread, not float32 rounding.
    check("drape", p, s.sim.mesh.positions.size(),
          {.mean_m = 0.025, .max_m = 0.13, .height_m = 0.006});
}

TEST_CASE("NFR-QUAL-04: GPU and CPU agree on a calico cantilever at the Fine setting") {
    if (device() == nullptr) {
        return;
    }
    const fabric::Preset* calico = fabric::find_preset("calico");
    REQUIRE(calico != nullptr);
    scene::Cantilever c = scene::make_cantilever(calico->fabric.parameters, false, 10.0);
    const Parity p =
        run_all(c.scene, {}, sim::quality_preset(pattern::Quality::fine).step, 1e-4, 60.0);
    // One stable shape: float32 rounding moves it by micrometres.
    check("cantilever", p, c.scene.sim.mesh.positions.size(),
          {.mean_m = 1e-4, .max_m = 5e-4, .height_m = 1e-4});
}

TEST_CASE("NFR-QUAL-04: GPU and CPU agree on a calico strip held at its strain limit") {
    if (device() == nullptr) {
        return;
    }
    // FR-SIM-09's scene: a calico strip loaded to twice its strain limit, 10 s at Fine. Without
    // the curvature terms of strain_limit_block the GPU strip fluttered at 6.4 mm/s.
    const fabric::Preset* calico = fabric::find_preset("calico");
    REQUIRE(calico != nullptr);
    const fabric::Parameters& fabric = calico->fabric.parameters;
    scene::Hang h = scene::make_hang(fabric, false, 5.0, 2.0 * fabric.strain_limit_percent / 100.0);
    const std::size_t n = h.scene.sim.mesh.positions.size();
    std::unique_ptr<sim::ISolver> gpu = sim::make_gpu_solver(*device());
    gpu->build(h.scene.sim.mesh, h.scene.sim.params, h.scene.sim.constraints);
    gpu->updateParams(h.load);
    const sim::StepSettings step = sim::quality_preset(pattern::Quality::fine).step;
    for (int f = 0; f < 300; ++f) {
        h.scene.solver->step(1.0F / 30.0F, step);
        gpu->step(1.0F / 30.0F, step);
    }
    const auto [mean, most] = distance(positions(*h.scene.solver, n), positions(*gpu, n));
    const double speed = gpu->stats().max_speed_m_s;
    std::printf("parity limit %5zu vertices; GPU-CPU mean %.4f mm max %.4f mm; GPU fastest %.3f "
                "mm/s\n",
                n, mean * 1e3, most * 1e3, speed * 1e3);
    CHECK(mean < 1e-5);
    CHECK(most < 5e-5);
    CHECK(speed < 1e-4);
}

TEST_CASE("NFR-QUAL-04: GPU and CPU agree on a poncho draped on the built-in body") {
    if (device() == nullptr || software_skip()) {
        return;
    }
    // As contact_test.cpp: 700 x 500 mm of calico with a neck hole, dropped round the neck.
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
    scene::Scene s = scene::make_scene(project, draft_h());
    const Parity p = run_all(s, scene::default_body(), normal_step(), 0.005, 12.0);
    // Chaotic as the drape: nudged CPU runs differ by 11 to 19 mm on average, 85 mm at most, and
    // settle up to 3 mm apart in height.
    check("poncho", p, s.sim.mesh.positions.size(),
          {.mean_m = 0.03, .max_m = 0.15, .height_m = 0.004});
}

TEST_CASE("FR-SIM-11: the automatic choice falls back to the CPU solver with the reason") {
    UuidSource ids(37);
    pattern::Project project;
    project.pieces.push_back(scene::rectangle(ids, "Sheet", 0.0, 0.0, 100.0, 100.0));
    const scene::Scene s = scene::make_scene(project, draft_h());
    const sim::SolverSelection none =
        sim::select_solver(pattern::SolverChoice::automatic, wgpu::Device{}, s.sim);
    REQUIRE(none.solver != nullptr);
    CHECK_FALSE(none.gpu);
    CHECK(none.notice.key == "sim.solver.no_gpu");
    CHECK(none.solver->stats().threads > 0); // the CPU solver
    if (device() == nullptr) {
        return;
    }
    const sim::SolverSelection chosen =
        sim::select_solver(pattern::SolverChoice::cpu, *device(), s.sim);
    CHECK_FALSE(chosen.gpu);
    CHECK(chosen.notice.empty());
    const sim::SolverSelection automatic =
        sim::select_solver(pattern::SolverChoice::automatic, *device(), s.sim);
    CHECK(automatic.gpu);
    CHECK(automatic.notice.empty());
}

TEST_CASE("NFR-QUAL-04: GPU and CPU agree on the friction slope at the default contact stiffness") {
    if (device() == nullptr) {
        return;
    }
    // M2 criterion C7 (friction_test.cpp): 2 degrees steeper than atan mu the strip slides, 2
    // degrees shallower it holds. Friction is lagged from a contact depth of tens of nanometres,
    // so this is the scene that needs the GPU solver's two-part positions.
    const sim::StepSettings step = normal_step();
    constexpr int frames = 60; // 2 s
    for (const double mu : {0.2, 0.5}) {
        CAPTURE(mu);
        const double critical = std::atan(mu) * 180.0 / std::numbers::pi;
        for (const double degrees : {critical + 2.0, critical - 2.0}) {
            scene::Slope s = scene::slope(mu, degrees);
            const std::size_t n = s.scene.sim.mesh.positions.size();
            std::unique_ptr<sim::ISolver> gpu = sim::make_gpu_solver(*device());
            gpu->build(s.scene.sim.mesh, s.scene.sim.params, s.scene.sim.constraints);
            gpu->setColliders(s.colliders);
            const double start = scene::travelled(s, s.scene.positions());
            std::thread cpu_run([&] {
                for (int f = 0; f < frames; ++f) {
                    s.scene.solver->step(1.0F / 30.0F, step);
                }
            });
            for (int f = 0; f < frames; ++f) {
                gpu->step(1.0F / 30.0F, step);
            }
            cpu_run.join();
            const double cpu = scene::travelled(s, s.scene.positions()) - start;
            const double on_gpu = scene::travelled(s, positions(*gpu, n)) - start;
            const double a = degrees * std::numbers::pi / 180.0;
            const double gamma = step.global_damping;
            const double accel = scene::gravity * (std::sin(a) - mu * std::cos(a));
            // A rigid block slides this far, or holds (0) below the critical angle.
            const double block =
                std::max(0.0, accel / gamma * (2.0 - (1.0 - std::exp(-gamma * 2.0)) / gamma));
            std::printf("parity slope mu %.1f at %.2f deg: 2 s moved CPU %.2f mm GPU %.2f mm "
                        "(rigid block %.2f mm)\n",
                        mu, degrees, cpu * 1e3, on_gpu * 1e3, block * 1e3);
            if (degrees > critical) {
                CHECK(std::abs(on_gpu - cpu) < 0.02 * cpu);
                CHECK(std::abs(on_gpu - block) < 0.02 * block);
            } else {
                CHECK(std::abs(on_gpu - cpu) < 0.001);
            }
        }
    }
}
