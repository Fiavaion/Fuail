// The GPU cloth solver and the solver choice (D3, D5, FR-SIM-11, ADR 0004). A separate library,
// fuail-sim-gpu, so that fuail-core never depends on Dawn (NFR-ENG-02). The caller owns the
// WebGPU device, so the renderer and the solver can share it.
#pragma once

#include <fuail/core/message.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/sim.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include <webgpu/webgpu_cpp.h>

namespace fuail::sim {

// The GPU solver's shaders on one device. Compiling them for the first time on a machine takes tens
// of seconds, so a program with a window starts it early and drapes on the CPU solver until they
// are ready. Used from one thread; the device must outlive them.
class GpuShaders {
public:
    GpuShaders() = default;
    GpuShaders(const GpuShaders&) = delete;
    GpuShaders& operator=(const GpuShaders&) = delete;
    GpuShaders(GpuShaders&&) = delete;
    GpuShaders& operator=(GpuShaders&&) = delete;
    virtual ~GpuShaders() = default;
    // Whether compiling has ended, well or not. Returns at once.
    [[nodiscard]] virtual bool ready() = 0;
};

// Starts compiling them on the device's own threads. Destroying them waits for that to end.
[[nodiscard]] std::shared_ptr<GpuShaders> compile_gpu_shaders(const wgpu::Device& device);

// Vertex Block Descent in WGSL compute, the same algorithm as the CPU solver (make_cpu_solver) in
// float32 and in the same garment-local frame, so the two agree within each scene's stated
// tolerance (NFR-QUAL-04); docs/formats/simulation.md lists where they differ. Each step() records
// one compute pass, submits it and waits for it, so stats() is current when it returns. The device
// must outlive the solver, and its instance must support timed waits (TimedWaitAny), as
// fuail::render::Gpu's does. Throws std::runtime_error, with the device's message, when the
// shaders do not compile on the device; build() and setColliders() throw std::invalid_argument
// where the CPU solver does, and also when the mesh or the body grid exceeds the device's limits.
// Waits for `shaders`, which only this call uses; compiles its own without them.
[[nodiscard]] std::unique_ptr<ISolver> make_gpu_solver(const wgpu::Device& device,
                                                       GpuShaders* shaders = nullptr);

// GPU time by entry point, summed over the steps of a timed solver (NFR-PERF-01, benches only).
struct PassTimes {
    struct Row {
        std::string entry; // the WGSL entry point
        std::uint64_t dispatches = 0;
        double ms = 0.0; // GPU time between its passes' start and end timestamps
    };
    std::vector<Row> rows{};
    int steps = 0;
};

// The GPU solver, timing every dispatch of step() with timestamp queries into `times`. Each
// dispatch gets a compute pass of its own, so a timed step is slower than an untimed one; the
// times show where a step's GPU time goes. The device must have FeatureName::TimestampQuery
// (render::GpuOptions::timestamps); without it this throws std::invalid_argument.
[[nodiscard]] std::unique_ptr<ISolver> make_timed_gpu_solver(const wgpu::Device& device,
                                                             PassTimes& times);

// The solver a simulation runs on (FR-SIM-11), built from the model.
struct SolverSelection {
    std::unique_ptr<ISolver> solver{};
    bool gpu = false;
    // Why an automatic choice runs on the CPU, as a "sim.solver.*" string-table key; empty when
    // the GPU solver runs or the CPU solver was chosen.
    Message notice{};
};

// The GPU solver on `device` for SolverChoice::automatic, built from `model`; the CPU solver
// when the choice is cpu, when `device` is null (no suitable adapter: "sim.solver.no_gpu"), or
// when the GPU solver cannot start or build on it ("sim.solver.gpu_failed" with its reason). With
// `shaders`, it never waits for them: until they are ready it is the CPU solver
// ("sim.solver.gpu_preparing").
[[nodiscard]] SolverSelection select_solver(pattern::SolverChoice choice,
                                            const wgpu::Device& device, const Model& model,
                                            const CpuSolverOptions& cpu = {},
                                            GpuShaders* shaders = nullptr);

} // namespace fuail::sim
