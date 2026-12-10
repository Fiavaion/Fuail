// The GPU cloth solver and the solver choice (D3, D5, FR-SIM-11, ADR 0004). A separate library,
// fuail-sim-gpu, so that fuail-core never depends on Dawn (NFR-ENG-02). The caller owns the
// WebGPU device, so the renderer and the solver can share it.
#pragma once

#include <fuail/core/message.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/sim.hpp>

#include <memory>
#include <webgpu/webgpu_cpp.h>

namespace fuail::sim {

// Vertex Block Descent in WGSL compute, the same algorithm as the CPU solver (make_cpu_solver) in
// float32 and in the same garment-local frame, so the two agree within each scene's stated
// tolerance (NFR-QUAL-04); docs/formats/simulation.md lists where they differ. Each step() records
// one compute pass, submits it and waits for it, so stats() is current when it returns. The device
// must outlive the solver, and its instance must support timed waits (TimedWaitAny), as
// fuail::render::Gpu's does. Throws std::runtime_error, with the device's message, when the
// shaders do not compile on the device; build() and setColliders() throw std::invalid_argument
// where the CPU solver does, and also when the mesh or the body grid exceeds the device's limits.
[[nodiscard]] std::unique_ptr<ISolver> make_gpu_solver(const wgpu::Device& device);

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
// when the GPU solver cannot start or build on it ("sim.solver.gpu_failed" with its reason).
[[nodiscard]] SolverSelection select_solver(pattern::SolverChoice choice,
                                            const wgpu::Device& device, const Model& model,
                                            const CpuSolverOptions& cpu = {});

} // namespace fuail::sim
