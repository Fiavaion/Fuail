// The collar test (PRD §7 M4, criterion C1; FR-PNT-05, D22), headless on the CPU solver: the sample
// shirt's collar turned up round an open neck, as it stands before its roll is pressed. It is cut
// in the sample's poplin and held along its neck edge and 10 mm above it, as the neckline's seam
// holds it; its points are free. This is its constructed position. In plain poplin the points
// fall; with medium fusible interfacing on the whole collar they stand.
//
// The collar is turned up because only there does the cloth's own stiffness carry the points: a
// collar turned down lies on its stand and the shirt. The neck is open because a closed ring this
// tall stands on its curvature alone, even in plain poplin.
#include "scene_support.hpp"

#include <fuail/core/fabric.hpp>
#include <fuail/core/fit.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/property_maps.hpp>
#include <fuail/core/sim.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <string_view>
#include <utility>
#include <vector>

namespace {

using namespace fuail;

constexpr double held_mm = 10.0;

pattern::Node node(UuidSource& ids, pattern::Vec2 p) {
    pattern::Node n;
    n.id = ids.next();
    n.position = p;
    return n;
}

// The collar after 10 s.
struct Stood {
    std::vector<double> drop; // of each point, mm
    fit::Report report;
};

Stood stood(const pattern::InterfacingValues* interfacing) {
    UuidSource ids(17);
    pattern::Project project = scene::load_sample("shirt");
    const auto named = std::ranges::find(project.pieces, "Collar", &pattern::Piece::name);
    REQUIRE(named != project.pieces.end());
    pattern::Piece collar = *named;
    const auto placed =
        std::ranges::find(project.scene.placements, collar.id, &pattern::Placement::piece);
    REQUIRE(placed != project.scene.placements.end());
    REQUIRE(placed->wrap_radius_mm.has_value());
    pattern::Placement upright{.piece = collar.id,
                               .position_mm = {0.0, 1500.0, 0.0},
                               .rotation_deg = {},
                               .wrap_radius_mm = placed->wrap_radius_mm};
    const Uuid cloth = project.assignments.at(collar.id);

    // The neck edge is edge 0, the outer edge edge 2; the pattern lies anywhere on the table.
    REQUIRE(collar.outline.size() == 4);
    const pattern::Vec2 neck_a = collar.outline[0].position;
    const pattern::Vec2 neck_b = collar.outline[1].position;
    const pattern::Vec2 point_b = collar.outline[2].position;
    const pattern::Vec2 point_a = collar.outline[3].position;
    REQUIRE(neck_a.y == neck_b.y);
    REQUIRE(point_a.y == point_b.y);
    const double height = point_a.y - neck_a.y;
    REQUIRE(height == doctest::Approx(80.0));

    // Not pressed yet: a line where the collar is held in place of the roll line.
    const auto end = [&](pattern::Vec2 neck, pattern::Vec2 point) {
        const double t = held_mm / height;
        return pattern::Vec2{neck.x + t * (point.x - neck.x), neck.y + held_mm};
    };
    const pattern::Vec2 held_a = end(neck_a, point_a);
    const pattern::Vec2 held_b = end(neck_b, point_b);
    pattern::Path line;
    line.id = ids.next();
    line.nodes = {node(ids, held_a), node(ids, held_b)};
    collar.internals = {line};

    project.pieces = {collar};
    project.seams.clear();
    project.pins.clear();
    project.assignments = {{collar.id, cloth}};
    project.scene.placements = {upright};
    constexpr int pins = 72; // about every 5 mm
    for (int k = 0; k <= pins; ++k) {
        const double u = neck_a.x + (neck_b.x - neck_a.x) * k / pins;
        project.pins.push_back({ids.next(), {collar.id, {u, neck_a.y}}, std::nullopt});
        project.pins.push_back({ids.next(), {collar.id, {u, held_a.y}}, std::nullopt});
    }
    if (interfacing != nullptr) {
        project.interfacing = {{ids.next(), collar.id, std::nullopt, "Collar", *interfacing}};
    }

    scene::Scene s = scene::make_scene(std::move(project), 10.0, 4);
    const std::vector<sim::Vec3f> start = s.positions();
    const sim::StepSettings step = sim::quality_preset(pattern::Quality::normal).step;
    for (int f = 0; f < 300; ++f) {
        s.solver->step(1.0F / 30.0F, step);
    }
    const std::vector<sim::Vec3f> x = s.positions();
    std::vector<double> drop;
    for (const pattern::Vec2 point : {point_a, point_b}) {
        const std::vector<std::uint32_t> at = s.vertices(
            0, [&](pattern::Vec2 q) { return std::hypot(q.x - point.x, q.y - point.y) < 1e-6; });
        REQUIRE(at.size() == 1);
        drop.push_back(1e3 * (static_cast<double>(start[at[0]].y) - x[at[0]].y));
    }
    std::printf("collar %-14s: %zu vertices; the points drop %.1f and %.1f mm\n",
                interfacing != nullptr ? "medium fusible" : "plain", x.size(), drop[0], drop[1]);
    return {std::move(drop), fit::fit_report(s.sim, x, {}, {}, nullptr, step)};
}

bool collapsed(const fit::Report& report) {
    return std::ranges::any_of(report.findings, [](const fit::Finding& f) {
        return f.kind == fit::FindingKind::collapse;
    });
}

} // namespace

TEST_CASE("FR-PNT-05: the points of a plain poplin shirt collar fall more than 25 mm (M4 C1)") {
    const Stood plain = stood(nullptr);
    for (const double drop : plain.drop) {
        CHECK(drop > 25.0);
    }
    CHECK(collapsed(plain.report)); // and the fit report says so (FR-AI-02, M4 C18)
}

TEST_CASE("FR-PNT-05: with medium fusible interfacing the same collar stands, its points within "
          "8 mm of where they were (M4 C1)") {
    const auto presets = fabric::interfacing_presets();
    const auto medium = std::ranges::find_if(
        presets, [](const auto& p) { return std::string_view(p.id) == "medium_fusible"; });
    REQUIRE(medium != presets.end());
    const Stood fused = stood(&medium->values);
    for (const double drop : fused.drop) {
        CHECK(std::abs(drop) < 8.0);
    }
    CHECK_FALSE(collapsed(fused.report));
}
