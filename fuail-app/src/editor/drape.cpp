#include "drape.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace fuail::app::editor {

namespace {

// Pins, tacks and frozen pieces reach a running solver through updateConstraints(); anything
// else needs a new build.
bool only_constraints_differ(const pattern::Project& built, pattern::Project now) {
    now.pins = built.pins;
    now.tacks = built.tacks;
    now.scene.frozen = built.scene.frozen;
    return now == built;
}

// The bytes a body is read from: the container entry of a mesh body.
std::vector<std::uint8_t> body_bytes(const pattern::Body& body, const Files& files) {
    if (body.source != pattern::BodySource::mesh) {
        return {};
    }
    const auto found = files.find(body.file);
    return found == files.end() ? std::vector<std::uint8_t>{} : found->second;
}

} // namespace

void Drape::sync(const pattern::Project& project, const Files& files) {
    if (seen_ && *seen_ == project) {
        return;
    }
    seen_ = project;
    const pattern::Body& body = project.scene.body;
    if (std::vector<std::uint8_t> bytes = body_bytes(body, files);
        !body_source_ || *body_source_ != body || bytes != body_file_) {
        body_source_ = body;
        body_file_ = std::move(bytes);
        colliders_.reset();
        Message error;
        if (std::optional<sim::BodyMesh> mesh = sim::scene_body_mesh(body, files, error)) {
            body_ = std::move(*mesh);
            body_error_.reset();
        } else {
            body_ = {};
            body_error_ = error;
        }
        ++body_revision_;
    }
    if (state_ == DrapeState::stopped) {
        rebuild(project);
        return;
    }
    if (mesh_ && only_constraints_differ(built_, project)) {
        Message error;
        if (std::optional<sim::Model> model = sim::build_simulation(project, *mesh_, error)) {
            model_.constraints = std::move(model->constraints);
            built_ = project;
            apply_constraints();
        }
    }
    stale_ = !(built_ == project);
}

void Drape::rebuild(const pattern::Project& project) {
    built_ = project;
    stale_ = false;
    error_.reset();
    preset_ = sim::simulation_settings(project.scene.simulation);
    mesh_.reset();
    model_ = {};
    positions_.clear();
    ++revision_;
    if (project.pieces.empty()) {
        return;
    }
    mesh::MeshSettings settings;
    settings.particle_distance_mm = preset_.particle_distance_mm;
    Message error;
    mesh_ = mesh::mesh_project(project, settings, error);
    std::optional<sim::Model> model;
    if (mesh_) {
        model = sim::build_simulation(project, *mesh_, error);
    }
    if (!model) {
        mesh_.reset();
        error_ = error;
        return;
    }
    model_ = std::move(*model);
    const sim::Vec3d o = model_.mesh.origin;
    positions_.reserve(model_.mesh.positions.size());
    for (const sim::Vec3f& p : model_.mesh.positions) {
        positions_.push_back({static_cast<float>(o.x + p.x), static_cast<float>(o.y + p.y),
                              static_cast<float>(o.z + p.z)});
    }
}

bool Drape::play(const SolverFactory& make) {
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
    ActiveSolver active = make(built_);
    solver_ = std::move(active.solver);
    solver_name_key_ = active.name_key;
    solver_note_ = std::move(active.note);
    solver_->build(model_.mesh, model_.params, model_.constraints);
    solver_->setColliders(*colliders_);
    error_.reset();
    state_ = DrapeState::playing;
    return true;
}

void Drape::pause() {
    if (state_ == DrapeState::playing) {
        state_ = DrapeState::paused;
    }
}

void Drape::reset() {
    solver_.reset();
    solver_name_key_ = nullptr;
    solver_note_.reset();
    grab_.reset();
    state_ = DrapeState::stopped;
    if (seen_) {
        rebuild(*seen_);
    }
}

void Drape::advance() {
    if (state_ != DrapeState::playing) {
        return;
    }
    solver_->step(frame_s, preset_.step);
    solver_->readPositions(positions_);
}

std::optional<sim::SolverStats> Drape::stats() const {
    if (!solver_) {
        return std::nullopt;
    }
    return solver_->stats();
}

std::optional<ClothHit> Drape::pick(const Ray& ray) const {
    // Möller-Trumbore, nearest hit in front of the eye.
    std::optional<ClothHit> best;
    const auto& tris = model_.mesh.triangles;
    const Vec3d o = ray.origin;
    const Vec3d d = ray.direction;
    for (std::uint32_t t = 0; t < tris.size(); ++t) {
        const sim::Vec3f& p0 = positions_[tris[t][0]];
        const sim::Vec3f& p1 = positions_[tris[t][1]];
        const sim::Vec3f& p2 = positions_[tris[t][2]];
        const Vec3d e1{double{p1.x} - p0.x, double{p1.y} - p0.y, double{p1.z} - p0.z};
        const Vec3d e2{double{p2.x} - p0.x, double{p2.y} - p0.y, double{p2.z} - p0.z};
        const Vec3d h{d.y * e2.z - d.z * e2.y, d.z * e2.x - d.x * e2.z, d.x * e2.y - d.y * e2.x};
        const double det = e1.x * h.x + e1.y * h.y + e1.z * h.z;
        if (std::abs(det) < 1e-14) {
            continue;
        }
        const double inv = 1.0 / det;
        const Vec3d s{o.x - p0.x, o.y - p0.y, o.z - p0.z};
        const double u = inv * (s.x * h.x + s.y * h.y + s.z * h.z);
        if (u < 0.0 || u > 1.0) {
            continue;
        }
        const Vec3d q{s.y * e1.z - s.z * e1.y, s.z * e1.x - s.x * e1.z, s.x * e1.y - s.y * e1.x};
        const double v = inv * (d.x * q.x + d.y * q.y + d.z * q.z);
        if (v < 0.0 || u + v > 1.0) {
            continue;
        }
        const double distance = inv * (e2.x * q.x + e2.y * q.y + e2.z * q.z);
        if (distance <= 0.0 || (best && distance >= best->distance)) {
            continue;
        }
        ClothHit hit;
        hit.at = {t,
                  {static_cast<float>(1.0 - u - v), static_cast<float>(u), static_cast<float>(v)}};
        hit.distance = distance;
        hit.world = {o.x + distance * d.x, o.y + distance * d.y, o.z + distance * d.z};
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
    grab_ = Grab{hit.at, hit.world};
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
    sim::ConstraintSet constraints = model_.constraints;
    if (grab_) {
        constraints.pins.push_back({grab_->at, grab_->target});
    }
    solver_->updateConstraints(constraints);
}

} // namespace fuail::app::editor
