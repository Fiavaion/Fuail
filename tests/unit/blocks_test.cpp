// The starter blocks as patterns (FR-PAT-10). How they drape: tests/scenes/blocks_test.cpp.
#include <fuail/core/blocks.hpp>
#include <fuail/core/commands.hpp>
#include <fuail/core/geometry.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/sewing.hpp>

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <cmath>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <string>

using namespace fuail;
using namespace fuail::pattern;
using nlohmann::json;

namespace {

double area(const Piece& piece) {
    double twice = 0.0;
    const auto line = flatten_loop(piece.outline, 0.1);
    for (std::size_t i = 0; i < line.size(); ++i) {
        const Vec2 a = line[i];
        const Vec2 b = line[(i + 1) % line.size()];
        twice += a.x * b.y - a.y * b.x;
    }
    return 0.5 * twice;
}

} // namespace

TEST_CASE("FR-PAT-10: every starter block is a pattern that sews together, on every body") {
    for (const char* kind : {"bodice", "bodice_sleeves", "skirt", "trousers"}) {
        for (const auto& [height, weight] :
             {std::pair{0.5, 0.5}, std::pair{0.2, 0.9}, std::pair{0.9, 0.1}, std::pair{0.8, 0.9},
              std::pair{0.2, 0.2}}) {
            CAPTURE(std::string(kind));
            CAPTURE(height);
            CAPTURE(weight);
            Project start;
            start.scene.body.parameters = {{"height", height}, {"weight", weight}};
            Document doc(start);
            const auto error = doc.run("block.add", json{{"kind", kind}}.dump());
            REQUIRE_MESSAGE(!error, error->key);
            const Project& p = doc.project();
            CHECK(p.scene.placements.size() == p.pieces.size());
            for (const Piece& piece : p.pieces) {
                CHECK(area(piece) > 0.0); // anticlockwise
                CHECK(piece.grainline.has_value());
            }
            for (const Seam& seam : p.seams) {
                const auto m = measure_seam(p, seam);
                REQUIRE(m.has_value());
                CHECK_FALSE(m->twisted);
                CHECK(std::abs(m->mismatch) < 0.05 * m->length_a);
            }
        }
    }
}

TEST_CASE("FR-PAT-10: a starter block goes beside the pattern, repeats, and is one undo") {
    Document doc;
    const json square{{"name", "Square"}, {"origin", {0, -50}}, {"width", 200}, {"height", 200}};
    REQUIRE_FALSE(doc.run("piece.create_rectangle", square.dump()));
    const Project before = doc.project();
    const std::string id = "3b241101-e2bb-4255-8caf-4136c566a962";
    const std::string args = json{{"kind", "trousers"}, {"id", id}, {"front", "Tosach"}}.dump();
    REQUIRE_FALSE(doc.run("block.add", args));
    const Project once = doc.project();
    REQUIRE(once.pieces.size() == 5);
    CHECK(once.pieces[1].name == "Tosach");
    double right = 200.0;
    for (std::size_t i = 1; i < once.pieces.size(); ++i) {
        const Extent box = outline_bounds(once.pieces[i]);
        CHECK(box.low.x == doctest::Approx(right + 60.0));
        CHECK(box.low.y == doctest::Approx(-50.0));
        right = box.high.x;
    }
    // The two halves are linked: a change to one is made in the other.
    REQUIRE(once.pieces[1].symmetry.has_value());
    const Uuid other = once.pieces[1].symmetry->partner;
    CHECK(other == once.pieces[3].id);
    const Vec2 hem = once.pieces[1].outline[0].position;
    REQUIRE_FALSE(doc.run("node.move", json{{"piece", once.pieces[1].id.to_string()},
                                            {"node", once.pieces[1].outline[0].id.to_string()},
                                            {"position", {hem.x, hem.y - 100.0}}}
                                           .dump()));
    CHECK(outline_bounds(*find_piece(doc.project(), other)).low.y ==
          doctest::Approx(hem.y - 100.0));
    REQUIRE(doc.undo());

    REQUIRE(doc.undo());
    CHECK(doc.project() == before);
    REQUIRE_FALSE(doc.run("block.add", args));
    CHECK(doc.project() == once);
    CHECK(doc.run("block.add", args)); // the same ids again
}

TEST_CASE("FR-PAT-10: a starter block needs the built-in body") {
    Project start;
    start.scene.body.source = BodySource::mesh;
    start.scene.body.file = "bodies/a.obj";
    Document doc(start);
    const auto error = doc.run("block.add", json{{"kind", "skirt"}}.dump());
    REQUIRE(error);
    CHECK(error->key == "command.error.builtin_body");
    CHECK(doc.project() == start);
}
