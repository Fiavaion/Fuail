// Strengthen and Solidify (FR-SIM-06, D22; M4 criterion C13), headless on the CPU solver.
#include "scene_support.hpp"

#include <fuail/core/fabric.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/sim.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <numbers>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <utility>
#include <vector>

namespace {

using namespace fuail;

using Matrix = std::array<std::array<double, 3>, 3>;

double determinant(const Matrix& m) {
    return m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) -
           m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
           m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
}

// The rotation nearest to m, by Newton's iteration on its polar decomposition.
Matrix rotation(Matrix m) {
    for (int i = 0; i < 60; ++i) {
        const double det = determinant(m);
        Matrix next{};
        for (std::size_t r = 0; r < 3; ++r) {
            for (std::size_t c = 0; c < 3; ++c) {
                const std::size_t r1 = (r + 1) % 3;
                const std::size_t r2 = (r + 2) % 3;
                const std::size_t c1 = (c + 1) % 3;
                const std::size_t c2 = (c + 2) % 3;
                next[r][c] =
                    0.5 * (m[r][c] + (m[r1][c1] * m[r2][c2] - m[r1][c2] * m[r2][c1]) / det);
            }
        }
        m = next;
    }
    return m;
}

// The furthest any vertex is from where it would be had `from` only moved and turned, mm.
double change_of_shape(const std::vector<sim::Vec3f>& from, const std::vector<sim::Vec3f>& to) {
    const auto array = [](const sim::Vec3f& p) { return std::array<double, 3>{p.x, p.y, p.z}; };
    const auto n = static_cast<double>(from.size());
    std::array<double, 3> a{};
    std::array<double, 3> b{};
    for (std::size_t v = 0; v < from.size(); ++v) {
        for (std::size_t k = 0; k < 3; ++k) {
            a[k] += array(from[v])[k] / n;
            b[k] += array(to[v])[k] / n;
        }
    }
    Matrix m{};
    for (std::size_t v = 0; v < from.size(); ++v) {
        for (std::size_t r = 0; r < 3; ++r) {
            for (std::size_t c = 0; c < 3; ++c) {
                m[r][c] += (array(to[v])[r] - b[r]) * (array(from[v])[c] - a[c]);
            }
        }
    }
    const Matrix turn = rotation(m);
    double most = 0.0;
    for (std::size_t v = 0; v < from.size(); ++v) {
        std::array<double, 3> off{};
        for (std::size_t r = 0; r < 3; ++r) {
            off[r] = array(to[v])[r] - b[r];
            for (std::size_t c = 0; c < 3; ++c) {
                off[r] -= turn[r][c] * (array(from[v])[c] - a[c]);
            }
        }
        most = std::max(most, 1e3 * std::hypot(off[0], off[1], off[2]));
    }
    return most;
}

} // namespace

TEST_CASE("FR-SIM-06: a strengthened cantilever droops as cloth ten times as stiff, and its "
          "project is untouched (M4 C13)") {
    const fabric::Parameters& poplin = fabric::find_preset("poplin")->fabric.parameters;
    scene::Cantilever c = scene::make_cantilever(poplin, false, 5.0);
    const pattern::Project project = c.scene.project;
    const sim::StepSettings fine = sim::quality_preset(pattern::Quality::fine).step;
    sim::ElementParams held = c.scene.sim.params;
    const std::vector<std::uint8_t> outer{0, 1}; // the clamp, then the overhang
    sim::strengthen(c.scene.sim.mesh, outer, sim::strengthen_factor, held);
    c.scene.solver->updateParams(sim::param_patches(c.scene.sim.params, held));
    REQUIRE(scene::run_to_rest(c.scene, fine, 60.0, 0.002, [&] { return scene::tip_drop(c); }) >
            0.0);
    const double expected = c.bending_length_m * std::cbrt(sim::strengthen_factor);
    const double fitted = scene::elastica_bending_length(c.overhang_m, scene::tip_drop(c));
    std::printf("strengthened: bending length %.2f mm, expected %.2f mm\n", 1e3 * fitted,
                1e3 * expected);
    CHECK(std::abs(fitted / expected - 1.0) < 0.10);
    CHECK(c.scene.project == project);
}

// A calico square drapes over a ball. The ball goes, and the square hangs from pins at its middle
// that move 100 mm to one side in 2 s and back in 2 s, about as fast as a hand would move it.
TEST_CASE("FR-SIM-06: a solidified piece keeps its shape within 5 mm while it is moved, and loose "
          "cloth does not (M4 C13)") {
    const sim::StepSettings step = sim::quality_preset(pattern::Quality::normal).step;
    constexpr float frame = 1.0F / 30.0F;
    std::array<double, 2> changed{};
    for (const bool solid : {true, false}) {
        UuidSource ids(41);
        pattern::Project project;
        project.pieces.push_back(scene::rectangle(ids, "Square", 0.0, 0.0, 240.0, 240.0));
        const Uuid square = project.pieces[0].id;
        scene::cut_all_from(ids, project, fabric::default_fabric().parameters);
        scene::place(project, square, {0.0, 1000.0, 0.0}, {-90.0, 0.0, 0.0});
        for (const double u : {110.0, 130.0}) {
            for (const double v : {110.0, 130.0}) {
                project.pins.push_back({ids.next(), {square, {u, v}}, std::nullopt});
            }
        }
        scene::Scene s = scene::make_scene(std::move(project), 10.0, 4);
        sim::ColliderSet ball;
        ball.spheres.push_back({{0.0, 1.0 - 0.1605, 0.0}, 0.16});
        s.solver->setColliders(ball);
        for (int f = 0; f < 120; ++f) {
            s.solver->step(frame, step);
        }
        const std::vector<sim::Vec3f> shape = s.positions();
        if (solid) {
            sim::ElementParams held = s.sim.params;
            sim::solidify(s.sim.mesh, 0, sim::piece_shape(s.sim, shape, 0),
                          sim::default_solidify_strength, held);
            s.solver->updateParams(sim::param_patches(s.sim.params, held));
        }
        s.solver->setColliders({});
        sim::ConstraintSet constraints = s.sim.constraints;
        double& most = changed.at(solid ? 0 : 1);
        for (int f = 1; f <= 150; ++f) {
            const double swing =
                0.05 * (1.0 - std::cos(std::numbers::pi * std::min(f, 120) / 60.0)); // m
            for (std::size_t p = 0; p < constraints.pins.size(); ++p) {
                constraints.pins[p].target.x = s.sim.constraints.pins[p].target.x + swing;
            }
            s.solver->updateConstraints(constraints);
            s.solver->step(frame, step);
            most = std::max(most, change_of_shape(shape, s.positions()));
        }
    }
    std::printf("solidify: the shape changed by %.2f mm at most, loose cloth's by %.1f mm\n",
                changed[0], changed[1]);
    CHECK(changed[0] < 5.0);
    CHECK(changed[1] > 20.0);
}
