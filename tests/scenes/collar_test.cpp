// The collar test (PRD §7 M4, criterion C1; FR-PNT-05, D22), headless on the CPU solver: a shirt
// collar cut in one with its stand, turned up round an open neck, as it stands before its roll is
// pressed. It fits the sample shirt's neckline, is cut in its poplin and is held along its neck
// edge and 10 mm above it, as the neckline's seam holds it; its points are free. This is its
// constructed position. In plain poplin the points fall; with medium fusible interfacing on the
// whole collar they stand.
//
// The collar is turned up because only there does the cloth's own stiffness carry the points: a
// collar turned down lies on its stand and the shirt. The neck is open because a closed ring this
// tall stands on its curvature alone, even in plain poplin.
#include "scene_support.hpp"

#include <fuail/core/alterations.hpp>
#include <fuail/core/commands.hpp>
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
constexpr double height = 80.0;
constexpr double half_neck = 185.3068; // of the sample shirt's neckline
constexpr double reach = 90.0;
constexpr pattern::Vec2 neck_a{-half_neck, 0.0};
constexpr pattern::Vec2 neck_b{half_neck, 0.0};
constexpr pattern::Vec2 point_b{half_neck + reach, height};
constexpr pattern::Vec2 point_a{-half_neck - reach, height};

pattern::Node node(UuidSource& ids, pattern::Vec2 p) {
    pattern::Node n;
    n.id = ids.next();
    n.position = p;
    return n;
}

pattern::Project collar_project() {
    UuidSource ids(17);
    pattern::Project project = scene::load_sample("shirt");
    const auto worn = std::ranges::find(project.pieces, "Collar", &pattern::Piece::name);
    REQUIRE(worn != project.pieces.end());
    const Uuid cloth = project.assignments.at(worn->id);

    // Edge 0 is the neck edge, edge 2 the outer edge; the ends slant out to the points.
    pattern::Piece collar;
    collar.id = ids.next();
    collar.name = "Collar";
    collar.outline = {node(ids, neck_a), node(ids, neck_b), node(ids, point_b), node(ids, point_a)};
    collar.grainline = pattern::Grainline{{0.0, 10.0}, {0.0, height - 10.0}};
    const pattern::Placement upright{.piece = collar.id,
                                     .position_mm = {0.0, 1500.0, 0.0},
                                     .rotation_deg = {},
                                     .wrap_radius_mm = 110.0};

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
    project.interfacing.clear();
    project.pins.clear();
    project.assignments = {{collar.id, cloth}};
    project.scene.placements = {upright};
    constexpr int pins = 72; // about every 5 mm
    for (int k = 0; k <= pins; ++k) {
        const double u = neck_a.x + (neck_b.x - neck_a.x) * k / pins;
        project.pins.push_back({ids.next(), {collar.id, {u, neck_a.y}}, std::nullopt});
        project.pins.push_back({ids.next(), {collar.id, {u, held_a.y}}, std::nullopt});
    }
    return project;
}

// The collar after 10 s.
struct Stood {
    std::vector<double> drop; // of each point, mm
    fit::Report report;
};

Stood stood(const char* name, pattern::Project project) {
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
    std::printf("collar %-14s: %zu vertices; the points drop %.1f and %.1f mm\n", name, x.size(),
                drop[0], drop[1]);
    return {std::move(drop), fit::fit_report(s.sim, x, {}, {}, nullptr, step)};
}

bool collapsed(const fit::Report& report) {
    return std::ranges::any_of(report.findings, [](const fit::Finding& f) {
        return f.kind == fit::FindingKind::collapse;
    });
}

} // namespace

TEST_CASE("FR-PNT-05: the points of a plain poplin shirt collar fall more than 25 mm (M4 C1)") {
    pattern::Document doc(collar_project(), UuidSource(1));
    const Stood plain = stood("plain", doc.project());
    for (const double drop : plain.drop) {
        CHECK(drop > 25.0);
    }
    REQUIRE(collapsed(plain.report)); // and the fit report says so (FR-AI-02, M4 C18)

    // The alteration offered for it cures it (M6 C22).
    const std::vector<fit::Alteration> tries =
        fit::alterations(doc.project(), plain.report, UuidSource(2));
    const auto fuse =
        std::ranges::find(tries, fit::AlterationKind::interface, &fit::Alteration::kind);
    REQUIRE(fuse != tries.end());
    REQUIRE_FALSE(doc.run("pattern.steps", fit::steps_json(*fuse)));
    CHECK_FALSE(collapsed(stood("altered", doc.project()).report));
}

TEST_CASE("FR-PNT-05: with medium fusible interfacing the same collar stands, its points within "
          "8 mm of where they were (M4 C1)") {
    const auto presets = fabric::interfacing_presets();
    const auto medium = std::ranges::find_if(
        presets, [](const auto& p) { return std::string_view(p.id) == "medium_fusible"; });
    REQUIRE(medium != presets.end());
    pattern::Project project = collar_project();
    project.interfacing = {
        {UuidSource(3).next(), project.pieces.front().id, std::nullopt, "Collar", medium->values}};
    const Stood fused = stood("medium fusible", std::move(project));
    for (const double drop : fused.drop) {
        CHECK(std::abs(drop) < 8.0);
    }
    CHECK_FALSE(collapsed(fused.report));
}
