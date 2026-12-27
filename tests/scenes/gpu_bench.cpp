// NFR-PERF-01, indicative: wall time per 1/30 s frame of the GPU and CPU solvers at the Normal
// preset, on a poncho of about 1,000, 10,000 and 30,000 vertices dropped round the built-in body's
// neck, with and without the body, and the GPU time of each pass at 30,000 vertices on the body,
// where the adapter has timestamp queries. Not in CTest: run fuail-gpu-bench by hand; the results
// are recorded in docs/formats/simulation.md.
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
#include <future>
#include <memory>
#include <numbers>
#include <string>
#include <thread>
#include <utility>
#include <vector>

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

namespace {

// Where the GPU time of a frame goes: GPU time per entry point over 30 timed frames, each dispatch
// timed in a pass of its own (make_timed_gpu_solver), beside the untimed solver's frame time.
void time_passes(scene::Scene s, const sim::ColliderSet& colliders, const sim::StepSettings& step) {
    render::Gpu gpu;
    std::string error;
    render::GpuOptions options;
    options.timestamps = true;
    options.shader_cache = render::user_shader_cache();
    REQUIRE_MESSAGE(gpu.init(options, error) == render::GpuStatus::ok, error);
    if (!gpu.device().HasFeature(wgpu::FeatureName::TimestampQuery)) {
        MESSAGE(gpu.adapter_name() << " has no timestamp queries: not timed");
        return;
    }
    std::unique_ptr<sim::ISolver> plain = sim::make_gpu_solver(gpu.device());
    plain->build(s.sim.mesh, s.sim.params, s.sim.constraints);
    plain->setColliders(colliders);
    const double frame_ms = per_frame_ms(*plain, step);
    const sim::SolverStats stats = plain->stats();

    sim::PassTimes times;
    std::unique_ptr<sim::ISolver> timed = sim::make_timed_gpu_solver(gpu.device(), times);
    timed->build(s.sim.mesh, s.sim.params, s.sim.constraints);
    timed->setColliders(colliders);
    constexpr float dt = 1.0F / 30.0F;
    for (int f = 0; f < 5; ++f) {
        timed->step(dt, step);
    }
    times = sim::PassTimes{};
    for (int f = 0; f < 30; ++f) {
        timed->step(dt, step);
    }
    std::sort(
        times.rows.begin(), times.rows.end(),
        [](const sim::PassTimes::Row& a, const sim::PassTimes::Row& b) { return a.ms > b.ms; });
    double total = 0.0;
    for (const sim::PassTimes::Row& r : times.rows) {
        total += r.ms;
    }
    std::printf("%s; %zu vertices, %u colours, body yes: untimed %.1f ms/frame, %u detections in "
                "the last frame, pair overflow %u\n",
                gpu.adapter_name().c_str(), s.sim.mesh.positions.size(), stats.colours, frame_ms,
                stats.detections, stats.pair_overflow);
    std::printf("GPU time in dispatches %.1f ms/frame:\n", total / times.steps);
    for (const sim::PassTimes::Row& r : times.rows) {
        std::printf("  %-16s %7.2f ms/frame %6.1f dispatches/frame\n", r.entry.c_str(),
                    r.ms / times.steps, static_cast<double>(r.dispatches) / times.steps);
    }
    CHECK(stats.pair_overflow == 0);
}

void time_sample(const char* name, pattern::Quality quality) {
    pattern::Project project = scene::load_sample(name);
    const sim::ColliderSet body = scene::body_of(project);
    const sim::QualityPreset preset = sim::quality_preset(quality);
    time_passes(scene::make_scene(std::move(project), preset.particle_distance_mm, 1), body,
                preset.step);
}

} // namespace

TEST_CASE("NFR-PERF-01: GPU time per pass, 31 052-vertex poncho on the body, Normal preset") {
    const sim::QualityPreset normal = sim::quality_preset(pattern::Quality::normal);
    time_passes(poncho(1750.0, 1550.0, normal.particle_distance_mm, 1), scene::default_body(),
                normal.step);
}

TEST_CASE("NFR-PERF-01: GPU time per pass, the sample T-shirt, Draft preset") {
    time_sample("t_shirt", pattern::Quality::draft);
}

TEST_CASE("NFR-PERF-01: GPU time per pass, the sample T-shirt, Normal preset") {
    time_sample("t_shirt", pattern::Quality::normal);
}

// Whether the window keeps drawing while the solver works (render::Gpu::solver_device): how long a
// small piece of work on the drawing device takes from hand-over to done.
TEST_CASE("NFR-PERF-01: drawing while the sample T-shirt drapes at Normal") {
    render::Gpu gpu;
    std::string error;
    REQUIRE_MESSAGE(gpu.init({}, error) == render::GpuStatus::ok, error);
    REQUIRE(gpu.solver_device() != nullptr);
    pattern::Project project = scene::load_sample("t_shirt");
    const sim::ColliderSet body = scene::body_of(project);
    const sim::QualityPreset normal = sim::quality_preset(pattern::Quality::normal);
    const scene::Scene s = scene::make_scene(std::move(project), normal.particle_distance_mm, 1);
    std::unique_ptr<sim::ISolver> solver = sim::make_gpu_solver(gpu.solver_device());
    solver->build(s.sim.mesh, s.sim.params, s.sim.constraints);
    solver->setColliders(body);

    wgpu::TextureDescriptor descriptor;
    descriptor.usage = wgpu::TextureUsage::RenderAttachment;
    descriptor.size = {1920, 1080};
    descriptor.format = wgpu::TextureFormat::RGBA8Unorm;
    const wgpu::Texture picture = gpu.device().CreateTexture(&descriptor);
    const auto draw_ms = [&] {
        const auto start = std::chrono::steady_clock::now();
        wgpu::RenderPassColorAttachment colour;
        colour.view = picture.CreateView();
        colour.loadOp = wgpu::LoadOp::Clear;
        colour.storeOp = wgpu::StoreOp::Store;
        wgpu::RenderPassDescriptor pass;
        pass.colorAttachmentCount = 1;
        pass.colorAttachments = &colour;
        const wgpu::CommandEncoder encoder = gpu.device().CreateCommandEncoder();
        encoder.BeginRenderPass(&pass).End();
        const wgpu::CommandBuffer commands = encoder.Finish();
        gpu.queue().Submit(1, &commands);
        REQUIRE(gpu.wait(
            gpu.queue().OnSubmittedWorkDone(wgpu::CallbackMode::WaitAnyOnly,
                                            [](wgpu::QueueWorkDoneStatus, wgpu::StringView) {}),
            error));
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
            .count();
    };
    const double frame_ms = per_frame_ms(*solver, normal.step);
    std::future<double> work =
        std::async(std::launch::async, [&] { return per_frame_ms(*solver, normal.step); });
    std::vector<double> waits;
    while (work.wait_for(std::chrono::milliseconds(5)) != std::future_status::ready) {
        waits.push_back(draw_ms());
    }
    std::sort(waits.begin(), waits.end());
    std::printf("Drawing beside the solver: %zu draws, half within %.1f ms, 99 in 100 within %.1f "
                "ms, the slowest %.1f ms; the solver %.1f ms/frame alone, %.1f beside drawing\n",
                waits.size(), waits[waits.size() / 2], waits[waits.size() * 99 / 100], waits.back(),
                frame_ms, work.get());
}
