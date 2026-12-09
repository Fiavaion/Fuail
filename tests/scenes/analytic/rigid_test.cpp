// Rigid motion (FR-SIM-02, D5): with damping and air drag off, a falling sheet falls as implicit
// Euler says it must, and a stiff sheet pinned at one corner swings in its own plane as a compound
// pendulum: the membrane is loaded, and the solver may lose no more of the swing than implicit
// Euler itself does.
#include "../scene_support.hpp"

#include <fuail/core/fabric.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/sim.hpp>
#include <fuail/core/uuid.hpp>

#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <numbers>
#include <vector>

namespace {

using namespace fuail;

constexpr double width_mm = 100.0;
constexpr double height_mm = 300.0;

// Calico with every source of damping off.
fabric::Parameters undamped() {
    fabric::Parameters f = fabric::default_fabric().parameters;
    f.damping = 0.0;
    f.air_drag = 0.0;
    return f;
}

sim::StepSettings undamped_step() {
    sim::StepSettings step = sim::quality_preset(sim::Quality::normal).step;
    step.global_damping = 0.0F;
    step.air_damping = 0.0F;
    return step;
}

// The upright rectangle [0, width] x [0, height] mm, rotated by `degrees` about Z, with its top
// left corner at world (0, 1000, 0) mm; pinned there when `pinned`.
scene::Scene sheet(double degrees, bool pinned) {
    UuidSource ids(17);
    pattern::Project project;
    project.pieces.push_back(scene::rectangle(ids, "Sheet", 0.0, 0.0, width_mm, height_mm));
    sim::BuildInput input;
    sim::PieceSetup setup;
    setup.piece = project.pieces[0].id;
    setup.fabric = undamped();
    // The corner relative to the piece's centre, rotated, then moved to (0, 1000).
    const double a = degrees * std::numbers::pi / 180.0;
    const double cx = -0.5 * width_mm;
    const double cy = 0.5 * height_mm;
    setup.placement.rotation_deg = {0.0, 0.0, degrees};
    setup.placement.position_mm = {-(std::cos(a) * cx - std::sin(a) * cy),
                                   1000.0 - (std::sin(a) * cx + std::cos(a) * cy), 0.0};
    input.pieces.push_back(setup);
    if (pinned) {
        sim::PinSetup pin;
        pin.at = {project.pieces[0].id, {0.0, height_mm}};
        input.pins.push_back(pin);
    }
    return scene::make_scene(project,
                             sim::quality_preset(sim::Quality::normal).particle_distance_mm, input);
}

// The mass-weighted centre of the cloth, world, m.
sim::Vec3d centroid(const scene::Scene& s) {
    const auto x = s.positions();
    sim::Vec3d c;
    double total = 0.0;
    for (std::size_t i = 0; i < x.size(); ++i) {
        const double m = s.sim.params.vertices[i].mass;
        c.x += m * x[i].x;
        c.y += m * x[i].y;
        c.z += m * x[i].z;
        total += m;
    }
    c.x /= total;
    c.y /= total;
    c.z /= total;
    return c;
}

} // namespace

TEST_CASE("FR-SIM-02: a sheet in free fall drops as implicit Euler predicts") {
    scene::Scene s = sheet(0.0, false);
    const sim::StepSettings step = undamped_step();
    const double start = centroid(s).y;
    constexpr int frames = 15; // 0.5 s
    for (int f = 0; f < frames; ++f) {
        s.solver->step(1.0F / 30.0F, step);
    }
    const double drop = start - centroid(s).y;
    const double t = frames / 30.0;
    const double n = frames * step.substeps;
    // Implicit Euler falls g h² n (n + 1) / 2 in n steps of h: ½ g t² (1 + 1 / n).
    const double expected = 0.5 * scene::gravity * t * t * (1.0 + 1.0 / n);
    std::printf("free fall: drop %.4f m, implicit Euler %.4f m (%+.3f%%), 0.5 g t^2 %.4f m\n", drop,
                expected, 100.0 * (drop / expected - 1.0), 0.5 * scene::gravity * t * t);
    CHECK(std::abs(drop / expected - 1.0) < 0.005);
}

TEST_CASE("FR-SIM-02: a pinned sheet swings in its plane with the compound pendulum's period") {
    // At rest the centre hangs straight below the pin: the corner-to-centre vector (w/2, -h/2)
    // turned by -atan(w / h). Released 10 degrees from there.
    const double rest_deg = -std::atan(width_mm / height_mm) * 180.0 / std::numbers::pi;
    scene::Scene s = sheet(rest_deg + 10.0, true);
    const sim::StepSettings step = undamped_step();
    const double w = width_mm * 1e-3;
    const double h = height_mm * 1e-3;
    const double d = 0.5 * std::sqrt(w * w + h * h);
    const double amplitude = 10.0 * std::numbers::pi / 180.0;
    // I about the corner = m (w² + h²) / 3; the period grows by about amplitude² / 16.
    const double period = 2.0 * std::numbers::pi *
                          std::sqrt((w * w + h * h) / 3.0 / (scene::gravity * d)) *
                          (1.0 + amplitude * amplitude / 16.0);
    constexpr double dt = 1.0 / 30.0;
    const auto angle = [&] {
        const sim::Vec3d c = centroid(s);
        return std::atan2(c.x, 1.0 - c.y); // from straight down, about the pin at (0, 1)
    };
    std::vector<double> crossings; // upward zero crossings, s
    std::vector<double> peaks;     // |angle| at each turning point
    double previous = angle();
    double before = previous;
    double t = 0.0;
    while (t < 3.5 * period) {
        s.solver->step(static_cast<float>(dt), step);
        t += dt;
        const double now = angle();
        if (previous < 0.0 && now >= 0.0) {
            crossings.push_back(t - dt * now / (now - previous));
        }
        if ((now - previous) * (previous - before) < 0.0) {
            peaks.push_back(std::abs(previous));
        }
        before = previous;
        previous = now;
    }
    REQUIRE(crossings.size() >= 3);
    REQUIRE(peaks.size() >= 6);
    const double measured =
        (crossings.back() - crossings.front()) / static_cast<double>(crossings.size() - 1);
    const double kept = peaks[5] / amplitude; // the sixth turning point is after 3 periods
    // Implicit Euler itself shrinks an oscillation of angular frequency w by 1 / sqrt(1 + (w h)²)
    // per step of h; that is all the solver may lose.
    const double sub = dt / step.substeps;
    const double omega = 2.0 * std::numbers::pi / period;
    const double euler = std::pow(1.0 + omega * omega * sub * sub, -0.5 * 3.0 * measured / sub);
    std::printf("pendulum: period %.4f s, analytic %.4f s (%+.2f%%); amplitude after 3 periods "
                "%.1f%% of the release, implicit Euler alone %.1f%%\n",
                measured, period, 100.0 * (measured / period - 1.0), 100.0 * kept, 100.0 * euler);
    CHECK(std::abs(measured / period - 1.0) < 0.03);
    CHECK(std::abs(kept - euler) < 0.03);
}
