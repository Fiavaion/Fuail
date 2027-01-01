// Cloth in motion, on the CPU solver (D22): contact between its layers must not brake or bend cloth
// that is only carried along, and a moving strip must be as stiff as its fabric says.
#include "../scene_support.hpp"

#include <fuail/core/fabric.hpp>
#include <fuail/core/runway.hpp>
#include <fuail/core/sim.hpp>

#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <memory>
#include <numbers>
#include <vector>

using namespace fuail;

// At 0.2 m/s the bounds once held both sheets back: they went 46 mm of 73 and crumpled by 28 mm.
TEST_CASE("FR-SIM-04, FR-MOT-06: two layers carried along at a steady speed keep their speed and "
          "their shape (ADR 0008)") {
    for (const double speed : {0.05, 0.2, 1.2}) {
        const std::unique_ptr<sim::ISolver> solver = sim::make_cpu_solver({.threads = 4});
        const scene::Carried c = scene::carried_layers(*solver, speed);
        std::printf("two layers at %.2f m/s: went %.1f mm of %.1f, bent by %.3f mm\n", speed,
                    c.went_m * 1e3, c.due_m * 1e3, c.bent_m * 1e3);
        CHECK(std::abs(c.went_m / c.due_m - 1.0) < 0.01);
        CHECK(c.bent_m < 1e-4);
    }
}

// The lowest swing of a strip held at one end, with no gravity and no air: f = 3.516 / (2 pi L²)
// sqrt(B / rho) (Euler-Bernoulli), so the stiffness goes as f².
TEST_CASE(
    "FR-SIM-02, FR-MOT-06: a calico strip swings at the speed its bending stiffness gives, in "
    "the substeps a walk takes at least") {
    const fabric::Parameters& calico = fabric::default_fabric().parameters;
    const sim::QualityPreset normal = sim::quality_preset(pattern::Quality::normal);
    scene::Cantilever c = scene::make_cantilever(calico, false, normal.particle_distance_mm);
    sim::StepSettings step = normal.step;
    step.substeps = motion::Run::least_substeps;
    step.global_damping = 0.0F;
    step.air_damping = 0.0F;
    constexpr double dt = 1.0 / 30.0;
    step.gravity = {0.0F, -0.5F, 0.0F}; // pushed aside a little, then let go
    for (int f = 0; f < 3; ++f) {
        c.scene.solver->step(static_cast<float>(dt), step);
    }
    step.gravity = {};
    std::vector<double> crossings; // zero crossings of the tip, s
    double before = scene::tip_drop(c);
    for (int f = 1; f <= 60; ++f) {
        c.scene.solver->step(static_cast<float>(dt), step);
        const double now = scene::tip_drop(c);
        if ((before < 0.0) != (now < 0.0)) {
            crossings.push_back(dt * (f - now / (now - before)));
        }
        before = now;
    }
    REQUIRE(crossings.size() >= 5);
    const double measured =
        0.5 * static_cast<double>(crossings.size() - 1) / (crossings.back() - crossings.front());
    const double length = c.overhang_m;
    const double analytic =
        3.516 / (2.0 * std::numbers::pi * length * length) *
        std::sqrt(calico.bending_warp_un_m * 1e-6 / (calico.density_g_m2 * 1e-3));
    std::printf("calico strip of %.0f mm swings at %.2f Hz, analytic %.2f Hz\n", length * 1e3,
                measured, analytic);
    CHECK(std::abs(measured / analytic - 1.0) < 0.10);
}
