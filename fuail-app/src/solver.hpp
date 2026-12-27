// The one place the app makes the solver a drape runs on (FR-SIM-11).
#pragma once

#include "editor/drape.hpp"

#include <fuail/core/pattern.hpp>
#include <fuail/core/sim.hpp>
#include <fuail/sim/gpu_solver.hpp>

#include <webgpu/webgpu_cpp.h>

namespace fuail::app {

// The solver for the project's choice (scene.simulation.solver), built from `model`: the GPU
// solver on `device`, the renderer's, for automatic; the CPU solver for cpu, or with a note when
// the GPU solver cannot run or its shaders are not ready (sim::select_solver).
[[nodiscard]] editor::ActiveSolver make_solver_for(const pattern::Project& project,
                                                   const sim::Model& model,
                                                   const wgpu::Device& device,
                                                   sim::GpuShaders* shaders);

} // namespace fuail::app
