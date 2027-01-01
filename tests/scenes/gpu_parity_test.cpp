// NFR-QUAL-04 (M2 criterion C5): the GPU solver agrees with the CPU reference. Each scene is built
// once, run to rest on both solvers side by side, and the settled positions compared: mean and
// largest vertex distance, each against the scene's stated tolerance (docs/formats/simulation.md).
// Without a WebGPU adapter, or with only a software one, every case prints "SKIP:", which CTest
// reports as skipped.
#include "gpu_support.hpp"
#include "scene_support.hpp"

#include <fuail/core/fabric.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/sim.hpp>
#include <fuail/core/uuid.hpp>
#include <fuail/sim/gpu_solver.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <memory>
#include <numbers>
#include <optional>
#include <string>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>
#include <webgpu/webgpu_cpp.h>

namespace {

using namespace fuail;
using scene::device;

// Settled: no vertex faster than rest_speed for 10 frames running (M2 criterion C10). The time
// taken, or -1 when it did not settle; overflow is the most contact pairs lost in any step.
double settle(sim::ISolver& solver, const sim::StepSettings& step, double rest_speed,
              double max_seconds, std::uint32_t& overflow) {
    constexpr float dt = 1.0F / 30.0F;
    int calm = 0;
    double t = 0.0;
    while (t < max_seconds && calm < 10) {
        solver.step(dt, step);
        t += dt;
        calm = solver.stats().max_speed_m_s < rest_speed ? calm + 1 : 0;
        overflow = std::max(overflow, solver.stats().pair_overflow);
    }
    return calm < 10 ? -1.0 : t;
}

struct Parity {
    double cpu_settled_s = 0.0;
    double gpu_settled_s = 0.0;
    double nudged_settled_s = 0.0; // the CPU run started one float32 step away
    double mean_m = 0.0;           // GPU against CPU
    double max_m = 0.0;
    double cpu_mean_m = 0.0; // CPU against CPU started one float32 step away
    double cpu_max_m = 0.0;
    double height_m = 0.0;      // the GPU's mean height less the CPU's
    double cpu_height_m = 0.0;  // likewise for the nudged CPU run
    std::uint32_t overflow = 0; // the GPU's contact pairs lost to full lists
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
    std::uint32_t cpu_overflow = 0;
    std::uint32_t nudged_overflow = 0;
    std::thread cpu_run(
        [&] { p.cpu_settled_s = settle(*s.solver, step, rest_speed, max_seconds, cpu_overflow); });
    std::thread nudged_run([&] {
        p.nudged_settled_s = settle(*nudged, step, rest_speed, max_seconds, nudged_overflow);
    });
    p.gpu_settled_s = settle(*gpu, step, rest_speed, max_seconds, p.overflow);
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

// Tolerances, in metres: mean and largest vertex distance, and the mean height difference; and
// whether the scene comes to rest, so that each run must.
struct Tolerance {
    double mean_m = 0.0;
    double max_m = 0.0;
    double height_m = 0.0;
    bool rests = true;
};

void check(const char* name, const Parity& p, std::size_t vertices, const Tolerance& tolerance) {
    std::printf("parity %-10s %5zu vertices, settled CPU %5.2f s GPU %5.2f s; GPU-CPU mean "
                "%7.3f mm (tolerance %6.2f) max %7.3f mm (tolerance %6.2f); CPU nudged one "
                "float32 step: mean %7.3f max %7.3f mm\n",
                name, vertices, p.cpu_settled_s, p.gpu_settled_s, p.mean_m * 1e3,
                tolerance.mean_m * 1e3, p.max_m * 1e3, tolerance.max_m * 1e3, p.cpu_mean_m * 1e3,
                p.cpu_max_m * 1e3);
    std::printf("parity %-10s mean height GPU-CPU %+.3f mm, nudged CPU-CPU %+.3f mm; nudged CPU "
                "settled %5.2f s\n",
                name, p.height_m * 1e3, p.cpu_height_m * 1e3, p.nudged_settled_s);
    if (tolerance.rests) {
        CHECK_MESSAGE(p.cpu_settled_s > 0.0, name << ": the CPU run did not come to rest");
        CHECK_MESSAGE(p.gpu_settled_s > 0.0, name << ": the GPU run did not come to rest");
    }
    CHECK(p.mean_m < tolerance.mean_m);
    CHECK(p.max_m < tolerance.max_m);
    CHECK(std::abs(p.height_m) < tolerance.height_m);
    CHECK(p.overflow == 0U);
}

// A contact scene (ADR 0008) run for `frames` frames from `start` on the CPU solver of s, on the
// GPU solver and on a CPU solver started one float32 step away, side by side: the settled
// distances as in run_all, and on the GPU the most vertex-triangle pairs and lost pairs in any
// step and the most cloth edges through cloth triangles at any frame from `checked_from`.
struct ContactRun {
    double mean_m = 0.0; // GPU against CPU
    double max_m = 0.0;
    double cpu_mean_m = 0.0; // nudged CPU against CPU
    double cpu_max_m = 0.0;
    std::uint32_t pairs = 0;
    std::uint32_t overflow = 0;
    std::size_t crossings = 0;
    std::vector<sim::Vec3f> gpu{};
};

ContactRun run_contact(scene::Scene& s, const sim::ColliderSet& colliders,
                       const std::vector<sim::Vec3f>& start, int frames, int checked_from) {
    const std::size_t n = s.sim.mesh.positions.size();
    std::unique_ptr<sim::ISolver> gpu = sim::make_gpu_solver(*device());
    std::unique_ptr<sim::ISolver> nudged = sim::make_cpu_solver({.threads = 1});
    std::vector<sim::Vec3f> nudge = start;
    for (sim::Vec3f& q : nudge) {
        q.x = std::nextafter(q.x, std::numeric_limits<float>::max());
    }
    for (sim::ISolver* solver : {gpu.get(), nudged.get(), s.solver.get()}) {
        solver->build(s.sim.mesh, s.sim.params, s.sim.constraints);
        solver->setColliders(colliders);
        solver->writePositions(solver == nudged.get() ? nudge : start);
    }
    const sim::StepSettings step = sim::quality_preset(pattern::Quality::normal).step;
    constexpr float dt = 1.0F / 30.0F;
    std::thread cpu_run([&] {
        for (int f = 0; f < frames; ++f) {
            s.solver->step(dt, step);
        }
    });
    std::thread nudged_run([&] {
        for (int f = 0; f < frames; ++f) {
            nudged->step(dt, step);
        }
    });
    ContactRun r;
    for (int f = 0; f < frames; ++f) {
        gpu->step(dt, step);
        r.pairs = std::max(r.pairs, gpu->stats().vertex_triangle_pairs);
        r.overflow = std::max(r.overflow, gpu->stats().pair_overflow);
        if (f >= checked_from) {
            r.crossings = std::max(r.crossings, scene::crossings(s.sim.mesh, positions(*gpu, n)));
        }
    }
    cpu_run.join();
    nudged_run.join();
    const std::vector<sim::Vec3f> cpu = positions(*s.solver, n);
    r.gpu = positions(*gpu, n);
    std::tie(r.mean_m, r.max_m) = distance(cpu, r.gpu);
    std::tie(r.cpu_mean_m, r.cpu_max_m) = distance(cpu, positions(*nudged, n));
    return r;
}

void report(const char* name, const ContactRun& r, std::size_t vertices) {
    std::printf("parity %-10s %5zu vertices; GPU-CPU mean %7.3f mm max %7.3f mm; CPU nudged one "
                "float32 step: mean %7.3f max %7.3f mm; GPU: up to %u vertex-triangle pairs, %u "
                "lost, worst crossings %zu\n",
                name, vertices, r.mean_m * 1e3, r.max_m * 1e3, r.cpu_mean_m * 1e3,
                r.cpu_max_m * 1e3, r.pairs, r.overflow, r.crossings);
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
    if (device() == nullptr) {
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
    if (device() == nullptr) {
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
    lay_flat(project, {0.0, 765.0 + scene::body_lift_mm, 50.0});
    scene::Scene s = scene::make_scene(project, draft_h());
    // The poncho never quite comes to rest on either solver: its corners keep swinging in towards
    // the body at up to 1 mm a frame, and contacts at the neck kick a vertex at up to 200 mm/s
    // now and then. A run that has had 10 frames under 5 mm/s has had them by chance (the CPU
    // after 11.3 s, then up to 200 mm/s again), so every run goes the full 12 s and is compared
    // there, with no settle check.
    const Parity p = run_all(s, scene::default_body(), normal_step(), 0.0, 12.0);
    // Chaotic as the drape: nudged CPU runs differ by 11 to 26 mm on average, 102 mm at most, and
    // over a dozen starts a float32 step or two apart either solver's mean height varies by up to
    // 10 mm, by which way the folds fell.
    check("poncho", p, s.sim.mesh.positions.size(),
          {.mean_m = 0.03, .max_m = 0.15, .height_m = 0.011, .rests = false});
}

TEST_CASE("NFR-QUAL-04: GPU and CPU agree on body contact, square by square, over one frame") {
    if (device() == nullptr) {
        return;
    }
    // The poncho checks GPU body contact only through a chaotic drape, at tolerances a misplaced
    // contact could pass. Here 10 mm calico squares lie on the built-in body, tangent to
    // it, inside its contact band, on smooth patches spread over it, with no gravity: for one
    // frame only contact and friction move them, by about 2 mm. A CPU run started one float32
    // step away is the yardstick, as in run_all. Frictionless squares are no test: contact
    // throws them off at metres a second, and creases and the gaps by the arms are as chaotic.
    const sim::BodyDistance surface(*scene::default_body().body);
    const auto phi = [&surface](sim::Vec3d p) { return surface.signed_distance(p); };
    constexpr double spacing = 0.06; // m between squares
    std::vector<sim::Vec3d> centres;
    std::vector<sim::Vec3d> normals;
    const double lift = 1e-3 * scene::body_lift_mm; // the torso, 0.05 to 0.8 m in Spike C's frame
    for (double y = lift + 0.05; y < lift + 0.8 && centres.size() < 40; y += 0.05) {
        for (double x = -0.25; x <= 0.25; x += 0.05) {
            for (double z = -0.15; z <= 0.15; z += 0.05) {
                sim::Vec3d p{x, y, z};
                if (std::abs(phi(p)) > 0.03) {
                    continue;
                }
                // Newton's method onto the surface.
                const auto gradient = [&phi](sim::Vec3d q) {
                    constexpr double e = 1e-4;
                    return sim::Vec3d{
                        (phi({q.x + e, q.y, q.z}) - phi({q.x - e, q.y, q.z})) / (2 * e),
                        (phi({q.x, q.y + e, q.z}) - phi({q.x, q.y - e, q.z})) / (2 * e),
                        (phi({q.x, q.y, q.z + e}) - phi({q.x, q.y, q.z - e})) / (2 * e)};
                };
                sim::Vec3d g;
                for (int k = 0; k < 8; ++k) {
                    g = gradient(p);
                    const double s = phi(p) / (g.x * g.x + g.y * g.y + g.z * g.z);
                    p = {p.x - s * g.x, p.y - s * g.y, p.z - s * g.z};
                }
                const double gl = std::hypot(g.x, g.y, g.z);
                const sim::Vec3d nrm{g.x / gl, g.y / gl, g.z / gl};
                // The square's own axes once placed (see below). Over the square and 10 mm round
                // it the body stays within 3 mm and its normal within 14 degrees of the centre's:
                // smooth patches only, no fingers, creases or arms close by.
                const double ca = std::sqrt(std::max(0.0, 1.0 - nrm.y * nrm.y));
                const double b = std::atan2(nrm.x, nrm.z);
                const sim::Vec3d u{std::cos(b), 0.0, -std::sin(b)};
                const sim::Vec3d v{-nrm.y * std::sin(b), ca, -nrm.y * std::cos(b)};
                bool smooth = true;
                for (const double i : {-1.0, -0.5, 0.0, 0.5, 1.0}) {
                    for (const double j : {-1.0, -0.5, 0.0, 0.5, 1.0}) {
                        const double h = 0.015; // half the square and 10 mm round it, m
                        const sim::Vec3d q{p.x + h * (i * u.x + j * v.x),
                                           p.y + h * (i * u.y + j * v.y),
                                           p.z + h * (i * u.z + j * v.z)};
                        const sim::Vec3d gq = gradient(q);
                        const double turn = (gq.x * nrm.x + gq.y * nrm.y + gq.z * nrm.z) /
                                            std::hypot(gq.x, gq.y, gq.z);
                        smooth = smooth && std::abs(phi(q)) < 3e-3 && turn > 0.97;
                    }
                }
                const bool far = std::ranges::all_of(centres, [&](const sim::Vec3d& c) {
                    return std::hypot(c.x - p.x, c.y - p.y, c.z - p.z) > spacing;
                });
                if (std::abs(phi(p)) < 1e-5 && far && smooth && centres.size() < 40) {
                    centres.push_back(p);
                    normals.push_back(nrm);
                }
            }
        }
    }
    REQUIRE(centres.size() >= 20);
    UuidSource ids(73);
    pattern::Project project;
    for (std::size_t i = 0; i < centres.size(); ++i) {
        project.pieces.push_back(
            scene::rectangle(ids, "Square " + std::to_string(i), 0.0, 0.0, 10.0, 10.0));
        // Extrinsic X then Y turns the piece's normal, +z, to (cos a sin b, -sin a, cos a cos b).
        const sim::Vec3d& c = centres[i];
        const sim::Vec3d& nrm = normals[i];
        const double a = std::asin(-nrm.y) * 180.0 / std::numbers::pi;
        const double b = std::atan2(nrm.x, nrm.z) * 180.0 / std::numbers::pi;
        scene::place(project, project.pieces.back().id, {1e3 * c.x, 1e3 * c.y, 1e3 * c.z},
                     {a, b, 0.0});
    }
    scene::Scene s = scene::make_scene(project, 5.0);
    const std::size_t n = s.sim.mesh.positions.size();
    sim::StepSettings step = normal_step();
    step.gravity = {0.0F, 0.0F, 0.0F};
    std::unique_ptr<sim::ISolver> gpu = sim::make_gpu_solver(*device());
    std::unique_ptr<sim::ISolver> nudged = sim::make_cpu_solver({.threads = 1});
    for (sim::ISolver* solver : {gpu.get(), nudged.get()}) {
        solver->build(s.sim.mesh, s.sim.params, s.sim.constraints);
    }
    for (sim::ISolver* solver : {gpu.get(), nudged.get(), s.solver.get()}) {
        solver->setColliders(scene::default_body());
    }
    const std::vector<sim::Vec3f> start = positions(*s.solver, n);
    std::vector<sim::Vec3f> nudge = start;
    for (sim::Vec3f& q : nudge) {
        q.x = std::nextafter(q.x, std::numeric_limits<float>::max());
    }
    nudged->writePositions(nudge);
    for (sim::ISolver* solver : {gpu.get(), nudged.get(), s.solver.get()}) {
        solver->step(1.0F / 30.0F, step);
    }
    const std::vector<sim::Vec3f> cpu = positions(*s.solver, n);
    const auto [moved_mean, moved_max] = distance(start, cpu);
    const auto [mean, largest] = distance(cpu, positions(*gpu, n));
    const auto [cpu_mean, cpu_max] = distance(cpu, positions(*nudged, n));
    std::printf("parity contact %zu squares, %zu vertices: contact moved them %.3f mm on average, "
                "%.3f mm at most; GPU-CPU mean %.4f mm, max %.4f mm; CPU nudged one float32 "
                "step: mean %.4f, max %.4f mm\n",
                centres.size(), n, moved_mean * 1e3, moved_max * 1e3, mean * 1e3, largest * 1e3,
                cpu_mean * 1e3, cpu_max * 1e3);
    // Measured on D3D12 (2026-12-10): GPU 0.22 mm mean, 3.4 mm max. Over six runs the nudged CPU
    // spread 0.13 to 0.17 mm mean and 1.3 to 3.0 mm max: some squares slip and some stick, which
    // a float32 step decides. A body contact half a cell (2.5 mm) off gave 3.8 and 19.7 mm.
    CHECK(moved_max > 1e-3); // contact acted
    CHECK(mean < 0.4e-3);
    CHECK(largest < 6e-3);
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

TEST_CASE("NFR-QUAL-04, FR-SIM-04: GPU and CPU agree on a satin strip folded onto itself (M3 C8, "
          "C16)") {
    if (device() == nullptr) {
        return;
    }
    scene::Scene s = scene::satin_strip();
    std::vector<std::uint8_t> top;
    const std::vector<sim::Vec3f> folded = scene::folded_strip(s, top);
    sim::ColliderSet floor;
    floor.planes.push_back({{0.0F, 1.0F, 0.0F}, 0.0});
    const ContactRun r = run_contact(s, floor, folded, 60, 0);
    report("strip", r, folded.size());
    // The top layer rests on the bottom one.
    float lowest_top = std::numeric_limits<float>::infinity();
    for (std::size_t i = 0; i < r.gpu.size(); ++i) {
        if (top[i] != 0 && r.gpu[i].x > 0.02F && r.gpu[i].x < 0.2F) {
            lowest_top = std::min(lowest_top, r.gpu[i].y);
        }
    }
    std::printf("parity strip  GPU: lowest point of the top layer %.2f mm above the floor\n",
                1e3 * lowest_top);
    CHECK(r.pairs > 0U);
    CHECK(r.overflow == 0U);
    CHECK(r.crossings == 0U);
    CHECK(lowest_top > 0.0005F);
    CHECK(lowest_top < 0.002F);
    // Measured on D3D12 (2026-12-10): GPU 0.23 mm mean; the nudged CPU 0.12 mm.
    CHECK(r.mean_m < 0.5e-3);
}

TEST_CASE("NFR-QUAL-04, FR-SIM-04: GPU and CPU agree on two sheets dropped on a ball (M3 C8, "
          "C16)") {
    if (device() == nullptr) {
        return;
    }
    scene::Scene s = scene::two_sheets(30.0, 1);
    const ContactRun r = run_contact(s, scene::two_sheets_ball(), s.positions(), 90, 0);
    report("sheets", r, r.gpu.size());
    CHECK(r.pairs > 0U);
    CHECK(r.overflow == 0U);
    CHECK(r.crossings == 0U);
    // Chaotic: the nudged CPU differs by 21 mm on average, 76 mm at most; the GPU by 17 mm.
    CHECK(r.mean_m < 0.04);
}

TEST_CASE("NFR-QUAL-04, FR-SIM-05: GPU and CPU agree on a higher layer pushed out over a lower one "
          "(M3 C13, C16)") {
    if (device() == nullptr) {
        return;
    }
    // Piece 0 is layer 1 and starts 6 mm below piece 1, layer 0. Crossings are expected while the
    // outer layer passes through; after 1 s, none.
    scene::Scene s = scene::two_sheets(6.0, 1);
    s.sim.mesh.layers = {1, 0};
    const ContactRun r = run_contact(s, scene::two_sheets_ball(), s.positions(), 90, 30);
    report("layers", r, r.gpu.size());
    // The outer layer's centre above the inner layer's.
    const auto centre = [&s](std::size_t piece) {
        std::uint32_t best = 0;
        double best_d = std::numeric_limits<double>::infinity();
        for (auto i = s.sim.mesh.piece_vertex_offset[piece];
             i < s.sim.mesh.piece_vertex_offset[piece + 1]; ++i) {
            const double d =
                std::hypot(s.sim.mesh.pattern_mm[i].x - 200.0, s.sim.mesh.pattern_mm[i].y - 200.0);
            if (d < best_d) {
                best_d = d;
                best = i;
            }
        }
        return best;
    };
    const double above = r.gpu[centre(0)].y - r.gpu[centre(1)].y;
    std::printf("parity layers GPU: the outer layer's centre %.2f mm above the inner one's\n",
                1e3 * above);
    CHECK(above > 0.0003);
    CHECK(r.pairs > 0U);
    CHECK(r.overflow == 0U);
    CHECK(r.crossings == 0U);
    // Chaotic: the nudged CPU differs by 19 mm on average, 78 mm at most.
    CHECK(r.mean_m < 0.04);
}

TEST_CASE("NFR-QUAL-04, FR-SIM-04: GPU and CPU agree on a lower layer placed wrong side out on a "
          "body, as a pleat's under layer is (ADR 0008)") {
    if (device() == nullptr) {
        return;
    }
    // As collision_test.cpp: the lower sheet turned over, its right side towards the ball, which
    // is a body mesh, so the GPU must take each piece's outside from the body. Crossings while the
    // sheets fold over the ball; in the last 1.5 s, none.
    pattern::Project project = scene::two_sheets(6.0, 1).project;
    for (pattern::Placement& placement : project.scene.placements) {
        const bool lower = placement.piece == project.pieces[0].id;
        placement.layer = lower ? 0 : 1;
        if (lower) {
            placement.rotation_deg = {90.0, 0.0, 0.0};
        }
    }
    scene::Scene s = scene::make_scene(project, draft_h(), 1);
    REQUIRE(s.sim.mesh.layers == std::vector<std::uint8_t>{0, 1});
    Message error;
    const std::optional<sim::ColliderSet> colliders =
        sim::body_colliders(scene::ball_body(0.15), error);
    REQUIRE(colliders.has_value());
    const ContactRun r = run_contact(s, *colliders, s.positions(), 90, 45);
    report("turned", r, r.gpu.size());
    // The upper sheet's centre above the lower one's.
    const auto centre = [&s, &r](std::size_t piece) {
        std::uint32_t best = 0;
        double best_d = std::numeric_limits<double>::infinity();
        for (auto i = s.sim.mesh.piece_vertex_offset[piece];
             i < s.sim.mesh.piece_vertex_offset[piece + 1]; ++i) {
            const double d =
                std::hypot(s.sim.mesh.pattern_mm[i].x - 200.0, s.sim.mesh.pattern_mm[i].y - 200.0);
            if (d < best_d) {
                best_d = d;
                best = i;
            }
        }
        return r.gpu[best].y;
    };
    const double above = centre(1) - centre(0);
    std::printf("parity turned GPU: the upper sheet's centre %.2f mm above the lower one's\n",
                1e3 * above);
    // Two vertices, not the gap to the lower surface: contact holds them within a thickness
    // (0.35 mm) of each other, so the check is only that the upper one is above.
    CHECK(above > 0.0);
    CHECK(r.overflow == 0U);
    CHECK(r.crossings == 0U);
    CHECK(r.mean_m < 0.04);
}

TEST_CASE("FR-SEW-05, FR-SIM-07: on the GPU too, a welded seam whose piece is moved away is sewn "
          "shut again") {
    if (device() == nullptr) {
        return;
    }
    const scene::Cantilever c = scene::make_cantilever(fabric::default_fabric().parameters, false,
                                                       10.0, scene::Split::welded);
    const std::unique_ptr<sim::ISolver> gpu = sim::make_gpu_solver(*device());
    const scene::PartedSeam r = scene::part_seam(c.scene, *gpu);
    std::printf("parted seam, GPU: fastest vertex %.2f m/s, %.4f mm open after 2 s\n",
                r.fastest_mps, r.gap_m * 1e3);
    CHECK(r.fastest_mps < 1.0); // snapping shut in one frame is 1.5 m/s
    CHECK(r.gap_m < 1e-3);
}

TEST_CASE(
    "NFR-QUAL-04, FR-SIM-05: GPU and CPU agree on two halves that start through each other at "
    "their seam (ADR 0008)") {
    if (device() == nullptr) {
        return;
    }
    scene::Scene s = scene::crossed_seam(30.0, 10.0, 1);
    const auto& sewing = s.sim.constraints.sewing;
    REQUIRE(scene::crossings(s.sim.mesh, s.positions(), sewing) > 0U);
    const ContactRun r = run_contact(s, scene::two_sheets_ball(), s.positions(), 60, 60);
    report("seam", r, r.gpu.size());
    CHECK(scene::crossings(s.sim.mesh, r.gpu, sewing) == 0U);
    CHECK(scene::crossings(s.sim.mesh, s.positions(), sewing) == 0U);
    CHECK(r.overflow == 0U);
    CHECK(r.mean_m < 0.04);
}

TEST_CASE("NFR-QUAL-04, FR-MOT-06: on the GPU too, tacks to the body go where the body goes") {
    if (device() == nullptr) {
        return;
    }
    const std::unique_ptr<sim::ISolver> gpu = sim::make_gpu_solver(*device());
    const double gap = scene::carried_strip_gap(*gpu);
    std::printf("strip on a moving board, GPU: tacks at most %.3f mm out\n", gap * 1e3);
    CHECK(gap < 1e-3);
}

TEST_CASE("FR-MOT-06: a leap of the body that takes more substeps than fit one buffer is walked on "
          "the GPU whole") {
    if (device() == nullptr) {
        return;
    }
    // A strip of calico tacked to the built-in body's chest, which goes 400 mm in one frame.
    UuidSource ids(53);
    pattern::Project project;
    project.pieces.push_back(scene::rectangle(ids, "Strip", 0.0, 0.0, 100.0, 150.0));
    scene::place(project, project.pieces[0].id, {0.0, 1300.0, 200.0});
    for (const double x : {10.0, 90.0}) {
        project.tacks.push_back({ids.next(),
                                 {project.pieces[0].id, {x, 145.0}},
                                 pattern::BodyPoint{{x - 50.0, 1370.0, 200.0}}});
    }
    scene::Scene s = scene::make_scene(project, draft_h());
    const sim::ColliderSet& body = scene::default_body();
    sim::hold_to_body(s.sim.constraints, *body.body);
    sim::BodyMesh leapt = *body.body;
    for (sim::Vec3f& p : leapt.positions) {
        p.x += 0.4F;
    }
    sim::ColliderSet there;
    there.body = std::make_shared<const sim::BodyMesh>(std::move(leapt));

    const std::unique_ptr<sim::ISolver> gpu = sim::make_gpu_solver(*device());
    gpu->build(s.sim.mesh, s.sim.params, s.sim.constraints);
    gpu->setColliders(body);
    gpu->setColliders(there);
    gpu->step(1.0F / 30.0F, sim::quality_preset(pattern::Quality::draft).step);
    std::vector<sim::Vec3f> x(s.sim.mesh.positions.size());
    gpu->readPositions(x);
    double least = 1.0;
    for (std::size_t v = 0; v < x.size(); ++v) {
        least = std::min(least, double{x[v].x} - s.sim.mesh.positions[v].x);
    }
    std::printf("leap, GPU: %d substeps, every vertex at least %.0f mm on\n", gpu->stats().substeps,
                least * 1e3);
    CHECK(gpu->stats().substeps > 150);
    CHECK(least > 0.2);
}

TEST_CASE("FR-MOT-06: on the GPU too, a run goes on from a saved state") {
    if (device() == nullptr) {
        return;
    }
    const std::unique_ptr<sim::ISolver> first = sim::make_gpu_solver(*device());
    const std::unique_ptr<sim::ISolver> second = sim::make_gpu_solver(*device());
    const double gap = scene::resumed_run_gap(*first, *second);
    std::printf("resumed run, GPU: at most %.4f mm from the first\n", gap * 1e3);
    CHECK(gap < 1e-3);
}

TEST_CASE("FR-SIM-04, FR-MOT-06: on the GPU too, two layers carried along keep their speed and "
          "their shape (ADR 0008)") {
    if (device() == nullptr) {
        return;
    }
    for (const double speed : {0.05, 0.2, 1.2}) {
        const std::unique_ptr<sim::ISolver> solver = sim::make_gpu_solver(*device());
        const scene::Carried c = scene::carried_layers(*solver, speed);
        std::printf("two layers at %.2f m/s, GPU: went %.1f mm of %.1f, bent by %.3f mm\n", speed,
                    c.went_m * 1e3, c.due_m * 1e3, c.bent_m * 1e3);
        CHECK(std::abs(c.went_m / c.due_m - 1.0) < 0.01);
        CHECK(c.bent_m < 1e-4);
    }
}
