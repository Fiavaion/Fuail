// Fabric looks and print placement in a project (FR-FAB-07, FR-VIS-02; ADR 0011, M4 C14).
#include <fuail/core/commands.hpp>
#include <fuail/core/container.hpp>
#include <fuail/core/print.hpp>
#include <fuail/core/project_json.hpp>

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <cmath>
#include <optional>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <string>

using namespace fuail;
using namespace fuail::pattern;
using nlohmann::json;

namespace {

const std::string piece_text = "a0000000-0000-4000-8000-000000000001";
const std::string fabric_text = "f0000000-0000-4000-8000-000000000001";

void ok(Document& doc, const std::string& name, const json& args) {
    const std::optional<Message> error = doc.run(name, args.dump());
    INFO(name << " " << args.dump() << " -> " << (error ? error->key : std::string("ok")));
    REQUIRE_FALSE(error.has_value());
}

// A 200 x 300 mm rectangle cut from denim, its grain up the page from (100, 50).
Document rectangle() {
    Document doc(Project{}, UuidSource(9));
    ok(doc, "piece.create_polygon",
       {{"id", piece_text},
        {"name", "Front"},
        {"points", json::parse("[[0,0],[200,0],[200,300],[0,300]]")}});
    ok(doc, "grainline.set", {{"piece", piece_text}, {"start", {100, 50}}, {"end", {100, 250}}});
    ok(doc, "fabric.add_preset", {{"id", fabric_text}, {"preset", "denim"}});
    ok(doc, "fabric.assign", {{"pieces", {piece_text}}, {"fabric", fabric_text}});
    return doc;
}

Vec2 at(const Document& doc, Vec2 p) {
    const Project& project = doc.project();
    return fabric::print_point(fabric::print_frame(project, project.pieces[0]), p);
}

bool near(Vec2 a, Vec2 b) {
    return std::hypot(a.x - b.x, a.y - b.y) < 1e-9;
}

} // namespace

TEST_CASE("FR-VIS-02: a print has its size in mm, runs with the grain and follows its piece") {
    Document doc = rectangle();
    ok(doc, "fabric.set_appearance", {{"fabric", fabric_text}, {"print_width_mm", 50.0}});
    CHECK(near(at(doc, {100, 50}), {0.0, 0.0}));
    CHECK(near(at(doc, {150, 50}), {1.0, 0.0})); // one image is 50 mm wide
    CHECK(near(at(doc, {100, 100}), {0.0, 1.0}));

    // Moved, then turned: the same point of cloth keeps its point of the print.
    ok(doc, "piece.move", {{"piece", piece_text}, {"offset", {500, 40}}});
    CHECK(near(at(doc, {650, 90}), {1.0, 0.0}));
    ok(doc, "piece.rotate", {{"piece", piece_text}, {"centre", {600, 90}}, {"degrees", 90}});
    CHECK(near(at(doc, {600, 140}), {1.0, 0.0}));
    ok(doc, "piece.rotate", {{"piece", piece_text}, {"centre", {600, 90}}, {"degrees", -90}});
    ok(doc, "piece.move", {{"piece", piece_text}, {"offset", {-500, -40}}});

    // Its own shift, turn and scale.
    ok(doc, "print.set", {{"piece", piece_text}, {"offset_mm", {10, 20}}, {"scale", 2.0}});
    CHECK(near(at(doc, {110, 70}), {0.0, 0.0}));
    CHECK(near(at(doc, {210, 70}), {1.0, 0.0}));
    ok(doc, "print.set", {{"piece", piece_text}, {"rotation_degrees", 90.0}});
    CHECK(near(at(doc, {110, 170}), {1.0, 0.0}));
    CHECK(near(at(doc, {110, 70}), {0.0, 0.0})); // the shift is kept

    // The mirror image of the piece has the mirrored place and turn, and the same size.
    const std::string copy = "0f8fad5b-d9cb-469f-a165-70867728950e";
    ok(doc, "piece.mirror",
       {{"id", copy},
        {"piece", piece_text},
        {"axis_start", {0, 0}},
        {"axis_end", {0, 1}},
        {"linked", false}});
    REQUIRE(doc.project().prints.size() == 2);
    const Print& turned = doc.project().prints.back();
    CHECK(turned.piece == *Uuid::parse(copy));
    CHECK(turned.offset_mm == Vec2{-10, 20});
    CHECK(turned.rotation_degrees == -90.0);
    CHECK(turned.scale == 2.0);
    ok(doc, "print.reset", {{"piece", piece_text}});
    CHECK(near(at(doc, {150, 50}), {1.0, 0.0}));
}

TEST_CASE("FR-FAB-07, D13: looks, prints and their images survive the container and undo") {
    Document doc = rectangle();
    const Project before = doc.project();
    ok(doc, "fabric.set_appearance",
       {{"fabric", fabric_text},
        {"front", {0.2, 0.4, 0.6}},
        {"roughness", 0.25},
        {"texture", "images/print.png"}});
    ok(doc, "print.set", {{"piece", piece_text}, {"rotation_degrees", 45.0}});
    const fabric::Appearance& look = doc.project().fabrics[0].fabric.appearance;
    CHECK(look.front == fabric::Rgb{0.2, 0.4, 0.6});
    CHECK(look.back == before.fabrics[0].fabric.appearance.back);

    Message error;
    ProjectFile file{doc.project(), {}};
    CHECK_FALSE(write_container(file, error));
    CHECK(error.key == "container.error.missing_file");
    file.files["images/print.png"] = {1, 2, 3};
    const auto bytes = write_container(file, error);
    REQUIRE_MESSAGE(bytes, error.key);
    const auto read = read_container(*bytes, error);
    REQUIRE_MESSAGE(read, error.key);
    CHECK(*read == file);

    // A deleted piece takes its print with it; undo brings both back.
    const Project placed = doc.project();
    ok(doc, "piece.delete", {{"piece", piece_text}});
    CHECK(doc.project().prints.empty());
    REQUIRE(doc.undo());
    CHECK(doc.project() == placed);
    REQUIRE(doc.undo());
    REQUIRE(doc.undo());
    CHECK(doc.project() == before);
}

TEST_CASE("ADR 0011: bad prints and looks are refused") {
    Document doc = rectangle();
    ok(doc, "print.set", {{"piece", piece_text}, {"scale", 2.0}});
    const json good = json::parse(to_json(doc.project()));
    const auto reason = [&](auto change) {
        json file = good;
        change(file);
        Message error;
        return from_json(file.dump(), error) ? std::string() : error.key;
    };
    CHECK(reason([](json&) {}).empty());
    CHECK(reason([](json& f) { f["prints"].push_back(f["prints"][0]); }) ==
          "project.error.bad_reference");
    CHECK(reason([](json& f) { f["prints"][0]["scale"] = 0; }) == "project.error.bad_value");
    CHECK(reason([](json& f) { f["fabrics"][0]["appearance"]["front"] = {0, 0, 2}; }) ==
          "project.error.bad_value");
    CHECK(reason([](json& f) { f["fabrics"][0]["appearance"].erase("sheen"); }) ==
          "project.error.missing");
}
