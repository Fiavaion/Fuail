#include "runway_scene.hpp"

#include "scene_support.hpp"

#include <fuail/core/message.hpp>
#include <fuail/core/paths.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/runway.hpp>
#include <fuail/core/sim.hpp>
#include <fuail/core/uuid.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace scene {

using namespace fuail;

namespace {

constexpr double longer_mm = 480.0;     // than the T-shirt: to the knee
constexpr double flare_mm = 130.0;      // of the hem, at each side seam
constexpr double deep_m = 0.002;        // M6 C9
constexpr std::size_t most_frames = 10; // that a vertex may stay that deep, or cloth crossed
constexpr double strain_limit = 0.60;   // of the sample's jersey
constexpr double still_m_s = 0.05;      // draped: no vertex faster, for 10 frames running
constexpr int most_drape_frames = 600;

pattern::Project dress() {
    pattern::Project project = scene::load_sample("t_shirt");
    for (std::size_t k = 0; k < 2; ++k) { // front and back
        pattern::Piece& piece = project.pieces[k];
        double hem = std::numeric_limits<double>::max();
        double middle = 0.0;
        for (const pattern::Node& n : piece.outline) {
            hem = std::min(hem, n.position.y);
            middle += n.position.x / static_cast<double>(piece.outline.size());
        }
        for (pattern::Node& n : piece.outline) {
            if (n.position.y < hem + 1.0) {
                n.position.y -= longer_mm;
                n.position.x += n.position.x < middle ? -flare_mm : flare_mm;
            }
        }
        for (pattern::Placement& p : project.scene.placements) {
            if (p.piece == piece.id) {
                p.position_mm.y -= 0.5 * longer_mm;
            }
        }
    }
    return project;
}

// Whether a point inside the body could be outside it: just beyond the nearest skin there is room.
// There is none where the body is folded on itself, as an arm hanging against the chest is at the
// armpit: the skins overlap there, and cloth held between them is inside whichever way it goes.
bool has_room(const sim::BodyDistance& body, sim::Vec3d p, double depth) {
    constexpr double beyond = 0.001; // m
    const sim::Vec3d skin = body.closest_point(p);
    const double k = beyond / depth;
    return body.signed_distance({skin.x + k * (skin.x - p.x), skin.y + k * (skin.y - p.y),
                                 skin.z + k * (skin.z - p.z)}) > 0.5 * beyond;
}

} // namespace

void walk_in(const std::string& character, std::unique_ptr<sim::ISolver> solver,
             std::optional<double> seconds) {
    pattern::Project project = dress();
    project.scene.simulation.quality = pattern::Quality::draft;
    UuidSource ids(5);
    for (const auto& [clip, length_s] :
         {std::pair{"walk_" + character, 3.5}, std::pair{"turn_" + character, 9.0},
          std::pair{std::string("stand_hands_on_hips"), 2.0},
          std::pair{"walk_" + character, 3.5}}) {
        pattern::MotionStep step;
        step.id = ids.next();
        step.clip = clip;
        step.seconds = length_s;
        project.motion.steps.push_back(step);
    }
    Message error;
    const std::optional<motion::Stage> stage = motion::project_stage(project, {}, error);
    REQUIRE_MESSAGE(stage, error.key);
    REQUIRE(static_cast<double>(stage->frames() - stage->lead()) * stage->frame_time() >= 10.0);

    const sim::QualityPreset draft = sim::quality_preset(pattern::Quality::draft);
    scene::Scene s = scene::make_scene(project, draft.particle_distance_mm);
    s.solver = std::move(solver);
    s.solver->build(s.sim.mesh, s.sim.params, s.sim.constraints);
    s.solver->setColliders(scene::default_body());
    int calm = 0;
    for (int f = 0; f < most_drape_frames && calm < 10; ++f) {
        s.solver->step(1.0F / 30.0F, draft.step);
        calm = s.solver->stats().max_speed_m_s < still_m_s ? calm + 1 : 0;
    }
    CHECK(calm == 10);
    // The samples close to 1 mm; the longer dress hangs twice their weight on its shoulder seams.
    CHECK(scene::max_pair_gap(s) < 2e-3);

    const std::filesystem::path file =
        std::filesystem::temp_directory_path() / ("fuail-runway-" + character + ".fucache");
    std::unique_ptr<motion::FrameCache> cache = motion::FrameCache::create(
        path_text(file), motion::cache_info(*stage, *s.solver, s.sim, project, {}), error);
    REQUIRE_MESSAGE(cache, error.key);
    motion::Run run(*stage, *s.solver, s.sim, draft.step, *cache);
    REQUIRE(run.begin(error));

    std::vector<std::size_t> inside(s.sim.mesh.positions.size(), 0); // frames running, per vertex
    std::vector<std::size_t> held(inside.size(), 0); // the same, between two folds of the body
    std::size_t longest = 0;
    std::size_t longest_held = 0;
    std::size_t crossed = 0;
    std::size_t longest_crossed = 0;
    double deepest = 0.0;
    double lead_stretch = 0.0;
    double stretch = 0.0;
    int substeps = 0;
    const std::size_t end =
        seconds ? stage->lead() + static_cast<std::size_t>(*seconds / stage->frame_time())
                : stage->frames();
    while (!run.done() && cache->recorded() < end) {
        const std::size_t f = cache->recorded();
        REQUIRE_MESSAGE(run.step(error), error.key);
        substeps += s.solver->stats().substeps;

        const std::vector<sim::Vec3f> x = s.positions();
        const sim::BodyDistance body(stage->body(f));
        for (std::size_t v = 0; v < x.size(); ++v) {
            const sim::Vec3d p{x[v].x, x[v].y, x[v].z};
            const double h = body.signed_distance(p);
            deepest = std::min(deepest, h);
            const bool deep = h < -deep_m;
            const bool pinched = deep && !has_room(body, p, -h);
            held[v] = pinched ? held[v] + 1 : 0;
            longest_held = std::max(longest_held, held[v]);
            inside[v] = deep && !pinched ? inside[v] + 1 : 0;
            longest = std::max(longest, inside[v]);
        }
        crossed = scene::crossings(s.sim.mesh, x, s.sim.constraints.sewing) > 0 ? crossed + 1 : 0;
        longest_crossed = std::max(longest_crossed, crossed);
        for (std::size_t k = 0; k < s.project.pieces.size(); ++k) {
            stretch = std::max(stretch, scene::max_principal_stretch(s, k) - 1.0);
        }
        if (f == stage->lead()) {
            lead_stretch = stretch;
        }
    }
    std::printf(
        "runway, %s: %zu vertices, %zu frames, %.1f substeps a frame; deepest %.1f mm, "
        "deeper than 2 mm for %zu frames at most (%zu in the body's own folds), crossed for "
        "%zu; stretch %.0f%% as it "
        "sets off, %.0f%% in all; widest seam %.2f mm\n",
        character.c_str(), inside.size(), cache->recorded(),
        static_cast<double>(substeps) / static_cast<double>(cache->recorded() - 1), deepest * 1e3,
        longest, longest_held, longest_crossed, lead_stretch * 100.0, stretch * 100.0,
        scene::max_pair_gap(s) * 1e3);
    cache.reset();
    std::filesystem::remove(file);
    CHECK(longest <= most_frames);
    CHECK(longest_crossed <= most_frames);
    CHECK(lead_stretch < strain_limit); // C7
}

} // namespace scene
