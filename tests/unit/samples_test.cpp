// The sample garments as the program holds them (FR-APP-06), and adding one to a project.
#include <fuail/core/commands.hpp>
#include <fuail/core/construction.hpp>
#include <fuail/core/geometry.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/samples.hpp>
#include <fuail/core/sewing.hpp>

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <cmath>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <string>

using namespace fuail;
using namespace fuail::pattern;
using json = nlohmann::json;

TEST_CASE("FR-APP-06: every sample is sewn up and placed, and no seam is twisted") {
    REQUIRE(sample_ids().size() == 5U);
    for (const char* id : sample_ids()) {
        CAPTURE(std::string(id));
        const Project p = sample(id);
        CHECK(p.scene.placements.size() == p.pieces.size());
        CHECK(p.assignments.size() == p.pieces.size());
        for (const Seam& seam : p.seams) {
            const auto m = measure_seam(p, seam);
            REQUIRE(m.has_value());
            CHECK_FALSE(m->twisted);
        }
    }
}

TEST_CASE("FR-APP-06, FR-APP-10: sample.add puts one garment over another, twice over, as one "
          "undo each") {
    Document doc;
    REQUIRE_FALSE(doc.run("sample.add", json{{"sample", "shirt"}}.dump()));
    const Project shirt = doc.project();
    // The first garment brings the pose it is arranged for.
    CHECK(shirt.scene.body.pose == Pose::t);
    CHECK(shirt.pieces.size() == sample("shirt").pieces.size());
    CHECK(shirt.pieces[0].id != sample("shirt").pieces[0].id);

    const Project alone = sample("lined_jacket");
    for (int k = 1; k <= 2; ++k) {
        REQUIRE_FALSE(doc.run("sample.add", json{{"sample", "lined_jacket"}}.dump()));
        const Project& both = doc.project();
        const auto n = static_cast<std::size_t>(k);
        CHECK(both.pieces.size() == shirt.pieces.size() + n * alone.pieces.size());
        CHECK(both.seams.size() == shirt.seams.size() + n * alone.seams.size());
        CHECK(both.tacks.size() == shirt.tacks.size() + n * alone.tacks.size());
        CHECK(both.interfacing == shirt.interfacing);
        CHECK(both.assignments.size() == both.pieces.size());
        CHECK(both.scene.placements.size() == both.pieces.size());
        // Placed on the body as in its own project, and beside the rest on the table.
        const std::size_t first = both.pieces.size() - alone.pieces.size();
        for (std::size_t i = 0; i < alone.pieces.size(); ++i) {
            CHECK(both.scene.placements[first + i].position_mm ==
                  alone.scene.placements[i].position_mm);
            for (std::size_t j = 0; j < first; ++j) {
                CHECK(outline_bounds(both.pieces[first + i]).low.x >
                      outline_bounds(both.pieces[j]).high.x);
            }
        }
        for (const Seam& seam : both.seams) {
            CHECK(measure_seam(both, seam).has_value());
        }
        // Tacks moved with their pieces.
        const std::size_t tacks = both.tacks.size() - alone.tacks.size();
        const Vec2 shift =
            both.pieces[first].outline[0].position - alone.pieces[0].outline[0].position;
        const Vec2 moved = both.tacks[tacks].a.point_mm - alone.tacks[0].a.point_mm;
        CHECK(std::hypot(moved.x - shift.x, moved.y - shift.y) < 1e-6);
    }
    REQUIRE(doc.undo());
    REQUIRE(doc.undo());
    CHECK(doc.project() == shirt);

    // Asked for with the ids it already has, it is refused.
    const std::string again =
        json{{"sample", "t_shirt"}, {"id", "3b241101-e2bb-4255-8caf-4136c566a962"}}.dump();
    REQUIRE_FALSE(doc.run("sample.add", again));
    CHECK(doc.run("sample.add", again));
    CHECK(doc.run("sample.add", R"({"sample":"ballgown"})"));
}
