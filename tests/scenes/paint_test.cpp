// Painted properties acting in the solver (FR-PNT-01, D22; ADR 0009, M4 criterion C5): stiffness,
// shrink and pin weight against what mechanics predicts.
#include "scene_support.hpp"

#include <fuail/core/fabric.hpp>
#include <fuail/core/property_maps.hpp>
#include <fuail/core/sim.hpp>

#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <utility>
#include <vector>

namespace {

using fuail::pattern::Channel;
using fuail::pattern::Project;

const fuail::fabric::Parameters& poplin() {
    return fuail::fabric::find_preset("poplin")->fabric.parameters;
}

fuail::sim::StepSettings fine() {
    return fuail::sim::quality_preset(fuail::pattern::Quality::fine).step;
}

} // namespace

TEST_CASE(
    "FR-PNT-01: a cantilever painted 4 times stiffer droops as cloth 4 times stiffer (M4 C5)") {
    scene::Cantilever c = scene::make_cantilever(poplin(), false, 5.0);
    Project project = c.scene.project;
    for (const Channel channel : fuail::fabric::stiffness_channels) {
        REQUIRE(fuail::fabric::paint_fill(project, project.pieces[1].id, channel, 4.0, nullptr));
    }
    c.scene = scene::make_scene(std::move(project), 5.0);
    REQUIRE(scene::run_to_rest(c.scene, fine(), 60.0, 0.002, [&] { return scene::tip_drop(c); }) >
            0.0);
    const double expected = c.bending_length_m * std::cbrt(4.0);
    const double fitted = scene::elastica_bending_length(c.overhang_m, scene::tip_drop(c));
    MESSAGE("bending length " << 1e3 * fitted << " mm, analytic " << 1e3 * expected << " mm");
    CHECK(std::abs(fitted / expected - 1.0) < 0.10);
}

TEST_CASE("FR-PNT-01: loose cloth painted to shrink to 0.8 becomes 0.8 times the size (M4 C5)") {
    fuail::UuidSource ids(5);
    Project project;
    project.pieces.push_back(scene::rectangle(ids, "Sheet", 0.0, 0.0, 100.0, 60.0));
    scene::cut_all_from(ids, project, poplin());
    REQUIRE(
        fuail::fabric::paint_fill(project, project.pieces[0].id, Channel::shrink, 0.8, nullptr));
    scene::Scene s = scene::make_scene(std::move(project), 5.0);
    fuail::sim::StepSettings weightless = fine();
    weightless.gravity = {};
    // Between its corners: with nothing to hold it, the sheet turns as it shrinks.
    const auto corner = [&](double x, double y) {
        return s
            .vertices(0,
                      [&](fuail::pattern::Vec2 q) {
                          return std::abs(q.x - x) < 1e-6 && std::abs(q.y - y) < 1e-6;
                      })
            .at(0);
    };
    const std::uint32_t origin = corner(0.0, 0.0);
    const std::uint32_t along = corner(100.0, 0.0);
    const std::uint32_t up = corner(0.0, 60.0);
    const auto size = [&] {
        const auto x = s.positions();
        const auto length = [&](std::uint32_t v) {
            return std::hypot(x[v].x - x[origin].x, x[v].y - x[origin].y, x[v].z - x[origin].z);
        };
        return std::pair<double, double>{length(along), length(up)};
    };
    REQUIRE(scene::run_to_rest(s, weightless, 60.0, 0.002, [&] { return size().first; }) > 0.0);
    const auto [width, height] = size();
    MESSAGE("100 x 60 mm became " << 1e3 * width << " x " << 1e3 * height << " mm");
    CHECK(std::abs(width / 0.080 - 1.0) < 0.005);
    CHECK(std::abs(height / 0.048 - 1.0) < 0.005);
}

TEST_CASE("FR-PNT-01: cloth painted with pin weight 5x sinks by its weight over the hold (M4 C5)") {
    fuail::UuidSource ids(3);
    Project project;
    project.pieces.push_back(scene::rectangle(ids, "Sheet", 0.0, 0.0, 200.0, 200.0));
    scene::cut_all_from(ids, project, poplin());
    scene::place(project, project.pieces[0].id, {0.0, 1000.0, 0.0}, {-90.0, 0.0, 0.0});
    REQUIRE(fuail::fabric::paint_fill(project, project.pieces[0].id, Channel::pin_weight, 5.0,
                                      nullptr));
    scene::Scene s = scene::make_scene(std::move(project), 10.0);
    const auto sag = [&] {
        double sum = 0.0;
        const auto x = s.positions();
        for (const fuail::sim::Vec3f& p : x) {
            sum += 1.0 - p.y;
        }
        return sum / static_cast<double>(x.size());
    };
    REQUIRE(scene::run_to_rest(s, fine(), 60.0, 0.002, sag) > 0.0);
    const double expected = poplin().density_g_m2 * 1e-3 * scene::gravity / (4.0 * 500.0);
    MESSAGE("sag " << 1e3 * sag() << " mm, expected " << 1e3 * expected << " mm");
    CHECK(std::abs(sag() / expected - 1.0) < 0.05);
}
