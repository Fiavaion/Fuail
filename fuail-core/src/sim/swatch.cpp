#include <fuail/core/mesh.hpp>
#include <fuail/core/message.hpp>
#include <fuail/core/swatch.hpp>
#include <fuail/core/uuid.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>

namespace fuail::sim {

namespace {

using fabric::Direction;
using pattern::Vec2;

constexpr double swatch_h_mm = 5.0; // NFR-QUAL-01's finest particle distance

pattern::Piece polygon(UuidSource& ids, std::string name, std::initializer_list<Vec2> corners) {
    pattern::Piece p;
    p.id = ids.next();
    p.name = std::move(name);
    for (const Vec2 q : corners) {
        pattern::Node n;
        n.id = ids.next();
        n.position = q;
        p.outline.push_back(n);
    }
    return p;
}

pattern::Piece rectangle(UuidSource& ids, std::string name, double x0, double y0, double x1,
                         double y1) {
    return polygon(ids, std::move(name), {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}});
}

// Four cubic quarter arcs about `centre`; the handle length keeps the radius within 0.03%.
std::vector<pattern::Node> circle(UuidSource& ids, double r, bool clockwise, Vec2 centre = {}) {
    const double turn = clockwise ? -1.0 : 1.0;
    const double k = 4.0 / 3.0 * std::tan(std::numbers::pi / 8.0) * r;
    std::vector<pattern::Node> out;
    for (int i = 0; i < 4; ++i) {
        const double a = turn * i * std::numbers::pi / 2.0;
        const double b = a + turn * std::numbers::pi / 2.0;
        pattern::Node n;
        n.id = ids.next();
        n.segment = pattern::SegmentKind::cubic;
        n.position = centre + Vec2{r * std::cos(a), r * std::sin(a)};
        n.handle_out = n.position + turn * k * Vec2{-std::sin(a), std::cos(a)};
        n.handle_in = centre + Vec2{r * std::cos(b), r * std::sin(b)} -
                      turn * k * Vec2{-std::sin(b), std::cos(b)};
        out.push_back(n);
    }
    return out;
}

// Freezes the first piece, welds `free` to `held`, and cuts both pieces from the fabric with the
// grain along `warp`.
void finish(UuidSource& ids, pattern::Project& project, const fabric::Parameters& fabric,
            pattern::SeamRun held, pattern::SeamRun free, Vec2 warp) {
    project.seams.push_back(pattern::Seam{ids.next(), {std::move(held)}, {std::move(free)}});
    project.seams.back().welded = true;
    pattern::ProjectFabric f;
    f.id = ids.next();
    f.fabric.name = "Swatch";
    f.fabric.parameters = fabric;
    project.fabrics.push_back(f);
    for (pattern::Piece& p : project.pieces) {
        p.grainline = pattern::Grainline{{0.0, 0.0}, warp};
        project.assignments[p.id] = f.id;
    }
    project.scene.frozen.push_back(project.pieces[0].id);
}

pattern::SeamRun edge(const pattern::Piece& p, std::size_t e, bool reversed) {
    return {p.id, {p.outline[e].id, 0.0}, {p.outline[e].id, 1.0}, reversed};
}

// The way the warp runs in a strip whose length runs along `along`.
Vec2 warp_of(Direction direction, Vec2 along) {
    const Vec2 across{-along.y, along.x};
    switch (direction) {
    case Direction::warp:
        return along;
    case Direction::weft:
        return across;
    case Direction::bias:
        break;
    }
    return along + across;
}

double area2(Vec2 a, Vec2 b, Vec2 c) {
    return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
}

} // namespace

pattern::Project cantilever_project(const fabric::Parameters& fabric, Direction direction,
                                    double overhang_mm, double h_mm) {
    UuidSource ids(7);
    pattern::Project project;
    const double width = std::max(25.0, 4.0 * h_mm);
    project.pieces.push_back(rectangle(ids, "Clamp", -2.0 * h_mm, 0.0, 0.0, width));
    project.pieces.push_back(rectangle(ids, "Strip", 0.0, 0.0, overhang_mm, width));
    finish(ids, project, fabric, edge(project.pieces[0], 1, false),
           edge(project.pieces[1], 3, true), warp_of(direction, {1.0, 0.0}));
    for (const pattern::Piece& p : project.pieces) {
        // The pattern plane laid level at y = 0, pattern +y towards -z, each piece about its own
        // centre.
        const Vec2 centre = 0.5 * (p.outline[0].position + p.outline[2].position);
        project.scene.placements.push_back(
            {p.id, {centre.x, 0.0, -centre.y}, {-90.0, 0.0, 0.0}, std::nullopt});
    }
    return project;
}

pattern::Project hang_project(const fabric::Parameters& fabric, Direction direction,
                              double width_mm, double length_mm, double h_mm) {
    UuidSource ids(11);
    pattern::Project project;
    project.pieces.push_back(rectangle(ids, "Clamp", 0.0, 0.0, width_mm, 2.0 * h_mm));
    project.pieces.push_back(rectangle(ids, "Strip", 0.0, -length_mm, width_mm, 0.0));
    finish(ids, project, fabric, edge(project.pieces[0], 0, false),
           edge(project.pieces[1], 2, true), warp_of(direction, {0.0, 1.0}));
    for (const pattern::Piece& p : project.pieces) {
        const Vec2 centre = 0.5 * (p.outline[0].position + p.outline[2].position);
        project.scene.placements.push_back({p.id, {centre.x, centre.y, 0.0}, {}, std::nullopt});
    }
    return project;
}

pattern::Project drape_project(const fabric::Parameters& fabric, double support_mm,
                               Vec2 off_centre) {
    UuidSource ids(13);
    pattern::Project project;
    pattern::Piece disc;
    disc.id = ids.next();
    disc.name = "Support";
    disc.outline = circle(ids, support_mm / 2.0, false);
    pattern::Piece ring;
    ring.id = ids.next();
    ring.name = "Swatch";
    ring.outline = circle(ids, drape_swatch_mm / 2.0, false, off_centre);
    ring.holes.push_back({ids.next(), circle(ids, support_mm / 2.0, true)});
    project.pieces = {disc, ring};
    // Round the disc, and round the hole, which is stored the other way.
    const std::vector<pattern::Node>& hole = project.pieces[1].holes[0].nodes;
    finish(ids, project, fabric,
           {disc.id, {disc.outline[0].id, 0.0}, {disc.outline[3].id, 1.0}, false},
           {ring.id, {hole[0].id, 0.0}, {hole[3].id, 1.0}, true}, {1.0, 0.0});
    for (const pattern::Piece& p : project.pieces) {
        // Each about its own centre.
        const Vec2 centre = p.id == disc.id ? Vec2{} : off_centre;
        project.scene.placements.push_back(
            {p.id, {centre.x, 0.0, -centre.y}, {-90.0, 0.0, 0.0}, std::nullopt});
    }
    return project;
}

namespace {

// The vertices of the second piece whose pattern point satisfies `pred`.
template <typename Pred>
std::vector<std::uint32_t> cloth_vertices(const SimMesh& mesh, Pred pred) {
    std::vector<std::uint32_t> out;
    for (std::uint32_t v = mesh.piece_vertex_offset[1]; v < mesh.piece_vertex_offset[2]; ++v) {
        if (pred(mesh.pattern_mm[v])) {
            out.push_back(v);
        }
    }
    return out;
}

// The strip's bottom edge, from left to right.
std::vector<std::uint32_t> bottom_edge(const SimMesh& mesh) {
    double lowest = 0.0;
    for (const Vec2 q : mesh.pattern_mm) {
        lowest = std::min(lowest, q.y);
    }
    std::vector<std::uint32_t> out =
        cloth_vertices(mesh, [&](Vec2 q) { return q.y < lowest + 1e-6; });
    std::sort(out.begin(), out.end(), [&](std::uint32_t a, std::uint32_t b) {
        return mesh.pattern_mm[a].x < mesh.pattern_mm[b].x;
    });
    return out;
}

} // namespace

std::vector<ElementParamPatch> hang_load(const Model& strip, double load_n) {
    const std::vector<std::uint32_t> bottom = bottom_edge(strip.mesh);
    const auto x = [&](std::size_t j) { return strip.mesh.pattern_mm[bottom[j]].x; };
    const double width = x(bottom.size() - 1) - x(0);
    std::vector<ElementParamPatch> out;
    for (std::size_t i = 0; i < bottom.size(); ++i) {
        const double lo = i == 0 ? x(0) : 0.5 * (x(i - 1) + x(i));
        const double hi = i + 1 == bottom.size() ? x(i) : 0.5 * (x(i) + x(i + 1));
        VertexParams v = strip.params.vertices[bottom[i]];
        v.mass += static_cast<float>(load_n / fabric::gravity_m_s2 * (hi - lo) / width);
        out.emplace_back(VertexPatch{bottom[i], v});
    }
    return out;
}

double drape_coefficient(const SimMesh& mesh, std::span<const Vec3f> positions, double support_mm) {
    // The shadow from above, on a grid of 0.5 mm; the disc's own shadow is always there.
    constexpr double cell = 0.5; // mm
    constexpr double half = drape_swatch_mm / 2.0 + 10.0;
    constexpr auto side = static_cast<int>(2.0 * half / cell);
    std::vector<std::uint8_t> shadow(static_cast<std::size_t>(side) * side, 0);
    const auto at = [](int i) { return (i + 0.5) * cell - half; };
    for (const auto& t : mesh.triangles) {
        std::array<Vec2, 3> q{};
        for (std::size_t i = 0; i < 3; ++i) {
            q[i] = {positions[t[i]].x * 1e3, positions[t[i]].z * 1e3};
        }
        const auto [x0, x1] = std::minmax({q[0].x, q[1].x, q[2].x});
        const auto [y0, y1] = std::minmax({q[0].y, q[1].y, q[2].y});
        const auto cell_of = [&](double v) {
            return std::clamp(static_cast<int>(std::floor((v + half) / cell)), 0, side - 1);
        };
        for (int j = cell_of(y0); j <= cell_of(y1); ++j) {
            for (int i = cell_of(x0); i <= cell_of(x1); ++i) {
                const Vec2 p{at(i), at(j)};
                const double a = area2(q[0], q[1], p);
                const double b = area2(q[1], q[2], p);
                const double c = area2(q[2], q[0], p);
                if ((a >= 0.0 && b >= 0.0 && c >= 0.0) || (a <= 0.0 && b <= 0.0 && c <= 0.0)) {
                    shadow[static_cast<std::size_t>(j) * side + static_cast<std::size_t>(i)] = 1;
                }
            }
        }
    }
    const auto covered = static_cast<double>(std::count(shadow.begin(), shadow.end(), 1));
    const double support = std::numbers::pi * support_mm * support_mm / 4.0;
    const double swatch = std::numbers::pi * drape_swatch_mm * drape_swatch_mm / 4.0;
    return 100.0 * (covered * cell * cell - support) / (swatch - support);
}

SwatchTest::SwatchTest(const fabric::Parameters& fabric, const SwatchSetup& setup)
    : setup_(setup),
      // The strips are small and held to NFR-QUAL-01 and 02; the drape has ten times their cloth.
      step_(quality_preset(setup.kind == SwatchKind::drape ? pattern::Quality::normal
                                                           : pattern::Quality::fine)
                .step) {
    fabric::Fabric checked;
    checked.name = "Swatch";
    checked.parameters = fabric;
    if (const std::optional<Message> problem = fabric::validate(checked, "fabric", "fabric")) {
        throw std::invalid_argument("sim: " + problem->key);
    }
    pattern::Project project;
    switch (setup.kind) {
    case SwatchKind::cantilever: {
        const double rigidity =
            setup.direction == Direction::warp ? fabric.bending_warp_un_m
            : setup.direction == Direction::weft
                ? fabric.bending_weft_un_m
                : fabric.bending_bias_un_m.value_or(
                      0.5 * (fabric.bending_warp_un_m + fabric.bending_weft_un_m));
        // About the overhang the real test stops at, in whole particle distances, and short
        // enough that the strip does not hang straight down.
        const double c =
            fabric::bending_length(rigidity * 1e-6, fabric.density_g_m2 * 1e-3) * 1e3 / swatch_h_mm;
        overhang_mm_ =
            swatch_h_mm * std::max(std::min(std::round(2.0 * c), std::floor(3.9 * c)), 2.0);
        project = cantilever_project(fabric, setup.direction, overhang_mm_, swatch_h_mm);
        break;
    }
    case SwatchKind::hang:
        project = hang_project(fabric, setup.direction, setup.strip_width_mm, setup.strip_length_mm,
                               swatch_h_mm);
        break;
    case SwatchKind::drape:
        project = drape_project(fabric);
        break;
    }
    Message error;
    const std::optional<mesh::ProjectMesh> meshed = mesh::mesh_project(
        project, {.particle_distance_mm = swatch_h_mm, .flatness_mm = 0.05}, error);
    std::optional<Model> model =
        meshed ? build_simulation(project, *meshed, error) : std::optional<Model>{};
    if (!model) {
        throw std::invalid_argument("sim: " + error.key);
    }
    model_ = std::move(*model);
    if (setup.kind == SwatchKind::cantilever) {
        tip_ = cloth_vertices(model_.mesh,
                              [&](Vec2 q) { return std::abs(q.x - overhang_mm_) < 1e-6; });
    } else if (setup.kind == SwatchKind::hang) {
        tip_ = bottom_edge(model_.mesh);
        for (const ElementParamPatch& patch :
             hang_load(model_, setup.load_g * 1e-3 * fabric::gravity_m_s2)) {
            const auto& v = std::get<VertexPatch>(patch);
            model_.params.vertices[v.index] = v.params;
        }
    }
    solver_ = make_cpu_solver();
    solver_->build(model_.mesh, model_.params, model_.constraints);
    positions_.resize(model_.mesh.positions.size());
    solver_->readPositions(positions_);
}

void SwatchTest::step() {
    if (state_ != SwatchState::running) {
        return;
    }
    constexpr int calm = 30;     // frames
    constexpr int watched = 150; // frames, once calm
    // The folds of a limp drape creep long after its shadow has stopped changing.
    const float rest_speed = setup_.kind == SwatchKind::drape ? 2e-3F : 1e-4F; // m/s
    solver_->step(static_cast<float>(frame_s), step_);
    solver_->readPositions(positions_);
    simulated_s_ += frame_s;
    if (calm_frames_ < calm) {
        calm_frames_ = solver_->stats().max_speed_m_s < rest_speed ? calm_frames_ + 1 : 0;
        if (calm_frames_ == calm) {
            calm_reading_ = reading();
        }
    } else if (++calm_frames_ == calm + watched) {
        if (std::abs(reading() - calm_reading_) < 0.01 * std::abs(reading())) {
            state_ = SwatchState::settled;
            return;
        }
        calm_frames_ = 0;
    }
    if (simulated_s_ >= longest_s) {
        state_ = SwatchState::unsettled;
    }
}

double SwatchTest::reading() const {
    if (setup_.kind == SwatchKind::drape) {
        return drape_coefficient(model_.mesh, positions_);
    }
    double drop = 0.0; // mm
    for (const std::uint32_t v : tip_) {
        drop -= positions_[v].y * 1e3 / static_cast<double>(tip_.size());
    }
    if (setup_.kind == SwatchKind::hang) {
        return drop;
    }
    // A strip still level at the first frame has no droop to read.
    return drop > 0.0
               ? fabric::cantilever_ratio() * fabric::elastica_bending_length(overhang_mm_, drop)
               : 0.0;
}

} // namespace fuail::sim
