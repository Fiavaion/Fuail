// Fabric from a photo (FR-AI-01, M5 C15 to C17; ADR 0013): settled drapes, photographed by a
// made-up phone and read back. The drapes to read are simulated on a mesh of 6 mm, much finer than
// the estimate's own, and kept in tests/golden/drapes/ because they take minutes.
#include "synthetic_camera.hpp"

#include <fuail/core/assist.hpp>
#include <fuail/core/fabric.hpp>
#include <fuail/core/fabric_tests.hpp>
#include <fuail/core/mesh.hpp>
#include <fuail/core/swatch.hpp>

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <format>
#include <fstream>
#include <memory>
#include <optional>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <string>
#include <thread>
#include <vector>

using namespace fuail;
using assist::Place;
using pattern::Vec2;

namespace {

constexpr Vec2 table_size{660.0, 580.0};
constexpr double degree = 3.14159265358979323846 / 180.0;

// A cloth that has fallen over its support.
struct Fallen {
    sim::SimMesh mesh;
    std::vector<sim::Vec3f> positions;
};

// The virtual swatch test of FR-FAB-05 on a mesh of `h_mm`, its middle `off_centre` from the
// support's, falling freely from flat.
Fallen flat(const fabric::Parameters& cloth, double support_mm, double h_mm, Vec2 off_centre,
            std::unique_ptr<sim::ISolver>& solver) {
    const pattern::Project project = sim::drape_project(cloth, support_mm, off_centre);
    Message error;
    const auto meshed =
        mesh::mesh_project(project, {.particle_distance_mm = h_mm, .flatness_mm = 0.05}, error);
    REQUIRE_MESSAGE(meshed.has_value(), error.key);
    const auto model = sim::build_simulation(project, *meshed, error);
    REQUIRE_MESSAGE(model.has_value(), error.key);
    solver = sim::make_cpu_solver({.threads = 1});
    solver->build(model->mesh, model->params, model->constraints);
    return {model->mesh, model->mesh.positions};
}

Fallen fall(const fabric::Parameters& cloth, double support_mm, double h_mm, Vec2 off_centre = {}) {
    std::unique_ptr<sim::ISolver> solver;
    Fallen out = flat(cloth, support_mm, h_mm, off_centre, solver);
    sim::StepSettings step = sim::quality_preset(pattern::Quality::normal).step;
    step.self_collision = false; // the cloth does not reach itself
    step.substeps = 6;
    step.iterations = 15;
    int calm = 0;
    for (int frame = 0; frame < 450 && calm < 20; ++frame) {
        solver->step(1.0F / 30.0F, step);
        calm = solver->stats().max_speed_m_s < 1e-3F ? calm + 1 : 0;
    }
    solver->readPositions(out.positions);
    return out;
}

// --- the kept drapes (tests/golden/drapes/README.md) -----------------------------------------

constexpr double golden_mesh_mm = 6.0;
constexpr double golden_height_mm = 120.0;

// Limp cloth is measured on a wide support, as the app tells the student to.
double support_of(const std::string& preset) {
    constexpr std::array limp{"poplin", "satin", "chiffon", "viscose_lining", "cotton_jersey"};
    return std::ranges::find(limp, preset) != limp.end() ? assist::wide_support_mm : 180.0;
}

std::string golden_path(const std::string& preset) {
    return std::string(FUAIL_DRAPE_GOLDEN_DIR) + "/" + preset + ".json";
}

Fallen golden(const std::string& preset) {
    std::ifstream in(golden_path(preset), std::ios::binary);
    REQUIRE_MESSAGE(in.good(), preset);
    const nlohmann::json kept = nlohmann::json::parse(in);
    std::unique_ptr<sim::ISolver> solver;
    Fallen out = flat(fabric::find_preset(preset)->fabric.parameters, support_of(preset),
                      golden_mesh_mm, {}, solver);
    const nlohmann::json& rows = kept.at("positions_mm");
    REQUIRE_MESSAGE(rows.size() == out.positions.size(),
                    "the mesher has changed: write the drapes again (tests/golden/drapes)");
    for (std::size_t v = 0; v < rows.size(); ++v) {
        out.positions[v] = {1e-3F * rows[v][0].get<float>(), 1e-3F * rows[v][1].get<float>(),
                            1e-3F * rows[v][2].get<float>()};
    }
    return out;
}

struct Photo {
    Image image;
    std::array<Vec2, 2> mark; // where the ends of the grain mark appear, on the table
    digitise::Camera camera;
};

// The cloth photographed on its support, `turn` from the table's edge, with the corner sheets
// round it. Seen from the camera its outline lies on the table where the rays past its edge land.
Photo photograph(const Fallen& fallen, const assist::Support& support, Vec2 off_centre,
                 const test::Shot& shot, double turn, std::uint64_t seed) {
    Photo out;
    out.camera = test::camera_for(shot, table_size);
    Place eye{}; // z up
    for (std::size_t i = 0; i < 3; ++i) {
        for (std::size_t row = 0; row < 3; ++row) {
            eye[i] -= out.camera.rotation[3 * row + i] * out.camera.translation[row];
        }
    }
    const Vec2 middle = 0.5 * table_size;
    const Vec2 warp{std::cos(turn), std::sin(turn)};
    const Vec2 weft{-warp.y, warp.x};
    // From the simulation's frame, mm, to where it is seen on the table.
    const auto on_table = [&](double x, double y, double z) {
        const Vec2 level = middle + x * warp - z * weft;
        const double t = eye[2] / (eye[2] - (support.height_mm + y));
        return Vec2{eye[0], eye[1]} + t * (level - Vec2{eye[0], eye[1]});
    };
    const Vec2 from_middle = Vec2{eye[0], eye[1]} - middle;
    const double above = eye[2] - support.height_mm;
    const assist::Outline outline = assist::outline_from(
        {pattern::dot(from_middle, warp), above, -pattern::dot(from_middle, weft)}, fallen.mesh,
        fallen.positions);
    std::vector<Vec2> edge;
    for (std::size_t d = 0; d < outline.size(); ++d) {
        const double angle = static_cast<double>(d) * degree;
        edge.push_back(on_table(outline[d] * std::cos(angle), 0.0, -outline[d] * std::sin(angle)));
    }
    constexpr double half = assist::grain_mark_mm / 2.0;
    out.mark = {on_table(off_centre.x - half, 0.0, -off_centre.y),
                on_table(off_centre.x + half, 0.0, -off_centre.y)};
    test::Table table(table_size.x, table_size.y, {104, 84, 66});
    test::lay_corners(table);
    table.fill(edge, {206, 200, 186});
    table.line(out.mark[0], out.mark[1], 1.0, {60, 60, 160});
    out.image = test::photograph(table, out.camera, {}, seed);
    return out;
}

std::optional<assist::DrapedSwatch> find(const Photo& photo, const assist::Support& support,
                                         Message& error) {
    const auto flat = digitise::flatten_photo(photo.image, digitise::check_line_mm, error);
    REQUIRE_MESSAGE(flat.has_value(), error.key);
    // Clicked in the photo, to the nearest pixel, and carried to the table as the app does.
    std::array<Vec2, 2> mark;
    for (std::size_t i = 0; i < 2; ++i) {
        const Vec2 pixel = photo.camera.project(photo.mark[i]).value_or(Vec2{});
        mark[i] =
            flat->camera->table_point({std::round(pixel.x), std::round(pixel.y)}).value_or(Vec2{});
    }
    return assist::find_swatch(*flat, mark, support, error);
}

const test::Shot from_above{.tilt = 8.0 * degree,
                            .towards = 50.0 * degree,
                            .roll = 12.0 * degree,
                            .focal = 0.75,
                            .k1 = -0.05,
                            .k2 = 0.01};

double bending_length_mm(double rigidity_un_m, const fabric::Parameters& cloth) {
    return 1e3 * fabric::bending_length(rigidity_un_m * 1e-6, cloth.density_g_m2 * 1e-3);
}

} // namespace

TEST_CASE(
    "FR-AI-01b, M5 C16: the swatch is found in the photo, and a bad photo is refused with the "
    "reason") {
    const fabric::Parameters calico = fabric::default_fabric().parameters;
    const assist::Support support{.diameter_mm = 180.0, .height_mm = 120.0};
    const Fallen even = fall(calico, support.diameter_mm, 12.0);
    const Photo photo = photograph(even, support, {}, from_above, 25.0 * degree, 1);
    Message error;
    const auto swatch = find(photo, support, error);
    REQUIRE_MESSAGE(swatch.has_value(), error.key);
    CHECK(swatch->off_centre_mm < 4.0);
    // What was photographed: the outline from where the camera really is.
    const assist::Outline truth = assist::outline_from(swatch->eye, even.mesh, even.positions);
    double off = 0.0;
    for (std::size_t d = 0; d < truth.size(); ++d) {
        off += std::pow(truth[d] - swatch->outline[d], 2) / static_cast<double>(truth.size());
    }
    std::printf("outline %.2f mm out, %.1f mm off centre\n", std::sqrt(off), swatch->off_centre_mm);
    CHECK(std::sqrt(off) < 2.0);

    // The estimate stops when told to.
    const std::atomic<bool> stop{true};
    CHECK_FALSE(assist::estimate_bending(*swatch, calico, error, {}, &stop).has_value());
    CHECK(error.key == "assist.error.stopped");

    SUBCASE("off its middle") {
        for (const auto& [preset, offset] :
             {std::pair{"calico", Vec2{4.0, 0.0}}, std::pair{"calico", Vec2{10.0, 8.0}},
              std::pair{"wool_coating", Vec2{4.0, 0.0}},
              std::pair{"wool_coating", Vec2{10.0, 8.0}}}) {
            const double far = std::hypot(offset.x, offset.y);
            const Fallen fallen = fall(fabric::find_preset(preset)->fabric.parameters,
                                       support.diameter_mm, 12.0, offset);
            const auto found = find(
                photograph(fallen, support, offset, from_above, 25.0 * degree, 2), support, error);
            std::printf("%s, %.0f mm off centre: %s, %.1f mm\n", preset, far, error.key.c_str(),
                        found ? found->off_centre_mm : 0.0);
            CHECK(found.has_value() == (far < assist::most_off_centre_mm));
            CHECK(error.key == (found ? "" : "assist.retake.off_centre"));
        }
    }
    SUBCASE("a wrong height, or the wrong ends marked") {
        CHECK_FALSE(find(photo, {.diameter_mm = 180.0, .height_mm = 220.0}, error).has_value());
        CHECK(error.key == "assist.retake.mark");
    }
    SUBCASE("a support too low or too narrow") {
        CHECK_FALSE(find(photo, {.diameter_mm = 180.0, .height_mm = 40.0}, error).has_value());
        CHECK(error.key == "assist.error.height");
        CHECK_FALSE(find(photo, {.diameter_mm = 100.0, .height_mm = 120.0}, error).has_value());
        CHECK(error.key == "assist.error.diameter");
    }
    SUBCASE("sheets that do not fit, a scan, and no cloth at the mark") {
        auto flat = digitise::flatten_photo(photo.image, digitise::check_line_mm, error);
        REQUIRE(flat.has_value());
        const auto refused = [&](const digitise::FlatPicture& picture, std::array<Vec2, 2> mark) {
            CHECK_FALSE(assist::find_swatch(picture, mark, support, error).has_value());
            return error.key;
        };
        const double seen =
            assist::grain_mark_mm * (swatch->eye[1] + support.height_mm) / swatch->eye[1];
        CHECK(refused(*flat, {Vec2{20.0, 250.0}, Vec2{20.0, 250.0 + seen}}) ==
              "assist.retake.not_found");
        flat->residual_mm = 1.2;
        CHECK(refused(*flat, photo.mark) == "assist.retake.sheets");
        flat->camera.reset();
        CHECK(refused(*flat, photo.mark) == "assist.error.scan");
    }
    SUBCASE("cloth too limp for the support, then for any, and too stiff") {
        const auto refused = [&](const assist::DrapedSwatch& s) {
            CHECK_FALSE(assist::estimate_bending(s, calico, error).has_value());
            return error.key;
        };
        // An outline near the rim is cloth hanging straight down, whatever its weight.
        assist::DrapedSwatch limp = *swatch;
        limp.outline.fill(98.0);
        CHECK(refused(limp) == "assist.retake.limp");
        limp.support.diameter_mm = assist::wide_support_mm;
        limp.outline.fill(119.0);
        CHECK(refused(limp) == "assist.retake.too_limp");
        // No cloth falls in so many deep folds.
        assist::DrapedSwatch odd = *swatch;
        for (std::size_t d = 0; d < odd.outline.size(); ++d) {
            odd.outline[d] += 12.0 * std::cos(20.0 * static_cast<double>(d) * degree);
        }
        CHECK(refused(odd) == "assist.retake.no_match");
        assist::DrapedSwatch stiff = *swatch;
        stiff.outline.fill(149.9);
        CHECK(refused(stiff) == "assist.retake.stiff");
    }
}

namespace {

// Reads the kept drape of a preset from a photo and checks what comes back (C15, C16).
// Of the two answers, how many are within C15's 15%. Limp cloth is not always (TD-008), but no
// answer may be far out or outside its band.
int check_estimate(const std::string& preset, std::size_t number) {
    CAPTURE(preset);
    const fabric::Parameters cloth = fabric::find_preset(preset)->fabric.parameters;
    const assist::Support support{.diameter_mm = support_of(preset), .height_mm = golden_height_mm};
    test::Shot shot = from_above;
    shot.towards += static_cast<double>(number);
    const Photo photo =
        photograph(golden(preset), support, {}, shot,
                   (15.0 + 20.0 * static_cast<double>(number)) * degree, 10 + number);
    Message error;
    const auto swatch = find(photo, support, error);
    REQUIRE_MESSAGE(swatch.has_value(), error.key);
    // Not told the bending stiffness: a new fabric starts as calico.
    fabric::Parameters typed = cloth;
    typed.bending_warp_un_m = fabric::default_fabric().parameters.bending_warp_un_m;
    typed.bending_weft_un_m = fabric::default_fabric().parameters.bending_weft_un_m;
    const auto start = std::chrono::steady_clock::now();
    const auto found = assist::estimate_bending(*swatch, typed, error);
    const double seconds =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    REQUIRE_MESSAGE(found.has_value(), error.key);
    std::printf("%-15s", preset.c_str());
    int close = 0;
    for (const auto& [band, truth] : {std::pair{found->warp, cloth.bending_warp_un_m},
                                      std::pair{found->weft, cloth.bending_weft_un_m}}) {
        std::printf(" %7.2f of %6.2f (%+5.1f%%, band %+3.0f to %+3.0f%%)", band.value, truth,
                    100.0 * (band.value / truth - 1.0), 100.0 * (band.low / truth - 1.0),
                    100.0 * (band.high / truth - 1.0));
        const double error_share = std::abs(band.value / truth - 1.0);
        CHECK(error_share < 0.30);
        close += error_share < 0.15 ? 1 : 0;
        CHECK(std::abs(bending_length_mm(band.value, cloth) / bending_length_mm(truth, cloth) -
                       1.0) < 0.10);
        CHECK(band.low <= truth);
        CHECK(band.high >= truth);
    }
    std::printf(" misfit %.2f mm, %.0f s\n", found->misfit_mm, seconds);
    std::fflush(stdout);
    return close;
}

} // namespace

TEST_CASE("FR-AI-01: a photo of calico's drape gives back its bending stiffness") {
    CHECK(check_estimate("calico", 0) == 2);
}

TEST_CASE("FR-AI-01: a photo of each other preset's drape gives back its bending stiffness, in a "
          "band that holds the true one (M5 C15)") {
    // Which folds a drape settles in moves the answer for limp cloth, so which values are close
    // changes with the smallest change to the simulation; how many are does not. Of 96 tried, 86.
    std::size_t number = 0;
    int close = 0;
    for (const fabric::Preset& p : fabric::presets()) {
        if (number++ > 0) {
            close += check_estimate(p.id, number - 1);
        }
    }
    CHECK(close >= 18); // of 22
}

// Not a test: writes the kept drapes, with doctest's --no-skip.
TEST_CASE("FR-AI-01: write the drapes to photograph" * doctest::skip()) {
    std::vector<std::jthread> threads;
    for (const fabric::Preset& p : fabric::presets()) {
        threads.emplace_back([id = std::string(p.id)] {
            const Fallen d =
                fall(fabric::find_preset(id)->fabric.parameters, support_of(id), golden_mesh_mm);
            nlohmann::json head{{"format", "fuail-drape-golden"},
                                {"version", 1},
                                {"preset", id},
                                {"support_mm", support_of(id)},
                                {"mesh_mm", golden_mesh_mm}};
            std::string text = head.dump(2);
            text.resize(text.size() - 2); // reopen the object: drop "\n}"
            text += ",\n  \"positions_mm\": [\n";
            for (std::size_t v = 0; v < d.positions.size(); ++v) {
                const sim::Vec3f& q = d.positions[v];
                text += std::format("    [{:.1f}, {:.1f}, {:.1f}]{}\n", 1e3F * q.x, 1e3F * q.y,
                                    1e3F * q.z, v + 1 < d.positions.size() ? "," : "");
            }
            text += "  ]\n}\n";
            std::ofstream(golden_path(id), std::ios::binary) << text;
        });
    }
}
