// The fit report on garments with one planted defect each (PRD §7 M4, criterion C18; FR-AI-02
// stage 1, NFR-PERF-07), headless on the CPU solver. The garments are in tests/golden/fit/, written
// by tools/samples/make_fit_garments.py; README.md there says what is wrong with each.
#include "scene_support.hpp"

#include <fuail/core/avatar.hpp>
#include <fuail/core/fit.hpp>
#include <fuail/core/i18n.hpp>
#include <fuail/core/measure.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/project_json.hpp>
#include <fuail/core/sim.hpp>

#include <doctest/doctest.h>

#include <chrono>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <optional>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using namespace fuail;

std::vector<fit::BodyTape> body_tapes() {
    std::string error;
    const std::optional<avatar::BodyModel> model = avatar::BodyModel::builtin(error);
    REQUIRE_MESSAGE(model, error);
    const std::optional<avatar::Shape> shape = model->shape(model->default_values());
    REQUIRE(shape);
    const std::optional<std::vector<avatar::Measurement>> measured =
        avatar::measure(*model, *shape);
    REQUIRE(measured);
    std::vector<fit::BodyTape> out;
    for (const avatar::Measurement& m : *measured) {
        fit::BodyTape tape{std::string(m.name), {}, m.tape.closed, m.value_mm};
        for (const avatar::Vec3& p : m.tape.points) {
            tape.points.push_back({p.x, p.y, p.z});
        }
        out.push_back(std::move(tape));
    }
    return out;
}

struct Garment {
    const char* name;
    std::optional<fit::FindingKind> kind; // the planted fault's; none for the control
    std::string_view place;
    std::string_view side; // empty where either will do
};

fit::Report drape_and_read(const Garment& garment, double& seconds) {
    std::ifstream in(std::string(FUAIL_FIT_DIR) + "/" + garment.name + "/project.json",
                     std::ios::binary);
    Message error;
    std::optional<pattern::Project> project = pattern::from_json(
        std::string{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()}, error);
    REQUIRE_MESSAGE(project, error.key);
    const sim::QualityPreset preset = sim::simulation_settings(project->scene.simulation);
    scene::Scene s = scene::make_scene(std::move(*project), preset.particle_distance_mm, 3);
    s.solver->setColliders(scene::default_body());
    constexpr int frames = 240;
    for (int f = 0; f < frames; ++f) {
        s.solver->step(1.0F / 30.0F, preset.step);
    }
    const std::vector<sim::Vec3f> x = s.positions();
    const std::vector<fit::BodyTape> tapes = body_tapes();
    const sim::BodyDistance distance(*scene::default_body().body);
    const auto start = std::chrono::steady_clock::now();
    fit::Report report =
        fit::fit_report(s.sim, x, tapes, scene::default_body(), &distance, preset.step);
    seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    std::printf("%s: %zu vertices, read in %.2f s\n", garment.name, x.size(), seconds);
    for (const fit::Finding& f : report.findings) {
        std::printf("  %5.2f %s, %s %s\n", f.severity, f.text.key.c_str(), f.place.c_str(),
                    f.side.c_str());
    }
    return report;
}

void check(const Garment& garment) {
    double seconds = 0.0;
    const fit::Report report = drape_and_read(garment, seconds);
    CHECK(seconds < 1.0); // NFR-PERF-07
    if (!garment.kind) {
        CHECK(report.findings.empty());
        return;
    }
    REQUIRE_FALSE(report.findings.empty());
    const fit::Finding& first = report.findings.front();
    CHECK(first.kind == *garment.kind);
    CHECK(first.place == "fit.place." + std::string(garment.place));
    if (!garment.side.empty()) {
        CHECK(first.side == "fit.side." + std::string(garment.side));
    }
    CHECK_FALSE(first.pieces.empty());
    CHECK_FALSE(first.triangles.empty());
}

} // namespace

// Each planted fault is the report's first finding, where it is, and a garment that fits has none.
// What is wrong with each: tests/golden/fit/README.md. One case a garment, to run side by side.
using fit::FindingKind;

TEST_CASE("FR-AI-02: the fit report on a garment that fits (M4 C18)") {
    check({"control", std::nullopt, "", ""});
}

TEST_CASE("FR-AI-02: the fit report on a waist cut too small (M4 C18)") {
    check({"waist_small", FindingKind::tight, "waist", ""});
}

TEST_CASE("FR-AI-02: the fit report on a tight hip (M4 C18)") {
    check({"hip_tight", FindingKind::tight, "hip", ""});
}

TEST_CASE("FR-AI-02: the fit report on a tight bust (M4 C18)") {
    check({"bust_tight", FindingKind::tight, "bust", ""});
}

TEST_CASE("FR-AI-02: the fit report on tight sleeves (M4 C18)") {
    check({"sleeve_tight", FindingKind::tight, "bicep", ""});
}

TEST_CASE("FR-AI-02: the fit report on a long back (M4 C18)") {
    check({"back_long", FindingKind::extra_length, "waist", "back"});
}

TEST_CASE("FR-AI-02: the fit report on a hem off level (M4 C18)") {
    check({"hem_off_level", FindingKind::hem, "hem", "front"});
}

TEST_CASE("FR-AI-02: the fit report on side seams that swing (M4 C18)") {
    check({"side_seam_swings", FindingKind::side_seam, "side_seam", ""});
}

TEST_CASE("FR-AI-02: the fit report on a front cut off grain (M4 C18)") {
    check({"off_grain", FindingKind::plumb, "centre", "front"});
}

TEST_CASE("FR-AI-02: the fit report on a collar with no interfacing (M4 C18)") {
    check({"collar_plain", FindingKind::collapse, "neck", "front"});
}
