// Reading the fit of a draped garment for the Fit panel (FR-AI-02 stage 1, M4 criterion C18),
// headless. What the report finds is tested in tests/scenes/fit_report_test.cpp.
#include "editor/camera.hpp"
#include "editor/drape.hpp"
#include "editor/fit_reader.hpp"

#include <fuail/core/fit.hpp>
#include <fuail/core/message.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/project_json.hpp>
#include <fuail/core/sim.hpp>

#include <doctest/doctest.h>

#include <chrono>
#include <cmath>
#include <cstddef>
#include <fstream>
#include <iterator>
#include <numbers>
#include <optional>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <string>
#include <thread>

using namespace fuail;
using namespace fuail::app::editor;

namespace {

ActiveSolver cpu_solver(const pattern::Project& /*project*/, const sim::Model& model) {
    ActiveSolver active{sim::make_cpu_solver(), "app.drape.solver_cpu", std::nullopt};
    active.solver->build(model.mesh, model.params, model.constraints);
    return active;
}

void frames(Drape& drape, int count) {
    for (int f = 0; f < count; ++f) {
        drape.advance();
        drape.wait();
    }
}

// Lets a reading in progress finish: each call is a window frame at the same wall time.
void wait(FitReader& reader, const Drape& drape, const pattern::Body& body, double now) {
    for (int i = 0; i < 2000 && reader.report() == nullptr; ++i) {
        reader.update(drape, body, true, now);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

} // namespace

TEST_CASE("FR-AI-02: the fit is read once the garment is draped, and the chosen finding is kept "
          "from one reading to the next") {
    std::ifstream in(std::string(FUAIL_FIT_DIR) + "/waist_small/project.json", std::ios::binary);
    Message error;
    std::optional<pattern::Project> project = pattern::from_json(
        std::string{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()}, error);
    REQUIRE_MESSAGE(project, error.key);
    const pattern::Body body = project->scene.body;
    Drape drape;
    drape.sync(*project, {});
    FitReader reader;
    reader.update(drape, body, true, 1.0);
    CHECK(reader.report() == nullptr); // where the pieces are set is not how they hang

    REQUIRE(drape.play(cpu_solver));
    frames(drape, 30);
    reader.update(drape, body, false, 2.0);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    reader.update(drape, body, false, 2.0);
    CHECK(reader.report() == nullptr); // the panel is not on show
    wait(reader, drape, body, 2.0);
    REQUIRE(reader.report() != nullptr);
    CHECK_FALSE(reader.at_rest());
    CHECK_FALSE(reader.report()->ease.empty());
    std::optional<std::size_t> waist;
    for (std::size_t i = 0; i < reader.report()->findings.size(); ++i) {
        if (reader.report()->findings[i].place == "fit.place.waist") {
            waist = i;
        }
    }
    REQUIRE(waist);
    reader.choose(waist);

    // The next reading, a second later.
    frames(drape, 5);
    const fit::Report* const first = reader.report();
    const std::size_t triangles = reader.finding()->triangles.size();
    CHECK(triangles > 0);
    reader.update(drape, body, true, 2.5); // too soon
    reader.update(drape, body, true, 3.5);
    std::this_thread::sleep_for(std::chrono::seconds(3));
    reader.update(drape, body, true, 3.5);
    CHECK(reader.report() == first); // the same object, read anew
    REQUIRE(reader.finding() != nullptr);
    CHECK(reader.finding()->place == "fit.place.waist");
    CHECK(reader.finding()->kind == fit::FindingKind::tight);

    // A tight waist goes all the way round: no side of it to turn to. The half in front does turn.
    OrbitCamera camera;
    camera.orbit(1.0, 0.0);
    CHECK(turn_to_face(*reader.finding(), drape, camera.forward()) == 0.0);
    fit::Finding front = *reader.finding();
    std::erase_if(front.triangles, [&](std::uint32_t t) {
        return t >= drape.model().mesh.piece_triangle_offset[1]; // the Front is the first piece
    });
    REQUIRE_FALSE(front.triangles.empty());
    camera.orbit(turn_to_face(front, drape, camera.forward()), 0.0);
    CHECK(camera.forward().z < -0.98);

    drape.reset();
    reader.update(drape, body, true, 5.0);
    CHECK(reader.report() == nullptr);
    CHECK(reader.finding() == nullptr);
}
