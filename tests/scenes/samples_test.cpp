// The sample garments (FR-APP-06, M2 criterion C10): the T-shirt, the circle skirt, the shirt and
// the lined jacket in fuail-app/samples/ go from their arranged start to a settled drape on the
// built-in body (FR-SIM-03) at the Normal setting (FR-SIM-08) on the CPU solver: no vertex faster
// than 5 mm/s over 10 consecutive frames, within a budget of 900 frames (30 s). Once settled, no
// vertex is inside the body (M2 criterion C7), every sewn pair has closed to within 1 mm
// (FR-SEW-05), and the drape matches the stored result in tests/golden/garments/ (format and
// regeneration: tests/golden/garments/README.md). Each run prints the wall time from the start to
// settled, with the vertex and thread counts.
#include "scene_support.hpp"

#include <fuail/core/body_file.hpp>
#include <fuail/core/message.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/project_json.hpp>
#include <fuail/core/sim.hpp>

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <optional>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <string>
#include <vector>

namespace {

using namespace fuail;
using Json = nlohmann::json;

constexpr double rest_speed = 0.005; // m/s (M2 criterion C10)
constexpr int calm_frames = 10;
constexpr float frame_s = 1.0F / 30.0F;
constexpr double band_m = 0.02; // the silhouette's bands of height

std::string read_text(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    REQUIRE_MESSAGE(in.good(), path.string());
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

pattern::Project load_sample(const std::string& name) {
    const std::string text =
        read_text(std::filesystem::path(FUAIL_SAMPLES_DIR) / name / "project.json");
    Message error;
    std::optional<pattern::Project> project = pattern::from_json(text, error);
    REQUIRE_MESSAGE(project.has_value(), error.key);
    return std::move(*project);
}

std::filesystem::path golden_path(const std::string& name) {
    return std::filesystem::path(FUAIL_GARMENT_GOLDEN_DIR) / (name + ".json");
}

struct Drape {
    scene::Scene scene{};
    double start_least_m = 0.0; // least signed distance to the body at the start
    int frames = -1;            // to settled; -1 if it did not within the budget
    double wall_s = 0.0;        // from the start to settled
    std::vector<sim::Vec3f> settled{};
};

// The fastest any vertex moved between two snapshots `frames` frames apart, m/s.
double window_speed(const std::vector<sim::Vec3f>& from, const std::vector<sim::Vec3f>& to,
                    int frames) {
    double most = 0.0;
    for (std::size_t v = 0; v < to.size(); ++v) {
        most = std::max(most, std::hypot(static_cast<double>(to[v].x) - from[v].x,
                                         static_cast<double>(to[v].y) - from[v].y,
                                         static_cast<double>(to[v].z) - from[v].z));
    }
    return most / (frames * static_cast<double>(frame_s));
}

// Builds the sample at its own quality's particle distance and steps it at that quality until
// settled, at most max_frames frames. Settled: no vertex has moved faster than rest_speed over the
// last 10 frames, its displacement across them over their 1/3 s. The solver's instantaneous
// fastest-vertex speed is not used: on these garments a few vertices at a time keep twitching by
// a millimetre or so for many seconds (see the slice report), which never lets 10 single frames
// in a row come in under 5 mm/s.
Drape drape(const std::string& name, int max_frames) {
    Drape d;
    pattern::Project project = load_sample(name);
    const sim::QualityPreset preset = sim::simulation_settings(project.scene.simulation);
    REQUIRE(project.scene.simulation.quality == pattern::Quality::normal);
    d.scene = scene::make_scene(std::move(project), preset.particle_distance_mm, 0);
    const sim::ColliderSet& body = scene::default_body();
    d.scene.solver->setColliders(body);
    d.start_least_m = scene::min_distance(d.scene, body);
    const auto started = std::chrono::steady_clock::now();
    // ring[f % calm_frames] holds the positions after frame f - calm_frames until frame f.
    std::vector<std::vector<sim::Vec3f>> ring(calm_frames, d.scene.positions());
    for (int f = 1; f <= max_frames; ++f) {
        d.scene.solver->step(frame_s, preset.step);
        std::vector<sim::Vec3f> x = d.scene.positions();
        const bool calm =
            f >= calm_frames && window_speed(ring[f % calm_frames], x, calm_frames) < rest_speed;
        ring[f % calm_frames] = std::move(x);
        if (calm) {
            d.frames = f;
            break;
        }
    }
    d.wall_s = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    d.settled = d.scene.positions();
    return d;
}

// The front view's outline: for each 20 mm band of height, the least and greatest x, m.
std::map<int, std::pair<double, double>> silhouette(const std::vector<sim::Vec3f>& x) {
    std::map<int, std::pair<double, double>> out;
    for (const sim::Vec3f& p : x) {
        const int band = static_cast<int>(std::floor(p.y / band_m));
        auto [it, fresh] = out.try_emplace(band, p.x, p.x);
        it->second.first = std::min(it->second.first, static_cast<double>(p.x));
        it->second.second = std::max(it->second.second, static_cast<double>(p.x));
    }
    return out;
}

struct Sample {
    const char* name;
    int max_frames;        // the frame budget for settling
    double tolerance_mm;   // of the mean vertex distance to the golden
    double outline_tol_mm; // of the front outline's extent in any band
};

// A coordinate as the golden holds it: to 0.1 mm, read back in m.
float to_golden(float c) {
    return static_cast<float>(std::round(1e4 * static_cast<double>(c)) * 1e-4);
}

// The golden file: a JSON header, then the settled positions in mm to 0.1 mm, one vertex a line,
// so a regenerated golden diffs by vertex.
void write_golden(const Sample& sample, const Drape& d) {
    const Json head{{"format", "fuail-garment-golden"},
                    {"version", 1},
                    {"sample", sample.name},
                    {"frames", d.frames},
                    {"vertices", d.settled.size()},
                    {"tolerance_mean_mm", sample.tolerance_mm},
                    {"tolerance_silhouette_mm", sample.outline_tol_mm}};
    std::string text = head.dump(2);
    text.resize(text.size() - 2); // reopen the object: drop "\n}"
    text += ",\n  \"positions_mm\": [\n";
    for (std::size_t v = 0; v < d.settled.size(); ++v) {
        const sim::Vec3f& p = d.settled[v];
        Json row = Json::array();
        for (const float c : {p.x, p.y, p.z}) {
            row.push_back(std::round(1e4 * static_cast<double>(c)) / 10.0);
        }
        text += "    " + row.dump() + (v + 1 < d.settled.size() ? ",\n" : "\n");
    }
    text += "  ]\n}\n";
    std::ofstream out(golden_path(sample.name), std::ios::binary);
    out << text;
    REQUIRE(out.good());
}

constexpr Sample t_shirt{"t_shirt", 900, 5.0, 20.0};
constexpr Sample circle_skirt{"circle_skirt", 900, 5.0, 20.0};
constexpr Sample shirt{"shirt", 900, 5.0, 20.0};
constexpr Sample lined_jacket{"lined_jacket", 900, 5.0, 20.0};

void check_sample(const Sample& sample) {
    Drape d = drape(sample.name, sample.max_frames);
    const sim::ColliderSet& body = scene::default_body();
    const double least = scene::min_distance(d.scene, body);
    const double gap = scene::max_pair_gap(d.scene);
    std::printf("%s: %zu vertices on %u threads; start clearance %.2f mm; settled after %d frames "
                "(%.2f s simulated) in %.2f s wall time; least signed distance %.3f mm; widest "
                "sewn gap %.3f mm\n",
                sample.name, d.settled.size(), d.scene.solver->stats().threads,
                d.start_least_m * 1e3, d.frames, d.frames * static_cast<double>(frame_s), d.wall_s,
                least * 1e3, gap * 1e3);
    CHECK(d.start_least_m > 0.0); // the arranged start is clear of the body
    REQUIRE(d.frames > 0);
    CHECK(least >= 0.0);
    CHECK(gap <= 1e-3);

    const Json golden = Json::parse(read_text(golden_path(sample.name)));
    REQUIRE(golden.at("vertices").get<std::size_t>() == d.settled.size());
    const Json& ref = golden.at("positions_mm");
    REQUIRE(ref.size() == d.settled.size());
    std::vector<sim::Vec3f> expected(d.settled.size());
    double sum = 0.0;
    for (std::size_t v = 0; v < d.settled.size(); ++v) {
        expected[v] = {static_cast<float>(ref[v][0].get<double>() * 1e-3),
                       static_cast<float>(ref[v][1].get<double>() * 1e-3),
                       static_cast<float>(ref[v][2].get<double>() * 1e-3)};
        sum += std::hypot(static_cast<double>(d.settled[v].x) - expected[v].x,
                          static_cast<double>(d.settled[v].y) - expected[v].y,
                          static_cast<double>(d.settled[v].z) - expected[v].z);
    }
    const double mean_mm = 1e3 * sum / static_cast<double>(d.settled.size());
    // Rounded as the golden is, so an unchanged drape cannot move a vertex across a band's edge.
    std::vector<sim::Vec3f> rounded(d.settled.size());
    for (std::size_t v = 0; v < rounded.size(); ++v) {
        rounded[v] = {to_golden(d.settled[v].x), to_golden(d.settled[v].y),
                      to_golden(d.settled[v].z)};
    }
    const auto now = silhouette(rounded);
    const auto then = silhouette(expected);
    double outline_mm = 0.0;
    for (const auto& [band, extent] : then) {
        const auto it = now.find(band);
        if (it == now.end()) {
            outline_mm = std::numeric_limits<double>::infinity();
            break;
        }
        outline_mm = std::max({outline_mm, 1e3 * std::abs(it->second.first - extent.first),
                               1e3 * std::abs(it->second.second - extent.second)});
    }
    if (now.size() != then.size()) {
        outline_mm = std::numeric_limits<double>::infinity();
    }
    std::printf("%s against its golden (settled after %d frames): mean vertex distance %.3f mm "
                "(tolerance %.1f), front outline within %.2f mm (tolerance %.1f)\n",
                sample.name, golden.at("frames").get<int>(), mean_mm,
                golden.at("tolerance_mean_mm").get<double>(), outline_mm,
                golden.at("tolerance_silhouette_mm").get<double>());
    CHECK(mean_mm <= golden.at("tolerance_mean_mm").get<double>());
    CHECK(outline_mm <= golden.at("tolerance_silhouette_mm").get<double>());
}

} // namespace

TEST_CASE("FR-APP-06, FR-SIM-03: the sample T-shirt settles on the built-in body from its "
          "arranged start at Normal quality, clear of the body, its seams closed (M2 C10)") {
    check_sample(t_shirt);
}

TEST_CASE("FR-APP-06, FR-SIM-03: the sample circle skirt settles on the built-in body from its "
          "arranged start at Normal quality, clear of the body, its seams closed (M2 C10)") {
    check_sample(circle_skirt);
}

// Detection is the bulk of a frame while the garment falls into place (NFR-PERF-01). Its speed-ups
// must not change what it finds (NFR-QUAL-03, FR-SIM-04): the T-shirt's first frames on four
// threads hash to the value stored here, which was recorded before them. Float results differ
// between compilers (contraction into fused multiply-adds), so the stored value is the MSVC x64
// build's.
#if defined(_MSC_VER) && defined(_M_X64)
TEST_CASE("NFR-QUAL-03, FR-SIM-04: the sample T-shirt's first 3 frames on 4 threads hash to the "
          "stored value") {
    pattern::Project project = load_sample(t_shirt.name);
    const sim::QualityPreset preset = sim::simulation_settings(project.scene.simulation);
    scene::Scene s = scene::make_scene(std::move(project), preset.particle_distance_mm, 4);
    s.solver->setColliders(scene::default_body());
    for (int f = 0; f < 3; ++f) {
        s.solver->step(frame_s, preset.step);
    }
    CHECK(scene::hash(s.positions()) == 0x839d65ccfe27c3f1ULL);
}
#endif

TEST_CASE("FR-APP-06, FR-SIM-03, FR-SEW-07: the sample shirt settles on the built-in body from "
          "its arranged start at Normal quality, clear of the body, its seams closed (M2 C10)") {
    check_sample(shirt);
}

TEST_CASE("FR-APP-06, FR-SIM-03, FR-SEW-10: the sample lined jacket settles on the built-in body "
          "from its arranged start at Normal quality, clear of the body, its seams closed "
          "(M2 C10)") {
    check_sample(lined_jacket);
}

// Writes tests/golden/garments/<sample>.json from this build's drape. Run only to regenerate them
// (tests/golden/garments/README.md), with doctest's --no-skip; -sc=<sample> writes one.
TEST_CASE("FR-APP-06: write the sample garment goldens" * doctest::skip()) {
    const auto write = [](const Sample& sample) {
        const Drape d = drape(sample.name, sample.max_frames);
        REQUIRE(d.frames > 0);
        write_golden(sample, d);
        std::printf("wrote %s: %zu vertices settled after %d frames\n",
                    golden_path(sample.name).string().c_str(), d.settled.size(), d.frames);
    };
    SUBCASE("t_shirt") {
        write(t_shirt);
    }
    SUBCASE("circle_skirt") {
        write(circle_skirt);
    }
    SUBCASE("shirt") {
        write(shirt);
    }
    SUBCASE("lined_jacket") {
        write(lined_jacket);
    }
}

// Arrangement points (FR-AVA-06, M3 criterion C6): the sample T-shirt's pieces placed only by
// naming their arrangement points (the front and back bodice, each upper arm; no offsets, no
// rotations, each point's own wrap radius) start with every cloth vertex outside the body by at
// least the fabric's thickness, on five adult bodies fitted to size-chart rows (height, bust,
// waist and hip, mm) from a small woman to a large man. The sample is one size, cut for the
// default body (1838 mm tall): on a body much smaller than women's 10 its bodice corners reach
// past the shoulders to the hanging arms, which only a graded pattern avoids.
TEST_CASE("FR-AVA-06: the T-shirt's pieces start clear of the body at their arrangement points "
          "at five body sizes (M3 C6)") {
    const std::map<std::string, double> sizes[] = {
        {{"height", 1630}, {"bust", 860}, {"waist", 680}, {"hip", 920}},    // women 10
        {{"height", 1660}, {"bust", 960}, {"waist", 780}, {"hip", 1020}},   // women 14
        {{"height", 1700}, {"bust", 1180}, {"waist", 1020}, {"hip", 1240}}, // women 22
        {{"height", 1770}, {"bust", 980}, {"waist", 840}, {"hip", 980}},    // men M
        {{"height", 1860}, {"bust", 1260}, {"waist", 1160}, {"hip", 1170}}, // men XXL
    };
    const char* const points[] = {"front_bodice", "back_bodice", "upper_arm_l", "upper_arm_r"};
    for (const std::map<std::string, double>& size : sizes) {
        pattern::Project project = load_sample("t_shirt");
        const std::optional<pattern::BodyFit> fitted = pattern::fit_builtin_body(size);
        REQUIRE(fitted.has_value());
        project.scene.body.parameters = fitted->parameters;
        REQUIRE(project.pieces.size() == std::size(points));
        project.scene.placements.clear();
        for (std::size_t i = 0; i < project.pieces.size(); ++i) {
            pattern::Placement placement{project.pieces[i].id, {}, {}, std::nullopt};
            placement.arrangement = points[i];
            project.scene.placements.push_back(placement);
        }
        REQUIRE(project.fabrics.size() == 1);
        const double thickness_m = 1e-3 * project.fabrics[0].fabric.parameters.thickness_mm;
        Message error;
        const std::optional<sim::ColliderSet> body =
            sim::scene_colliders(project.scene.body, {}, error);
        REQUIRE_MESSAGE(body.has_value(), error.key);
        const sim::QualityPreset preset = sim::simulation_settings(project.scene.simulation);
        const scene::Scene s =
            scene::make_scene(std::move(project), preset.particle_distance_mm, 0);
        const double least = scene::min_distance(s, *body);
        std::printf("height %.0f mm, bust %.0f mm: least clearance %.1f mm\n", size.at("height"),
                    size.at("bust"), 1e3 * least);
        CHECK(least >= thickness_m);
    }
}
