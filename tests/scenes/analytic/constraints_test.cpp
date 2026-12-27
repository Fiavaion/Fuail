// FR-SEW-09 and FR-SIM-06 (M2 criterion C9): a pin holds its cloth point to within 0.1 mm of its
// target, a tack holds its two points to within 1 mm of each other, and a frozen piece does not
// move at all. A hanging piece is pinned by one top corner to a point 4 mm inward of where it
// starts, so the pin has to move the cloth, and tacked by the other to the corner of a frozen
// piece. Pinned 20 mm outward instead, the pin and the tack stretch the piece's top edge 10% past
// its length, against its strain limit; the cloth must still come to rest.
#include "../scene_support.hpp"

#include <fuail/core/pattern.hpp>
#include <fuail/core/sim.hpp>
#include <fuail/core/uuid.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {

using fuail::sim::Vec3d;

// The world position of a cloth point, m.
Vec3d at(const std::vector<fuail::sim::Vec3f>& x, const fuail::sim::SimMesh& mesh,
         const fuail::sim::BaryPoint& p) {
    Vec3d out;
    for (std::size_t j = 0; j < 3; ++j) {
        const fuail::sim::Vec3f& q = x[mesh.triangles[p.triangle][j]];
        out.x += p.weights[j] * q.x;
        out.y += p.weights[j] * q.y;
        out.z += p.weights[j] * q.z;
    }
    return out;
}

double distance(const Vec3d& a, const Vec3d& b) {
    return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) +
                     (a.z - b.z) * (a.z - b.z));
}

// The hanging piece pinned by its top left corner to world (pin_x_mm, 650, 0) mm and tacked by its
// top right corner to the frozen piece's top left one, at world (200, 650, 0) mm. Both are cut
// from the default fabric.
fuail::pattern::Project pinned(double pin_x_mm) {
    using namespace fuail;
    UuidSource ids(13);
    pattern::Project project;
    project.pieces.push_back(scene::rectangle(ids, "Hanging", 0.0, 0.0, 200.0, 100.0));
    project.pieces.push_back(scene::rectangle(ids, "Frozen", 300.0, 0.0, 400.0, 100.0));
    for (std::size_t i = 0; i < project.pieces.size(); ++i) {
        const pattern::Piece& p = project.pieces[i];
        const pattern::Vec2 centre = 0.5 * (p.outline[0].position + p.outline[2].position);
        // Upright: the hanging piece's pattern point (u, v) at world (u, 550 + v, 0) mm, the frozen
        // piece's at (u - 100, 550 + v, 0), so its top left corner meets the hanging piece's top
        // right one.
        scene::place(project, p.id, {centre.x - (i == 1 ? 100.0 : 0.0), 550.0 + centre.y, 0.0});
    }
    project.scene.frozen.push_back(project.pieces[1].id);
    project.pins.push_back(
        {ids.next(), {project.pieces[0].id, {0.0, 100.0}}, pattern::Point3{pin_x_mm, 650.0, 0.0}});
    project.tacks.push_back({ids.next(),
                             {project.pieces[0].id, {200.0, 100.0}},
                             pattern::ClothPoint{project.pieces[1].id, {300.0, 100.0}}});
    return project;
}

} // namespace

TEST_CASE("FR-SEW-09, FR-SIM-06: pins and tacks hold, and a frozen piece stays put") {
    using namespace fuail;
    const sim::QualityPreset normal = sim::quality_preset(pattern::Quality::normal);
    scene::Scene s = scene::make_scene(pinned(4.0), normal.particle_distance_mm);
    const auto frozen = s.vertices(1, [](pattern::Vec2) { return true; });
    REQUIRE(!frozen.empty());
    const auto start = s.positions();
    for (int f = 0; f < 150; ++f) {
        s.solver->step(1.0F / 30.0F, normal.step);
    }
    const auto x = s.positions();

    REQUIRE(s.sim.constraints.pins.size() == 1);
    REQUIRE(s.sim.constraints.tacks.size() == 1);
    const sim::Pin& p = s.sim.constraints.pins[0];
    const double pin_error = distance(at(x, s.sim.mesh, p.at), p.target);
    const sim::Tack& t = s.sim.constraints.tacks[0];
    const double tack_gap = distance(at(x, s.sim.mesh, t.a), at(x, s.sim.mesh, t.b));
    std::size_t moved = 0;
    for (const std::uint32_t v : frozen) {
        moved += std::memcmp(&start[v], &x[v], sizeof x[v]) != 0 ? 1 : 0;
    }
    std::printf("constraints: pin %.4f mm from its target, tack gap %.4f mm, %zu of %zu frozen "
                "vertices moved\n",
                pin_error * 1e3, tack_gap * 1e3, moved, frozen.size());
    CHECK(pin_error < 1e-4);
    CHECK(tack_gap < 1e-3);
    CHECK(moved == 0);
}

TEST_CASE("FR-SEW-09: cloth pinned wider than itself comes to rest") {
    using namespace fuail;
    const sim::QualityPreset normal = sim::quality_preset(pattern::Quality::normal);
    scene::Scene s = scene::make_scene(pinned(-20.0), normal.particle_distance_mm);
    double fastest = 0.0; // the largest speed from 2 s on, m/s
    bool finite = true;
    for (int f = 1; f <= 150; ++f) {
        s.solver->step(1.0F / 30.0F, normal.step);
        if (f >= 60) {
            fastest = std::max(fastest, static_cast<double>(s.solver->stats().max_speed_m_s));
        }
    }
    for (const sim::Vec3f& q : s.positions()) {
        finite = finite && std::isfinite(q.x) && std::isfinite(q.y) && std::isfinite(q.z);
    }
    std::printf("pinned wider than itself: fastest vertex from 2 s to 5 s %.4f mm/s\n",
                fastest * 1e3);
    CHECK(finite);
    CHECK(fastest < 5e-3);
}

TEST_CASE("FR-SEW-09: cloth pinned just inside its top edge comes to rest") {
    // A calico sheet hung by three pins 10 mm below its top edge, tilted 10 degrees so gravity
    // acts across it. At 100 000 N/m the pins outweighed a vertex's inertia over a step so far
    // that ten Gauss-Seidel iterations could not settle the strip above them: the sheet flapped
    // at 3 Hz and 15 to 30 mm/s for as long as it ran.
    using namespace fuail;
    const sim::QualityPreset normal = sim::quality_preset(pattern::Quality::normal);
    UuidSource ids(17);
    pattern::Project project;
    project.pieces.push_back(scene::rectangle(ids, "Sheet", 0.0, 0.0, 300.0, 300.0));
    scene::place(project, project.pieces[0].id, {150.0, 1000.0, 0.0}, {10.0, 0.0, 0.0});
    for (const double u : {20.0, 150.0, 280.0}) {
        project.pins.push_back({ids.next(), {project.pieces[0].id, {u, 290.0}}, std::nullopt});
    }
    scene::Scene s = scene::make_scene(project, normal.particle_distance_mm);
    double fastest = 0.0; // the largest speed from 5 s on, m/s
    for (int f = 1; f <= 240; ++f) {
        s.solver->step(1.0F / 30.0F, normal.step);
        if (f > 150) {
            fastest = std::max(fastest, static_cast<double>(s.solver->stats().max_speed_m_s));
        }
    }
    std::printf("pinned inside its top edge: fastest vertex from 5 s to 8 s %.4f mm/s\n",
                fastest * 1e3);
    CHECK(fastest < 5e-3);
}
