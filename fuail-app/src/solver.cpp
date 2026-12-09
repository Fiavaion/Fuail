#include "solver.hpp"

#include <fuail/core/sim.hpp>

#include <optional>

namespace fuail::app {

editor::ActiveSolver make_solver_for(const pattern::Project& /*project*/,
                                     const wgpu::Device& /*device*/) {
    return {sim::make_cpu_solver(), "app.drape.solver_cpu", std::nullopt};
}

} // namespace fuail::app
