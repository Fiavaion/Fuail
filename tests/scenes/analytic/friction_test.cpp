// Coulomb friction (FR-SIM-03, M2 criterion C7): a strip resting on a plane tilted 2 degrees
// steeper than atan mu slides, and 2 degrees shallower it holds, for two values of the fabric's
// cloth-body friction mu.
#include "../scene_support.hpp"

#include <fuail/core/pattern.hpp>
#include <fuail/core/sim.hpp>

#include <doctest/doctest.h>

#include <cmath>
#include <cstdio>
#include <numbers>

namespace {

using namespace fuail;

constexpr double frame = 1.0 / 30.0;

void run(scene::Slope& s, double seconds) {
    const sim::StepSettings step = sim::quality_preset(pattern::Quality::normal).step;
    for (int f = 0; f < static_cast<int>(std::lround(seconds / frame)); ++f) {
        s.scene.solver->step(static_cast<float>(frame), step);
    }
}

} // namespace

TEST_CASE("FR-SIM-03: a strip slides on a slope 2 degrees steeper than atan mu, and holds on one "
          "2 degrees shallower") {
    for (const double mu : {0.2, 0.5}) {
        const double critical = std::atan(mu) * 180.0 / std::numbers::pi;
        CAPTURE(mu);

        scene::Slope steep = scene::slope(mu, critical + 2.0);
        const double start = scene::travelled(steep, steep.scene.positions());
        run(steep, 2.0);
        const double slid = scene::travelled(steep, steep.scene.positions()) - start;
        // With global damping gamma the centre moves a / gamma (t - (1 - exp(-gamma t)) / gamma).
        const double a = (critical + 2.0) * std::numbers::pi / 180.0;
        const double accel = scene::gravity * (std::sin(a) - mu * std::cos(a));
        const double gamma = sim::quality_preset(pattern::Quality::normal).step.global_damping;
        const double predicted = accel / gamma * (2.0 - (1.0 - std::exp(-gamma * 2.0)) / gamma);

        scene::Slope shallow = scene::slope(mu, critical - 2.0);
        run(shallow, 0.5);
        const double settled = scene::travelled(shallow, shallow.scene.positions());
        run(shallow, 2.0);
        const double held = scene::travelled(shallow, shallow.scene.positions()) - settled;

        std::printf("friction mu %.1f: at %.2f deg slid %.1f mm in 2 s (rigid block %.1f mm); at "
                    "%.2f deg moved %.3f mm in 2 s after settling\n",
                    mu, critical + 2.0, slid * 1e3, predicted * 1e3, critical - 2.0, held * 1e3);
        // Within 2% of the rigid block, as the GPU's slide (gpu_parity_test.cpp): 1.4% on Windows.
        CHECK(std::abs(slid - predicted) < 0.02 * predicted);
        CHECK(std::abs(held) < 0.001);
    }
}
