// Coulomb friction (FR-SIM-03, M2 criterion C7): a strip resting on a plane tilted 2 degrees
// steeper than atan mu slides, and 2 degrees shallower it holds, for two values of the fabric's
// cloth-body friction mu.
#include "../scene_support.hpp"

#include <fuail/core/fabric.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/sim.hpp>
#include <fuail/core/uuid.hpp>

#include <doctest/doctest.h>

#include <cmath>
#include <cstdio>
#include <numbers>

namespace {

using namespace fuail;

constexpr double frame = 1.0 / 30.0;

struct Slope {
    scene::Scene scene{};
    sim::Vec3d downhill{}; // unit, along the plane
};

// A 100 x 40 mm calico strip with friction mu lying on a plane through the origin tilted by
// `degrees` about Z, so that it would slide towards +X.
Slope slope(double mu, double degrees) {
    UuidSource ids(23);
    pattern::Project project;
    project.pieces.push_back(scene::rectangle(ids, "Strip", 0.0, 0.0, 100.0, 40.0));
    fabric::Parameters cloth = fabric::default_fabric().parameters;
    cloth.friction_body = mu;
    scene::cut_all_from(ids, project, cloth);
    const double a = degrees * std::numbers::pi / 180.0;
    const sim::Vec3d normal{std::sin(a), std::cos(a), 0.0};
    // Face up (X by -90), then tilted with the plane (Z by -degrees), resting at its thickness.
    const double t = cloth.thickness_mm;
    scene::place(project, project.pieces[0].id, {t * normal.x, t * normal.y, 0.0},
                 {-90.0, 0.0, -degrees});
    Slope s{scene::make_scene(project,
                              sim::quality_preset(pattern::Quality::normal).particle_distance_mm),
            {std::cos(a), -std::sin(a), 0.0}};
    sim::ColliderSet colliders;
    colliders.planes.push_back(
        {{static_cast<float>(normal.x), static_cast<float>(normal.y), 0.0F}, 0.0});
    s.scene.solver->setColliders(colliders);
    return s;
}

// How far the strip's centre has moved down the slope, m.
double travelled(const Slope& s) {
    double sum = 0.0;
    const auto x = s.scene.positions();
    for (const sim::Vec3f& p : x) {
        sum += p.x * s.downhill.x + p.y * s.downhill.y;
    }
    return sum / static_cast<double>(x.size());
}

void run(Slope& s, double seconds) {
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

        Slope steep = slope(mu, critical + 2.0);
        const double start = travelled(steep);
        run(steep, 2.0);
        const double slid = travelled(steep) - start;
        // With global damping gamma the centre moves a / gamma (t - (1 - exp(-gamma t)) / gamma).
        const double a = (critical + 2.0) * std::numbers::pi / 180.0;
        const double accel = scene::gravity * (std::sin(a) - mu * std::cos(a));
        const double gamma = sim::quality_preset(pattern::Quality::normal).step.global_damping;
        const double predicted = accel / gamma * (2.0 - (1.0 - std::exp(-gamma * 2.0)) / gamma);

        Slope shallow = slope(mu, critical - 2.0);
        run(shallow, 0.5);
        const double settled = travelled(shallow);
        run(shallow, 2.0);
        const double held = travelled(shallow) - settled;

        std::printf("friction mu %.1f: at %.2f deg slid %.1f mm in 2 s (rigid block %.1f mm); at "
                    "%.2f deg moved %.3f mm in 2 s after settling\n",
                    mu, critical + 2.0, slid * 1e3, predicted * 1e3, critical - 2.0, held * 1e3);
        CHECK(slid > 0.020);
        CHECK(std::abs(held) < 0.001);
    }
}
