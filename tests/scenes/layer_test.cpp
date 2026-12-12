// The layer test (PRD §7 M3, criterion C9; FR-SIM-04, FR-SEW-10, ADR 0008), headless on the CPU
// solver (D22): the sample shirt (layer 0) under the sample lined jacket (lining layer 1, shell
// layer 2), built together into one model on the built-in body, whose arms move.
//
// Timeline, in frames of 1/30 s:
// - 0 to 5 s: both garments drape from their arranged starts on the still body (A pose);
// - then the criterion's 10 s: from 0 to 3 s both arms rise 40 degrees at the shoulders
//   (abduction, about the body's front-to-back axis), from 3 to 6 s they come back down, and
//   from 6 to 10 s the body holds still in the A pose. The angle follows a half cosine each way,
//   so the arms start and stop without a jump in speed.
// The body is kinematic (ADR 0008): each frame the built-in body is posed by skinning and handed
// to the solver, which carries it from where it was over the frame.
//
// At the end: no cloth vertex inside the body (exact signed distance below zero) and no cloth edge
// crossing a cloth triangle, within or between the garments (scene::crossings, as C8, with the two
// vertices of a sewing pair as one: the triangles on either side of a seam meet there).
//
// Draft quality (20 mm, 3 substeps of 8 iterations): at Normal the two garments make about 25,000
// vertices, some 5 s of CPU time a frame on the development laptop, over an hour for the 15 s.
// The wall time is printed.
#include "scene_support.hpp"

#include <fuail/core/avatar.hpp>
#include <fuail/core/message.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/project_json.hpp>
#include <fuail/core/sim.hpp>

#include <doctest/doctest.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <numbers>
#include <optional>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace fuail;

constexpr float frame_s = 1.0F / 30.0F;
constexpr int drape_frames = 150; // 5 s
constexpr int raise_frames = 90;  // 3 s
constexpr int lower_frames = 90;  // 3 s
constexpr int hold_frames = 120;  // 4 s
constexpr double raise_deg = 40.0;

pattern::Project load_sample(const std::string& name) {
    const std::filesystem::path path =
        std::filesystem::path(FUAIL_SAMPLES_DIR) / name / "project.json";
    std::ifstream in(path, std::ios::binary);
    REQUIRE_MESSAGE(in.good(), path.string());
    const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    Message error;
    std::optional<pattern::Project> project = pattern::from_json(text, error);
    REQUIRE_MESSAGE(project.has_value(), error.key);
    return std::move(*project);
}

// Both garments in one project: `outer`'s pieces, seams, fabrics, assignments and placements
// added to `inner`'s. Their identities are distinct (each sample derives its own).
pattern::Project dressed(pattern::Project inner, pattern::Project outer) {
    REQUIRE(inner.scene.body == outer.scene.body);
    const auto append = [](auto& to, auto& from) {
        to.insert(to.end(), std::make_move_iterator(from.begin()),
                  std::make_move_iterator(from.end()));
    };
    append(inner.pieces, outer.pieces);
    append(inner.seams, outer.seams);
    append(inner.fabrics, outer.fabrics);
    append(inner.pins, outer.pins);
    append(inner.tacks, outer.tacks);
    append(inner.elastics, outer.elastics);
    append(inner.scene.placements, outer.scene.placements);
    inner.assignments.merge(outer.assignments);
    REQUIRE(outer.assignments.empty());
    return inner;
}

avatar::Mat3 multiply(const avatar::Mat3& a, const avatar::Mat3& b) {
    avatar::Mat3 out;
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) {
            float sum = 0.0F;
            for (int k = 0; k < 3; ++k) {
                sum += a.m[static_cast<std::size_t>(3 * r + k)] *
                       b.m[static_cast<std::size_t>(3 * k + c)];
            }
            out.m[static_cast<std::size_t>(3 * r + c)] = sum;
        }
    }
    return out;
}

avatar::Mat3 transpose(const avatar::Mat3& a) {
    avatar::Mat3 out;
    for (std::size_t r = 0; r < 3; ++r) {
        for (std::size_t c = 0; c < 3; ++c) {
            out.m[3 * r + c] = a.m[3 * c + r];
        }
    }
    return out;
}

// The built-in body at its default shape, posed with both upper arms raised by an angle.
class Arms {
public:
    Arms() {
        std::string error;
        std::optional<avatar::BodyModel> model = avatar::BodyModel::builtin(error);
        REQUIRE_MESSAGE(model.has_value(), error);
        model_ = std::move(*model);
        std::optional<avatar::Shape> shape = model_.shape(model_.default_values());
        REQUIRE(shape.has_value());
        shape_ = std::move(*shape);
        std::optional<std::vector<avatar::Mat3>> frames = model_.rest_frames(shape_);
        REQUIRE(frames.has_value());
        frames_ = std::move(*frames);
        for (const char* name : {"upperarm01.L", "upperarm01.R"}) {
            const std::optional<std::size_t> joint = model_.find_joint(name);
            REQUIRE_MESSAGE(joint.has_value(), name);
            joints_.push_back(*joint);
        }
    }

    // The body with the left arm turned `degrees` about +Z and the right one about -Z, each at
    // its shoulder joint: both rise away from the sides.
    [[nodiscard]] sim::BodyMesh at(double degrees) const {
        std::vector<avatar::Mat3> rotations(model_.joints().size());
        const auto radians = static_cast<float>(degrees * std::numbers::pi / 180.0);
        for (std::size_t side = 0; side < joints_.size(); ++side) {
            const std::size_t j = joints_[side];
            const avatar::Mat3 world =
                avatar::axis_angle({0.0F, 0.0F, side == 0 ? 1.0F : -1.0F}, radians);
            // pose() takes each rotation in its bone's rest frame F: F^T R F.
            rotations[j] = multiply(transpose(frames_[j]), multiply(world, frames_[j]));
        }
        const std::optional<avatar::Posed> posed = model_.pose(shape_, rotations);
        REQUIRE(posed.has_value());
        sim::BodyMesh mesh;
        mesh.positions.reserve(posed->vertices.size());
        for (const avatar::Vec3& v : posed->vertices) {
            mesh.positions.push_back({v.x, v.y, v.z});
        }
        mesh.triangles.assign(model_.triangles().begin(), model_.triangles().end());
        return mesh;
    }

    // The height of the left elbow's joint, m, to show that the arm moved.
    [[nodiscard]] float elbow_height(double degrees) const {
        std::vector<avatar::Mat3> rotations(model_.joints().size());
        const auto radians = static_cast<float>(degrees * std::numbers::pi / 180.0);
        const std::size_t j = joints_[0];
        rotations[j] =
            multiply(transpose(frames_[j]),
                     multiply(avatar::axis_angle({0.0F, 0.0F, 1.0F}, radians), frames_[j]));
        const std::optional<avatar::Posed> posed = model_.pose(shape_, rotations);
        REQUIRE(posed.has_value());
        const std::optional<std::size_t> elbow = model_.find_joint("lowerarm01.L");
        REQUIRE(elbow.has_value());
        return posed->heads[*elbow].y;
    }

private:
    avatar::BodyModel model_;
    avatar::Shape shape_;
    std::vector<avatar::Mat3> frames_;
    std::vector<std::size_t> joints_;
};

// The arms' angle at frame f of the criterion's 10 s, degrees.
double arm_angle(int f) {
    const auto ease = [](double t) { return 0.5 * (1.0 - std::cos(std::numbers::pi * t)); };
    if (f <= raise_frames) {
        return raise_deg * ease(static_cast<double>(f) / raise_frames);
    }
    if (f <= raise_frames + lower_frames) {
        return raise_deg * ease(1.0 - static_cast<double>(f - raise_frames) / lower_frames);
    }
    return 0.0;
}

// Cloth vertices with a negative signed distance to the body.
std::size_t inside(const std::vector<sim::Vec3f>& x, const sim::BodyDistance& body) {
    std::size_t count = 0;
    for (const sim::Vec3f& p : x) {
        count += body.signed_distance({p.x, p.y, p.z}) < 0.0 ? 1 : 0;
    }
    return count;
}

} // namespace

TEST_CASE("FR-SIM-04, FR-SEW-10: the shirt under the lined jacket stays out of the body and "
          "uncrossed while the arms rise 40 degrees and come down again (M3 C9)") {
    pattern::Project project = dressed(load_sample("shirt"), load_sample("lined_jacket"));
    const sim::QualityPreset preset = sim::quality_preset(pattern::Quality::draft);
    scene::Scene s = scene::make_scene(std::move(project), preset.particle_distance_mm, 0);
    const Arms arms;
    std::printf("layer test: %zu vertices (shirt and jacket) on %u threads at Draft; the left "
                "elbow rises from %.0f mm to %.0f mm\n",
                s.sim.mesh.positions.size(), s.solver->stats().threads,
                1e3 * arms.elbow_height(0.0), 1e3 * arms.elbow_height(raise_deg));
    REQUIRE(scene::crossings(s.sim.mesh, s.positions(), s.sim.constraints.sewing) == 0U);

    const auto started = std::chrono::steady_clock::now();
    const auto report = [&](const char* when, const sim::BodyMesh& body) {
        const auto x = s.positions();
        const sim::BodyDistance distance(body);
        std::printf(
            "%s (%.0f s wall): %zu vertices inside the body, %zu crossings\n", when,
            std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count(),
            inside(x, distance), scene::crossings(s.sim.mesh, x, s.sim.constraints.sewing));
    };
    const sim::ColliderSet& rest = scene::default_body();
    s.solver->setColliders(rest);
    for (int f = 0; f < drape_frames; ++f) {
        s.solver->step(frame_s, preset.step);
    }
    report("draped, 5 s", *rest.body);

    sim::BodyMesh body;
    for (int f = 1; f <= raise_frames + lower_frames + hold_frames; ++f) {
        body = arms.at(arm_angle(f));
        sim::ColliderSet colliders;
        colliders.body = std::make_shared<const sim::BodyMesh>(body);
        s.solver->setColliders(colliders);
        s.solver->step(frame_s, preset.step);
        if (f == raise_frames) {
            report("arms raised 40 degrees, 3 s", body);
        } else if (f == raise_frames + lower_frames) {
            report("arms lowered, 6 s", body);
        }
    }
    const auto x = s.positions();
    const sim::BodyDistance distance(body);
    const std::size_t in = inside(x, distance);
    const std::size_t crossed = scene::crossings(s.sim.mesh, x, s.sim.constraints.sewing);
    const double wall =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    std::printf("layer test end, 10 s: %zu vertices inside the body, %zu crossings; %.0f s wall "
                "time for 15 s simulated\n",
                in, crossed, wall);
    CHECK(in == 0U);
    CHECK(crossed == 0U);
}
