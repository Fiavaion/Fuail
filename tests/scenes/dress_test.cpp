// The neck-to-hem test (PRD §7 M4, criterion C2; FR-PNT-01, FR-PNT-04, D22), headless on the CPU
// solver: a flared poplin dress painted from 6 times its stiffness at the neckline to its own at
// the hem. Five gores of a three-quarter circle, sewn and welded, are held at the neckline and
// fall over a ball of 170 mm for the shoulders. It starts with irregular ripples, up to about
// 60 mm at the hem: from an even start it settles in five folds, one to a gore, whatever its
// stiffness, because nothing favours any other number.
//
// The fold wavelength is read on lines across the gores at eight distances below the neckline: the
// line's length round the dress over the number of folds in it. The dress widens downwards and its
// folds run to the hem, so the wavelength grows from neck to hem. Small folds near the hem take
// about 15 s to merge into the large ones; the reading is taken after 24 s.
#include "scene_support.hpp"

#include <fuail/core/fabric.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/property_maps.hpp>
#include <fuail/core/sim.hpp>

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <memory>
#include <numbers>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace fuail;

constexpr int gores = 5;
constexpr double flare_deg = 270.0; // the whole dress, laid flat
constexpr double neck_mm = 100.0;   // pattern radius of the neckline
constexpr double hem_mm = 900.0;
constexpr double neck_stiffness = 6.0; // times the fabric's own; 1 at the hem
constexpr double ball_mm = 170.0;
constexpr double neck_y_mm = 1500.0;
constexpr double half = 0.5 * flare_deg / gores * std::numbers::pi / 180.0; // of a gore's angle
constexpr int arc = 6;                                                      // edges in a hem
constexpr std::array<double, 8> lines_mm{340.0, 420.0, 500.0, 580.0, 660.0, 740.0, 820.0, 890.0};
constexpr double fold_mm = 3.0; // a rise and fall smaller than this is not a fold

// The pattern point at radius r and angle t from the gore's centre line.
pattern::Vec2 at(double r, double t) {
    return {r * std::sin(t), -r * std::cos(t)};
}

struct Dress {
    scene::Scene scene{};
    sim::ColliderSet shoulders{};
};

Dress make_dress() {
    UuidSource ids(23);
    const auto node = [&](double r, double t) {
        pattern::Node n;
        n.id = ids.next();
        n.position = at(r, t);
        return n;
    };
    pattern::Project project;
    for (int g = 0; g < gores; ++g) {
        pattern::Piece gore =
            scene::rectangle(ids, "Gore " + std::to_string(g + 1), 0.0, 0.0, 1.0, 1.0);
        // Edges 0 to 5 the hem, 6 the right side up, 7 and 8 the neck, 9 the left side down.
        gore.outline.clear();
        for (int k = 0; k <= arc; ++k) {
            gore.outline.push_back(node(hem_mm, half * (2.0 * k / arc - 1.0)));
        }
        for (const double t : {half, 0.0, -half}) {
            gore.outline.push_back(node(neck_mm, t));
        }
        // The lines the folds are counted on; the mesh follows them.
        for (const double r : lines_mm) {
            pattern::Path line;
            line.id = ids.next();
            // A hem edge is a chord, so the lines keep to the same corners.
            for (int k = 0; k <= arc; ++k) {
                line.nodes.push_back(node(r, half * (2.0 * k / arc - 1.0)));
            }
            gore.internals.push_back(line);
        }
        project.pieces.push_back(gore);
    }
    for (std::size_t g = 0; g < gores; ++g) {
        pattern::Seam seam =
            scene::edge_seam(ids, project.pieces[g], arc, project.pieces[(g + 1) % gores], arc + 3);
        seam.welded = true;
        project.seams.push_back(seam);
    }
    scene::cut_all_from(ids, project, fabric::find_preset("poplin")->fabric.parameters);

    // The gores start as a pyramid, their sides touching: this steep below the horizontal.
    const double slope = std::acos(std::tan(half) / std::tan(std::numbers::pi / gores));
    const double middle = 0.5 * (hem_mm + neck_mm * std::cos(half)); // of the outline's box
    for (int g = 0; g < gores; ++g) {
        const Uuid gore = project.pieces[static_cast<std::size_t>(g)].id;
        const double turn = 2.0 * std::numbers::pi * g / gores;
        const double out = middle * std::cos(slope);
        const double degrees = 180.0 / std::numbers::pi;
        scene::place(
            project, gore,
            {out * std::sin(turn), neck_y_mm - middle * std::sin(slope), out * std::cos(turn)},
            {slope * degrees - 90.0, turn * degrees, 0.0});
        for (int k = -4; k <= 4; ++k) {
            project.pins.push_back(
                {ids.next(), {gore, at(neck_mm + 1.0, 0.99 * half * k / 4.0)}, std::nullopt});
        }
        for (const pattern::Channel channel : fabric::stiffness_channels) {
            REQUIRE(fabric::paint_gradient(project, gore, channel, at(neck_mm, 0.0),
                                           at(hem_mm, 0.0), neck_stiffness, 1.0, nullptr));
        }
    }
    Dress d;
    d.scene = scene::make_scene(std::move(project), 20.0, 4);
    // The neckline lies on the ball, a millimetre clear of it.
    const double ring = neck_mm * std::cos(slope);
    const double centre =
        neck_y_mm - neck_mm * std::sin(slope) - std::sqrt(ball_mm * ball_mm - ring * ring) - 1.0;
    d.shoulders.spheres.push_back({{0.0, 1e-3 * centre, 0.0}, 1e-3 * ball_mm});
    d.scene.solver->setColliders(d.shoulders);
    // Waves of 4 to 24 to the round, their heights and phases spread by multiples of irrationals.
    std::vector<sim::Vec3f> x = d.scene.positions();
    for (sim::Vec3f& p : x) {
        const double round = std::atan2(p.x, p.z);
        const double down =
            (1e3 * std::hypot(p.x, p.z) - ring) / ((hem_mm - neck_mm) * std::cos(slope));
        double wave = 0.0;
        for (int m = 4; m <= 24; ++m) {
            const auto part = [m](double irrational) {
                return m * irrational - std::floor(m * irrational);
            };
            wave += part(std::numbers::sqrt2) *
                    std::cos(m * round + 2.0 * std::numbers::pi * part(std::numbers::phi));
        }
        p.y += static_cast<float>(1e-3 * 18.0 * wave * std::clamp(down, 0.0, 1.0));
    }
    d.scene.solver->writePositions(x);
    return d;
}

struct Band {
    int folds = 0;
    double wavelength_mm = 0.0;
};

// The folds round the dress on the line at pattern radius r: the times the cloth goes out from
// the dress's axis and in again by more than fold_mm.
Band band(const scene::Scene& s, double r) {
    const std::vector<sim::Vec3f> x = s.positions();
    std::vector<sim::Vec3f> round;
    for (std::size_t g = 0; g < gores; ++g) {
        // On the line's chords: their distance from the apex is r at the corners and r cos(half /
        // arc) at the middles.
        const double least = r * std::cos(half / arc) - 1e-6;
        std::vector<std::uint32_t> on = s.vertices(g, [&](pattern::Vec2 q) {
            const double t = std::atan2(q.x, -q.y);
            const double step = 2.0 * half / arc;
            const double from_middle =
                t + half - step * (std::clamp(std::floor((t + half) / step), 0.0, arc - 1.0) + 0.5);
            return std::abs(std::hypot(q.x, q.y) * std::cos(from_middle) - least) < 1e-3;
        });
        const auto& pattern_mm = s.sim.mesh.pattern_mm;
        std::ranges::sort(
            on, {}, [&](std::uint32_t v) { return std::atan2(pattern_mm[v].x, -pattern_mm[v].y); });
        REQUIRE(on.size() > static_cast<std::size_t>(arc));
        for (const std::uint32_t v : on) {
            round.push_back(x[v]);
        }
    }
    const std::size_t n = round.size();
    double length = 0.0;
    std::vector<double> out(n);
    for (std::size_t i = 0; i < n; ++i) {
        const sim::Vec3f& a = round[i];
        const sim::Vec3f& b = round[(i + 1) % n];
        length += 1e3 * std::hypot(a.x - b.x, a.y - b.y, a.z - b.z);
        out[i] = 1e3 * std::hypot(a.x, a.z);
    }
    // Once round from the furthest point: a fold ends where the cloth has come in by fold_mm and
    // gone out by it again.
    const auto first = static_cast<std::size_t>(std::ranges::max_element(out) - out.begin());
    Band b;
    double most = out[first];
    double least = out[first];
    bool falling = false;
    for (std::size_t i = 1; i <= n; ++i) {
        const double now = out[(first + i) % n];
        most = std::max(most, now);
        least = std::min(least, now);
        if (!falling && now < most - fold_mm) {
            falling = true;
            least = now;
        } else if (falling && now > least + fold_mm) {
            falling = false;
            most = now;
            ++b.folds;
        }
    }
    REQUIRE(b.folds > 0);
    b.wavelength_mm = length / b.folds;
    return b;
}

} // namespace

TEST_CASE("FR-PNT-01, FR-PNT-04: a dress painted from 6 times its stiffness at the neck to its own "
          "at the hem settles in folds whose wavelength changes steadily down it (M4 C2)") {
    const Dress dress = make_dress();
    const sim::StepSettings step = sim::quality_preset(pattern::Quality::normal).step;
    for (int f = 0; f < 720; ++f) {
        dress.scene.solver->step(1.0F / 30.0F, step);
    }
    std::ifstream in(FUAIL_NECK_TO_HEM_GOLDEN, std::ios::binary);
    REQUIRE(in.good());
    const nlohmann::json golden = nlohmann::json::parse(in);
    const double tolerance = golden.at("tolerance").get<double>();
    double above = 0.0;
    for (std::size_t i = 0; i < lines_mm.size(); ++i) {
        const Band b = band(dress.scene, lines_mm[i]);
        std::printf("neck to hem, %3.0f mm below the neck: %d folds of %.0f mm\n",
                    lines_mm[i] - neck_mm, b.folds, b.wavelength_mm);
        CHECK(b.wavelength_mm > above);
        above = b.wavelength_mm;
        CHECK(std::abs(b.wavelength_mm / golden.at("wavelength_mm").at(i).get<double>() - 1.0) <
              tolerance);
    }
}
