// Simulation quality presets (FR-SIM-08, ADR 0004). Values and status: docs/formats/simulation.md.
#include <fuail/core/sim.hpp>

namespace fuail::sim {

QualityPreset quality_preset(Quality quality) {
    QualityPreset p;
    switch (quality) {
    case Quality::draft:
        p.particle_distance_mm = 20.0;
        p.step.substeps = 3;
        p.step.iterations = 8;
        p.step.chebyshev_rho = 0.9F;
        break;
    case Quality::normal:
        p.particle_distance_mm = 10.0;
        p.step.substeps = 5;
        p.step.iterations = 10;
        p.step.chebyshev_rho = 0.9F;
        break;
    case Quality::fine:
        p.particle_distance_mm = 5.0;
        p.step.substeps = 10;
        p.step.iterations = 20;
        p.step.chebyshev_rho = 0.9F;
        break;
    }
    return p;
}

} // namespace fuail::sim
