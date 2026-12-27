// Draping in the app, headless (M2 criteria C9 and C13, M3 criteria C12 and C14; FR-SIM-06,
// FR-SIM-07, FR-SIM-08, FR-SIM-11, ADR 0005): a small sewn garment dropped over the built-in body,
// played, paused and reset; a point grabbed and pulled; pins, frozen pieces, placements, fabric and
// seam properties and a dart's width taken up by a running drape; the CPU solver stepping on a
// worker thread; the 3D camera's rays.
#include "editor/camera.hpp"
#include "editor/drape.hpp"
#include "editor/editor.hpp"

#include <fuail/core/commands.hpp>
#include <fuail/core/mesh.hpp>
#include <fuail/core/sim.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <future>
#include <memory>
#include <optional>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <utility>
#include <variant>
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

// One frame: started on the worker thread, then waited for and shown.
void frame(Drape& drape, int count = 1) {
    for (int f = 0; f < count; ++f) {
        drape.advance();
        drape.wait();
    }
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

TEST_CASE("C13, FR-SIM-06: a sewn garment drapes on the body, play, pause and reset") {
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
    frame(drape, 45);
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
    frame(drape);
    CHECK(drape.positions() == paused);
    REQUIRE(drape.play(cpu_solver));
    frame(drape);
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
    frame(drape, 15);
    const std::optional<ClothHit> hit = drape.pick(down_at(0.12, 0.15));
    REQUIRE(hit);
    CHECK(hit->point.piece == front_id);
    REQUIRE(drape.grab(*hit));
    // Up 80 mm and 60 mm out to the side: away from where the cloth would go by itself.
    const Vec3d target{hit->world.x + 0.06, hit->world.y + 0.08, hit->world.z};
    drape.move_grab(target);
    frame(drape, 30);
    const double held = distance(drape.point(*drape.grabbed()), target);
    MESSAGE("grabbed point " << held * 1e3 << " mm from the target after 1 s");
    CHECK(held < 0.005);
    drape.release_grab();
    CHECK_FALSE(drape.grabbing());
}

TEST_CASE("FR-SIM-06, FR-SEW-09, FR-SIM-07: pins, frozen pieces and placements reach a running "
          "drape") {
    pattern::Document doc = garment();
    Drape drape;
    drape.sync(doc.project(), {});
    int solvers = 0;
    const SolverFactory counted = [&solvers](const pattern::Project& p, const sim::Model& m) {
        ++solvers;
        return cpu_solver(p, m);
    };
    REQUIRE(drape.play(counted));
    frame(drape, 10);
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
    REQUIRE(drape.pin_points().size() == 1);
    // Freeze the back: it stops where it is.
    run(doc, "piece.freeze", R"({"piece": ")" + back_id.to_string() + R"(", "frozen": true})");
    drape.sync(doc.project(), {});
    frame(drape);
    const std::vector<sim::Vec3f> before = drape.positions();
    frame(drape, 20);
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

    // A piece placed anew starts again at its new place; the other carries on where it is.
    const std::vector<sim::Vec3f> placed_before = drape.positions();
    run(doc, "piece.place",
        R"({"piece": "a0000000-0000-4000-8000-000000000001", "position_mm": [0, 1100, 125],
            "rotation_deg": [-90, 0, 0]})");
    drape.sync(doc.project(), {});
    CHECK(drape.state() == DrapeState::playing);
    CHECK(solvers == 1); // no rebuild
    const std::size_t half = drape.positions().size() / 2;
    for (std::size_t i = 0; i < drape.positions().size(); ++i) {
        if (i < half) {
            CHECK(std::abs(drape.positions()[i].y - 1.1F) < 1e-3F);
        } else {
            CHECK(drape.positions()[i] == placed_before[i]);
        }
    }
    frame(drape);
    CHECK(solvers == 1);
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

namespace {

// A CPU solver that records what the drape asks of it: builds, parameter patches, and the thread
// each step runs on. With a gate, each step first waits for the gate to open.
class Recorder final : public sim::ISolver {
public:
    explicit Recorder(std::shared_future<void> gate = {}) : gate_(std::move(gate)) {}

    void build(const sim::SimMesh& mesh, const sim::ElementParams& params,
               const sim::ConstraintSet& constraints) override {
        ++builds;
        solver_->build(mesh, params, constraints);
    }
    void updateParams(std::span<const sim::ElementParamPatch> incoming) override {
        patches.insert(patches.end(), incoming.begin(), incoming.end());
        solver_->updateParams(incoming);
    }
    void updateConstraints(const sim::ConstraintSet& constraints) override {
        solver_->updateConstraints(constraints);
    }
    void setColliders(const sim::ColliderSet& colliders) override {
        solver_->setColliders(colliders);
    }
    void step(float dt, const sim::StepSettings& settings) override {
        if (gate_.valid()) {
            gate_.wait();
        }
        step_thread = std::this_thread::get_id();
        ++steps;
        solver_->step(dt, settings);
    }
    void readPositions(std::span<sim::Vec3f> out) override { solver_->readPositions(out); }
    void writePositions(std::span<const sim::Vec3f> positions) override {
        solver_->writePositions(positions);
    }
    [[nodiscard]] std::vector<std::uint8_t> saveState() const override {
        return solver_->saveState();
    }
    void restoreState(std::span<const std::uint8_t> state) override {
        solver_->restoreState(state);
    }
    [[nodiscard]] sim::SolverStats stats() const override { return solver_->stats(); }

    int builds = 0;
    int steps = 0;
    std::vector<sim::ElementParamPatch> patches;
    std::thread::id step_thread;

private:
    std::unique_ptr<sim::ISolver> solver_ = sim::make_cpu_solver();
    std::shared_future<void> gate_;
};

// Makes Recorders and keeps a pointer to each (the drape owns them).
struct Recorders {
    std::vector<Recorder*> made;
    std::shared_future<void> gate;

    SolverFactory factory() {
        return [this](const pattern::Project& /*project*/, const sim::Model& model) {
            auto recorder = std::make_unique<Recorder>(gate);
            made.push_back(recorder.get());
            recorder->build(model.mesh, model.params, model.constraints);
            return ActiveSolver{std::move(recorder), "app.drape.solver_cpu", std::nullopt};
        };
    }
};

sim::Model fresh_build(const pattern::Project& project) {
    Message error;
    mesh::MeshSettings settings;
    settings.particle_distance_mm =
        sim::simulation_settings(project.scene.simulation).particle_distance_mm;
    std::optional<mesh::ProjectMesh> mesh = mesh::mesh_project(project, settings, error);
    REQUIRE(mesh);
    std::optional<sim::Model> model = sim::build_simulation(project, *mesh, error);
    REQUIRE(model);
    return std::move(*model);
}

void apply_patches(sim::ElementParams& params, const std::vector<sim::ElementParamPatch>& patches) {
    for (const sim::ElementParamPatch& patch : patches) {
        std::visit(
            [&params](const auto& p) {
                using P = std::decay_t<decltype(p)>;
                if constexpr (std::is_same_v<P, sim::TrianglePatch>) {
                    params.triangles[p.index] = p.params;
                } else if constexpr (std::is_same_v<P, sim::HingePatch>) {
                    params.hinges[p.index] = p.params;
                } else {
                    params.vertices[p.index] = p.params;
                }
            },
            patch);
    }
}

double largest_move(const std::vector<sim::Vec3f>& a, const std::vector<sim::Vec3f>& b) {
    double out = 0.0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        out = std::max(out, distance({a[i].x, a[i].y, a[i].z}, {b[i].x, b[i].y, b[i].z}));
    }
    return out;
}

} // namespace

TEST_CASE("FR-SIM-07: an edit that cannot be built leaves the drape as it was, mesh and pieces "
          "together") {
    pattern::Document doc = garment();
    Drape drape;
    drape.sync(doc.project(), {});
    REQUIRE(drape.play(cpu_solver));
    frame(drape, 2);
    const std::size_t vertices = drape.positions().size();

    // One piece less, a new mesh size, and a pin that is not on the cloth.
    run(doc, "piece.delete", R"({"piece": "b0000000-0000-4000-8000-000000000001"})");
    pattern::Project broken = doc.project();
    broken.scene.simulation.quality = pattern::Quality::normal;
    broken.pins.push_back({.id = *Uuid::parse("d0000000-0000-4000-8000-000000000001"),
                           .at = {front_id, {5000.0, 5000.0}},
                           .world_mm = {}});
    drape.sync(broken, {});
    frame(drape);
    CHECK(drape.error());
    CHECK(drape.positions().size() == vertices);
    REQUIRE(drape.model().mesh.pieces.size() == 2);
    REQUIRE(drape.meshed_pieces().size() == 2);
    CHECK(drape.built_from().pieces.size() == 2);

    broken.pins.clear();
    drape.sync(broken, {});
    frame(drape);
    CHECK_FALSE(drape.error());
    CHECK(drape.model().mesh.pieces.size() == 1);
    CHECK(drape.meshed_pieces().size() == 1);
}

TEST_CASE("C14, FR-SIM-07: fabric and seam changes reach a running drape in the next frame, "
          "without a rebuild") {
    pattern::Document doc = garment();
    run(doc, "fabric.add_preset",
        R"({"id": "f0000000-0000-4000-8000-000000000001", "preset": "calico"})");
    run(doc, "fabric.assign",
        R"({"pieces": [")" + front_id.to_string() + R"(", ")" + back_id.to_string() +
            R"("], "fabric": "f0000000-0000-4000-8000-000000000001"})");
    Drape drape;
    drape.sync(doc.project(), {});
    Recorders recorders;
    REQUIRE(drape.play(recorders.factory()));
    frame(drape, 5);
    REQUIRE(recorders.made.size() == 1);
    Recorder& solver = *recorders.made[0];
    sim::ElementParams params = fresh_build(doc.project()).params;
    const std::uint32_t revision = drape.revision();

    for (const char* edit :
         {R"({"fabric": "f0000000-0000-4000-8000-000000000001", "parameter": "bending_warp_un_m",
              "value": 45})",
          R"({"fabric": "f0000000-0000-4000-8000-000000000001", "parameter": "stretch_weft_n_m",
              "value": 300})",
          R"({"seam": "c0000000-0000-4000-8000-000000000001", "stiffness": 4})"}) {
        CAPTURE(edit);
        run(doc,
            std::string_view(edit).find("seam") != std::string_view::npos ? "seam.set_properties"
                                                                          : "fabric.set",
            edit);
        const int steps = solver.steps;
        solver.patches.clear();
        drape.sync(doc.project(), {});
        frame(drape);
        CHECK(solver.steps == steps + 1);
        CHECK_FALSE(solver.patches.empty());
        // What the solver was given before this frame turns its parameters into a fresh build's.
        apply_patches(params, solver.patches);
        CHECK(params == fresh_build(doc.project()).params);
    }
    CHECK(recorders.made.size() == 1); // no new solver
    CHECK(solver.builds == 1);         // and no rebuild of this one
    CHECK(drape.revision() == revision);
}

TEST_CASE("C12, FR-SIM-07: changing a dart's width while draping remeshes and carries on from the "
          "garment's state") {
    pattern::Document doc = garment();
    // Hung to the side of the body, Back above Front, from four pins along Back's top edge: it
    // comes to rest, so the frame after the edit shows the edit's own jump.
    run(doc, "piece.place",
        R"({"piece": "a0000000-0000-4000-8000-000000000001", "position_mm": [1000, 1000, 0],
            "rotation_deg": [0, 0, 0]})");
    run(doc, "piece.place",
        R"({"piece": "b0000000-0000-4000-8000-000000000001", "position_mm": [1000, 1250, 0],
            "rotation_deg": [0, 0, 0]})");
    for (const char* x : {"410", "500", "650", "740"}) {
        run(doc, "pin.add",
            std::string(
                R"({"at": {"piece": "b0000000-0000-4000-8000-000000000001", "point_mm": [)") +
                x + ", 245]}}");
    }
    // A 20 mm dart in the middle of Front's free edge (from node 0), 60 mm long.
    run(doc, "dart.add",
        R"({"piece": "a0000000-0000-4000-8000-000000000001",
            "id": "d0000000-0000-4000-8000-000000000001",
            "edge": "a0000000-0000-4000-8000-000000000010", "fraction": 0.5, "width": 20,
            "apex": [175, 60]})");
    Drape drape;
    drape.sync(doc.project(), {});
    Recorders recorders;
    REQUIRE(drape.play(recorders.factory()));
    // At rest: C12 measures the jump an edit causes, not the cloth still swinging.
    int frames = 0;
    do {
        frame(drape);
        ++frames;
    } while ((frames < 90 || drape.stats()->max_speed_m_s > 0.01F) && frames < 300);
    MESSAGE("at rest after " << frames << " frames; fastest point " << drape.stats()->max_speed_m_s
                             << " m/s");
    const std::vector<sim::Vec3f> before = drape.positions();
    const std::uint32_t revision = drape.revision();
    const double cloth_s = drape.stats()->simulated_s;

    run(doc, "dart.set_width",
        R"({"piece": "a0000000-0000-4000-8000-000000000001",
            "dart": "d0000000-0000-4000-8000-000000000001", "width_mm": 32})");
    drape.sync(doc.project(), {});
    CHECK(drape.state() == DrapeState::playing);
    CHECK_FALSE(drape.error());
    CHECK(drape.revision() != revision); // remeshed
    REQUIRE(recorders.made.size() == 2); // on a new solver
    const sim::Model model = fresh_build(doc.project());
    REQUIRE(drape.triangles() == model.mesh.triangles);
    REQUIRE(drape.positions().size() == model.mesh.positions.size());
    // The back did not change: it carries on exactly where it was. (Front's vertices come first.)
    const std::size_t back_new = model.mesh.piece_vertex_offset[1];
    const std::size_t back_old = before.size() - (drape.positions().size() - back_new);
    for (std::size_t i = back_new; i < drape.positions().size(); ++i) {
        REQUIRE(drape.positions()[i] == before[back_old + (i - back_new)]);
    }
    const std::vector<sim::Vec3f> transferred = drape.positions();
    frame(drape);
    // It carried on from the drape, not from the start: the cloth time runs on, and in the next
    // frame no vertex jumped more than 5 mm beyond the edit's own displacement (C12, as defined in
    // tests/scenes/live_test.cpp: how far the edit moves the vertex once the garment is at rest).
    CHECK(drape.stats()->simulated_s > cloth_s);
    const std::vector<sim::Vec3f> next = drape.positions();
    frames = 1;
    do {
        frame(drape);
        ++frames;
    } while ((frames < 90 || drape.stats()->max_speed_m_s > 0.01F) && frames < 300);
    double beyond = -1.0;
    for (std::size_t v = 0; v < transferred.size(); ++v) {
        beyond = std::max(beyond, largest_move({transferred[v]}, {next[v]}) -
                                      largest_move({transferred[v]}, {drape.positions()[v]}));
    }
    MESSAGE("largest jump beyond the edit's own displacement in the frame after the edit: "
            << beyond * 1e3 << " mm");
    CHECK(beyond <= 0.005);
}

TEST_CASE("FR-SIM-07: the CPU solver steps on a worker thread, the drape shows the last finished "
          "frame and applies edits between frames") {
    pattern::Document doc = garment();
    Drape drape;
    drape.sync(doc.project(), {});
    std::promise<void> open;
    Recorders recorders;
    recorders.gate = open.get_future().share();
    REQUIRE(drape.play(recorders.factory()));
    Recorder& solver = *recorders.made[0];
    const std::vector<sim::Vec3f> start = drape.positions();

    // The frame is held on the worker: advance() comes back at once and the view keeps the start.
    const auto t0 = std::chrono::steady_clock::now();
    drape.advance();
    drape.advance();
    const double ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    MESSAGE("advance() with a frame in flight: " << ms << " ms");
    CHECK(ms < 100.0);
    CHECK(drape.positions() == start);
    // An edit made meanwhile waits for the frame.
    run(doc, "fabric.add_preset",
        R"({"id": "f0000000-0000-4000-8000-000000000001", "preset": "denim"})");
    run(doc, "fabric.assign",
        R"({"pieces": [")" + front_id.to_string() +
            R"("], "fabric": "f0000000-0000-4000-8000-000000000001"})");
    drape.sync(doc.project(), {});
    CHECK(solver.patches.empty());
    // A grab made meanwhile is held too, and taken up between frames.
    const std::optional<ClothHit> hit = drape.pick(down_at(0.1, 0.1));
    REQUIRE(hit);
    REQUIRE(drape.grab(*hit));
    drape.move_grab({hit->world.x, hit->world.y + 0.05, hit->world.z});

    open.set_value();
    drape.wait();
    CHECK(solver.steps == 1);
    CHECK(solver.step_thread != std::this_thread::get_id());
    CHECK_FALSE(drape.positions() == start);
    CHECK(solver.patches.empty()); // not yet: only between frames
    drape.advance();               // applies the edit, then starts the next frame
    CHECK_FALSE(solver.patches.empty());
    drape.wait();
    CHECK(solver.steps == 2);
    CHECK(drape.grabbing());
    drape.reset();
    CHECK(drape.state() == DrapeState::stopped);
}

TEST_CASE("FR-SIM-11: a drape moves to another solver between frames and carries on from where the "
          "garment is, still grabbed and held") {
    pattern::Document doc = garment();
    Drape drape;
    drape.sync(doc.project(), {});
    Recorders recorders;
    REQUIRE(drape.play(recorders.factory()));
    frame(drape, 10);
    drape.hold(back_id, {.strengthened = false, .solid = sim::default_solidify_strength});
    const std::optional<ClothHit> hit = drape.pick(down_at(-0.15, 0.2));
    REQUIRE(hit);
    REQUIRE(drape.grab(*hit));
    const std::vector<sim::Vec3f> before = drape.positions();
    const std::uint32_t revision = drape.revision();
    REQUIRE(drape.stats());
    const double cloth_s = drape.stats()->simulated_s;

    drape.renew_solver();
    REQUIRE(recorders.made.size() == 2);
    CHECK(drape.positions() == before);
    std::vector<sim::Vec3f> taken(before.size());
    recorders.made.back()->readPositions(taken);
    CHECK(taken == before);
    CHECK_FALSE(recorders.made.back()->patches.empty()); // the solidified back
    CHECK(drape.revision() == revision);
    CHECK(drape.grabbing());
    CHECK(drape.held(back_id).solid);

    // Asked for during a frame, it waits for the frame.
    drape.advance();
    drape.renew_solver();
    CHECK(recorders.made.size() == 2);
    frame(drape, 2);
    CHECK(recorders.made.size() == 3);
    CHECK(std::abs(drape.stats()->simulated_s - cloth_s - 2.0 * Drape::frame_s) < 1e-6);

    // While a walk is shown, it waits for the drape to be shown again.
    drape.show(drape.positions(), drape.body().positions);
    drape.renew_solver();
    CHECK(recorders.made.size() == 3);
    drape.show_drape();
    drape.advance();
    CHECK(recorders.made.size() == 4);

    drape.reset();
    drape.renew_solver(); // nothing is running
    CHECK(recorders.made.size() == 4);
}

TEST_CASE("M4 C13, FR-SIM-06: a piece is strengthened and solidified in a running drape, and the "
          "project never knows") {
    pattern::Document doc = garment();
    const pattern::Project before = doc.project();
    const sim::Model model = fresh_build(before);
    Drape drape;
    drape.sync(before, {});
    Recorders recorders;

    // Stopped: strengthened from the first frame; there is no shape to hold yet.
    drape.hold(front_id, {.strengthened = true, .solid = 1000.0});
    CHECK(drape.held(front_id) == PieceHold{.strengthened = true, .solid = std::nullopt});
    REQUIRE(drape.play(recorders.factory()));
    REQUIRE(recorders.made.size() == 1);
    Recorder& solver = *recorders.made[0];
    sim::ElementParams given = model.params;
    const auto take = [&] {
        apply_patches(given, solver.patches);
        solver.patches.clear();
    };
    take();
    sim::ElementParams strong = model.params;
    const std::vector<std::uint8_t> front{1, 0};
    sim::strengthen(model.mesh, front, sim::strengthen_factor, strong);
    CHECK(given == strong);

    // Let go: the fabric's own values again.
    drape.hold(front_id, {});
    frame(drape, 3);
    take();
    CHECK(given == model.params);

    // Solidified in the shape it has then, which stays when only the strength changes.
    const sim::PieceShape shape = sim::piece_shape(model, drape.positions(), 1);
    drape.hold(back_id, {.strengthened = false, .solid = 1000.0});
    take();
    sim::ElementParams solid = model.params;
    sim::solidify(model.mesh, 1, shape, 1000.0, solid);
    CHECK(given == solid);
    frame(drape, 2);
    drape.hold(back_id, {.strengthened = false, .solid = 50.0});
    take();
    solid = model.params;
    sim::solidify(model.mesh, 1, shape, 50.0, solid);
    CHECK(given == solid);

    // A remesh keeps the hold, in the shape carried across.
    run(doc, "scene.set_simulation", R"({"quality": "normal", "solver": "cpu"})");
    drape.sync(doc.project(), {});
    REQUIRE(recorders.made.size() == 2);
    CHECK_FALSE(recorders.made[1]->patches.empty());
    CHECK(drape.held(back_id).solid == 50.0);

    // A reset lets a solid piece go.
    drape.reset();
    CHECK(drape.held(back_id) == PieceHold{});
    CHECK(doc.project().fabrics == before.fabrics);
}
