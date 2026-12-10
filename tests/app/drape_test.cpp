// Draping in the app, headless (M2 criteria C9 and C13; FR-SIM-06, FR-SIM-08, FR-SIM-11, ADR
// 0005): a small sewn garment dropped over the built-in body, played, paused and reset; a point
// grabbed and pulled; a pin and a frozen piece taken up by a running drape; the 3D camera's rays.
#include "editor/camera.hpp"
#include "editor/drape.hpp"
#include "editor/editor.hpp"

#include <fuail/core/commands.hpp>
#include <fuail/core/sim.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <string>
#include <utility>
#include <vector>

using namespace fuail;
using namespace fuail::app::editor;

namespace {

// Two 350 x 250 mm calico pieces laid flat, side by side front to back, welded along the edge where
// they meet (x along the body's width, the seam at z = 0), 1868 mm up: above the built-in body's
// head (about 1838 mm), so they fall onto it and drape like a cloth thrown over it.
constexpr const char* garment_script[] = {
    R"({"id": "a0000000-0000-4000-8000-000000000001", "name": "Front", "origin": [0, 0],
        "width": 350, "height": 250,
        "node_ids": ["a0000000-0000-4000-8000-000000000010", "a0000000-0000-4000-8000-000000000011",
                     "a0000000-0000-4000-8000-000000000012", "a0000000-0000-4000-8000-000000000013"]})",
    R"({"id": "b0000000-0000-4000-8000-000000000001", "name": "Back", "origin": [400, 0],
        "width": 350, "height": 250,
        "node_ids": ["b0000000-0000-4000-8000-000000000010", "b0000000-0000-4000-8000-000000000011",
                     "b0000000-0000-4000-8000-000000000012", "b0000000-0000-4000-8000-000000000013"]})",
};

const Uuid front_id = *Uuid::parse("a0000000-0000-4000-8000-000000000001");
const Uuid back_id = *Uuid::parse("b0000000-0000-4000-8000-000000000001");

void run(pattern::Document& doc, std::string_view name, const std::string& args) {
    const std::optional<Message> error = doc.run(name, args);
    const std::string what = std::string(name) + ": " + (error ? error->key : "");
    REQUIRE_MESSAGE(!error, what);
}

pattern::Document garment() {
    pattern::Document doc;
    for (const char* args : garment_script) {
        run(doc, "piece.create_rectangle", args);
    }
    // Front's top edge (the one from node 2) to Back's bottom edge (from node 0), end to end.
    run(doc, "seam.create", R"({"id": "c0000000-0000-4000-8000-000000000001",
        "a": [{"piece": "a0000000-0000-4000-8000-000000000001",
               "from": {"edge": "a0000000-0000-4000-8000-000000000012", "fraction": 0},
               "to": {"edge": "a0000000-0000-4000-8000-000000000012", "fraction": 1}}],
        "b": [{"piece": "b0000000-0000-4000-8000-000000000001",
               "from": {"edge": "b0000000-0000-4000-8000-000000000010", "fraction": 0},
               "to": {"edge": "b0000000-0000-4000-8000-000000000010", "fraction": 1},
               "reversed": true}]})");
    run(doc, "seam.set_welded",
        R"({"seam": "c0000000-0000-4000-8000-000000000001", "welded": true})");
    // Rotated -90 degrees about X: pattern +y runs to world -z and the right side faces up.
    run(doc, "piece.place",
        R"({"piece": "a0000000-0000-4000-8000-000000000001", "position_mm": [0, 1868, 125],
            "rotation_deg": [-90, 0, 0]})");
    run(doc, "piece.place",
        R"({"piece": "b0000000-0000-4000-8000-000000000001", "position_mm": [0, 1868, -125],
            "rotation_deg": [-90, 0, 0]})");
    run(doc, "scene.set_simulation", R"({"quality": "draft", "solver": "cpu"})");
    return doc;
}

ActiveSolver cpu_solver(const pattern::Project& /*project*/, const sim::Model& model) {
    ActiveSolver active{sim::make_cpu_solver(), "app.drape.solver_cpu", std::nullopt};
    active.solver->build(model.mesh, model.params, model.constraints);
    return active;
}

double distance(Vec3d a, Vec3d b) {
    return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) +
                     (a.z - b.z) * (a.z - b.z));
}

// A ray straight down onto the garment at (x, z), m.
Ray down_at(double x, double z) {
    return {{x, 3.0, z}, {0.0, -1.0, 0.0}};
}

} // namespace

TEST_CASE("C13, FR-SIM-06: a sewn garment drapes on the body; play, pause and reset") {
    pattern::Document doc = garment();
    Drape drape;
    drape.sync(doc.project(), {});
    CHECK(drape.state() == DrapeState::stopped);
    CHECK_FALSE(drape.error());
    REQUIRE_FALSE(drape.positions().empty());
    CHECK_FALSE(drape.body().triangles.empty());
    const std::vector<sim::Vec3f> start = drape.positions();
    for (const sim::Vec3f& p : start) {
        CHECK(std::abs(p.y - 1.868F) < 1e-3F); // where the placements put them
    }

    REQUIRE(drape.play(cpu_solver));
    CHECK(drape.state() == DrapeState::playing);
    CHECK(std::string(drape.solver_name_key()) == "app.drape.solver_cpu");
    for (int f = 0; f < 45; ++f) {
        drape.advance();
    }
    const std::optional<sim::SolverStats> stats = drape.stats();
    REQUIRE(stats);
    CHECK(std::abs(stats->simulated_s - 1.5) < 1e-6);
    // Fallen onto the head: the middle of the garment rests on it, the edges hang lower.
    float lowest = 10.0F;
    for (const sim::Vec3f& p : drape.positions()) {
        REQUIRE(std::isfinite(p.x));
        REQUIRE(std::isfinite(p.y));
        REQUIRE(std::isfinite(p.z));
        lowest = std::min(lowest, p.y);
    }
    const std::optional<ClothHit> top = drape.pick(down_at(0.0, 0.0));
    REQUIRE(top);
    MESSAGE("middle of the garment at y = " << top->world.y << " m; lowest point " << lowest);
    CHECK(top->world.y > 1.668);
    CHECK(top->world.y < 1.858);
    CHECK(lowest < top->world.y - 0.1);
    Message error;
    const auto body = sim::scene_colliders(doc.project().scene.body, {}, error);
    REQUIRE(body);
    const sim::BodyDistance distance(*body->body);
    for (const sim::Vec3f& p : drape.positions()) {
        CHECK(distance.signed_distance({p.x, p.y, p.z}) > -1e-3);
    }

    // Paused, nothing moves; played again, it carries on.
    drape.pause();
    CHECK(drape.state() == DrapeState::paused);
    const std::vector<sim::Vec3f> paused = drape.positions();
    drape.advance();
    CHECK(drape.positions() == paused);
    REQUIRE(drape.play(cpu_solver));
    drape.advance();
    CHECK(drape.stats()->simulated_s > stats->simulated_s);

    // Reset: back to the start, with no solver.
    drape.reset();
    CHECK(drape.state() == DrapeState::stopped);
    CHECK(drape.positions() == start);
    CHECK_FALSE(drape.stats());
}

TEST_CASE("C9, FR-SIM-06: a grabbed point follows the target while held") {
    pattern::Document doc = garment();
    Drape drape;
    drape.sync(doc.project(), {});
    CHECK_FALSE(drape.grab(*drape.pick(down_at(0.05, 0.05)))); // not while stopped
    REQUIRE(drape.play(cpu_solver));
    for (int f = 0; f < 15; ++f) {
        drape.advance();
    }
    const std::optional<ClothHit> hit = drape.pick(down_at(0.12, 0.15));
    REQUIRE(hit);
    CHECK(hit->point.piece == front_id);
    REQUIRE(drape.grab(*hit));
    // Up 80 mm and 60 mm out to the side: away from where the cloth would go by itself.
    const Vec3d target{hit->world.x + 0.06, hit->world.y + 0.08, hit->world.z};
    drape.move_grab(target);
    for (int f = 0; f < 30; ++f) {
        drape.advance();
    }
    const double held = distance(drape.point(*drape.grabbed()), target);
    MESSAGE("grabbed point " << held * 1e3 << " mm from the target after 1 s");
    CHECK(held < 0.005);
    drape.release_grab();
    CHECK_FALSE(drape.grabbing());
}

TEST_CASE("FR-SIM-06, FR-SEW-09: pins and frozen pieces reach a running drape; other edits wait") {
    pattern::Document doc = garment();
    Drape drape;
    drape.sync(doc.project(), {});
    REQUIRE(drape.play(cpu_solver));
    for (int f = 0; f < 10; ++f) {
        drape.advance();
    }
    // A pin at a point picked on the cloth, held where it is now (as the app's pin tool does).
    const std::optional<ClothHit> hit = drape.pick(down_at(-0.15, 0.2));
    REQUIRE(hit);
    const std::string pin =
        R"({"at": {"piece": ")" + hit->point.piece.to_string() + R"(", "point_mm": [)" +
        std::to_string(hit->point.point_mm.x) + ", " + std::to_string(hit->point.point_mm.y) +
        R"(]}, "world_mm": [)" + std::to_string(1e3 * hit->world.x) + ", " +
        std::to_string(1e3 * hit->world.y) + ", " + std::to_string(1e3 * hit->world.z) + "]}";
    run(doc, "pin.add", pin);
    drape.sync(doc.project(), {});
    CHECK_FALSE(drape.stale());
    REQUIRE(drape.pin_points().size() == 1);
    // Freeze the back: it stops where it is.
    run(doc, "piece.freeze", R"({"piece": ")" + back_id.to_string() + R"(", "frozen": true})");
    drape.sync(doc.project(), {});
    CHECK_FALSE(drape.stale());
    drape.advance();
    const std::vector<sim::Vec3f> before = drape.positions();
    for (int f = 0; f < 20; ++f) {
        drape.advance();
    }
    MESSAGE("pinned point " << distance(drape.pin_points()[0], hit->world) * 1e3
                            << " mm from its pin");
    CHECK(distance(drape.pin_points()[0], hit->world) < 1e-3);
    std::size_t back_moved = 0;
    std::size_t front_moved = 0;
    for (std::size_t i = 0; i < before.size(); ++i) {
        const bool moved = !(before[i] == drape.positions()[i]);
        // Front's vertices come first (project order).
        (i < before.size() / 2 ? front_moved : back_moved) += moved ? 1 : 0;
    }
    CHECK(back_moved == 0);
    CHECK(front_moved > 0);

    // Moving a piece needs a new start: the drape says so until it is reset.
    run(doc, "piece.place",
        R"({"piece": "a0000000-0000-4000-8000-000000000001", "position_mm": [0, 1100, 125],
            "rotation_deg": [-90, 0, 0]})");
    drape.sync(doc.project(), {});
    CHECK(drape.stale());
    drape.reset();
    CHECK_FALSE(drape.stale());
    CHECK(std::abs(drape.positions().front().y - 1.1F) < 1e-3F);
}

TEST_CASE("FR-SIM-08: the quality choice keeps the advanced settings and is undoable") {
    Editor e;
    REQUIRE(e.set_simulation(pattern::Quality::fine, pattern::SolverChoice::automatic));
    CHECK(e.project().scene.simulation.quality == pattern::Quality::fine);
    CHECK(e.undo());
    CHECK(e.project().scene.simulation.quality == pattern::Quality::normal);
}

TEST_CASE("NFR-UX-03: the 3D camera's rays and projection agree") {
    OrbitCamera camera;
    camera.frame({-0.3, -0.9, -0.2}, {0.3, 0.9, 0.2});
    camera.orbit(0.4, 0.2);
    camera.pan(0.1, -0.05);
    camera.zoom(0.8);
    const double aspect = 0.75;
    for (const auto [x, y] : {std::pair{0.0, 0.0}, std::pair{0.5, -0.25}, std::pair{-0.9, 0.8}}) {
        const Ray r = camera.ray(x, y, aspect);
        const Vec3d p{r.origin.x + 2.0 * r.direction.x, r.origin.y + 2.0 * r.direction.y,
                      r.origin.z + 2.0 * r.direction.z};
        const auto back = camera.project(p, aspect);
        REQUIRE(back);
        CHECK((*back)[0] == doctest::Approx(x).epsilon(1e-9));
        CHECK((*back)[1] == doctest::Approx(y).epsilon(1e-9));
        // The matrix the renderer uses puts the point at the same place.
        const std::array<float, 16> m = camera.view_projection(aspect);
        const double cx = m[0] * p.x + m[4] * p.y + m[8] * p.z + m[12];
        const double cy = m[1] * p.x + m[5] * p.y + m[9] * p.z + m[13];
        const double cz = m[2] * p.x + m[6] * p.y + m[10] * p.z + m[14];
        const double cw = m[3] * p.x + m[7] * p.y + m[11] * p.z + m[15];
        CHECK(cx / cw == doctest::Approx(x).epsilon(1e-5));
        CHECK(cy / cw == doctest::Approx(y).epsilon(1e-5));
        CHECK(cz / cw > 0.0);
        CHECK(cz / cw < 1.0);
    }
    // The target is in the middle of the view.
    const auto middle = camera.project(camera.target(), aspect);
    REQUIRE(middle);
    CHECK(std::abs((*middle)[0]) < 1e-9);
    CHECK(std::abs((*middle)[1]) < 1e-9);
}

TEST_CASE("FR-SIM-06: a point of the cloth is picked through the camera") {
    pattern::Document doc = garment();
    Drape drape;
    drape.sync(doc.project(), {});
    OrbitCamera camera;
    camera.frame({-0.5, -0.9, -0.3}, {0.5, 1.1, 0.3});
    camera.orbit(0.3, 0.4);
    const double aspect = 0.8;
    const sim::Vec3f& p = drape.positions()[drape.positions().size() / 3];
    const auto at = camera.project({p.x, p.y, p.z}, aspect);
    REQUIRE(at);
    const std::optional<ClothHit> hit = drape.pick(camera.ray((*at)[0], (*at)[1], aspect));
    REQUIRE(hit);
    CHECK(distance(hit->world, {p.x, p.y, p.z}) < 1e-3);
}
