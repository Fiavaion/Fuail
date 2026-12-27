// Painting in the app, headless (M4 criteria C8 and C9; FR-PNT-01, 02, 04 to 07, NFR-PERF-05): the
// Paint tool's strokes, fills and gradients from pattern points, the overlay's values and legend,
// interfacing, and how soon a stroke reaches a running drape.
#include "editor/drape.hpp"
#include "editor/editor.hpp"
#include "editor/overlay.hpp"

#include <fuail/core/fabric.hpp>
#include <fuail/core/property_maps.hpp>
#include <fuail/core/sim.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <optional>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <string>
#include <vector>

using namespace fuail;
using namespace fuail::app::editor;
using pattern::Channel;

namespace {

// An editor with rectangles of width x height mm side by side, 50 mm apart, the first at 0, 0.
void rectangles(Editor& e, int count, double width, double height) {
    e.view().set_canvas({0.0, 0.0}, {1000.0, 1000.0});
    e.set_hit_radius(1.0);
    e.set_tool(Tool::rectangle);
    e.options().rectangle_width = width;
    e.options().rectangle_height = height;
    for (int i = 0; i < count; ++i) {
        e.click({i * (width + 50.0), 0.0}, {.shift = true});
    }
    REQUIRE(e.project().pieces.size() == static_cast<std::size_t>(count));
}

// The painted multiplier; 1 where nothing is painted.
double painted(const pattern::Project& project, std::size_t piece, Channel channel, Vec2 at) {
    return fabric::PieceSampler(project, project.pieces[piece]).painted(channel, at);
}

double milliseconds(std::chrono::steady_clock::time_point from) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from)
        .count();
}

} // namespace

TEST_CASE("FR-PNT-04: a brush stroke shows as it is drawn and is one undo") {
    Editor e;
    rectangles(e, 2, 300.0, 400.0);
    e.set_tool(Tool::paint);
    PaintOptions& o = e.options().paint;
    o.value = 5.0;
    o.radius_mm = 30.0;
    const pattern::Project before = e.project();

    e.pointer_down({100.0, 100.0});
    e.pointer_move({100.0, 200.0});
    CHECK(e.painting());
    CHECK(e.project() == before); // nothing is committed yet
    CHECK(painted(e.live(), 0, Channel::bending_warp, {100.0, 150.0}) ==
          doctest::Approx(5.0).epsilon(0.001));
    e.pointer_move({100.0, 300.0});
    const pattern::Project shown = e.live();
    e.pointer_up({100.0, 300.0});
    CHECK_FALSE(e.painting());
    // What was shown is what was made, on every stiffness channel and no other.
    for (const Channel channel : fabric::stiffness_channels) {
        for (const Vec2 at : {Vec2{100.0, 300.0}, Vec2{120.0, 200.0}, Vec2{200.0, 200.0}}) {
            CHECK(painted(e.project(), 0, channel, at) == painted(shown, 0, channel, at));
        }
    }
    CHECK(painted(e.project(), 0, Channel::density, {100.0, 200.0}) == 1.0);
    CHECK(painted(e.project(), 1, Channel::bending_warp, {450.0, 200.0}) == 1.0);
    REQUIRE(e.undo());
    CHECK(e.project() == before);

    // Escape drops a stroke in progress.
    e.pointer_down({100.0, 100.0});
    e.pointer_move({100.0, 200.0});
    REQUIRE(e.key_press(Key::escape));
    e.pointer_up({100.0, 200.0});
    CHECK(e.project() == before);
    // Off the pieces there is nothing to paint.
    e.click({325.0, 100.0});
    REQUIRE(e.status());
    CHECK(e.status()->key == "app.error.outside_piece");
}

TEST_CASE("FR-PNT-04: a stroke carried onto another piece paints both") {
    Editor e;
    rectangles(e, 2, 300.0, 400.0);
    e.set_tool(Tool::paint);
    const Uuid a = e.project().pieces[0].id;
    const Uuid b = e.project().pieces[1].id;
    e.paint_down({a, {250.0, 200.0}});
    e.paint_move({a, {290.0, 200.0}});
    e.paint_move({b, {360.0, 200.0}});
    e.paint_move({b, {400.0, 200.0}});
    e.paint_up();
    const double value = e.options().paint.value;
    CHECK(painted(e.project(), 0, Channel::shear, {290.0, 200.0}) ==
          doctest::Approx(value).epsilon(0.001));
    CHECK(painted(e.project(), 1, Channel::shear, {380.0, 200.0}) ==
          doctest::Approx(value).epsilon(0.001));
}

TEST_CASE("FR-PNT-04: a mirrored stroke paints both sides of the piece's middle") {
    Editor e;
    rectangles(e, 1, 300.0, 400.0);
    e.set_tool(Tool::paint);
    e.options().paint.mirror = true;
    e.options().paint.channel = Channel::density;
    e.click({60.0, 100.0});
    const double left = painted(e.project(), 0, Channel::density, {60.0, 100.0});
    CHECK(left == doctest::Approx(e.options().paint.value).epsilon(0.001));
    CHECK(std::abs(painted(e.project(), 0, Channel::density, {240.0, 100.0}) / left - 1.0) < 0.01);
}

TEST_CASE("FR-PNT-04, FR-PNT-05: fills keep to the closed region they are made in") {
    Editor e;
    rectangles(e, 1, 300.0, 400.0);
    e.set_tool(Tool::internal_line);
    e.options().line_kind = pattern::PathKind::region;
    const Modifiers free{.shift = true};
    for (const Vec2 p :
         {Vec2{50.0, 50.0}, Vec2{150.0, 50.0}, Vec2{150.0, 150.0}, Vec2{50.0, 150.0}}) {
        e.click(p, free);
    }
    REQUIRE(e.key_press(Key::enter));
    REQUIRE(e.project().pieces[0].internals.size() == 1);
    const Uuid region = e.project().pieces[0].internals[0].id;

    e.set_tool(Tool::paint);
    PaintOptions& o = e.options().paint;
    o.mode = PaintMode::fill;
    o.channel = Channel::thickness;
    o.value = 3.0;
    e.click({100.0, 100.0});
    CHECK(painted(e.project(), 0, Channel::thickness, {100.0, 100.0}) ==
          doctest::Approx(3.0).epsilon(0.001));
    CHECK(painted(e.project(), 0, Channel::thickness, {250.0, 300.0}) == 1.0);
    e.click({250.0, 300.0});
    CHECK(painted(e.project(), 0, Channel::thickness, {250.0, 300.0}) ==
          doctest::Approx(3.0).epsilon(0.001));

    // The selected piece's paint comes off, one channel at a time.
    REQUIRE(e.clear_paint());
    CHECK(e.project().maps.empty());

    // Interfacing on the region alone, then its values and its removal.
    const pattern::Project bare = e.project();
    e.select({SelectionKind::internal, e.project().pieces[0].id, region});
    REQUIRE(e.add_interfacing("medium_fusible"));
    REQUIRE(e.project().interfacing.size() == 1);
    CHECK(e.project().interfacing[0].region == region);
    const pattern::Piece& piece = e.project().pieces[0];
    const double base = fabric::default_fabric().parameters.bending_warp_un_m;
    const double fused = e.project().interfacing[0].values.bending_warp;
    CHECK(channel_value(e.project(), piece, Channel::bending_warp, {100.0, 100.0}) ==
          doctest::Approx(base * fused));
    CHECK(channel_value(e.project(), piece, Channel::bending_warp, {250.0, 300.0}) ==
          doctest::Approx(base));
    REQUIRE(e.set_interfacing(e.project().interfacing[0].id, "added_g_m2", 40.0));
    CHECK(e.project().interfacing[0].values.added_g_m2 == 40.0);
    REQUIRE(e.delete_interfacing(e.project().interfacing[0].id));
    CHECK(e.project() == bare);
}

TEST_CASE("FR-PNT-04: a gradient is dragged, or clicked end by end") {
    for (const bool dragged : {true, false}) {
        CAPTURE(dragged);
        Editor e;
        rectangles(e, 1, 300.0, 400.0);
        e.set_tool(Tool::paint);
        PaintOptions& o = e.options().paint;
        o.mode = PaintMode::gradient;
        o.channel = Channel::bending_weft;
        o.from_value = 6.0;
        o.to_value = 1.0;
        if (dragged) {
            e.pointer_down({150.0, 350.0});
            e.pointer_move({150.0, 200.0});
            e.pointer_move({150.0, 50.0});
            e.pointer_up({150.0, 50.0});
        } else {
            e.click({150.0, 350.0});
            CHECK(e.project().maps.empty());
            e.click({150.0, 50.0});
        }
        CHECK(painted(e.project(), 0, Channel::bending_weft, {20.0, 390.0}) ==
              doctest::Approx(6.0).epsilon(0.002));
        // Even in ratios: half way between 6 and 1 is their geometric mean.
        CHECK(painted(e.project(), 0, Channel::bending_weft, {280.0, 200.0}) ==
              doctest::Approx(std::sqrt(6.0)).epsilon(0.005));
        CHECK(painted(e.project(), 0, Channel::bending_weft, {150.0, 10.0}) ==
              doctest::Approx(1.0).epsilon(0.002));
        CHECK(e.pending_points().empty());
    }
}

TEST_CASE("M4 C8, FR-PNT-06: the overlay gives each channel in its own unit, with its legend") {
    Editor e;
    rectangles(e, 1, 300.0, 400.0);
    e.set_simulation(pattern::Quality::draft, pattern::SolverChoice::cpu);
    e.set_tool(Tool::paint);
    PaintOptions& o = e.options().paint;
    o.mode = PaintMode::gradient;
    o.from_value = 6.0;
    o.to_value = 1.0;
    const fabric::Parameters& calico = fabric::default_fabric().parameters;
    for (std::size_t c = 0; c < pattern::channel_names.size(); ++c) {
        const auto channel = static_cast<Channel>(c);
        CAPTURE(pattern::channel_names[c]);
        o.channel = channel;
        e.click({150.0, 380.0});
        e.click({150.0, 20.0});
        Drape drape;
        drape.sync(e.project(), {});
        const FabricOverlay overlay =
            fabric_overlay(e.project(), drape.meshed_pieces(), drape.model().mesh, channel);
        double base = 1.0;
        if (const char* key = fabric::channel_parameter(channel)) {
            for (const fabric::ParameterInfo& p : fabric::parameter_table()) {
                if (std::string(p.key) == key) {
                    base = calico.*p.value;
                    CHECK(std::string(channel_unit(channel)) == p.unit);
                }
            }
        } else if (channel == Channel::shrink) {
            base = 100.0;
        }
        const auto [least, most] =
            std::minmax_element(overlay.map.values.begin(), overlay.map.values.end());
        CHECK(*least == doctest::Approx(base).epsilon(0.01));
        CHECK(*most == doctest::Approx(6.0 * base).epsilon(0.01));
        CHECK(overlay.map.logarithmic);
        CHECK(overlay.map.low <= *least * 1.001F);
        CHECK(overlay.map.high >= *most * 0.999F);
        // Both windows show the same values: the 2D points begin with the mesh's vertices.
        REQUIRE(overlay.points.size() == overlay.values.size());
        CHECK(overlay.triangles.size() == 4 * drape.triangles().size());
        CHECK(std::equal(overlay.map.values.begin(), overlay.map.values.end(),
                         overlay.values.begin()));
    }
    // The ramp runs in ratios.
    OverlayMap map;
    map.low = 10.0F;
    map.high = 1000.0F;
    map.logarithmic = true;
    CHECK(ramp_position(map, 100.0F) == doctest::Approx(0.5F));
}

TEST_CASE("FR-PNT-05, FR-PNT-06: an interfaced region is sharp in the 2D overlay") {
    Editor e;
    rectangles(e, 1, 300.0, 400.0);
    e.set_tool(Tool::internal_line);
    e.options().line_kind = pattern::PathKind::region;
    for (const Vec2 p :
         {Vec2{50.0, 50.0}, Vec2{250.0, 50.0}, Vec2{250.0, 200.0}, Vec2{50.0, 200.0}}) {
        e.click(p, {.shift = true});
    }
    REQUIRE(e.key_press(Key::enter));
    e.select(
        {SelectionKind::internal, e.project().pieces[0].id, e.project().pieces[0].internals[0].id});
    REQUIRE(e.add_interfacing("firm_fusible"));
    Drape drape;
    drape.sync(e.project(), {});
    const FabricOverlay overlay = fabric_overlay(e.project(), drape.meshed_pieces(),
                                                 drape.model().mesh, Channel::bending_warp);
    const float base = static_cast<float>(fabric::default_fabric().parameters.bending_warp_un_m);
    const float fused = base * static_cast<float>(e.project().interfacing[0].values.bending_warp);
    std::size_t inside = 0;
    for (const auto& t : overlay.triangles) {
        // No triangle blends the two: the mesh follows the region's line.
        for (const std::uint32_t v : t) {
            CHECK(overlay.values[v] == overlay.values[t[0]]);
        }
        const float value = overlay.values[t[0]];
        const bool either =
            std::abs(value / base - 1.0F) < 1e-4F || std::abs(value / fused - 1.0F) < 1e-4F;
        CHECK(either);
        inside += value > 2.0F * base ? 1U : 0U;
    }
    CHECK(inside > 0);
}

TEST_CASE("M4 C9, FR-PNT-07, NFR-PERF-05: a stroke reaches a running drape without a restart") {
    // About the size of the sample shirt: four pieces, 10,000 vertices at Normal quality.
    Editor e;
    rectangles(e, 4, 420.0, 520.0);
    e.set_simulation(pattern::Quality::normal, pattern::SolverChoice::cpu);
    Drape drape;
    drape.sync(e.project(), {});
    int solvers = 0;
    REQUIRE(drape.play([&](const pattern::Project& /*project*/, const sim::Model& model) {
        ++solvers;
        ActiveSolver active{sim::make_cpu_solver(), "app.drape.solver_cpu", std::nullopt};
        active.solver->build(model.mesh, model.params, model.constraints);
        return active;
    }));
    const std::uint32_t revision = drape.revision();
    e.set_tool(Tool::paint);
    e.options().paint.value = 8.0;
    e.pointer_down({100.0, 60.0});
    std::vector<double> times;
    double y = 60.0;
    for (int k = 0; k < 20; ++k) {
        y += 20.0;
        const auto start = std::chrono::steady_clock::now();
        e.pointer_move({100.0, y});
        drape.sync(e.live(), {});
        const FabricOverlay overlay = fabric_overlay(e.live(), drape.meshed_pieces(),
                                                     drape.model().mesh, Channel::bending_warp);
        times.push_back(milliseconds(start));
        REQUIRE_FALSE(overlay.values.empty());
    }
    e.pointer_up({100.0, y});
    drape.sync(e.project(), {});
    CHECK(solvers == 1);
    CHECK(drape.revision() == revision);
    // The solver has the painted stiffness.
    const float base = static_cast<float>(fabric::default_fabric().parameters.stretch_warp_n_m);
    const auto& triangles = drape.model().params.triangles;
    const float most =
        std::max_element(triangles.begin(), triangles.end(), [](const auto& a, const auto& b) {
            return a.stretch_warp < b.stretch_warp;
        })->stretch_warp;
    CHECK(most == doctest::Approx(8.0F * base).epsilon(0.01));
    std::sort(times.begin(), times.end());
    MESSAGE(drape.positions().size()
            << " vertices: stroke to solver and overlay, median " << times[times.size() / 2]
            << " ms, worst " << times.back() << " ms");
}
