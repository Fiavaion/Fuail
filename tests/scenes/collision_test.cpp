// Cloth-cloth and self-collision (FR-SIM-04, FR-SIM-05, FR-SEW-10; ADR 0008; M3 criteria C8, C13,
// C14, C16), headless on the CPU solver (D22). Cloth that folds onto itself or lands on other
// cloth never passes through it: an exact count of cloth edges crossing cloth triangles stays at
// zero at every frame.
#include "collision.hpp"
#include "scene_support.hpp"

#include <fuail/core/fabric.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/sim.hpp>
#include <fuail/core/uuid.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <numbers>
#include <set>
#include <utility>
#include <vector>

namespace {

using namespace fuail;

sim::StepSettings normal_step() {
    return sim::quality_preset(pattern::Quality::normal).step;
}

double draft_h() {
    return sim::quality_preset(pattern::Quality::draft).particle_distance_mm;
}

sim::Vec3d to_d(sim::Vec3f p) {
    return {p.x, p.y, p.z};
}

sim::Vec3d sub(sim::Vec3d a, sim::Vec3d b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}

sim::Vec3d cross(sim::Vec3d a, sim::Vec3d b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

double dot(sim::Vec3d a, sim::Vec3d b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

// Whether segment pq passes through the inside of triangle abc (Möller-Trumbore): a crossing, not
// a touch at an edge or a corner.
bool crosses(sim::Vec3d p, sim::Vec3d q, sim::Vec3d a, sim::Vec3d b, sim::Vec3d c) {
    const sim::Vec3d d = sub(q, p);
    const sim::Vec3d e1 = sub(b, a);
    const sim::Vec3d e2 = sub(c, a);
    const sim::Vec3d s = cross(d, e2);
    const double det = dot(e1, s);
    if (std::abs(det) < 1e-18) {
        return false;
    }
    const sim::Vec3d o = sub(p, a);
    const double u = dot(o, s) / det;
    const sim::Vec3d r = cross(o, e1);
    const double v = dot(d, r) / det;
    const double t = dot(e2, r) / det;
    constexpr double eps = 1e-9;
    return u > eps && v > eps && u + v < 1.0 - eps && t > eps && t < 1.0 - eps;
}

// The number of (cloth edge, cloth triangle) pairs sharing no vertex where the edge passes through
// the triangle. Zero means the cloth does not pass through itself or other cloth.
std::size_t crossings(const sim::SimMesh& mesh, const std::vector<sim::Vec3f>& xf) {
    std::vector<sim::Vec3d> x(xf.size());
    std::transform(xf.begin(), xf.end(), x.begin(), to_d);
    std::set<std::pair<std::uint32_t, std::uint32_t>> edges;
    for (const auto& t : mesh.triangles) {
        for (int k = 0; k < 3; ++k) {
            const std::uint32_t a = t[k];
            const std::uint32_t b = t[(k + 1) % 3];
            edges.emplace(std::min(a, b), std::max(a, b));
        }
    }
    struct Box {
        sim::Vec3d lo, hi;
    };
    std::vector<Box> boxes;
    boxes.reserve(mesh.triangles.size());
    for (const auto& t : mesh.triangles) {
        Box box{x[t[0]], x[t[0]]};
        for (int k = 1; k < 3; ++k) {
            const sim::Vec3d p = x[t[k]];
            box.lo = {std::min(box.lo.x, p.x), std::min(box.lo.y, p.y), std::min(box.lo.z, p.z)};
            box.hi = {std::max(box.hi.x, p.x), std::max(box.hi.y, p.y), std::max(box.hi.z, p.z)};
        }
        boxes.push_back(box);
    }
    std::size_t count = 0;
    for (const auto& [a, b] : edges) {
        const sim::Vec3d p = x[a];
        const sim::Vec3d q = x[b];
        const sim::Vec3d lo{std::min(p.x, q.x), std::min(p.y, q.y), std::min(p.z, q.z)};
        const sim::Vec3d hi{std::max(p.x, q.x), std::max(p.y, q.y), std::max(p.z, q.z)};
        for (std::size_t k = 0; k < mesh.triangles.size(); ++k) {
            const Box& box = boxes[k];
            if (box.lo.x > hi.x || box.hi.x < lo.x || box.lo.y > hi.y || box.hi.y < lo.y ||
                box.lo.z > hi.z || box.hi.z < lo.z) {
                continue;
            }
            const auto& t = mesh.triangles[k];
            if (std::find(t.begin(), t.end(), a) != t.end() ||
                std::find(t.begin(), t.end(), b) != t.end()) {
                continue;
            }
            count += crosses(p, q, x[t[0]], x[t[1]], x[t[2]]) ? 1 : 0;
        }
    }
    return count;
}

// A calico rectangle of w x h mm.
pattern::Piece piece(UuidSource& ids, const char* name, double w, double h) {
    return scene::rectangle(ids, name, 0.0, 0.0, w, h);
}

// Lays piece `index` flat, right side up (its outer normal +Y), its centre at centre_mm.
void lay_flat(pattern::Project& project, std::size_t index, pattern::Point3 centre_mm) {
    scene::place(project, project.pieces[index].id, centre_mm, {-90.0, 0.0, 0.0});
}

// The vertex of piece `index` nearest its pattern point (u, v) mm.
std::uint32_t nearest(const scene::Scene& s, std::size_t index, double u, double v) {
    std::uint32_t best = 0;
    double best_d = std::numeric_limits<double>::infinity();
    for (auto i = s.sim.mesh.piece_vertex_offset[index];
         i < s.sim.mesh.piece_vertex_offset[index + 1]; ++i) {
        const pattern::Vec2 q = s.sim.mesh.pattern_mm[i];
        const double d = std::hypot(q.x - u, q.y - v);
        if (d < best_d) {
            best_d = d;
            best = i;
        }
    }
    return best;
}

// A ball of radius r (m) at the origin as a body mesh, its triangles anticlockwise from outside.
sim::BodyMesh ball(double r) {
    constexpr int rings = 16;
    constexpr int sectors = 32;
    sim::BodyMesh mesh;
    mesh.positions.push_back({0.0F, static_cast<float>(r), 0.0F});
    for (int j = 1; j < rings; ++j) {
        const double polar = std::numbers::pi * j / rings;
        for (int k = 0; k < sectors; ++k) {
            const double a = 2.0 * std::numbers::pi * k / sectors;
            mesh.positions.push_back({static_cast<float>(r * std::sin(polar) * std::cos(a)),
                                      static_cast<float>(r * std::cos(polar)),
                                      static_cast<float>(r * std::sin(polar) * std::sin(a))});
        }
    }
    mesh.positions.push_back({0.0F, static_cast<float>(-r), 0.0F});
    const auto at = [](int j, int k) {
        return static_cast<std::uint32_t>(1 + (j - 1) * sectors + (k % sectors));
    };
    const auto south = static_cast<std::uint32_t>(mesh.positions.size() - 1);
    for (int k = 0; k < sectors; ++k) {
        mesh.triangles.push_back({0, at(1, k + 1), at(1, k)});
        for (int j = 1; j + 1 < rings; ++j) {
            mesh.triangles.push_back({at(j, k), at(j, k + 1), at(j + 1, k)});
            mesh.triangles.push_back({at(j, k + 1), at(j + 1, k + 1), at(j + 1, k)});
        }
        mesh.triangles.push_back({south, at(rings - 1, k), at(rings - 1, k + 1)});
    }
    return mesh;
}

sim::ColliderSet with_body(sim::BodyMesh mesh) {
    sim::ColliderSet colliders;
    colliders.body = std::make_shared<const sim::BodyMesh>(std::move(mesh));
    return colliders;
}

// Two 400 x 400 mm calico sheets laid flat over a ball of radius 150 mm: the lower 30 mm above
// its top, the upper `gap_mm` above the lower. Meshed at Draft.
scene::Scene two_sheets(double gap_mm, unsigned threads) {
    UuidSource ids(67);
    pattern::Project project;
    project.pieces.push_back(piece(ids, "Lower", 400.0, 400.0));
    project.pieces.push_back(piece(ids, "Upper", 400.0, 400.0));
    lay_flat(project, 0, {0.0, 180.0, 0.0});
    lay_flat(project, 1, {0.0, 180.0 + gap_mm, 0.0});
    scene::Scene s = scene::make_scene(project, draft_h(), threads);
    sim::ColliderSet colliders;
    colliders.spheres.push_back({{0.0, 0.0, 0.0}, 0.15});
    s.solver->setColliders(colliders);
    return s;
}

// Where p lies against piece `index`'s surface at positions x: its distance to the nearest
// triangle, m, and the height of p above that nearest point, m.
struct Gap {
    double distance = std::numeric_limits<double>::infinity();
    double above = 0.0;
};

Gap surface_gap(const scene::Scene& s, std::size_t index, sim::Vec3f p,
                const std::vector<sim::Vec3f>& x) {
    using sim::detail::Vd;
    const auto d = [](sim::Vec3f q) { return Vd{q.x, q.y, q.z}; };
    Gap gap;
    for (auto k = s.sim.mesh.piece_triangle_offset[index];
         k < s.sim.mesh.piece_triangle_offset[index + 1]; ++k) {
        const auto& t = s.sim.mesh.triangles[k];
        const Vd a = d(x[t[0]]);
        const Vd b = d(x[t[1]]);
        const Vd c = d(x[t[2]]);
        const sim::detail::TrianglePoint q = sim::detail::closest_on_triangle(d(p), a, b, c);
        const Vd on = q.w[0] * a + q.w[1] * b + q.w[2] * c;
        const double dist = sim::detail::length(d(p) - on);
        if (dist < gap.distance) {
            gap.distance = dist;
            gap.above = p.y - on.y;
        }
    }
    return gap;
}

// FNV-1a over the bytes of every position.
std::uint64_t hash(const std::vector<sim::Vec3f>& x) {
    std::uint64_t h = 1469598103934665603ULL;
    for (const sim::Vec3f& p : x) {
        for (const float c : {p.x, p.y, p.z}) {
            std::uint32_t bits = 0;
            std::memcpy(&bits, &c, sizeof bits);
            for (int b = 0; b < 4; ++b) {
                h ^= (bits >> (8 * b)) & 0xFFU;
                h *= 1099511628211ULL;
            }
        }
    }
    return h;
}

constexpr float frame = 1.0F / 30.0F;

} // namespace

TEST_CASE("ADR 0008: contact bounds do not slow a sheet in free fall") {
    UuidSource ids(61);
    pattern::Project project;
    project.pieces.push_back(piece(ids, "Sheet", 400.0, 400.0));
    lay_flat(project, 0, {0.0, 2000.0, 0.0});
    scene::Scene with = scene::make_scene(project, draft_h());
    scene::Scene without = scene::make_scene(project, draft_h());
    sim::StepSettings off = normal_step();
    off.self_collision = false;
    std::uint32_t detections = 0;
    for (int f = 0; f < 30; ++f) {
        with.solver->step(frame, normal_step());
        without.solver->step(frame, off);
        detections += with.solver->stats().detections;
    }
    const auto a = with.positions();
    const auto b = without.positions();
    double fell_with = 0.0;
    double fell_without = 0.0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        fell_with += 2.0 - a[i].y;
        fell_without += 2.0 - b[i].y;
    }
    fell_with /= static_cast<double>(a.size());
    fell_without /= static_cast<double>(b.size());
    std::printf("free fall: %.1f mm with self-collision, %.1f mm without, %u detections in 30 "
                "frames\n",
                1e3 * fell_with, 1e3 * fell_without, detections);
    CHECK(std::abs(fell_with - fell_without) < 1e-3 * fell_without);
    // One detection a substep: nothing was clamped.
    CHECK(detections == 30U * static_cast<std::uint32_t>(normal_step().substeps));
}

TEST_CASE("FR-SIM-04: a satin strip folded back over itself falls onto itself without passing "
          "through itself (M3 C8)") {
    UuidSource ids(71);
    pattern::Project project;
    project.pieces.push_back(piece(ids, "Strip", 500.0, 100.0));
    const fabric::Preset* satin = fabric::find_preset("satin");
    REQUIRE(satin != nullptr);
    scene::cut_all_from(ids, project, satin->fabric.parameters);
    scene::Scene s = scene::make_scene(project, 10.0);
    // Along its length u: 230 mm flat 1 mm above the floor, a fold of radius 15 mm, and the rest
    // back over the first part 30 mm above it.
    constexpr double flat = 0.23;
    constexpr double radius = 0.015;
    constexpr double floor_gap = 0.001;
    std::vector<sim::Vec3f> folded(s.sim.mesh.positions.size());
    std::vector<std::uint8_t> top(folded.size(), 0);
    for (std::size_t i = 0; i < folded.size(); ++i) {
        const double u = 1e-3 * s.sim.mesh.pattern_mm[i].x;
        const double v = 1e-3 * s.sim.mesh.pattern_mm[i].y;
        double x = u;
        double y = floor_gap;
        if (u > flat + std::numbers::pi * radius) {
            x = flat - (u - flat - std::numbers::pi * radius);
            y = floor_gap + 2.0 * radius;
            top[i] = 1;
        } else if (u > flat) {
            const double a = (u - flat) / radius;
            x = flat + radius * std::sin(a);
            y = floor_gap + radius * (1.0 - std::cos(a));
        }
        folded[i] = {static_cast<float>(x), static_cast<float>(y), static_cast<float>(v)};
    }
    s.solver->writePositions(folded);
    REQUIRE(crossings(s.sim.mesh, folded) == 0U);
    sim::ColliderSet floor;
    floor.planes.push_back({{0.0F, 1.0F, 0.0F}, 0.0});
    s.solver->setColliders(floor);
    std::uint32_t most_pairs = 0;
    std::size_t worst = 0;
    for (int f = 0; f < 60; ++f) {
        s.solver->step(frame, normal_step());
        most_pairs = std::max(most_pairs, s.solver->stats().vertex_triangle_pairs);
        worst = std::max(worst, crossings(s.sim.mesh, s.positions()));
    }
    // The top layer rests on the bottom one: its lowest point over the bottom part.
    const auto x = s.positions();
    float lowest_top = std::numeric_limits<float>::infinity();
    for (std::size_t i = 0; i < x.size(); ++i) {
        if (top[i] != 0 && x[i].x > 0.02F && x[i].x < 0.2F) {
            lowest_top = std::min(lowest_top, x[i].y);
        }
    }
    std::printf("folded strip: %zu vertices, lowest point of the top layer %.2f mm above the "
                "floor after 2 s, up to %u vertex-triangle pairs, worst crossings %zu\n",
                x.size(), 1e3 * lowest_top, most_pairs, worst);
    CHECK(most_pairs > 0U);
    CHECK(worst == 0U);
    // The bottom layer lies at satin's thickness (0.15 mm) on the floor, the top one the contact
    // distance (0.5 mm, the solver's floor) above it.
    CHECK(lowest_top > 0.0005F);
    CHECK(lowest_top < 0.002F);
}

TEST_CASE("FR-SIM-04: two sheets dropped on a ball drape one over the other without crossing "
          "(M3 C8)") {
    scene::Scene s = two_sheets(30.0, 1);
    std::size_t worst = 0;
    std::uint32_t most_pairs = 0;
    for (int f = 0; f < 90; ++f) {
        s.solver->step(frame, normal_step());
        most_pairs = std::max(most_pairs, s.solver->stats().vertex_triangle_pairs);
        worst = std::max(worst, crossings(s.sim.mesh, s.positions()));
    }
    const auto x = s.positions();
    const Gap gap = surface_gap(s, 0, x[nearest(s, 1, 200.0, 200.0)], x);
    std::printf("two sheets: %zu vertices, the upper centre %.2f mm from the lower sheet and %.2f "
                "mm above it, up to %u "
                "vertex-triangle pairs, worst crossings %zu\n",
                x.size(), 1e3 * gap.distance, 1e3 * gap.above, most_pairs, worst);
    CHECK(most_pairs > 0U);
    CHECK(worst == 0U);
    CHECK(gap.above > 0.0);       // the upper sheet on top
    CHECK(gap.distance > 0.0003); // about the contact distance (0.5 mm) apart
    CHECK(gap.distance < 0.002);  // and resting on it
}

TEST_CASE("NFR-QUAL-03: two sheets in contact hash the same on two runs of four threads "
          "(M3 C16)") {
    std::uint64_t h[2] = {0, 0};
    for (auto& value : h) {
        scene::Scene s = two_sheets(30.0, 4);
        for (int f = 0; f < 30; ++f) {
            s.solver->step(frame, normal_step());
        }
        REQUIRE(s.solver->stats().vertex_triangle_pairs > 0U);
        value = hash(s.positions());
    }
    CHECK(h[0] == h[1]);
}

TEST_CASE("FR-SIM-05, FR-SEW-10: a higher layer started 6 mm under a lower one is pushed out over "
          "it (M3 C13)") {
    // Piece 0 is layer 1 by its placement, and starts below piece 1, layer 0.
    pattern::Project project = two_sheets(6.0, 1).project;
    for (pattern::Placement& placement : project.scene.placements) {
        placement.layer = placement.piece == project.pieces[0].id ? 1 : 0;
    }
    scene::Scene s = scene::make_scene(project, draft_h(), 1);
    REQUIRE(s.sim.mesh.layers == std::vector<std::uint8_t>{1, 0});
    sim::ColliderSet colliders;
    colliders.spheres.push_back({{0.0, 0.0, 0.0}, 0.15});
    s.solver->setColliders(colliders);
    // Crossings are expected while the outer layer passes through; once out, none.
    std::size_t crossed = 0;
    for (int f = 0; f < 90; ++f) {
        s.solver->step(frame, normal_step());
        if (f >= 30) {
            crossed = std::max(crossed, crossings(s.sim.mesh, s.positions()));
        }
    }
    const auto x = s.positions();
    const Gap gap = surface_gap(s, 1, x[nearest(s, 0, 200.0, 200.0)], x);
    std::printf("layers: the outer layer's centre %.2f mm above the inner layer, at most %zu "
                "crossings after 1 s\n",
                1e3 * gap.above, crossed);
    CHECK(gap.above > 0.0003);
    CHECK(crossed == 0U);
}

TEST_CASE("FR-SIM-03: a ball swept through a hanging sheet pushes it aside and stays out of it") {
    UuidSource ids(73);
    pattern::Project project;
    project.pieces.push_back(piece(ids, "Curtain", 300.0, 300.0));
    scene::place(project, project.pieces[0].id, {0.0, 1000.0, 0.0});
    project.pins.push_back({ids.next(), {project.pieces[0].id, {5.0, 295.0}}, std::nullopt});
    project.pins.push_back({ids.next(), {project.pieces[0].id, {295.0, 295.0}}, std::nullopt});
    scene::Scene s = scene::make_scene(project, draft_h());
    const sim::BodyMesh rest = ball(0.06);
    // Hang for a second, then sweep the ball from 150 mm behind to 150 mm in front of the sheet,
    // through its centre, at 0.3 m/s.
    for (int f = 0; f < 30; ++f) {
        s.solver->step(frame, normal_step());
    }
    double least = std::numeric_limits<double>::infinity();
    float pushed = -1.0F;
    std::size_t worst = 0;
    const std::uint32_t centre = nearest(s, 0, 150.0, 150.0);
    for (int f = 0; f <= 30; ++f) {
        sim::BodyMesh moved = rest;
        const float z = -0.15F + 0.01F * static_cast<float>(f);
        for (sim::Vec3f& p : moved.positions) {
            p.y += 1.0F;
            p.z += z;
        }
        const sim::BodyDistance distance(moved);
        s.solver->setColliders(with_body(std::move(moved)));
        s.solver->step(frame, normal_step());
        const auto x = s.positions();
        for (const sim::Vec3f& p : x) {
            least = std::min(least, distance.signed_distance({p.x, p.y, p.z}));
        }
        pushed = std::max(pushed, x[centre].z);
        worst = std::max(worst, crossings(s.sim.mesh, x));
    }
    std::printf("swept ball: least signed distance %.2f mm, sheet centre pushed %.1f mm, worst "
                "crossings %zu\n",
                1e3 * least, 1e3 * pushed, worst);
    CHECK(least > -0.001); // no vertex more than 1 mm into the moving ball
    CHECK(pushed > 0.1F);  // the ball carried the sheet's centre forward
    CHECK(worst == 0U);
}

TEST_CASE("FR-SIM-05: pull out of the body moves only points deeper than the depth, to the "
          "clearance outside (M3 C14)") {
    const sim::BodyDistance body(ball(0.1));
    std::vector<sim::Vec3f> points = {
        {0.0F, 0.0F, 0.03F},  // 70 mm inside
        {0.0F, 0.095F, 0.0F}, // 5 mm inside: shallower than the depth
        {0.2F, 0.0F, 0.0F},   // outside
    };
    const std::vector<sim::Vec3f> before = points;
    const std::size_t moved = sim::pull_out_of_body(body, points, 0.02, 0.001);
    CHECK(moved == 1U);
    const double out = body.signed_distance({points[0].x, points[0].y, points[0].z});
    CHECK(out == doctest::Approx(0.001).epsilon(0.01));
    CHECK(points[1] == before[1]);
    CHECK(points[2] == before[2]);
}
