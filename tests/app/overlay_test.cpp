// The strain and pressure overlays' values, legend and colours (FR-VIS-03, M3 criterion C15),
// headless. The overlays' readings against analytic scenes are in tests/scenes/fit_maps_test.cpp.
#include "editor/overlay.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <vector>

using namespace fuail;
using namespace fuail::app::editor;

namespace {

// Relative luminance of an sRGB colour (WCAG 2.2).
double luminance(const std::array<float, 3>& c) {
    const auto lin = [](double x) {
        return x <= 0.04045 ? x / 12.92 : std::pow((x + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * lin(c[0]) + 0.7152 * lin(c[1]) + 0.0722 * lin(c[2]);
}

// One right triangle of rest legs 1 m along the warp and the weft.
sim::Model one_triangle() {
    sim::Model m;
    m.mesh.positions = {{0.0F, 0.0F, 0.0F}, {1.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F}};
    m.mesh.triangles = {{0, 1, 2}};
    sim::TriangleParams t;
    t.rest = {1.0F, 0.0F, 0.0F, 1.0F};
    t.area = 0.5F;
    m.params.triangles = {t};
    m.params.vertices.resize(3);
    return m;
}

} // namespace

TEST_CASE("FR-VIS-03: the overlay ramp runs from dark to light without a reversal") {
    CHECK(ramp(0.0F)[0] == doctest::Approx(0.267F));
    CHECK(ramp(1.0F)[1] == doctest::Approx(0.906F));
    CHECK(ramp(-1.0F) == ramp(0.0F));
    CHECK(ramp(2.0F) == ramp(1.0F));
    // Lightness alone orders the ramp, so it reads in greyscale and with any colour deficiency.
    double previous = -1.0;
    for (int i = 0; i <= 100; ++i) {
        const double l = luminance(ramp(static_cast<float>(i) / 100.0F));
        CHECK(l > previous);
        previous = l;
    }
}

TEST_CASE("FR-VIS-03: the legend's top is a round number over nearly all the values") {
    CHECK(legend_top(std::vector<float>{0.1F, 0.3F}, 1.0F) == doctest::Approx(1.0F));
    CHECK(legend_top(std::vector<float>{3.4F}, 1.0F) == doctest::Approx(5.0F));
    CHECK(legend_top(std::vector<float>{12.0F}, 1.0F) == doctest::Approx(20.0F));
    CHECK(legend_top(std::vector<float>{0.02F}, 0.01F) == doctest::Approx(0.02F));
    CHECK(legend_top(std::vector<float>{}, 0.01F) == doctest::Approx(0.01F));
    // One spike among 200 values does not stretch the legend.
    std::vector<float> values(199, 2.0F);
    values.push_back(80.0F);
    CHECK(legend_top(values, 1.0F) == doctest::Approx(2.0F));
}

TEST_CASE("FR-VIS-03: the stretch overlay reads a triangle stretched 10% along the warp") {
    const sim::Model m = one_triangle();
    const std::vector<sim::Vec3f> stretched{
        {0.0F, 0.0F, 0.0F}, {1.1F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F}};
    const OverlayMap map = stretch_map(m, stretched);
    REQUIRE(map.values.size() == 3);
    for (const float v : map.values) {
        CHECK(v == doctest::Approx(10.0F).epsilon(1e-4));
    }
    CHECK(map.kind == OverlayKind::stretch);
    CHECK(map.high == doctest::Approx(10.0F));
    CHECK(value_at(map, m.mesh, {0, {0.2F, 0.3F, 0.5F}}) == doctest::Approx(10.0F).epsilon(1e-4));
}

TEST_CASE("FR-VIS-03: overlay colours are the ramp at value over the legend's top, linear") {
    OverlayMap map{
        .kind = OverlayKind::stretch, .values = {0.0F, 5.0F, 10.0F, 20.0F}, .high = 10.0F};
    const std::vector<std::array<float, 3>> c = vertex_colours(map);
    REQUIRE(c.size() == 4);
    CHECK(c[0][0] == doctest::Approx(std::pow((0.267 + 0.055) / 1.055, 2.4)).epsilon(1e-3));
    CHECK(c[3] == c[2]); // above the top: the top's colour
    CHECK(c[1][1] > c[0][1]);
    CHECK(c[2][1] > c[1][1]);
}
