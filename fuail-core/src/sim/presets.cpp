// Simulation quality presets (FR-SIM-08, ADR 0004) and the project's overrides of them
// (FR-SIM-02, ADR 0005). Values and status: docs/formats/simulation.md.
#include <fuail/core/sim.hpp>

namespace fuail::sim {

QualityPreset quality_preset(pattern::Quality quality) {
    QualityPreset p;
    switch (quality) {
    case pattern::Quality::draft:
        p.particle_distance_mm = 20.0;
        p.step.substeps = 3;
        p.step.iterations = 8;
        p.step.chebyshev_rho = 0.9F;
        break;
    case pattern::Quality::normal:
        p.particle_distance_mm = 10.0;
        p.step.substeps = 5;
        p.step.iterations = 10;
        p.step.chebyshev_rho = 0.9F;
        break;
    case pattern::Quality::fine:
        p.particle_distance_mm = 5.0;
        p.step.substeps = 10;
        p.step.iterations = 20;
        p.step.chebyshev_rho = 0.9F;
        break;
    }
    return p;
}

QualityPreset simulation_settings(const pattern::Simulation& settings) {
    QualityPreset p = quality_preset(settings.quality);
    const pattern::SimulationOverrides& o = settings.overrides;
    p.particle_distance_mm = o.particle_distance_mm.value_or(p.particle_distance_mm);
    p.step.substeps = o.substeps.value_or(p.step.substeps);
    p.step.iterations = o.iterations.value_or(p.step.iterations);
    if (o.gravity_m_s2) {
        p.step.gravity = {0.0F, -static_cast<float>(*o.gravity_m_s2), 0.0F};
    }
    if (o.air_damping) {
        p.step.air_damping = static_cast<float>(*o.air_damping);
    }
    if (o.global_damping) {
        p.step.global_damping = static_cast<float>(*o.global_damping);
    }
    return p;
}

} // namespace fuail::sim
