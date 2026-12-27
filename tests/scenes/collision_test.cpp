// Cloth-cloth and self-collision (FR-SIM-04, FR-SIM-05, FR-SEW-10; ADR 0008; M3 criteria C8, C13,
// C14, C16), headless on the CPU solver (D22). Cloth that folds onto itself or lands on other
// cloth never passes through it: an exact count of cloth edges crossing cloth triangles
// (scene::crossings) stays at zero at every frame.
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
#include <cstdlib>
#include <limits>
#include <memory>
#include <numbers>
#include <thread>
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

sim::ColliderSet with_body(sim::BodyMesh mesh) {
    sim::ColliderSet colliders;
    colliders.body = std::make_shared<const sim::BodyMesh>(std::move(mesh));
    return colliders;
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
    scene::Scene s = scene::satin_strip();
    std::vector<std::uint8_t> top;
    const std::vector<sim::Vec3f> folded = scene::folded_strip(s, top);
    s.solver->writePositions(folded);
    REQUIRE(scene::crossings(s.sim.mesh, folded) == 0U);
    sim::ColliderSet floor;
    floor.planes.push_back({{0.0F, 1.0F, 0.0F}, 0.0});
    s.solver->setColliders(floor);
    std::uint32_t most_pairs = 0;
    std::size_t worst = 0;
    for (int f = 0; f < 60; ++f) {
        s.solver->step(frame, normal_step());
        most_pairs = std::max(most_pairs, s.solver->stats().vertex_triangle_pairs);
        worst = std::max(worst, scene::crossings(s.sim.mesh, s.positions()));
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
    scene::Scene s = scene::two_sheets(30.0, 1);
    std::size_t worst = 0;
    std::uint32_t most_pairs = 0;
    for (int f = 0; f < 90; ++f) {
        s.solver->step(frame, normal_step());
        most_pairs = std::max(most_pairs, s.solver->stats().vertex_triangle_pairs);
        worst = std::max(worst, scene::crossings(s.sim.mesh, s.positions()));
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

TEST_CASE("FR-SIM-04: a sheet twisted between its pinned ends wraps round itself without crossing "
          "(M3 C8)") {
    // A 120 x 300 mm satin strip hangs between pins along its top and bottom edges. The bottom
    // edge turns two and a half times about the strip's middle in 5 s, and is held for 1 s.
    UuidSource ids(79);
    pattern::Project project;
    project.pieces.push_back(piece(ids, "Strip", 120.0, 300.0));
    const Uuid strip = project.pieces[0].id;
    const fabric::Preset* satin = fabric::find_preset("satin");
    REQUIRE(satin != nullptr);
    scene::cut_all_from(ids, project, satin->fabric.parameters);
    scene::place(project, strip, {0.0, 1000.0, 0.0});
    constexpr int along = 12; // pins every 10 mm
    std::vector<double> across;
    for (int k = 0; k <= along; ++k) {
        const double u = 120.0 * k / along;
        across.push_back(u - 60.0);
        project.pins.push_back({ids.next(), {strip, {u, 300.0}}, std::nullopt});
    }
    for (const double u : across) {
        project.pins.push_back({ids.next(), {strip, {u + 60.0, 0.0}}, std::nullopt});
    }
    scene::Scene s = scene::make_scene(project, 10.0);
    sim::ConstraintSet constraints = s.sim.constraints;
    REQUIRE(constraints.pins.size() == 2 * across.size());
    std::size_t worst = 0;
    std::uint32_t most_pairs = 0;
    for (int f = 1; f <= 180; ++f) {
        const double angle = 5.0 * std::numbers::pi * std::min(1.0, f / 150.0);
        // Shorter as it twists, as a rope is.
        const double lift = 0.06 * std::min(1.0, f / 150.0);
        for (std::size_t k = 0; k < across.size(); ++k) {
            const double r = 1e-3 * across[k];
            constraints.pins[across.size() + k].target = {r * std::cos(angle), 0.85 + lift,
                                                          r * std::sin(angle)};
        }
        s.solver->updateConstraints(constraints);
        s.solver->step(frame, normal_step());
        most_pairs = std::max(most_pairs, s.solver->stats().vertex_triangle_pairs);
        if (f % 10 == 0) {
            worst = std::max(worst, scene::crossings(s.sim.mesh, s.positions()));
        }
    }
    const auto x = s.positions();
    double narrowest = std::numeric_limits<double>::infinity();
    for (double y = 0.92; y < 1.08; y += 0.02) {
        double reach = 0.0;
        for (const sim::Vec3f& p : x) {
            if (std::abs(p.y - y) < 0.01) {
                reach = std::max(reach, std::hypot(double{p.x}, double{p.z}));
            }
        }
        narrowest = std::min(narrowest, reach);
    }
    std::printf("twisted strip: %zu vertices, narrowest %.1f mm from its axis, up to %u "
                "vertex-triangle pairs, worst crossings %zu\n",
                x.size(), 1e3 * narrowest, most_pairs, worst);
    CHECK(narrowest < 0.045); // from 60 mm: it has rolled up on itself
    CHECK(most_pairs > 0U);
    CHECK(worst == 0U);
}

TEST_CASE("NFR-QUAL-03: two sheets in contact hash the same on two runs of four threads "
          "(M3 C16)") {
    std::uint64_t h[2] = {0, 0};
    for (auto& value : h) {
        scene::Scene s = scene::two_sheets(30.0, 4);
        for (int f = 0; f < 30; ++f) {
            s.solver->step(frame, normal_step());
        }
        REQUIRE(s.solver->stats().vertex_triangle_pairs > 0U);
        value = scene::hash(s.positions());
    }
    CHECK(h[0] == h[1]);
}

TEST_CASE("FR-SIM-05, FR-SEW-10: a higher layer started 6 mm under a lower one is pushed out over "
          "it (M3 C13)") {
    // Piece 0 is layer 1 by its placement, and starts below piece 1, layer 0.
    pattern::Project project = scene::two_sheets(6.0, 1).project;
    for (pattern::Placement& placement : project.scene.placements) {
        placement.layer = placement.piece == project.pieces[0].id ? 1 : 0;
    }
    // Whether the two layers hook through each other on the way is chance: of five starts a float32
    // step or two apart, four once stayed hooked for good (ADR 0008). So several starts.
    struct Run {
        int nudge = 0; // float32 steps in x
        double above = 0.0;
        std::size_t crossed = 0;
    };
    std::vector<Run> runs{{0}, {1}, {-1}, {2}};
    const auto drape = [&project](Run& run) {
        scene::Scene s = scene::make_scene(project, draft_h(), 1);
        sim::ColliderSet colliders;
        colliders.spheres.push_back({{0.0, 0.0, 0.0}, 0.15});
        s.solver->setColliders(colliders);
        std::vector<sim::Vec3f> x = s.positions();
        for (sim::Vec3f& p : x) {
            for (int k = 0; k < std::abs(run.nudge); ++k) {
                p.x = std::nextafter(p.x, run.nudge > 0 ? 1.0F : -1.0F);
            }
        }
        s.solver->writePositions(x);
        // Crossings are expected while the outer layer passes through; once out, none.
        for (int f = 0; f < 90; ++f) {
            s.solver->step(frame, normal_step());
            if (f >= 30) {
                run.crossed = std::max(run.crossed, scene::crossings(s.sim.mesh, s.positions()));
            }
        }
        x = s.positions();
        run.above = surface_gap(s, 1, x[nearest(s, 0, 200.0, 200.0)], x).above;
    };
    REQUIRE(scene::make_scene(project, draft_h(), 1).sim.mesh.layers ==
            std::vector<std::uint8_t>{1, 0});
    std::vector<std::thread> threads;
    for (Run& run : runs) {
        threads.emplace_back([&drape, &run] { drape(run); });
    }
    for (std::thread& t : threads) {
        t.join();
    }
    for (const Run& run : runs) {
        CAPTURE(run.nudge);
        std::printf("layers, start moved %d float32 steps: the outer layer's centre %.2f mm above "
                    "the inner layer, at most %zu crossings after 1 s\n",
                    run.nudge, 1e3 * run.above, run.crossed);
        CHECK(run.above > 0.0003);
        CHECK(run.crossed == 0U);
    }
}

TEST_CASE("FR-SIM-04, FR-SEW-10: a lower layer placed wrong side out, as a pleat's under layer "
          "or a facing is, keeps the higher layer outside it on a body (ADR 0008)") {
    // The two sheets in order, 6 mm apart, the upper one the higher layer, and the lower one
    // turned over, its right side towards the ball, which is a body mesh. Judged by its normal
    // alone, the lower sheet's outside would be its underside and each sheet would belong under
    // the other; its outside is the side away from the body.
    pattern::Project project = scene::two_sheets(6.0, 1).project;
    for (pattern::Placement& placement : project.scene.placements) {
        const bool lower = placement.piece == project.pieces[0].id;
        placement.layer = lower ? 0 : 1;
        if (lower) {
            placement.rotation_deg = {90.0, 0.0, 0.0};
        }
    }
    scene::Scene s = scene::make_scene(project, draft_h(), 1);
    REQUIRE(s.sim.mesh.layers == std::vector<std::uint8_t>{0, 1});
    Message error;
    const std::optional<sim::ColliderSet> colliders =
        sim::body_colliders(scene::ball_body(0.15), error);
    REQUIRE(colliders.has_value());
    s.solver->setColliders(*colliders);
    // Crossings while the sheets fold over the ball, and once the drape has formed (the last
    // 1.5 s).
    std::size_t passing = 0;
    std::size_t crossed = 0;
    for (int f = 0; f < 90; ++f) {
        s.solver->step(frame, normal_step());
        const std::size_t now = scene::crossings(s.sim.mesh, s.positions());
        std::size_t& worst = f < 45 ? passing : crossed;
        worst = std::max(worst, now);
    }
    const auto x = s.positions();
    const Gap gap = surface_gap(s, 0, x[nearest(s, 1, 200.0, 200.0)], x);
    std::printf("turned lower layer: the upper layer's centre %.2f mm above it; at most %zu "
                "crossings in the first 1.5 s and %zu in the last\n",
                1e3 * gap.above, passing, crossed);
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
    const sim::BodyMesh rest = scene::ball_body(0.06);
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
        worst = std::max(worst, scene::crossings(s.sim.mesh, x));
    }
    std::printf("swept ball: least signed distance %.2f mm, sheet centre pushed %.1f mm, worst "
                "crossings %zu\n",
                1e3 * least, 1e3 * pushed, worst);
    CHECK(least > -0.001); // no vertex more than 1 mm into the moving ball
    CHECK(pushed > 0.1F);  // the ball carried the sheet's centre forward
    CHECK(worst == 0U);
}

// The body's vertices hold up the innermost sheet, not only whichever is nearest: once the inner
// one gave a little, they held the outer sheet alone and the ball sank 12 mm through the inner.
TEST_CASE("FR-SIM-03, FR-SIM-04: a ball pressed down into stacked sheets stays out of each") {
    UuidSource ids(75);
    pattern::Project project;
    for (int k = 0; k < 3; ++k) {
        project.pieces.push_back(piece(ids, "Sheet", 400.0, 400.0));
        lay_flat(project, project.pieces.size() - 1, {0.0, 1000.0 - 2.0 * k, 0.0});
        project.scene.placements.back().layer = k; // the ball's side is the wearer's
        for (const double u : {5.0, 200.0, 395.0}) {
            for (const double v : {5.0, 200.0, 395.0}) {
                if (u != 200.0 || v != 200.0) {
                    project.pins.push_back(
                        {ids.next(), {project.pieces.back().id, {u, v}}, std::nullopt});
                }
            }
        }
    }
    scene::Scene s = scene::make_scene(project, draft_h());
    const sim::BodyMesh rest = scene::ball_body(0.06);
    const sim::StepSettings draft = sim::quality_preset(pattern::Quality::draft).step;
    double least = std::numeric_limits<double>::infinity();
    std::size_t worst = 0;
    // Down 180 mm in 2 s, from just above the sheets, until they are stretched tight.
    for (int f = 0; f <= 60; ++f) {
        sim::BodyMesh moved = rest;
        for (sim::Vec3f& p : moved.positions) {
            p.y += 1.065F - 0.003F * static_cast<float>(f);
        }
        const sim::BodyDistance distance(moved);
        s.solver->setColliders(with_body(std::move(moved)));
        s.solver->step(frame, draft);
        const auto x = s.positions();
        for (const sim::Vec3f& p : x) {
            least = std::min(least, distance.signed_distance({p.x, p.y, p.z}));
        }
        worst = std::max(worst, scene::crossings(s.sim.mesh, x));
    }
    std::printf("ball into stacked sheets: least signed distance %.2f mm, worst crossings %zu\n",
                1e3 * least, worst);
    CHECK(least > -0.001); // no vertex more than 1 mm into the ball
    CHECK(worst == 0U);
}

TEST_CASE("FR-SIM-03: a body that stops moving stops dragging the cloth on it") {
    // A sheet draped over a ball, which slides 30 mm sideways in half a second and stops. The
    // sheet stays where it comes to rest; friction against the last motion would carry it off
    // the ball at 60 mm/s.
    UuidSource ids(83);
    pattern::Project project;
    project.pieces.push_back(piece(ids, "Sheet", 300.0, 300.0));
    lay_flat(project, 0, {0.0, 155.0, 0.0});
    scene::Scene s = scene::make_scene(project, draft_h());
    sim::BodyMesh ball = scene::ball_body(0.15);
    s.solver->setColliders(with_body(ball));
    for (int f = 0; f < 45; ++f) {
        s.solver->step(frame, normal_step());
    }
    for (int f = 0; f < 15; ++f) {
        for (sim::Vec3f& p : ball.positions) {
            p.x += 0.002F;
        }
        s.solver->setColliders(with_body(ball));
        s.solver->step(frame, normal_step());
    }
    const auto middle = [&] {
        double sum = 0.0;
        const auto x = s.positions();
        for (const sim::Vec3f& p : x) {
            sum += p.x;
        }
        return sum / static_cast<double>(x.size());
    };
    for (int f = 0; f < 45; ++f) { // the swing dies down
        s.solver->step(frame, normal_step());
    }
    const double stopped = middle();
    for (int f = 0; f < 60; ++f) {
        s.solver->step(frame, normal_step());
    }
    const double crept = middle() - stopped;
    std::printf("stopped ball: the sheet's middle moved %.3f mm in the 2 s after they settled\n",
                1e3 * crept);
    CHECK(std::abs(crept) < 0.005);
}

TEST_CASE("FR-SIM-05, FR-SEW-10: pull out of the body keeps layers in order: two layered sheets "
          "pushed through the body come out with the higher layer outside, uncrossed (M3 C14)") {
    // Two calico sheets laid flat through the top of a ball of radius 150 mm: the lower (layer
    // 0) 30 mm below its top, the upper (layer 1) 5 mm above the lower.
    UuidSource ids(79);
    pattern::Project project;
    project.pieces.push_back(piece(ids, "Lower", 400.0, 400.0));
    project.pieces.push_back(piece(ids, "Upper", 400.0, 400.0));
    lay_flat(project, 0, {0.0, 120.0, 0.0});
    lay_flat(project, 1, {0.0, 125.0, 0.0});
    project.scene.placements[1].layer = 1;
    const scene::Scene s = scene::make_scene(project, draft_h());
    const sim::BodyDistance body(scene::ball_body(0.15));
    std::vector<sim::Vec3f> x = s.positions();
    REQUIRE(scene::crossings(s.sim.mesh, x) == 0U);
    std::array<std::size_t, 2> inside_count{};
    for (std::size_t v = 0; v < x.size(); ++v) {
        const bool inside = body.signed_distance({x[v].x, x[v].y, x[v].z}) < 0.0;
        inside_count[v < s.sim.mesh.piece_vertex_offset[1] ? 0 : 1] += inside ? 1 : 0;
    }
    REQUIRE(inside_count[0] > 0U);
    REQUIRE(inside_count[1] > 0U);

    const double min_contact = normal_step().min_contact_distance;
    const std::size_t moved = sim::pull_out_of_body(body, s.sim, min_contact, x);
    // Each vertex's offset is its cloth-body contact distance r (calico's thickness or the
    // floor), plus for the upper sheet the layer gap of 2 r. The two sheets are meshed alike,
    // so vertex i of one lies over vertex i of the other.
    const double r = std::max(static_cast<double>(s.sim.params.vertices[0].thickness), min_contact);
    const std::uint32_t n = s.sim.mesh.piece_vertex_offset[1];
    REQUIRE(2 * n == x.size());
    double least = std::numeric_limits<double>::infinity();
    double least_apart = std::numeric_limits<double>::infinity();
    for (std::uint32_t v = 0; v < n; ++v) {
        const double lower = body.signed_distance({x[v].x, x[v].y, x[v].z});
        const double upper = body.signed_distance({x[n + v].x, x[n + v].y, x[n + v].z});
        least = std::min({least, lower, upper});
        least_apart = std::min(least_apart, upper - lower);
    }
    const std::size_t crossed = scene::crossings(s.sim.mesh, x);
    std::printf("layered pull-out: %zu and %zu vertices inside, %zu moved; nearest the body %.3f "
                "mm; the upper sheet at least %.3f mm further out; %zu crossings\n",
                inside_count[0], inside_count[1], moved, 1e3 * least, 1e3 * least_apart, crossed);
    CHECK(moved >= inside_count[0] + inside_count[1]);
    CHECK(least == doctest::Approx(r).epsilon(0.01)); // the deepest vertex lands at its offset
    CHECK(least_apart > 0.0);                         // the higher layer stays outside
    CHECK(crossed == 0U);
}

TEST_CASE("FR-SIM-04, FR-SEW-10: a lined panel whose shell and lining are each seamed down the "
          "middle and sewn together at the hem keeps the shell's seam on the lining") {
    // The shell (layer 1) and the lining (layer 0) are each two 150 x 300 mm calico halves sewn
    // edge to edge down the middle, the shell laid 5 mm over the lining with the two middle
    // seams one over the other, and the shell's hem sewn to the lining's. Draped over a ball of
    // radius 150 mm, the shell's middle seam lies on the lining's: the two seams are joined
    // only through the hem, 150 mm away along the cloth, so they collide like any other cloth.
    UuidSource ids(83);
    pattern::Project project;
    for (const char* name : {"Shell left", "Shell right", "Lining left", "Lining right"}) {
        project.pieces.push_back(piece(ids, name, 150.0, 300.0));
    }
    const auto& p = project.pieces;
    const auto whole = [](const pattern::Piece& piece, std::size_t e) {
        return pattern::SeamRun{piece.id, {piece.outline[e].id, 0.0}, {piece.outline[e].id, 1.0}};
    };
    project.seams.push_back(scene::edge_seam(ids, p[0], 1, p[1], 3));
    project.seams.push_back(scene::edge_seam(ids, p[2], 1, p[3], 3));
    project.seams.push_back({ids.next(), {whole(p[0], 0)}, {whole(p[2], 0)}});
    project.seams.push_back({ids.next(), {whole(p[1], 0)}, {whole(p[3], 0)}});
    lay_flat(project, 0, {-75.0, 160.0, 0.0});
    lay_flat(project, 1, {75.0, 160.0, 0.0});
    lay_flat(project, 2, {-75.0, 155.0, 0.0});
    lay_flat(project, 3, {75.0, 155.0, 0.0});
    project.scene.placements[0].layer = 1;
    project.scene.placements[1].layer = 1;
    scene::Scene s = scene::make_scene(project, draft_h());
    s.solver->setColliders(scene::two_sheets_ball());
    const auto& sewing = s.sim.constraints.sewing;
    REQUIRE(scene::crossings(s.sim.mesh, s.positions(), sewing) == 0U);
    std::size_t worst = 0;
    for (int f = 0; f < 60; ++f) {
        s.solver->step(frame, normal_step());
        worst = std::max(worst, scene::crossings(s.sim.mesh, s.positions(), sewing));
    }
    // Over the top of the ball, where the cloth is nearly level, every shell vertex rests on
    // the lining, more than 0.2 mm above it (the contact distance is 0.5 mm).
    const auto x = s.positions();
    const std::uint32_t lining = s.sim.mesh.piece_vertex_offset[2];
    std::size_t under = 0;
    std::size_t over_top = 0;
    double lowest = std::numeric_limits<double>::infinity();
    for (std::uint32_t v = 0; v < lining; ++v) {
        if (std::hypot(x[v].x, x[v].z) > 0.075) {
            continue;
        }
        const Gap left = surface_gap(s, 2, x[v], x);
        const Gap right = surface_gap(s, 3, x[v], x);
        const double above = left.distance < right.distance ? left.above : right.above;
        ++over_top;
        lowest = std::min(lowest, above);
        under += above > 0.0002 ? 0 : 1;
    }
    std::printf("lined panel: %zu shell vertices over the top of the ball, %zu not resting on "
                "the lining, the lowest %.2f mm above it; worst crossings %zu\n",
                over_top, under, 1e3 * lowest, worst);
    REQUIRE(over_top > 0U);
    CHECK(under == 0U);
    CHECK(worst == 0U);
}

TEST_CASE("FR-SIM-04, FR-SIM-05: two halves that start through each other at their seam come apart "
          "and close it (ADR 0008)") {
    // Without the pull that shortens the line where they cross, every one of these stays
    // hooked, its seam 0.3 mm to 3 mm open.
    struct Run {
        double overlap_mm = 0.0;
        double tilt_deg = 0.0;
        std::size_t start = 0;
        std::size_t end = 0;
        double gap_m = 0.0;
    };
    std::vector<Run> runs{{16.0, 2.0}, {18.0, 10.0}, {30.0, 10.0}, {100.0, 20.0}};
    std::vector<std::thread> threads;
    for (Run& run : runs) {
        threads.emplace_back([&run] {
            scene::Scene s = scene::crossed_seam(run.overlap_mm, run.tilt_deg, 1);
            s.solver->setColliders(scene::two_sheets_ball());
            const auto count = [&s] {
                return scene::crossings(s.sim.mesh, s.positions(), s.sim.constraints.sewing);
            };
            run.start = count();
            for (int f = 0; f < 60; ++f) {
                s.solver->step(frame, normal_step());
            }
            run.end = count();
            run.gap_m = scene::max_pair_gap(s);
        });
    }
    for (std::thread& t : threads) {
        t.join();
    }
    for (const Run& run : runs) {
        CAPTURE(run.overlap_mm);
        CAPTURE(run.tilt_deg);
        std::printf("crossed seam, %.0f mm over each other, tilted %.0f degrees: %zu crossings at "
                    "the start, %zu after 2 s, the seam %.2f mm open\n",
                    run.overlap_mm, run.tilt_deg, run.start, run.end, 1e3 * run.gap_m);
        CHECK(run.start > 0U);
        CHECK(run.end == 0U);
        CHECK(run.gap_m < 0.001);
    }
}
