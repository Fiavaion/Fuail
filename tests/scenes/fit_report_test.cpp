// The fit report on garments with one planted defect each (PRD §7 M4, criterion C18; FR-AI-02
// stage 1, NFR-PERF-07), headless on the CPU solver. The garments are in tests/golden/fit/, written
// by tools/samples/make_fit_garments.py; README.md there says what is wrong with each.
#include "scene_support.hpp"

#include <fuail/core/alterations.hpp>
#include <fuail/core/avatar.hpp>
#include <fuail/core/commands.hpp>
#include <fuail/core/fit.hpp>
#include <fuail/core/i18n.hpp>
#include <fuail/core/measure.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/project_json.hpp>
#include <fuail/core/sim.hpp>
#include <fuail/core/tutor.hpp>

#include <doctest/doctest.h>

#include <algorithm>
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

pattern::Project load(const char* name) {
    std::ifstream in(std::string(FUAIL_FIT_DIR) + "/" + name + "/project.json", std::ios::binary);
    Message error;
    std::optional<pattern::Project> project = pattern::from_json(
        std::string{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()}, error);
    REQUIRE_MESSAGE(project, error.key);
    return std::move(*project);
}

fit::Report drape_and_read(const char* name, const pattern::Project& project, double& seconds) {
    const sim::QualityPreset preset = sim::simulation_settings(project.scene.simulation);
    scene::Scene s = scene::make_scene(project, preset.particle_distance_mm, 3);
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
    std::printf("%s: %zu vertices, read in %.2f s\n", name, x.size(), seconds);
    for (const fit::Finding& f : report.findings) {
        std::printf("  %5.2f %s, %s %s, %.1f\n", f.severity, f.text.key.c_str(), f.place.c_str(),
                    f.side.c_str(), f.amount);
    }
    return report;
}

void check(const Garment& garment) {
    double seconds = 0.0;
    pattern::Document doc(load(garment.name), UuidSource(1));
    const fit::Report report = drape_and_read(garment.name, doc.project(), seconds);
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

    // The alteration offered for it is one step, and with it made the fault is gone (M6 C22). Not
    // so for the collar on this dress: its neckline is free, and lets a stiff collar lean out as a
    // limp one does. collar_test.cpp makes the alteration to a collar whose neck seam is held.
    const std::vector<fit::Alteration> tries =
        fit::alterations(doc.project(), report, UuidSource(2));
    REQUIRE_FALSE(tries.empty());
    const fit::Alteration& change = tries.front();
    REQUIRE(change.findings.front() == 0);
    REQUIRE_FALSE(change.steps.empty());
    std::printf("  altered: kind %d, %.1f, %zu pieces, %zu seams, %zu commands\n",
                static_cast<int>(change.kind), change.amount, change.pieces.size(),
                change.seams.size(), change.steps.size());
    const std::string before = pattern::to_json(doc.project());
    REQUIRE_FALSE(doc.run("pattern.steps", fit::steps_json(change)));
    if (change.kind != fit::AlterationKind::interface) {
        const fit::Report after = drape_and_read("  then", doc.project(), seconds);
        CHECK(std::ranges::none_of(after.findings, [&](const fit::Finding& f) {
            return f.kind == first.kind && f.place == first.place &&
                   f.severity > 0.4 * first.severity;
        }));
    }
    REQUIRE(doc.undo());
    CHECK(pattern::to_json(doc.project()) == before);
}

// What the fit tutor is asked about a garment, in English and Irish, for tests/golden/tutor/.
void write_questions(const char* name) {
    double seconds = 0.0;
    const pattern::Project project = load(name);
    const fit::Report report = drape_and_read(name, project, seconds);
    const std::vector<fit::Alteration> changes = fit::alterations(project, report, UuidSource(2));
    std::vector<tutor::BodyLength> body;
    for (const fit::BodyTape& tape : body_tapes()) {
        body.push_back({tape.name, tape.length_mm});
    }
    i18n::Translator tr;
    for (const auto& [language, code] :
         {std::pair{i18n::Language::en, "en"}, std::pair{i18n::Language::ga, "ga"}}) {
        tr.set_language(language);
        std::ofstream out(std::string(FUAIL_TUTOR_DIR) + "/" + name + "." + code + ".json",
                          std::ios::binary);
        out << tutor::question(project, report, changes, body, tr, {}) << '\n';
        CHECK(out.good());
    }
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

TEST_CASE("write the tutor's questions" * doctest::skip()) {
    for (const char* name : {"waist_small", "hip_tight", "bust_tight", "sleeve_tight", "back_long",
                             "hem_off_level", "side_seam_swings", "off_grain", "collar_plain"}) {
        SUBCASE(name) {
            write_questions(name);
        }
    }
}
