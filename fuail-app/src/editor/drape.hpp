// Draping in the app (PRD §2; FR-SIM-06, FR-SIM-08, FR-SIM-11; ADR 0005): the garment built from
// the project, the body it drapes on, the solver that runs it frame by frame (play, pause, reset),
// picking a point of the cloth, and grabbing it. Pins and frozen pieces are project data, edited
// through the editor's commands; a running drape takes them up at once. Grabbing is not project
// data and is not undoable (ADR 0005). No ImGui or Dawn here, so tests/app can drive it headless.
#pragma once

#include "camera.hpp"

#include <fuail/core/mesh.hpp>
#include <fuail/core/message.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/sim.hpp>

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace fuail::app::editor {

using Files = std::map<std::string, std::vector<std::uint8_t>>;

enum class DrapeState : std::uint8_t { stopped, playing, paused };

// The solver a drape runs on, and what to tell the user about it (FR-SIM-11).
struct ActiveSolver {
    std::unique_ptr<sim::ISolver> solver{};
    const char* name_key = "app.drape.solver_cpu"; // string-table key: what it runs on
    std::optional<Message> note{};                 // why it is not the one asked for
};

// Makes the solver for a project and builds it from the project's model.
using SolverFactory = std::function<ActiveSolver(const pattern::Project&, const sim::Model&)>;

// A point of the cloth under a ray.
struct ClothHit {
    sim::BaryPoint at{};
    Vec3d world{};               // m
    double distance = 0.0;       // along the ray, m
    pattern::ClothPoint point{}; // the same point in its pattern piece, mm (D8)
};

class Drape {
public:
    static constexpr float frame_s = 1.0F / 30.0F;

    // Follows the project. While stopped, a change rebuilds the garment where it starts. While
    // draping, a change to pins, tacks or frozen pieces takes effect at once; any other change
    // makes the drape stale() until reset().
    void sync(const pattern::Project& project, const Files& files);

    // Starts draping from the start, on the solver `make` gives, or carries on after a pause.
    // False, with error() set, when there is nothing to drape or the body cannot be used.
    bool play(const SolverFactory& make);
    void pause();
    // Back to where the garment starts, with the project as it is now.
    void reset();
    // One frame of frame_s while playing.
    void advance();

    [[nodiscard]] DrapeState state() const { return state_; }
    [[nodiscard]] bool stale() const { return stale_; }
    [[nodiscard]] const std::optional<Message>& error() const { return error_; }
    [[nodiscard]] const char* solver_name_key() const { return solver_name_key_; }
    [[nodiscard]] const std::optional<Message>& solver_note() const { return solver_note_; }
    [[nodiscard]] std::optional<sim::SolverStats> stats() const;
    [[nodiscard]] const sim::QualityPreset& preset() const { return preset_; }

    // The garment as drawn: world positions (m) and triangles. revision() changes whenever the
    // triangles do.
    [[nodiscard]] const std::vector<sim::Vec3f>& positions() const { return positions_; }
    [[nodiscard]] const std::vector<std::array<std::uint32_t, 3>>& triangles() const {
        return model_.mesh.triangles;
    }
    [[nodiscard]] std::uint32_t revision() const { return revision_; }
    // The body (world, m), and a counter that changes with it.
    [[nodiscard]] const sim::BodyMesh& body() const { return body_; }
    [[nodiscard]] std::uint32_t body_revision() const { return body_revision_; }

    // The nearest point of the cloth along the ray, if any.
    [[nodiscard]] std::optional<ClothHit> pick(const Ray& ray) const;
    // Where a point of the cloth is now, world, m.
    [[nodiscard]] Vec3d point(const sim::BaryPoint& at) const;
    // The cloth points held by pins and tacks to the body, where they are now.
    [[nodiscard]] std::vector<Vec3d> pin_points() const;

    // Grabbing (FR-SIM-06): while the drape runs, the grabbed point is pulled to the target.
    bool grab(const ClothHit& hit);
    void move_grab(Vec3d target);
    void release_grab();
    [[nodiscard]] bool grabbing() const { return grab_.has_value(); }
    [[nodiscard]] std::optional<sim::BaryPoint> grabbed() const;
    [[nodiscard]] std::optional<Vec3d> grab_target() const;

private:
    struct Grab {
        sim::BaryPoint at{};
        Vec3d target{};
    };

    void rebuild(const pattern::Project& project);
    void apply_constraints();

    std::optional<pattern::Project> seen_{}; // as of the last sync
    pattern::Project built_{};               // what the garment was built from
    sim::QualityPreset preset_{};
    std::optional<mesh::ProjectMesh> mesh_{};
    sim::Model model_{};
    std::vector<sim::Vec3f> positions_{};
    std::uint32_t revision_ = 0;

    std::optional<pattern::Body> body_source_{};
    std::vector<std::uint8_t> body_file_{}; // the mesh entry it was read from
    sim::BodyMesh body_{};
    std::optional<Message> body_error_{};
    std::optional<sim::ColliderSet> colliders_{};
    std::uint32_t body_revision_ = 0;

    std::unique_ptr<sim::ISolver> solver_{};
    const char* solver_name_key_ = nullptr;
    std::optional<Message> solver_note_{};
    DrapeState state_ = DrapeState::stopped;
    bool stale_ = false;
    std::optional<Message> error_{};
    std::optional<Grab> grab_{};
};

} // namespace fuail::app::editor
