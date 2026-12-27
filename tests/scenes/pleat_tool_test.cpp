// FR-SEW-11 (M5 C14): what the pleat and tuck tools make hangs folded. A flat calico panel is sewn
// to a waistband of its own width; then the tool puts pleats in it, and it hangs from the band.
#include "scene_support.hpp"

#include <fuail/core/commands.hpp>
#include <fuail/core/fabric.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/sewing.hpp>
#include <fuail/core/sim.hpp>

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <string>
#include <thread>
#include <vector>

using namespace fuail;
using nlohmann::json;

namespace {

constexpr double width_mm = 240.0; // finished
constexpr double height_mm = 200.0;
constexpr double depth_mm = 20.0;
constexpr double spacing_mm = 80.0;
constexpr int count = 3;
constexpr double first_mm = 40.0; // the first pleat's line, from the left

struct Case {
    const char* kind;
    double opened; // depths, for each pleat
    // A place in each pleat's cloth, in depths from its line, and one that should lie behind it
    // (farther from the viewer of the right side).
    double front;
    double back;
};

// The vertex of the panel nearest to a point of its pattern.
std::uint32_t nearest(const scene::Scene& s, pattern::Vec2 to) {
    std::uint32_t best = 0;
    double least = std::numeric_limits<double>::max();
    for (auto v = s.sim.mesh.piece_vertex_offset[1]; v < s.sim.mesh.piece_vertex_offset[2]; ++v) {
        const pattern::Vec2 q = s.sim.mesh.pattern_mm[v];
        const double d = std::hypot(q.x - to.x, q.y - to.y);
        if (d < least) {
            least = d;
            best = v;
        }
    }
    return best;
}

pattern::Project panel(const Case& c) {
    pattern::Document doc(pattern::Project{}, UuidSource(61));
    const auto run = [&doc](const char* name, const json& args) {
        const auto error = doc.run(name, args.dump());
        REQUIRE_MESSAGE(!error, name << ": " << error->key);
    };
    const auto rectangle = [&](const char* name, double y, double height) {
        run("piece.create_rectangle",
            {{"name", name}, {"origin", {0.0, y}}, {"width", width_mm}, {"height", height}});
    };
    rectangle("Band", 0.0, 30.0);
    rectangle("Panel", -height_mm, height_mm);
    const auto edge = [&](std::size_t piece, std::size_t node, double fraction) {
        return json{{"edge", doc.project().pieces[piece].outline[node].id.to_string()},
                    {"fraction", fraction}};
    };
    const auto side = [&](std::size_t piece, std::size_t node, bool reversed) {
        return json::array({{{"piece", doc.project().pieces[piece].id.to_string()},
                             {"from", edge(piece, node, 0.0)},
                             {"to", edge(piece, node, 1.0)},
                             {"reversed", reversed}}});
    };
    run("seam.create", {{"a", side(0, 0, false)}, {"b", side(1, 2, true)}});
    // Across from left to right: the cut runs from the hem up, so the later pleats go right.
    // The folds are held at the top, where the tool starts.
    run("piece.add_pleats", {{"piece", doc.project().pieces[1].id.to_string()},
                             {"kind", c.kind},
                             {"from", edge(1, 2, first_mm / width_mm)},
                             {"to", edge(1, 0, 1.0 - first_mm / width_mm)},
                             {"count", count},
                             {"depth_mm", depth_mm},
                             {"spacing_mm", spacing_mm}});
    pattern::Project project = doc.project();
    const auto band = pattern::measure_seam(project, project.seams[0]);
    REQUIRE(band.has_value());
    CHECK(band->mismatch == doctest::Approx(0.0)); // the pleats are left out of the band's seam
    UuidSource ids(62);
    scene::cut_all_from(ids, project, fabric::default_fabric().parameters);
    scene::place(project, project.pieces[0].id, {0.0, 1015.0, 0.0});
    scene::place(project, project.pieces[1].id, {0.0, 1000.0 - 0.5 * height_mm, 0.0});
    project.scene.frozen.push_back(project.pieces[0].id);
    return project;
}

} // namespace

TEST_CASE("FR-SEW-11: pleats made by the tool hang folded from a waistband (M5 C14)") {
    // The panel's edge runs from right to left, so depths count to the left.
    const std::vector<Case> cases{{"knife", 2.0, -0.5, 0.5},
                                  {"box", 4.0, 2.0, 0.5},
                                  {"inverted", 4.0, -0.5, 1.5},
                                  {"tuck", 2.0, 0.5, 1.5}};
    std::vector<scene::Scene> scenes;
    scenes.reserve(cases.size());
    for (const Case& c : cases) {
        scenes.push_back(scene::make_scene(panel(c), 10.0, 3));
    }
    {
        std::vector<std::jthread> threads;
        for (scene::Scene& s : scenes) {
            threads.emplace_back([&s] {
                const sim::StepSettings step = sim::quality_preset(pattern::Quality::normal).step;
                for (int f = 0; f < 45; ++f) {
                    s.solver->step(1.0F / 30.0F, step);
                }
            });
        }
    }
    for (std::size_t i = 0; i < cases.size(); ++i) {
        const Case& c = cases[i];
        CAPTURE(std::string(c.kind));
        const scene::Scene& s = scenes[i];
        const auto x = s.positions();
        const double wide = width_mm + count * c.opened * depth_mm;
        // Across the panel, 50 mm down.
        double low = 1e9;
        double high = -1e9;
        for (const std::uint32_t v :
             s.vertices(1, [](pattern::Vec2 q) { return std::abs(q.y + 50.0) < 8.0; })) {
            low = std::min(low, 1e3 * x[v].x);
            high = std::max(high, 1e3 * x[v].x);
        }
        const std::size_t crossed = scene::crossings(s.sim.mesh, x, s.sim.constraints.sewing);
        std::printf("%-9s %3.0f mm of cloth hangs %3.0f mm wide, %zu crossings, gap %.2f mm, "
                    "%.1f mm/s; front - back mm:",
                    c.kind, wide, high - low, crossed, 1e3 * scene::max_pair_gap(s),
                    1e3 * static_cast<double>(s.solver->stats().max_speed_m_s));
        int folded = 0;
        for (int k = 0; k < count; ++k) {
            // Pleat k's line, from the right.
            const double line = width_mm - first_mm - k * (spacing_mm + c.opened * depth_mm);
            const auto z = [&](double depths) {
                return 1e3 * x[nearest(s, {line - depths * depth_mm, -30.0})].z;
            };
            std::printf(" %.1f", z(c.front) - z(c.back));
            folded += z(c.front) > z(c.back) ? 1 : 0;
        }
        std::printf("\n");
        CHECK(folded == count);
        CHECK(high - low < 1.2 * width_mm);
        CHECK(crossed == 0);
    }
}
