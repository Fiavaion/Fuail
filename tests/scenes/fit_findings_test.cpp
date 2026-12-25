// What the fit report reads, on cloth set in place by hand instead of draped (FR-AI-02 stage 1):
// the findings that no garment in fit_report_test.cpp has as its first, trousers, and the time a
// full-sized garment takes (NFR-PERF-07).
#include "scene_support.hpp"

#include <fuail/core/commands.hpp>
#include <fuail/core/fabric.hpp>
#include <fuail/core/fit.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/project_json.hpp>
#include <fuail/core/sim.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <functional>
#include <iterator>
#include <numbers>
#include <optional>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace fuail;
using fit::FindingKind;
using pattern::Vec2;

constexpr double pi = std::numbers::pi;

const fabric::Parameters& calico() {
    return fabric::find_preset("calico")->fabric.parameters;
}

// A 300 x 300 mm square of calico, its middle at the origin of its pattern.
scene::Scene square(double h_mm) {
    UuidSource ids(3);
    pattern::Project project;
    project.pieces.push_back(scene::rectangle(ids, "Square", -150, -150, 150, 150));
    scene::cut_all_from(ids, project, calico());
    return scene::make_scene(std::move(project), h_mm);
}

using Shape = std::function<sim::Vec3d(std::size_t piece, Vec2 q)>; // q in mm; the world in m

fit::Report report_on(const scene::Scene& s, const Shape& shape,
                      const std::vector<fit::BodyTape>& tapes,
                      const sim::ColliderSet& colliders = {}) {
    const sim::SimMesh& mesh = s.sim.mesh;
    std::vector<sim::Vec3f> x(mesh.positions.size());
    for (std::size_t p = 0; p < mesh.pieces.size(); ++p) {
        for (auto v = mesh.piece_vertex_offset[p]; v < mesh.piece_vertex_offset[p + 1]; ++v) {
            const sim::Vec3d at = shape(p, mesh.pattern_mm[v]);
            x[v] = {static_cast<float>(at.x), static_cast<float>(at.y), static_cast<float>(at.z)};
        }
    }
    return fit::fit_report(s.sim, x, tapes, colliders, nullptr,
                           sim::quality_preset(pattern::Quality::normal).step);
}

const fit::Finding* find(const fit::Report& report, FindingKind kind) {
    const auto it = std::ranges::find(report.findings, kind, &fit::Finding::kind);
    return it == report.findings.end() ? nullptr : &*it;
}

// A level loop round the upright line through (x, 0).
fit::BodyTape tape(const char* name, double x, double y, double radius, double length_mm) {
    fit::BodyTape out{name, {}, true, length_mm};
    for (int i = 0; i < 24; ++i) {
        const double a = 2.0 * pi * i / 24.0;
        out.points.push_back({x + radius * std::sin(a), y, radius * std::cos(a)});
    }
    return out;
}

// Trousers of two legs, each a tube, and two halves above them from the front round one hip to the
// back.
struct Trousers {
    scene::Scene scene;

    explicit Trousers(double shrink = 1.0) {
        UuidSource ids(5);
        pattern::Project project;
        auto& p = project.pieces;
        p.push_back(scene::rectangle(ids, "Left leg", 0, 0, 500, 900));
        p.push_back(scene::rectangle(ids, "Left hip", 0, 900, 500, 1100));
        p.push_back(scene::rectangle(ids, "Right leg", 600, 0, 1100, 900));
        p.push_back(scene::rectangle(ids, "Right hip", 600, 900, 1100, 1100));
        for (const std::size_t leg : {0U, 2U}) {
            project.seams.push_back(scene::edge_seam(ids, p[leg], 1, p[leg], 3));
            project.seams.push_back(scene::edge_seam(ids, p[leg], 2, p[leg + 1], 0));
        }
        project.seams.push_back(scene::edge_seam(ids, p[1], 1, p[3], 3)); // the back
        project.seams.push_back(scene::edge_seam(ids, p[3], 1, p[1], 3)); // the front
        scene::cut_all_from(ids, project, calico());
        if (shrink != 1.0) {
            pattern::Document doc(std::move(project), UuidSource(7));
            for (const std::size_t hip : {1U, 3U}) {
                const std::string args =
                    R"({"piece": ")" + doc.project().pieces[hip].id.to_string() +
                    R"(", "channel": "shrink", "value": )" + std::to_string(shrink) + "}";
                REQUIRE_FALSE(doc.run("map.fill", args));
            }
            project = doc.project();
        }
        scene = scene::make_scene(std::move(project), 20.0);
    }

    // The waist hangs so much lower in front than at the back, the left hem at the back.
    [[nodiscard]] fit::Report read(double waist_front_mm, double left_hem_back_mm) const {
        const std::vector<fit::BodyTape> tapes{tape("waist", 0.0, 1.05, 0.14, 700.0),
                                               tape("thigh", 0.1, 0.7, 0.07, 400.0),
                                               tape("calf", 0.1, 0.3, 0.06, 350.0)};
        return report_on(
            scene,
            [&](std::size_t piece, Vec2 q) -> sim::Vec3d {
                const bool right = piece >= 2;
                const double u = (q.x - (right ? 600.0 : 0.0)) / 500.0;
                if (piece % 2 == 1) { // from the front over the left to the back, and on
                    const double a = pi * (right ? 1.0 + u : u);
                    const double top = (q.y - 900.0) / 200.0;
                    const double down = 0.5e-3 * waist_front_mm * (1.0 + std::cos(a)) * top;
                    return {0.16 * std::sin(a), 1e-3 * q.y - down, 0.16 * std::cos(a)};
                }
                const double a = 2.0 * pi * u;
                const double foot = 1.0 - q.y / 900.0;
                const double down =
                    right ? 0.0 : 0.5e-3 * left_hem_back_mm * (1.0 - std::cos(a)) * foot;
                return {(right ? -0.1 : 0.1) + 0.08 * std::sin(a), 1e-3 * q.y - down,
                        0.08 * std::cos(a)};
            },
            tapes);
    }
};

} // namespace

TEST_CASE("FR-AI-02: cloth stretched past what is comfortable is a finding") {
    const scene::Scene s = square(15.0);
    const double limit = calico().strain_limit_percent / 100.0;
    const auto stretched = [&](double strain) {
        return report_on(s,
                         [&](std::size_t, Vec2 q) -> sim::Vec3d {
                             return {1e-3 * q.x * (1.0 + strain), 1e-3 * q.y, 0.0};
                         },
                         {});
    };
    CHECK(find(stretched(0.2 * limit), FindingKind::strain) == nullptr);
    const fit::Report report = stretched(0.7 * limit);
    REQUIRE(find(report, FindingKind::strain) != nullptr);
    CHECK(find(report, FindingKind::strain)->severity == doctest::Approx(2.0).epsilon(0.05));
}

TEST_CASE("FR-AI-02: cloth stretched hard over the body is a pressure finding") {
    const scene::Scene s = square(15.0);
    constexpr double radius = 0.15;
    sim::ColliderSet ball;
    ball.spheres.push_back({{0.0F, 0.0F, 0.0F}, static_cast<float>(radius)});
    // Over the front of a ball, stretched alike every way from the middle.
    const auto over = [&](double stretch) {
        return report_on(
            s,
            [&](std::size_t, Vec2 q) -> sim::Vec3d {
                const double r = radius + 1e-3 * calico().thickness_mm;
                const double from = 1e-3 * std::hypot(q.x, q.y);
                const double a = stretch * from / r;
                const double side = from > 0.0 ? r * std::sin(a) * 1e-3 / from : 0.0;
                return {q.x * side, q.y * side, r * std::cos(a)};
            },
            {}, ball);
    };
    CHECK(find(over(1.0), FindingKind::pressure) == nullptr);
    CHECK(find(over(1.15), FindingKind::pressure) != nullptr);
}

TEST_CASE("FR-AI-02: slanting folds are drag lines, and folds that hang are not") {
    const scene::Scene s = square(7.0);
    const auto folds = [&](double lean_degrees) {
        const double a = lean_degrees * pi / 180.0;
        return report_on(s,
                         [&](std::size_t, Vec2 q) -> sim::Vec3d {
                             const double across = q.x * std::cos(a) + q.y * std::sin(a);
                             return {1e-3 * q.x, 1e-3 * q.y,
                                     4e-3 * std::sin(2.0 * pi * across / 50.0)};
                         },
                         {});
    };
    CHECK(find(folds(0.0), FindingKind::drag_lines) == nullptr);
    const fit::Report report = folds(45.0);
    REQUIRE(find(report, FindingKind::drag_lines) != nullptr);
    CHECK(find(report, FindingKind::drag_lines)->text.key == "fit.finding.drag_lines");
    // Its folds are 50 mm apart and 4 mm deep to each side: 45 per metre, of which the mesh and
    // the window's few folds lose some. The threshold is 20.
    CHECK(find(report, FindingKind::drag_lines)->severity == doctest::Approx(1.8).epsilon(0.15));
}

TEST_CASE("FR-AI-02: drag lines that run out from one point are found there") {
    const scene::Scene s = square(7.0);
    // Folds spread like a fan from the top left corner.
    const sim::Vec3d corner{-0.15, 0.15, 0.0};
    const fit::Report report =
        report_on(s,
                  [&](std::size_t, Vec2 q) -> sim::Vec3d {
                      const double x = 1e-3 * q.x - corner.x;
                      const double y = 1e-3 * q.y - corner.y;
                      const double r = std::hypot(x, y);
                      const double wave = std::sin(26.0 * std::atan2(y, x));
                      return {1e-3 * q.x, 1e-3 * q.y, 0.015 * r * wave};
                  },
                  {{"shoulder_width", {corner, {0.15, 0.15, 0.0}}, false, 300.0}});
    const fit::Finding* const f = find(report, FindingKind::drag_lines);
    REQUIRE(f != nullptr);
    CHECK(f->text.key == "fit.finding.drag_lines_from");
    CHECK(std::hypot(f->at.x - corner.x, f->at.y - corner.y) < 0.03);
    CHECK(f->place == "fit.place.shoulder");
}

TEST_CASE("FR-AI-02: trousers have a hem on each leg, and their waist is not one") {
    const Trousers trousers;
    CHECK(find(trousers.read(0.0, 0.0), FindingKind::hem) == nullptr);
    CHECK(find(trousers.read(60.0, 0.0), FindingKind::hem) == nullptr); // a waist cut low in front
    const fit::Report report = trousers.read(0.0, 60.0);
    REQUIRE(find(report, FindingKind::hem) != nullptr);
    CHECK(find(report, FindingKind::hem)->side == "fit.side.left");
    CHECK(std::ranges::count(report.findings, FindingKind::hem, &fit::Finding::kind) == 1);
}

TEST_CASE("FR-AI-02, FR-PNT-01: ease counts cloth painted to shrink") {
    const auto waist = [](const Trousers& trousers) {
        const fit::Report report = trousers.read(0.0, 0.0);
        const auto it = std::ranges::find(report.ease, "waist", &fit::Ease::tape);
        REQUIRE(it != report.ease.end());
        return it->garment_mm;
    };
    CHECK(waist(Trousers()) == doctest::Approx(1000.0).epsilon(0.01));
    CHECK(waist(Trousers(0.8)) == doctest::Approx(800.0).epsilon(0.01));
}

TEST_CASE("NFR-PERF-07: the fit report on the sample T-shirt takes under 1 s at Normal") {
    std::ifstream in(std::string(FUAIL_SAMPLES_DIR) + "/t_shirt/project.json", std::ios::binary);
    Message error;
    std::optional<pattern::Project> project = pattern::from_json(
        std::string{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()}, error);
    REQUIRE_MESSAGE(project, error.key);
    const sim::QualityPreset preset = sim::quality_preset(pattern::Quality::normal);
    const scene::Scene s = scene::make_scene(std::move(*project), preset.particle_distance_mm);
    const sim::BodyDistance distance(*scene::default_body().body);
    const std::vector<sim::Vec3f> x = s.positions();
    const auto start = std::chrono::steady_clock::now();
    static_cast<void>(fit::fit_report(s.sim, x, {}, scene::default_body(), &distance, preset.step));
    const double seconds =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    std::printf("T-shirt at Normal: %zu vertices, read in %.2f s\n", x.size(), seconds);
    CHECK(seconds < 1.0);
}
