// Draping in the app (PRD §2; FR-SIM-06, FR-SIM-07, FR-SIM-08, FR-SIM-11; ADR 0005): the garment
// built from the project, the body it drapes on, the solver that runs it frame by frame (play,
// pause, reset), picking a point of the cloth, and grabbing it. Pins and frozen pieces are project
// data, edited through the editor's commands. Every edit reaches a running drape (FR-SIM-07).
// Grabbing is not project data and is not undoable (ADR 0005). No ImGui or Dawn here, so tests/app
// can drive it headless.
//
// The solver steps on a worker thread, one frame at a time, so the window stays responsive while
// a frame takes longer than the window's. Only that thread touches the solver while a frame is in
// flight; the window shows the last frame completed, and an edit or a grab made meanwhile is
// applied to the solver between frames.
#pragma once

#include "camera.hpp"

#include <fuail/core/mesh.hpp>
#include <fuail/core/message.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/sim.hpp>

#include <array>
#include <cstdint>
#include <functional>
#include <future>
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

// Makes the solver for a project and builds it from the project's model. A drape keeps it from
// play() to reset(), to make a new solver when an edit remeshes the garment.
using SolverFactory = std::function<ActiveSolver(const pattern::Project&, const sim::Model&)>;

// A point of the cloth under a ray.
struct ClothHit {
    sim::BaryPoint at{};
    Vec3d world{};               // m
    double distance = 0.0;       // along the ray, m
    pattern::ClothPoint point{}; // the same point in its pattern piece, mm (D8)
};

// How a piece is held while draping (FR-SIM-06): not project data, not undoable, never saved.
struct PieceHold {
    bool strengthened = false;
    std::optional<double> solid{}; // the strength, sim::min_solidify_strength and up; or not solid

    friend bool operator==(const PieceHold&, const PieceHold&) = default;
};

// One of a kind, so its members stay in the order they are read, not the tightest one.
// NOLINTNEXTLINE(clang-analyzer-optin.performance.Padding)
class Drape {
public:
    static constexpr float frame_s = 1.0F / 30.0F;

    Drape() = default;
    Drape(const Drape&) = delete;
    Drape& operator=(const Drape&) = delete;
    Drape(Drape&&) = delete;
    Drape& operator=(Drape&&) = delete;
    ~Drape(); // waits for a frame in flight

    // Follows the project. While stopped, a change rebuilds the garment where it starts. While
    // draping, a change reaches the running solver (FR-SIM-07): one that keeps the mesh (fabric,
    // seam properties, pins, tacks, elastics, frozen pieces, step settings) as parameter and
    // constraint updates; one that remeshes (a dart's width, an outline, the particle distance) as
    // a new solver that carries on from the garment's state, transferred through pattern
    // coordinates (sim::transfer_positions). A piece whose placement changed starts again at its
    // new place; a changed body moves under the garment. While a frame is in flight, the change
    // waits for it.
    void sync(const pattern::Project& project, const Files& files);

    // Starts draping from the start, on the solver `make` gives, the garment first pulled out of
    // the body (sim::pull_out_of_body, FR-SIM-05), or carries on after a pause. False, with error()
    // set, when there is nothing to drape or the body cannot be used.
    bool play(const SolverFactory& make);
    void pause();
    // Back to where the garment starts, with the project as it is now.
    void reset();
    // Once per window frame: when the frame in flight has finished, it is shown and pending edits
    // are applied; then, while playing, the next frame of frame_s starts on the worker thread.
    void advance();
    // Carries the drape on, from where the garment is, on the solver play()'s factory gives now:
    // for one that started on the CPU while the graphics card was being prepared. Waits for a frame
    // in flight, as an edit does, and for show_drape() while another moment is shown.
    void renew_solver();
    // Waits for the frame in flight, if any, and shows it.
    void wait();

    [[nodiscard]] DrapeState state() const { return state_; }
    [[nodiscard]] const std::optional<Message>& error() const { return error_; }
    [[nodiscard]] const char* solver_name_key() const { return solver_name_key_; }
    [[nodiscard]] const std::optional<Message>& solver_note() const { return solver_note_; }
    // As of the last frame shown.
    [[nodiscard]] const std::optional<sim::SolverStats>& stats() const { return stats_; }
    [[nodiscard]] const sim::QualityPreset& preset() const { return preset_; }

    // Shows the garment and the body at another moment, such as a frame of a walk, in place of the
    // drape, which pauses; everything read from here is of that moment. As many positions of each
    // as there are now. show_drape() goes back, as does any edit, play(), reset() or a grab.
    void show(std::vector<sim::Vec3f> garment, std::vector<sim::Vec3f> body);
    void show_drape();
    [[nodiscard]] bool elsewhere() const { return drape_.has_value(); }

    // The garment as drawn: world positions (m) and triangles. revision() changes whenever the
    // triangles do, moment() whenever anything has moved.
    [[nodiscard]] const std::vector<sim::Vec3f>& positions() const { return positions_; }
    [[nodiscard]] const std::vector<std::array<std::uint32_t, 3>>& triangles() const {
        return model_.mesh.triangles;
    }
    [[nodiscard]] std::uint32_t revision() const { return revision_; }
    [[nodiscard]] std::uint32_t moment() const { return moment_; }
    // The garment's model as built (mesh in pattern and world space, element parameters,
    // constraints), and what it collides with; the overlays read them (FR-VIS-03).
    [[nodiscard]] const sim::Model& model() const { return model_; }
    // The project the model was built from, and its mesh; nullptr without one. For the exports.
    [[nodiscard]] const pattern::Project& built_from() const { return built_; }
    [[nodiscard]] const mesh::ProjectMesh* garment_mesh() const {
        return meshed_.mesh ? &*meshed_.mesh : nullptr;
    }
    // The pattern pieces the garment's mesh was made from, in the mesh's order.
    [[nodiscard]] const std::vector<pattern::Piece>& meshed_pieces() const {
        return meshed_.pieces;
    }
    [[nodiscard]] const std::optional<sim::ColliderSet>& colliders() const { return colliders_; }
    // The body (world, m), and a counter that changes with it.
    [[nodiscard]] const sim::BodyMesh& body() const { return body_; }
    [[nodiscard]] std::uint32_t body_revision() const { return body_revision_; }

    // The nearest point of the cloth along the ray, if any.
    [[nodiscard]] std::optional<ClothHit> pick(const Ray& ray) const;
    // Where a point of the cloth is now, world, m.
    [[nodiscard]] Vec3d point(const sim::BaryPoint& at) const;
    // The cloth points held by pins and tacks to the body, where they are now.
    [[nodiscard]] std::vector<Vec3d> pin_points() const;

    // Grabbing (FR-SIM-06): while the drape runs, the grabbed point is pulled to the target. A
    // remesh lets go.
    bool grab(const ClothHit& hit);
    void move_grab(Vec3d target);
    void release_grab();
    [[nodiscard]] bool grabbing() const { return grab_.has_value(); }
    [[nodiscard]] std::optional<sim::BaryPoint> grabbed() const;
    [[nodiscard]] std::optional<Vec3d> grab_target() const;

    // Strengthen and Solidify (FR-SIM-06). A strengthened piece stays so until it is let go,
    // through a reset too. A solidified piece takes the shape it has when the solver next takes up
    // edits, and holds it until it is let go, placed anew or reset; there is no shape to hold while
    // stopped, so `solid` is ignored then.
    void hold(const Uuid& piece, const PieceHold& hold);
    [[nodiscard]] PieceHold held(const Uuid& piece) const;

private:
    struct Grab {
        sim::BaryPoint at{};
        Vec3d target{};
    };

    // What the garment's mesh depends on, and the mesh: an edit that changes none of it, such as
    // a brush stroke, keeps the mesh (NFR-PERF-05).
    struct Meshed {
        std::vector<pattern::Piece> pieces{};
        std::vector<pattern::Seam> seams{};
        double particle_distance_mm = 0.0;
        std::optional<mesh::ProjectMesh> mesh{};
    };

    // The garment and the body of the drape while another moment is shown.
    struct Aside {
        std::vector<sim::Vec3f> garment{};
        std::vector<sim::Vec3f> body{};
    };

    void rebuild(const pattern::Project& project);
    // The project's garment at preset_'s particle distance.
    [[nodiscard]] std::optional<sim::Model> build(const pattern::Project& project, Message& error);
    [[nodiscard]] bool in_flight() const { return frame_.valid(); }
    void collect();
    void solver_failed();
    // With no frame in flight: brings the solver up to date with the body, the project and the
    // grab.
    void apply_edits();
    void apply_project(const pattern::Project& project);
    void use_solver(ActiveSolver active);
    void replace_solver();
    void take_stats();
    void apply_constraints();
    void apply_holds();

    std::optional<pattern::Project> seen_{}; // as of the last sync
    pattern::Project built_{};               // what the solver has taken up
    sim::QualityPreset preset_{};
    Meshed meshed_{};
    sim::Model model_{};
    std::vector<sim::Vec3f> positions_{};
    std::uint32_t revision_ = 0;
    std::uint32_t moment_ = 0;
    std::optional<Aside> drape_{};

    std::optional<pattern::Body> body_source_{};
    std::vector<std::uint8_t> body_file_{}; // the mesh entry it was read from
    sim::BodyMesh body_{};
    std::optional<Message> body_error_{};
    std::optional<sim::ColliderSet> colliders_{};
    std::uint32_t body_revision_ = 0;

    SolverFactory make_{};
    std::unique_ptr<sim::ISolver> solver_{};
    std::future<void> frame_{};         // the frame the worker thread is stepping
    std::vector<sim::Vec3f> stepped_{}; // its positions, written by the worker
    std::optional<sim::SolverStats> stats_{};
    double carried_s_ = 0.0;         // cloth time of the solvers a remesh replaced
    bool project_dirty_ = false;     // the project changed while draping
    bool colliders_dirty_ = false;   // the body changed while draping
    bool solver_dirty_ = false;      // renew_solver() was called while draping
    bool constraints_dirty_ = false; // a grab changed while a frame was in flight
    const char* solver_name_key_ = nullptr;
    std::optional<Message> solver_note_{};
    DrapeState state_ = DrapeState::stopped;
    std::optional<Message> error_{};
    std::optional<Grab> grab_{};
    std::map<Uuid, PieceHold> holds_{};
    std::map<Uuid, sim::PieceShape> shapes_{}; // of the solidified pieces, on the current mesh
    sim::ElementParams given_{};               // the parameters the solver has: the model's, held
    bool holds_dirty_ = false;                 // a hold changed while a frame was in flight
};

} // namespace fuail::app::editor
