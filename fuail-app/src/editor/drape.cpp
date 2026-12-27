#include "drape.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <exception>
#include <utility>

namespace fuail::app::editor {

namespace {

// The bytes a body is read from: the container entry of a mesh body.
std::vector<std::uint8_t> body_bytes(const pattern::Body& body, const Files& files) {
    if (body.source != pattern::BodySource::mesh) {
        return {};
    }
    const auto found = files.find(body.file);
    return found == files.end() ? std::vector<std::uint8_t>{} : found->second;
}

// The placement of a piece, less its layer (a layer is not a place).
std::optional<pattern::Placement> place_of(const pattern::Project& project, const Uuid& piece) {
    for (pattern::Placement p : project.scene.placements) {
        if (p.piece == piece) {
            p.layer = 0;
            return p;
        }
    }
    return std::nullopt;
}

// World start positions of `model`'s vertices.
sim::Vec3f start_of(const sim::Model& model, std::size_t v) {
    const sim::Vec3d o = model.mesh.origin;
    const sim::Vec3f& p = model.mesh.positions[v];
    return {static_cast<float>(o.x + p.x), static_cast<float>(o.y + p.y),
            static_cast<float>(o.z + p.z)};
}

} // namespace

Drape::~Drape() {
    if (in_flight()) {
        frame_.wait();
    }
}

void Drape::sync(const pattern::Project& project, const Files& files) {
    if (seen_ && *seen_ == project) {
        return;
    }
    show_drape();
    seen_ = project;
    const pattern::Body& body = project.scene.body;
    if (std::vector<std::uint8_t> bytes = body_bytes(body, files);
        !body_source_ || *body_source_ != body || bytes != body_file_) {
        body_source_ = body;
        body_file_ = std::move(bytes);
        Message error;
        if (std::optional<sim::BodyMesh> mesh = sim::scene_body_mesh(body, files, error)) {
            body_ = std::move(*mesh);
            body_error_.reset();
        } else {
            body_ = {};
            body_error_ = error;
        }
        ++body_revision_;
        ++moment_;
        if (solver_) {
            colliders_dirty_ = true;
        } else {
            colliders_.reset();
        }
    }
    if (state_ == DrapeState::stopped) {
        rebuild(project);
        return;
    }
    project_dirty_ = true;
    if (!in_flight()) {
        apply_edits();
    }
}

void Drape::show(std::vector<sim::Vec3f> garment, std::vector<sim::Vec3f> body) {
    pause();
    wait();
    if (garment.size() != positions_.size() || body.size() != body_.positions.size()) {
        return;
    }
    if (drape_) {
        positions_ = std::move(garment);
        body_.positions = std::move(body);
    } else {
        drape_ = Aside{std::exchange(positions_, std::move(garment)),
                       std::exchange(body_.positions, std::move(body))};
    }
    ++moment_;
}

void Drape::show_drape() {
    if (drape_) {
        positions_ = std::move(drape_->garment);
        body_.positions = std::move(drape_->body);
        drape_.reset();
        ++moment_;
    }
}

std::optional<sim::Model> Drape::build(const pattern::Project& project, Message& error) {
    const double distance = preset_.particle_distance_mm;
    Meshed fresh{};
    if (!meshed_.mesh || meshed_.particle_distance_mm != distance ||
        meshed_.pieces != project.pieces || meshed_.seams != project.seams) {
        mesh::MeshSettings settings;
        settings.particle_distance_mm = distance;
        std::optional<mesh::ProjectMesh> mesh = mesh::mesh_project(project, settings, error);
        if (!mesh) {
            return std::nullopt;
        }
        fresh = {project.pieces, project.seams, distance, std::move(mesh)};
    }
    const std::optional<mesh::ProjectMesh>& meshed = fresh.mesh ? fresh.mesh : meshed_.mesh;
    if (!meshed) {
        return std::nullopt;
    }
    std::optional<sim::Model> model = sim::build_simulation(project, *meshed, error);
    if (model && fresh.mesh) {
        meshed_ = std::move(fresh); // only with its model: the views read the two together
    }
    return model;
}

void Drape::rebuild(const pattern::Project& project) {
    built_ = project;
    error_ = body_error_;
    preset_ = sim::simulation_settings(project.scene.simulation);
    model_ = {};
    positions_.clear();
    ++revision_;
    ++moment_;
    if (project.pieces.empty()) {
        return;
    }
    Message error;
    std::optional<sim::Model> model = build(project, error);
    if (!model) {
        error_ = error;
        return;
    }
    model_ = std::move(*model);
    positions_.reserve(model_.mesh.positions.size());
    for (std::size_t v = 0; v < model_.mesh.positions.size(); ++v) {
        positions_.push_back(start_of(model_, v));
    }
}

bool Drape::play(const SolverFactory& make) {
    show_drape();
    if (state_ == DrapeState::paused) {
        state_ = DrapeState::playing;
        return true;
    }
    if (state_ == DrapeState::playing) {
        return true;
    }
    if (model_.mesh.positions.empty()) {
        if (!error_) {
            error_ = Message{"app.drape.error.no_pieces", {}};
        }
        return false;
    }
    if (body_error_) {
        error_ = body_error_;
        return false;
    }
    if (!colliders_) {
        Message error;
        colliders_ = sim::body_colliders(body_, error);
        if (!colliders_) {
            error_ = error;
            return false;
        }
    }
    make_ = make;
    use_solver(make_(built_, model_));
    // A fresh start (FR-SIM-05, ADR 0008): the garment is first pulled out of the body, in
    // order, layer over layer. Not on a live update, which keeps the garment's state.
    if (colliders_ && colliders_->body &&
        sim::pull_out_of_body(sim::BodyDistance(*colliders_->body), model_,
                              preset_.step.min_contact_distance, positions_) > 0) {
        solver_->writePositions(positions_);
        ++moment_;
    }
    apply_holds();
    error_.reset();
    state_ = DrapeState::playing;
    return true;
}

void Drape::use_solver(ActiveSolver active) {
    solver_ = std::move(active.solver);
    solver_name_key_ = active.name_key;
    solver_note_ = std::move(active.note);
    if (colliders_) {
        solver_->setColliders(*colliders_);
    }
    given_ = model_.params;
    take_stats();
}

// A new solver for the model, carrying on from the garment's state.
void Drape::replace_solver() {
    carried_s_ = stats_ ? stats_->simulated_s : carried_s_;
    solver_.reset();
    use_solver(make_(built_, model_));
    solver_->writePositions(positions_);
    apply_constraints();
    apply_holds();
}

void Drape::renew_solver() {
    if (!solver_) {
        return;
    }
    solver_dirty_ = true;
    if (!in_flight()) {
        apply_edits();
    }
}

void Drape::take_stats() {
    stats_ = solver_->stats();
    stats_->simulated_s += carried_s_;
}

void Drape::pause() {
    if (state_ == DrapeState::playing) {
        state_ = DrapeState::paused;
    }
}

void Drape::reset() {
    show_drape();
    wait();
    solver_.reset();
    make_ = nullptr;
    stats_.reset();
    carried_s_ = 0.0;
    solver_name_key_ = nullptr;
    solver_note_.reset();
    grab_.reset();
    project_dirty_ = false;
    colliders_dirty_ = false;
    solver_dirty_ = false;
    constraints_dirty_ = false;
    holds_dirty_ = false;
    for (auto& [piece, hold] : holds_) {
        hold.solid.reset();
    }
    shapes_.clear();
    colliders_.reset();
    state_ = DrapeState::stopped;
    if (seen_) {
        rebuild(*seen_);
    }
}

void Drape::advance() {
    if (!solver_) {
        return;
    }
    if (in_flight()) {
        if (frame_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
            return;
        }
        collect();
    }
    apply_edits();
    if (!solver_ || state_ != DrapeState::playing) {
        return;
    }
    stepped_.resize(positions_.size());
    // The worker owns the solver and stepped_ until collect(); the step settings are copied.
    frame_ = std::async(std::launch::async,
                        [solver = solver_.get(), out = &stepped_, step = preset_.step] {
                            solver->step(frame_s, step);
                            solver->readPositions(*out);
                        });
}

void Drape::wait() {
    if (in_flight()) {
        frame_.wait();
        collect();
    }
}

void Drape::collect() {
    try {
        frame_.get(); // rethrows what the step threw
    } catch (const std::exception&) {
        solver_failed();
        return;
    }
    positions_.swap(stepped_);
    ++moment_;
    take_stats();
}

// The solver threw, as a GPU solver does when the graphics card is reset or taken away: the drape
// goes back to its start with a message, and the pattern is untouched.
void Drape::solver_failed() {
    reset();
    error_ = Message{"app.drape.error.solver_failed", {}};
}

void Drape::apply_edits() {
    if (!solver_) {
        return;
    }
    if (colliders_dirty_) {
        colliders_dirty_ = false;
        Message error;
        std::optional<sim::ColliderSet> colliders;
        if (!body_error_) {
            colliders = sim::body_colliders(body_, error);
        }
        if (colliders) {
            colliders_ = std::move(colliders);
            solver_->setColliders(*colliders_);
        } else if (!body_error_) {
            body_error_ = error;
        }
        error_ = body_error_;
    }
    if (project_dirty_ && seen_) {
        project_dirty_ = false;
        apply_project(*seen_);
    }
    if (solver_dirty_ && solver_ && !drape_) { // an edit may have reset the drape
        solver_dirty_ = false;
        replace_solver();
    }
    if (constraints_dirty_) {
        apply_constraints();
    }
    if (holds_dirty_) {
        apply_holds();
    }
}

void Drape::apply_project(const pattern::Project& project) {
    if (project.pieces.empty()) {
        reset();
        return;
    }
    const sim::QualityPreset was =
        std::exchange(preset_, sim::simulation_settings(project.scene.simulation));
    Message error;
    std::optional<sim::Model> model = build(project, error);
    if (!model) {
        error_ = error; // the drape carries on as it was until an edit builds again
        preset_ = was;
        return;
    }
    const pattern::Project before = std::exchange(built_, project);
    error_ = body_error_; // the body's problem is still there
    const bool same = sim::same_topology(model_, *model) &&
                      project.scene.simulation.solver == before.scene.simulation.solver;
    std::vector<sim::Vec3f> positions =
        same ? positions_ : sim::transfer_positions(model_.mesh, positions_, model->mesh);
    // A piece placed anew starts again at its new place.
    bool moved = false;
    for (std::size_t p = 0; p < model->mesh.pieces.size(); ++p) {
        const Uuid& id = model->mesh.pieces[p];
        if (place_of(before, id) == place_of(project, id)) {
            continue;
        }
        moved = true;
        for (std::uint32_t v = model->mesh.piece_vertex_offset[p];
             v < model->mesh.piece_vertex_offset[p + 1]; ++v) {
            positions[v] = start_of(*model, v);
        }
        if (const auto it = holds_.find(id); it != holds_.end()) {
            it->second.solid.reset();
            shapes_.erase(id);
        }
    }
    if (same) {
        const bool held_alike = model_.constraints == model->constraints;
        model_ = std::move(*model);
        apply_holds();
        if (!held_alike) { // else skipped: it costs the solver more than all the rest
            apply_constraints();
        }
        if (moved) {
            positions_ = std::move(positions);
            solver_->writePositions(positions_);
            ++moment_;
        }
        return;
    }
    // A new mesh: a new solver, carrying on from the garment's state.
    model_ = std::move(*model);
    grab_.reset();
    shapes_.clear();
    positions_ = std::move(positions);
    ++revision_;
    ++moment_;
    replace_solver();
}

std::optional<ClothHit> Drape::pick(const Ray& ray) const {
    std::optional<ClothHit> best;
    const auto& tris = model_.mesh.triangles;
    const auto corner = [&](std::uint32_t v) {
        const sim::Vec3f& p = positions_[v];
        return Vec3d{p.x, p.y, p.z};
    };
    for (std::uint32_t t = 0; t < tris.size(); ++t) {
        const std::optional<RayHit> found =
            ray_triangle(ray, corner(tris[t][0]), corner(tris[t][1]), corner(tris[t][2]));
        if (!found || (best && found->distance >= best->distance)) {
            continue;
        }
        ClothHit hit;
        hit.at = {t,
                  {static_cast<float>(found->weights[0]), static_cast<float>(found->weights[1]),
                   static_cast<float>(found->weights[2])}};
        hit.distance = found->distance;
        hit.world = {ray.origin.x + found->distance * ray.direction.x,
                     ray.origin.y + found->distance * ray.direction.y,
                     ray.origin.z + found->distance * ray.direction.z};
        best = hit;
    }
    if (best) {
        // The piece owning the triangle, and the pattern point at the same weights (D8).
        const std::vector<std::uint32_t>& offsets = model_.mesh.piece_triangle_offset;
        const auto piece = static_cast<std::size_t>(
            std::upper_bound(offsets.begin(), offsets.end(), best->at.triangle) - offsets.begin() -
            1);
        best->point.piece = model_.mesh.pieces[piece];
        for (std::size_t i = 0; i < 3; ++i) {
            const pattern::Vec2 p = model_.mesh.pattern_mm[tris[best->at.triangle][i]];
            best->point.point_mm.x += best->at.weights[i] * p.x;
            best->point.point_mm.y += best->at.weights[i] * p.y;
        }
    }
    return best;
}

Vec3d Drape::point(const sim::BaryPoint& at) const {
    Vec3d p;
    for (std::size_t i = 0; i < 3; ++i) {
        const sim::Vec3f& x = positions_[model_.mesh.triangles[at.triangle][i]];
        const double w = at.weights[i];
        p = {p.x + w * x.x, p.y + w * x.y, p.z + w * x.z};
    }
    return p;
}

std::vector<Vec3d> Drape::pin_points() const {
    std::vector<Vec3d> out;
    out.reserve(model_.constraints.pins.size());
    for (const sim::Pin& pin : model_.constraints.pins) {
        out.push_back(point(pin.at));
    }
    return out;
}

bool Drape::grab(const ClothHit& hit) {
    if (!solver_) {
        return false;
    }
    show_drape();
    grab_ = Grab{hit.at, point(hit.at)};
    apply_constraints();
    return true;
}

void Drape::move_grab(Vec3d target) {
    if (grab_) {
        grab_->target = target;
        apply_constraints();
    }
}

void Drape::release_grab() {
    if (grab_) {
        grab_.reset();
        apply_constraints();
    }
}

void Drape::hold(const Uuid& piece, const PieceHold& hold) {
    PieceHold& now = holds_[piece];
    now = hold;
    show_drape();
    if (!solver_) {
        now.solid.reset();
        return;
    }
    if (!now.solid) {
        shapes_.erase(piece);
    }
    holds_dirty_ = true;
    if (!in_flight()) {
        apply_edits();
    }
}

PieceHold Drape::held(const Uuid& piece) const {
    const auto it = holds_.find(piece);
    return it == holds_.end() ? PieceHold{} : it->second;
}

// Gives the solver the model's parameters with the holds in them, where they differ from what it
// has. A solidified piece without a shape yet takes the one it has now.
void Drape::apply_holds() {
    holds_dirty_ = false;
    sim::ElementParams params = model_.params;
    std::vector<std::uint8_t> strong;
    for (std::size_t p = 0; p < model_.mesh.pieces.size(); ++p) {
        const Uuid& id = model_.mesh.pieces[p];
        const PieceHold hold = held(id);
        strong.push_back(hold.strengthened ? 1 : 0);
        if (hold.solid) {
            auto it = shapes_.find(id);
            if (it == shapes_.end()) {
                it = shapes_.emplace(id, sim::piece_shape(model_, positions_, p)).first;
            }
            sim::solidify(model_.mesh, p, it->second, *hold.solid, params);
        }
    }
    sim::strengthen(model_.mesh, strong, sim::strengthen_factor, params);
    const std::vector<sim::ElementParamPatch> patches = sim::param_patches(given_, params);
    if (!patches.empty()) {
        solver_->updateParams(patches);
        given_ = std::move(params);
    }
}

std::optional<sim::BaryPoint> Drape::grabbed() const {
    return grab_ ? std::optional(grab_->at) : std::nullopt;
}

std::optional<Vec3d> Drape::grab_target() const {
    return grab_ ? std::optional(grab_->target) : std::nullopt;
}

void Drape::apply_constraints() {
    if (!solver_) {
        return;
    }
    if (in_flight()) {
        constraints_dirty_ = true;
        return;
    }
    constraints_dirty_ = false;
    sim::ConstraintSet constraints = model_.constraints;
    if (grab_) {
        constraints.pins.push_back({grab_->at, grab_->target});
    }
    solver_->updateConstraints(constraints);
}

} // namespace fuail::app::editor
