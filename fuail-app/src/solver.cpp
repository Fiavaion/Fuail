#include "solver.hpp"

#include <fuail/sim/gpu_solver.hpp>

#include <optional>
#include <utility>

namespace fuail::app {

editor::ActiveSolver make_solver_for(const pattern::Project& project, const sim::Model& model,
                                     const wgpu::Device& device, sim::GpuShaders* shaders) {
    sim::SolverSelection selection =
        sim::select_solver(project.scene.simulation.solver, device, model, {}, shaders);
    editor::ActiveSolver out;
    out.solver = std::move(selection.solver);
    out.name_key = selection.gpu ? "app.drape.solver_gpu" : "app.drape.solver_cpu";
    out.gpu = selection.gpu;
    if (!selection.notice.empty()) {
        out.note = std::move(selection.notice);
    }
    return out;
}

} // namespace fuail::app
