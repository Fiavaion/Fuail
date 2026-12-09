// The one place the app makes the solver a drape runs on (FR-SIM-11).
#pragma once

#include "editor/drape.hpp"

#include <fuail/core/pattern.hpp>

#include <webgpu/webgpu_cpp.h>

namespace fuail::app {

// The solver for the project's choice (scene.simulation.solver). Both choices run the CPU solver
// for now; the GPU solver (M2 round 3, on its own branch) will use `device`, the renderer's, and
// fall back to the CPU with a note when it cannot run.
[[nodiscard]] editor::ActiveSolver make_solver_for(const pattern::Project& project,
                                                   const wgpu::Device& device);

} // namespace fuail::app
