// FR-SEW-09 and FR-SIM-06 (M2 criterion C9): a pin holds its cloth point to within 0.1 mm of its
// target, a tack holds its two points to within 1 mm of each other, and a frozen piece does not
// move at all. A hanging piece is pinned by one top corner to a point 4 mm inward of where it
// starts, so the pin has to move the cloth, and tacked by the other to the corner of a frozen
// piece.
#include "../scene_support.hpp"

#include <fuail/core/fabric.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/sim.hpp>
#include <fuail/core/uuid.hpp>

#include <doctest/doctest.h>

#include <array>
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

} // namespace

TEST_CASE("FR-SEW-09, FR-SIM-06: pins and tacks hold, and a frozen piece stays put") {
    using namespace fuail;
    UuidSource ids(13);
    pattern::Project project;
    project.pieces.push_back(scene::rectangle(ids, "Hanging", 0.0, 0.0, 200.0, 100.0));
    project.pieces.push_back(scene::rectangle(ids, "Frozen", 300.0, 0.0, 400.0, 100.0));
    sim::BuildInput input;
    for (std::size_t i = 0; i < project.pieces.size(); ++i) {
        const pattern::Piece& p = project.pieces[i];
        sim::PieceSetup setup;
        setup.piece = p.id;
        setup.fabric = fabric::default_fabric().parameters;
        const pattern::Vec2 centre = 0.5 * (p.outline[0].position + p.outline[2].position);
        // Upright: the hanging piece's pattern point (u, v) at world (u, 550 + v, 0) mm, the frozen
        // piece's at (u - 100, 550 + v, 0), so its top left corner meets the hanging piece's top
        // right one.
        setup.placement.position_mm = {centre.x - (i == 1 ? 100.0 : 0.0), 550.0 + centre.y, 0.0};
        setup.frozen = i == 1;
        input.pieces.push_back(setup);
    }
    sim::PinSetup pin;
    pin.at = {project.pieces[0].id, {0.0, 100.0}};
    pin.world_mm = std::array<double, 3>{4.0, 650.0, 0.0};
    input.pins.push_back(pin);
    sim::TackSetup tack;
    tack.a = {project.pieces[0].id, {200.0, 100.0}};
    tack.b = {project.pieces[1].id, {300.0, 100.0}};
    input.tacks.push_back(tack);

    const sim::QualityPreset normal = sim::quality_preset(sim::Quality::normal);
    scene::Scene s = scene::make_scene(project, normal.particle_distance_mm, input);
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
