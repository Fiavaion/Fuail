// Live update (FR-SIM-07, D8): the topology test, the parameter patches and the transfer of a
// garment's state through pattern coordinates.
#include <fuail/core/sim.hpp>
#include <fuail/core/uuid.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <stdexcept>
#include <type_traits>
#include <variant>
#include <vector>

using fuail::Uuid;
using fuail::UuidSource;
using fuail::pattern::Vec2;
using namespace fuail::sim;

namespace {

// A world position that is an affine function of the pattern point (mm in, m out), so barycentric
// interpolation reproduces it exactly.
Vec3f affine(Vec2 p) {
    return {static_cast<float>(0.5 + 0.002 * p.x + 0.0005 * p.y),
            static_cast<float>(1.0 - 0.003 * p.y), static_cast<float>(0.25 + 0.001 * p.x)};
}

// One piece: the square [0, 10] x [0, 10] mm in two triangles, plus `extra` pattern points as
// vertices of no triangle.
void add_square(SimMesh& m, const Uuid& id, std::vector<Vec2> extra = {}) {
    const auto base = static_cast<std::uint32_t>(m.pattern_mm.size());
    if (m.piece_vertex_offset.empty()) {
        m.piece_vertex_offset.push_back(0);
        m.piece_triangle_offset.push_back(0);
    }
    m.pieces.push_back(id);
    std::vector<Vec2> points{{0, 0}, {10, 0}, {10, 10}, {0, 10}};
    points.insert(points.end(), extra.begin(), extra.end());
    for (const Vec2 p : points) {
        m.pattern_mm.push_back(p);
        m.positions.push_back({0.0F, 0.0F, 0.0F});
    }
    m.triangles.push_back({base, base + 1, base + 2});
    m.triangles.push_back({base, base + 2, base + 3});
    m.piece_vertex_offset.push_back(static_cast<std::uint32_t>(m.pattern_mm.size()));
    m.piece_triangle_offset.push_back(static_cast<std::uint32_t>(m.triangles.size()));
}

void check_near(const Vec3f& a, const Vec3f& b) {
    CHECK(a.x == doctest::Approx(b.x).epsilon(1e-6));
    CHECK(a.y == doctest::Approx(b.y).epsilon(1e-6));
    CHECK(a.z == doctest::Approx(b.z).epsilon(1e-6));
}

} // namespace

TEST_CASE("FR-SIM-07: param_patches lists every changed element, and nothing when none changed") {
    ElementParams from;
    from.triangles.resize(4);
    from.hinges.resize(3);
    from.vertices.resize(5);
    CHECK(param_patches(from, from).empty());

    ElementParams to = from;
    to.triangles[3].stretch_warp = 120.0F;
    to.hinges[1].stiffness = 2e-6F;
    to.vertices[0].mass = 1e-3F;
    to.vertices[4].friction = 0.4F;
    const std::vector<ElementParamPatch> patches = param_patches(from, to);
    REQUIRE(patches.size() == 4);
    REQUIRE(std::holds_alternative<TrianglePatch>(patches[0]));
    CHECK(std::get<TrianglePatch>(patches[0]).index == 3);
    CHECK(std::get<TrianglePatch>(patches[0]).params == to.triangles[3]);
    REQUIRE(std::holds_alternative<HingePatch>(patches[1]));
    CHECK(std::get<HingePatch>(patches[1]).index == 1);
    CHECK(std::get<HingePatch>(patches[1]).params == to.hinges[1]);
    REQUIRE(std::holds_alternative<VertexPatch>(patches[2]));
    CHECK(std::get<VertexPatch>(patches[2]).index == 0);
    REQUIRE(std::holds_alternative<VertexPatch>(patches[3]));
    CHECK(std::get<VertexPatch>(patches[3]).index == 4);
    CHECK(std::get<VertexPatch>(patches[3]).params == to.vertices[4]);

    // Applying them to `from` gives `to`.
    ElementParams applied = from;
    for (const ElementParamPatch& patch : patches) {
        std::visit(
            [&applied](const auto& p) {
                using P = std::decay_t<decltype(p)>;
                if constexpr (std::is_same_v<P, TrianglePatch>) {
                    applied.triangles[p.index] = p.params;
                } else if constexpr (std::is_same_v<P, HingePatch>) {
                    applied.hinges[p.index] = p.params;
                } else {
                    applied.vertices[p.index] = p.params;
                }
            },
            patch);
    }
    CHECK(applied == to);

    to.hinges.pop_back();
    CHECK_THROWS_AS((void)param_patches(from, to), std::invalid_argument);
}

TEST_CASE("FR-SIM-07: same_topology ignores parameters, start positions and pins, not the mesh or "
          "the sewing") {
    UuidSource ids(7);
    Model a;
    add_square(a.mesh, ids.next());
    a.params.triangles.resize(2);
    a.params.vertices.resize(4);
    a.constraints.sewing.push_back({0, 2, true});

    Model b = a;
    b.mesh.positions[1] = {0.1F, 0.2F, 0.3F};
    b.mesh.origin = {1.0, 2.0, 3.0};
    b.params.triangles[0].shear = 50.0F;
    b.constraints.pins.push_back({{0, {1.0F, 0.0F, 0.0F}}, {}});
    b.constraints.frozen.assign(4, 1);
    CHECK(same_topology(a, b));

    Model c = a;
    c.mesh.pattern_mm[2] = {10.0, 11.0};
    CHECK_FALSE(same_topology(a, c));
    Model d = a;
    d.constraints.sewing[0].welded = false;
    CHECK_FALSE(same_topology(a, d));
    Model e = a;
    e.mesh.triangles[1] = {0, 3, 2};
    CHECK_FALSE(same_topology(a, e));
    Model f = a;
    f.mesh.layers = {1};
    CHECK_FALSE(same_topology(a, f));
}

TEST_CASE("FR-SIM-07, D8: transfer_positions keeps unchanged pieces, interpolates changed ones "
          "through pattern points and starts new ones where they start") {
    UuidSource ids(11);
    const Uuid kept = ids.next();
    const Uuid changed = ids.next();
    const Uuid added = ids.next();

    SimMesh from;
    add_square(from, kept);
    add_square(from, changed);
    std::vector<Vec3f> positions(from.pattern_mm.size());
    for (std::size_t v = 0; v < positions.size(); ++v) {
        positions[v] = affine(from.pattern_mm[v]);
    }
    // The kept piece is somewhere no affine map puts it, so a copy is told from an interpolation.
    positions[1] = {9.0F, -4.0F, 2.5F};

    SimMesh to;
    to.origin = {0.1, 0.2, 0.3};
    add_square(to, kept);
    // Inside the old square, on its diagonal, and outside it on two sides (taking the nearest
    // point of the square).
    add_square(to, changed, {{3.0, 4.0}, {5.0, 5.0}, {12.0, 4.0}, {-2.0, 13.0}});
    add_square(to, added);
    for (std::uint32_t v = to.piece_vertex_offset[2]; v < to.piece_vertex_offset[3]; ++v) {
        to.positions[v] = {0.01F * static_cast<float>(v), 0.5F, -0.25F};
    }

    const std::vector<Vec3f> out = transfer_positions(from, positions, to);
    REQUIRE(out.size() == to.positions.size());
    for (std::uint32_t v = 0; v < 4; ++v) {
        CHECK(out[v] == positions[v]); // exactly
    }
    for (std::uint32_t v = to.piece_vertex_offset[1]; v < to.piece_vertex_offset[2]; ++v) {
        CAPTURE(v);
        const Vec2 p = to.pattern_mm[v];
        check_near(out[v], affine({std::clamp(p.x, 0.0, 10.0), std::clamp(p.y, 0.0, 10.0)}));
    }
    for (std::uint32_t v = to.piece_vertex_offset[2]; v < to.piece_vertex_offset[3]; ++v) {
        const Vec3f& p = to.positions[v];
        check_near(out[v], {static_cast<float>(0.1 + p.x), static_cast<float>(0.2 + p.y),
                            static_cast<float>(0.3 + p.z)});
    }

    positions.pop_back();
    CHECK_THROWS_AS((void)transfer_positions(from, positions, to), std::invalid_argument);
}
