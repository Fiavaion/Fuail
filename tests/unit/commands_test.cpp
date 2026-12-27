// Edit commands, the registry and undo (ADR 0002, FR-PAT-02, FR-PAT-11, FR-APP-10; M1 criteria
// A2 and A3).
#include <fuail/core/commands.hpp>
#include <fuail/core/fabric.hpp>
#include <fuail/core/geometry.hpp>
#include <fuail/core/project_json.hpp>
#include <fuail/core/samples.hpp>
#include <fuail/core/sewing.hpp>

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <map>
#include <numbers>
#include <optional>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <random>
#include <string>
#include <utility>
#include <variant>
#include <vector>

using namespace fuail;
using namespace fuail::pattern;
using nlohmann::json;

namespace {

// Runs a command that must succeed.
void ok(Document& doc, const std::string& name, const json& args) {
    const std::optional<Message> error = doc.run(name, args.dump());
    INFO(name << " " << args.dump() << " -> " << (error ? error->key : std::string("ok")));
    REQUIRE_FALSE(error.has_value());
}

std::string key_of(Document& doc, const std::string& name, const std::string& args) {
    const std::optional<Message> error = doc.run(name, args);
    return error ? error->key : std::string();
}

json pt(double x, double y) {
    return json::array({x, y});
}

const Piece& last_piece(const Document& doc) {
    return doc.project().pieces.back();
}

std::string id_of(const Piece& p) {
    return p.id.to_string();
}

std::string node_id(const Piece& p, std::size_t i) {
    return p.outline[i].id.to_string();
}

// Where a notch sits in the layout.
Vec2 notch_position(const Piece& p, const Notch& n) {
    for (std::size_t i = 0; i < p.outline.size(); ++i) {
        if (p.outline[i].id == n.edge) {
            const Cubic c = loop_segment(p.outline, i);
            return point_at(c, parameter_at_fraction(c, n.fraction));
        }
    }
    return {std::nan(""), std::nan("")};
}

double distance(Vec2 a, Vec2 b) {
    return std::hypot(a.x - b.x, a.y - b.y);
}

Document rectangle_document() {
    Document doc(Project{}, UuidSource(7));
    ok(doc, "piece.create_rectangle",
       {{"name", "Front"}, {"origin", pt(0, 0)}, {"width", 100}, {"height", 200}});
    return doc;
}

} // namespace

TEST_CASE("FR-APP-10: every command is listed with a JSON schema") {
    const std::vector<CommandInfo> commands = list_commands();
    REQUIRE(commands.size() >= 30);
    for (std::size_t i = 0; i < commands.size(); ++i) {
        CAPTURE(commands[i].name);
        if (i > 0) {
            CHECK(commands[i - 1].name < commands[i].name);
        }
        const json schema = json::parse(commands[i].schema_json);
        CHECK(schema["title"] == commands[i].name);
        CHECK(schema["type"] == "object");
        if (commands[i].name == std::string_view("fabric.add")) {
            // A fabric as the project writes it, looks and all.
            const json& fabric = schema["properties"]["fabric"]["properties"];
            CHECK(fabric.contains("appearance"));
            CHECK(fabric["appearance"]["required"].size() == 7);
        }
        CHECK(schema["additionalProperties"] == false);
        for (const json& required : schema["required"]) {
            CHECK(schema["properties"].contains(required.get<std::string>()));
        }
    }
}

TEST_CASE("FR-PAT-02: rectangle, circle and polygon pieces") {
    Document doc(Project{}, UuidSource(1));
    ok(doc, "piece.create_rectangle",
       {{"name", "Back"}, {"origin", pt(10, 20)}, {"width", 100}, {"height", 200}});
    CHECK(signed_area(last_piece(doc).outline) == doctest::Approx(20000.0));
    CHECK(last_piece(doc).name == "Back");

    ok(doc, "piece.create_circle", {{"name", "Circle"}, {"centre", pt(0, 0)}, {"radius", 50}});
    const double circle = signed_area(last_piece(doc).outline);
    CHECK(circle == doctest::Approx(std::numbers::pi * 2500.0).epsilon(1e-3));
    CHECK(loop_length(last_piece(doc).outline) ==
          doctest::Approx(2.0 * std::numbers::pi * 50.0).epsilon(1e-3));

    // Clockwise input comes out anticlockwise.
    ok(doc, "piece.create_polygon",
       {{"name", "Tri"}, {"points", json::array({pt(0, 0), pt(0, 30), pt(40, 0)})}});
    CHECK(signed_area(last_piece(doc).outline) == doctest::Approx(600.0));
    CHECK(doc.project().pieces.size() == 3);
}

TEST_CASE("FR-PAT-11: a refused command changes nothing") {
    Document doc = rectangle_document();
    const std::string before = to_json(doc.project());
    const std::string piece = id_of(last_piece(doc));

    CHECK(key_of(doc, "piece.explode", "{}") == "command.error.unknown");
    CHECK(key_of(doc, "piece.delete", "{not json") == "command.error.not_json");
    CHECK(key_of(doc, "piece.delete", "[]") == "command.error.wrong_type");
    CHECK(key_of(doc, "piece.delete", "{}") == "command.error.missing");
    CHECK(key_of(doc, "piece.delete", R"({"piece":")" + piece + R"(","colour":1})") ==
          "command.error.unknown_field");
    CHECK(key_of(doc, "piece.delete", R"({"piece":3})") == "command.error.wrong_type");
    CHECK(key_of(doc, "piece.delete", R"({"piece":"00000000-0000-0000-0000-000000000000"})") ==
          "command.error.bad_value");
    CHECK(key_of(doc, "piece.delete", R"({"piece":"0b7a3c5e-1f2d-4c3b-9a8e-7d6c5b4a3f2e"})") ==
          "command.error.not_found");
    CHECK(key_of(doc, "piece.create_rectangle",
                 R"({"name":"x","origin":[0,0],"width":-1,"height":5})") ==
          "command.error.bad_value");
    CHECK(key_of(doc, "piece.set_quantity", R"({"piece":")" + piece + R"(","quantity":1.5})") ==
          "command.error.wrong_type");
    CHECK(key_of(doc, "notch.add",
                 R"({"piece":")" + piece + R"(","edge":")" + piece +
                     R"(","fraction":0.5,"kind":"slit"})") == "command.error.not_found");
    CHECK(key_of(doc, "notch.add",
                 R"({"piece":")" + piece + R"(","edge":")" + node_id(last_piece(doc), 0) +
                     R"(","fraction":0.5,"kind":"round"})") == "command.error.bad_value");
    // A command whose result would not validate: a node moved so the outline turns clockwise.
    CHECK(key_of(doc, "node.move",
                 json{{"piece", piece},
                      {"node", node_id(last_piece(doc), 2)},
                      {"position", pt(-300, -300)}}
                     .dump()) == "project.error.winding");
    // A new object may not reuse an identifier.
    CHECK(key_of(doc, "point.add",
                 json{{"piece", piece}, {"id", piece}, {"position", pt(5, 5)}, {"kind", "drill"}}
                     .dump()) == "project.error.duplicate_id");

    CHECK(to_json(doc.project()) == before);
    CHECK(doc.undo_count() == 1);
    CHECK(doc.history().size() == 1);
}

TEST_CASE("FR-PAT-02: inserting a node keeps the curve and the notches in place") {
    Document doc = rectangle_document();
    const std::string piece = id_of(last_piece(doc));
    const std::string edge = node_id(last_piece(doc), 1); // (100,0) -> (100,200)
    // A straight segment has no handles to set.
    CHECK(key_of(doc, "segment.set_handles",
                 json{{"piece", piece},
                      {"node", edge},
                      {"handle_out", pt(0, 0)},
                      {"handle_in", pt(0, 0)}}
                     .dump()) == "command.error.not_cubic");

    ok(doc, "segment.set_kind", {{"piece", piece}, {"node", edge}, {"kind", "cubic"}});
    ok(doc, "segment.set_handles",
       {{"piece", piece},
        {"node", edge},
        {"handle_out", pt(160, 40)},
        {"handle_in", pt(140, 180)}});
    for (const double f : {0.2, 0.5, 0.9}) {
        ok(doc, "notch.add", {{"piece", piece}, {"edge", edge}, {"fraction", f}, {"kind", "slit"}});
    }
    const Piece before = last_piece(doc);
    const Cubic curve = loop_segment(before.outline, 1);

    ok(doc, "node.insert", {{"piece", piece}, {"node", edge}, {"fraction", 0.4}});
    const Piece& after = last_piece(doc);
    REQUIRE(after.outline.size() == 5);
    // The new node sits on the old curve at 40% of its length, and the halves retrace it.
    const Vec2 split_at = point_at(curve, parameter_at_fraction(curve, 0.4));
    CHECK(distance(after.outline[2].position, split_at) < 1e-9);
    CHECK(length(loop_segment(after.outline, 1)) + length(loop_segment(after.outline, 2)) ==
          doctest::Approx(length(curve)).epsilon(1e-9));
    for (std::size_t i = 0; i < before.notches.size(); ++i) {
        CHECK(distance(notch_position(before, before.notches[i]),
                       notch_position(after, after.notches[i])) < 1e-6);
    }
    CHECK(after.notches[0].edge == before.outline[1].id);
    CHECK(after.notches[1].edge == after.outline[2].id);

    // Deleting it again merges the halves back into one cubic with the original handles.
    ok(doc, "node.delete", {{"piece", piece}, {"node", after.outline[2].id.to_string()}});
    const Piece& merged = last_piece(doc);
    REQUIRE(merged.outline.size() == 4);
    CHECK(distance(merged.outline[1].handle_out, before.outline[1].handle_out) < 1e-9);
    CHECK(distance(merged.outline[1].handle_in, before.outline[1].handle_in) < 1e-9);
    CHECK(merged.outline[1].segment == SegmentKind::cubic);
    for (const Notch& n : merged.notches) {
        CHECK(n.edge == merged.outline[1].id);
        CHECK(n.fraction >= 0.0);
        CHECK(n.fraction <= 1.0);
    }
    CHECK(merged.notches[0].fraction < merged.notches[1].fraction);
    CHECK(merged.notches[1].fraction < merged.notches[2].fraction);
}

TEST_CASE("FR-PAT-02: deleting a corner keeps the outer handles of segments that were never one") {
    Document doc = rectangle_document(); // (0,0) (100,0) (100,200) (0,200)
    const std::string piece = id_of(last_piece(doc));
    const std::string corner = node_id(last_piece(doc), 1);
    // A curve leaving the corner with its first handle almost on the corner: a naive inverse
    // split would throw the merged handle metres away.
    ok(doc, "segment.set_kind", {{"piece", piece}, {"node", corner}, {"kind", "cubic"}});
    ok(doc, "segment.set_handles",
       {{"piece", piece},
        {"node", corner},
        {"handle_out", pt(100, 1)},
        {"handle_in", pt(100, 199)}});
    ok(doc, "node.delete", {{"piece", piece}, {"node", corner}});
    const Piece& merged = last_piece(doc);
    REQUIRE(merged.outline.size() == 3);
    CHECK(merged.outline[0].segment == SegmentKind::cubic);
    CHECK(distance(merged.outline[0].handle_out, Vec2{100.0 / 3.0, 0}) < 1e-9);
    CHECK(distance(merged.outline[0].handle_in, Vec2{100, 199}) < 1e-9);
}

TEST_CASE("FR-PAT-02: numeric edge length, node moves and seam allowance") {
    Document doc = rectangle_document();
    const std::string piece = id_of(last_piece(doc));

    // A straight edge: the end node moves along it.
    ok(doc, "edge.set_length",
       {{"piece", piece}, {"node", node_id(last_piece(doc), 0)}, {"length", 120}});
    CHECK(length(loop_segment(last_piece(doc).outline, 0)) == doctest::Approx(120.0));
    CHECK(last_piece(doc).outline[1].position == Vec2{120, 0});

    // A curve: scaled about its start, so its length is exact.
    const std::string edge = node_id(last_piece(doc), 2);
    ok(doc, "segment.set_kind", {{"piece", piece}, {"node", edge}, {"kind", "cubic"}});
    ok(doc, "segment.set_handles",
       {{"piece", piece}, {"node", edge}, {"handle_out", pt(80, 240)}, {"handle_in", pt(30, 160)}});
    ok(doc, "edge.set_length", {{"piece", piece}, {"node", edge}, {"length", 150}});
    CHECK(length(loop_segment(last_piece(doc).outline, 2)) == doctest::Approx(150.0).epsilon(1e-9));

    // Moving a node carries the handles either side of it.
    const Piece before = last_piece(doc);
    ok(doc, "node.move",
       {{"piece", piece},
        {"node", edge},
        {"position", pt(before.outline[2].position.x + 5, before.outline[2].position.y + 7)}});
    const Piece moved = last_piece(doc);
    CHECK(moved.outline[2].handle_out == before.outline[2].handle_out + Vec2{5, 7});
    CHECK(moved.outline[1].handle_in == before.outline[1].handle_in); // segment 1 is a line

    ok(doc, "piece.set_seam_allowance", {{"piece", piece}, {"seam_allowance", 15}});
    ok(doc, "edge.set_seam_allowance",
       {{"piece", piece}, {"edge", node_id(moved, 3)}, {"seam_allowance", 40}});
    CHECK(last_piece(doc).outline[0].seam_allowance == 15.0);
    CHECK(last_piece(doc).outline[3].seam_allowance == 40.0);
    CHECK(key_of(doc, "edge.set_seam_allowance",
                 json{{"piece", piece}, {"edge", node_id(moved, 3)}, {"seam_allowance", 101}}
                     .dump()) == "command.error.bad_value");
}

TEST_CASE("FR-PAT-04: dart and fold nodes are protected") {
    Document doc = rectangle_document();
    Project p = doc.project();
    Piece& piece = p.pieces[0];
    piece.darts.push_back(Dart{Uuid::parse("0b7a3c5e-1f2d-4c3b-9a8e-7d6c5b4a3f2e").value(),
                               piece.outline[0].id, piece.outline[1].id, piece.outline[2].id});
    piece.fold_edge = piece.outline[3].id;
    REQUIRE_FALSE(validate(p).has_value());
    Document dart(p, UuidSource(3));
    const std::string id = id_of(piece);
    CHECK(key_of(dart, "node.delete", json{{"piece", id}, {"node", node_id(piece, 1)}}.dump()) ==
          "command.error.dart");
    CHECK(key_of(dart, "node.insert",
                 json{{"piece", id}, {"node", node_id(piece, 0)}, {"fraction", 0.5}}.dump()) ==
          "command.error.dart");
    CHECK(key_of(dart, "node.insert",
                 json{{"piece", id}, {"node", node_id(piece, 3)}, {"fraction", 0.5}}.dump()) ==
          "command.error.fold");
    CHECK(key_of(dart, "segment.set_kind",
                 json{{"piece", id}, {"node", node_id(piece, 3)}, {"kind", "cubic"}}.dump()) ==
          "command.error.fold");
    ok(dart, "fold.clear", {{"piece", id}});
    ok(dart, "segment.set_kind", {{"piece", id}, {"node", node_id(piece, 3)}, {"kind", "cubic"}});
    CHECK(key_of(dart, "fold.set", json{{"piece", id}, {"edge", node_id(piece, 3)}}.dump()) ==
          "command.error.bad_value");
}

TEST_CASE("FR-PAT-03: internal lines, points, holes, grainline and backgrounds") {
    Document doc = rectangle_document();
    const std::string piece = id_of(last_piece(doc));
    ok(doc, "internal.add",
       {{"piece", piece}, {"kind", "fold"}, {"points", json::array({pt(50, 10), pt(50, 190)})}});
    ok(doc, "internal.add",
       {{"piece", piece},
        {"kind", "region"},
        {"points", json::array({pt(10, 150), pt(40, 150), pt(40, 190)})}});
    CHECK(last_piece(doc).internals[1].closed);
    ok(doc, "point.add", {{"piece", piece}, {"position", pt(30, 60)}, {"kind", "drill"}});
    ok(doc, "hole.add",
       {{"piece", piece}, {"points", json::array({pt(60, 60), pt(80, 60), pt(70, 80)})}});
    CHECK(signed_area(last_piece(doc).holes[0].nodes) < 0.0); // stored clockwise
    ok(doc, "grainline.set", {{"piece", piece}, {"start", pt(50, 20)}, {"end", pt(50, 180)}});
    ok(doc, "background.add",
       {{"image", "maps/photo.png"}, {"origin", pt(0, 0)}, {"mm_per_pixel", 0.25}});
    const std::string bg = doc.project().backgrounds[0].id.to_string();
    ok(doc, "background.set", {{"background", bg}, {"locked", false}, {"opacity", 0.5}});
    CHECK_FALSE(doc.project().backgrounds[0].locked);
    CHECK(doc.project().backgrounds[0].opacity == 0.5);

    // Moving and rotating the piece carries everything on it.
    ok(doc, "piece.move", {{"piece", piece}, {"offset", pt(10, -5)}});
    CHECK(last_piece(doc).points[0].position == Vec2{40, 55});
    CHECK(last_piece(doc).grainline->start == Vec2{60, 15});
    ok(doc, "piece.rotate", {{"piece", piece}, {"centre", pt(0, 0)}, {"degrees", 90}});
    CHECK(distance(last_piece(doc).points[0].position, Vec2{-55, 40}) < 1e-9);
    CHECK(signed_area(last_piece(doc).outline) == doctest::Approx(20000.0));

    ok(doc, "internal.delete",
       {{"piece", piece}, {"internal", last_piece(doc).internals[0].id.to_string()}});
    ok(doc, "hole.delete", {{"piece", piece}, {"hole", last_piece(doc).holes[0].id.to_string()}});
    ok(doc, "grainline.clear", {{"piece", piece}});
    ok(doc, "background.delete", {{"background", bg}});
    CHECK(last_piece(doc).internals.size() == 1);
    CHECK(last_piece(doc).holes.empty());
    CHECK_FALSE(last_piece(doc).grainline.has_value());
    CHECK(doc.project().backgrounds.empty());
}

TEST_CASE("FR-PAT-11: undo and redo, a new command discards the redo list") {
    Document doc = rectangle_document();
    const std::string piece = id_of(last_piece(doc));
    ok(doc, "piece.set_name", {{"piece", piece}, {"name", "Back"}});
    CHECK(doc.undo());
    CHECK(last_piece(doc).name == "Front");
    CHECK(doc.can_redo());
    ok(doc, "piece.set_quantity", {{"piece", piece}, {"quantity", 2}});
    CHECK_FALSE(doc.can_redo());
    CHECK(doc.history().size() == 2);
    CHECK(doc.undo());
    CHECK(doc.undo());
    CHECK(doc.project().pieces.empty());
    CHECK_FALSE(doc.undo());
    CHECK(doc.redo());
    CHECK(doc.redo());
    CHECK_FALSE(doc.redo());
    CHECK(last_piece(doc).quantity == 2);
}

TEST_CASE("FR-APP-10, FR-AI-02: several commands run as one step, all or none (pattern.steps)") {
    Document doc({}, UuidSource(5));
    Document one_by_one({}, UuidSource(5));
    const std::string piece = "00000000-0000-4000-8000-000000000001";
    const json create{
        {"id", piece}, {"name", "Yoke"}, {"origin", pt(0, 0)}, {"width", 100}, {"height", 50}};
    const json move{{"piece", piece}, {"offset", pt(10, 20)}};
    const auto steps = [](std::initializer_list<std::pair<const char*, json>> list) {
        json out = json::array();
        for (const auto& [name, args] : list) {
            out.push_back({{"command", name}, {"arguments", args}});
        }
        return json{{"steps", out}}.dump();
    };
    REQUIRE_FALSE(doc.run("pattern.steps",
                          steps({{"piece.create_rectangle", create}, {"piece.move", move}})));
    REQUIRE_FALSE(one_by_one.run("piece.create_rectangle", create.dump()));
    REQUIRE_FALSE(one_by_one.run("piece.move", move.dump()));
    CHECK(to_json(doc.project()) == to_json(one_by_one.project()));
    CHECK(doc.undo_count() == 1);

    // The ids it made are kept with the step: run again from its record, the result is the same.
    Document again;
    const CommandRecord record = doc.history().front();
    REQUIRE_FALSE(again.run(record.name, record.args_json));
    CHECK(to_json(again.project()) == to_json(doc.project()));

    REQUIRE(doc.undo());
    CHECK(doc.project().pieces.empty());

    // The second step fails, so the first is not done either.
    const std::string before = to_json(doc.project());
    const auto refused = doc.run(
        "pattern.steps", steps({{"piece.create_rectangle", create},
                                {"piece.delete", {{"piece", UuidSource(9).next().to_string()}}}}));
    REQUIRE(refused);
    CHECK(to_json(doc.project()) == before);
    // Not within itself, and not an unknown command.
    CHECK(doc.run("pattern.steps", steps({{"pattern.steps", json::parse(steps({}))}})));
    CHECK(doc.run("pattern.steps", steps({{"piece.sing", json::object()}})));
    CHECK(doc.run("pattern.steps", steps({})));
}

TEST_CASE("FR-PAT-11: a piece held across a change stays readable, with its old values") {
    Document doc = rectangle_document();
    const Piece& held = last_piece(doc);
    const std::string id = id_of(held);
    for (std::size_t i = 0; i + 2 < Document::kept_projects; ++i) {
        ok(doc, "piece.set_name", {{"piece", id}, {"name", "Name " + std::to_string(i)}});
    }
    CHECK(doc.undo());
    CHECK(doc.redo());
    CHECK(held.name == "Front");
    CHECK(held.outline.size() == 4);
    CHECK(last_piece(doc).name != "Front");
}

TEST_CASE("FR-PAT-11: the history forgets its oldest steps only past its memory budget") {
    // A two-piece project; moving one piece copies only that piece into the history.
    Document doc(Project{}, UuidSource(3), 200'000);
    json ring = json::array(); // 400 points: about 40 kB a copy
    for (int i = 0; i < 400; ++i) {
        const double a = 2.0 * std::numbers::pi * i / 400.0;
        ring.push_back(pt(100.0 * std::cos(a), 100.0 * std::sin(a)));
    }
    ok(doc, "piece.create_polygon", {{"name", "Big"}, {"points", ring}});
    ok(doc, "piece.create_rectangle",
       {{"name", "Small"}, {"origin", pt(300, 0)}, {"width", 10}, {"height", 10}});
    const std::string small = id_of(last_piece(doc));
    for (int i = 0; i < 100; ++i) {
        ok(doc, "piece.move", {{"piece", small}, {"offset", pt(1, 0)}});
    }
    // Each move stores one small piece, so all 102 steps fit.
    CHECK(doc.undo_count() == 102);
    const std::string big = id_of(doc.project().pieces.front());
    for (int i = 0; i < 100; ++i) {
        ok(doc, "piece.move", {{"piece", big}, {"offset", pt(0, 1)}});
    }
    // The big piece's copies pass the budget: old steps are gone, recent ones still undo.
    CHECK(doc.undo_count() < 202);
    CHECK(doc.undo_count() >= 1);
    CHECK(doc.history().size() == doc.undo_count());
    const double y = doc.project().pieces.front().outline.front().position.y;
    CHECK(doc.undo());
    CHECK(doc.project().pieces.front().outline.front().position.y == doctest::Approx(y - 1));
    while (doc.undo()) {
    }
    CHECK(doc.project().pieces.size() == 2); // the creations were forgotten, not undone
}
namespace {

// Arguments for `name` that are usually valid for the current project (M1 criterion A3). When
// the command needs something the piece lacks (a notch to delete, a fold to unfold), the
// command that adds it is returned instead, so the next draw can succeed.
std::pair<std::string, json> command_for(std::string name, const Project& project,
                                         std::mt19937_64& rng) {
    const auto uniform = [&rng](double lo, double hi) {
        return std::uniform_real_distribution<double>(lo, hi)(rng);
    };
    const auto index = [&rng](std::size_t n) {
        return std::uniform_int_distribution<std::size_t>(0, n - 1)(rng);
    };
    const auto pick = [&index](const auto& list) {
        return list[index(list.size())].id.to_string();
    };
    if (name == "pattern.add") {
        Document imported(Project{}, UuidSource(rng()));
        ok(imported, "piece.create_rectangle",
           {{"name", "Imported"},
            {"origin", pt(uniform(-500, 500), uniform(-500, 500))},
            {"width", uniform(50, 300)},
            {"height", uniform(50, 300)}});
        return {name, {{"pieces", json::parse(to_json(imported.project()))["pieces"]}}};
    }
    if (project.pieces.empty() && !name.starts_with("piece.create") &&
        !name.starts_with("background.")) {
        name = "piece.create_rectangle";
    }
    if (name.starts_with("elastic.") && !project.elastics.empty() && name != "elastic.add") {
        const std::string id = pick(project.elastics);
        if (name == "elastic.set") {
            return {name, {{"elastic", id}, {"ratio", uniform(0.3, 1)}}};
        }
        return {name, {{"elastic", id}}};
    }
    if (name.starts_with("seam.") || name.starts_with("elastic.")) {
        // Whole outline segments that may be sewn: not dart legs, not the fold.
        std::vector<json> runs;
        for (const Piece& p : project.pieces) {
            for (const Node& n : p.outline) {
                const bool leg = std::any_of(p.darts.begin(), p.darts.end(), [&](const Dart& d) {
                    return d.leg_a == n.id || d.apex == n.id;
                });
                if (!leg && !(p.fold_edge && *p.fold_edge == n.id)) {
                    runs.push_back({{"piece", p.id.to_string()},
                                    {"from", {{"edge", n.id.to_string()}, {"fraction", 0.0}}},
                                    {"to", {{"edge", n.id.to_string()}, {"fraction", 1.0}}},
                                    {"reversed", index(2) == 0}});
                }
            }
        }
        if (runs.size() < 2) {
            name = "piece.create_rectangle";
        } else if (name.starts_with("elastic.")) {
            return {"elastic.add",
                    {{"run", runs[index(runs.size())]},
                     {"ratio", uniform(0.3, 1)},
                     {"strength_n", uniform(1, 100)}}};
        } else if (name == "seam.create" || project.seams.empty()) {
            const std::size_t i = index(runs.size());
            const std::size_t k = (i + 1 + index(runs.size() - 1)) % runs.size();
            return {"seam.create", {{"a", json::array({runs[i]})}, {"b", json::array({runs[k]})}}};
        } else {
            const Seam& seam = project.seams[index(project.seams.size())];
            const std::string id = seam.id.to_string();
            if (name == "seam.set_runs") {
                // The same stretches, sides swapped.
                const auto side = [](const std::vector<SeamRun>& list) {
                    json out = json::array();
                    for (const SeamRun& r : list) {
                        out.push_back(
                            {{"piece", r.piece.to_string()},
                             {"from",
                              {{"edge", r.from.edge.to_string()}, {"fraction", r.from.fraction}}},
                             {"to", {{"edge", r.to.edge.to_string()}, {"fraction", r.to.fraction}}},
                             {"reversed", r.reversed}});
                    }
                    return out;
                };
                return {name, {{"seam", id}, {"a", side(seam.b)}, {"b", side(seam.a)}}};
            }
            if (name == "seam.set_welded") {
                // A folded seam stays welded; its fold goes first.
                const bool folded = seam.fold_angle_deg || seam.fold_strength;
                if (folded) {
                    return {"seam.set_properties", {{"seam", id}}};
                }
                return {name, {{"seam", id}, {"welded", !seam.welded}}};
            }
            if (name == "seam.set_properties") {
                json args{{"seam", id}, {"stiffness", uniform(0.05, 20)}};
                if (seam.welded) {
                    args["fold_angle_deg"] = uniform(-180, 180);
                    args["fold_strength"] = uniform(0.05, 20);
                }
                return {name, args};
            }
            return {name, {{"seam", id}}};
        }
    }
    if (name == "piece.create_rectangle") {
        return {name,
                {{"name", "R"},
                 {"origin", pt(uniform(-500, 500), uniform(-500, 500))},
                 {"width", uniform(20, 300)},
                 {"height", uniform(20, 300)}}};
    }
    if (name == "piece.create_circle") {
        return {name,
                {{"name", "C"},
                 {"centre", pt(uniform(-500, 500), uniform(-500, 500))},
                 {"radius", uniform(10, 150)}}};
    }
    if (name == "piece.create_polygon") {
        json points = json::array();
        const std::size_t n = 3 + index(6);
        const double r = uniform(20, 200);
        for (std::size_t i = 0; i < n; ++i) {
            const double a =
                2.0 * std::numbers::pi * static_cast<double>(i) / static_cast<double>(n);
            points.push_back(pt(r * std::cos(a), r * std::sin(a)));
        }
        return {name, {{"name", "P"}, {"points", points}}};
    }
    if (name.starts_with("fabric.")) {
        // Fabric commands need a fabric, and assignments need one assigned.
        if (name == "fabric.add_preset" || project.fabrics.empty()) {
            const auto ps = fabric::presets();
            return {"fabric.add_preset", {{"preset", ps[index(ps.size())].id}}};
        }
        const std::string fab = pick(project.fabrics);
        const std::string piece = pick(project.pieces);
        if (name == "fabric.add") {
            json f = json::parse(fabric::to_fufab(project.fabrics[0].fabric));
            f.erase("schema");
            return {name, {{"fabric", f}}};
        }
        if (name == "fabric.set") {
            const auto table = fabric::parameter_table();
            const fabric::ParameterInfo& info = table[index(table.size())];
            return {name,
                    {{"fabric", fab},
                     {"parameter", info.key},
                     {"value", uniform(info.minimum, info.maximum)}}};
        }
        if (name == "fabric.clear_bias" && index(2) == 0) {
            return {"fabric.set",
                    {{"fabric", fab}, {"parameter", fabric::bias_key}, {"value", 20}}};
        }
        if (name == "fabric.measure") {
            return {name,
                    {{"fabric", fab},
                     {"date", "2026-12-24"},
                     {"swatch", "Shelf 3"},
                     {"readings", {{"thickness_mm", uniform(0.1, 2)}}}}};
        }
        if (name == "fabric.measure_by_photo") {
            const double warp = uniform(1, 50);
            const double weft = uniform(1, 50);
            return {name,
                    {{"fabric", fab},
                     {"date", "2026-12-24"},
                     {"swatch", "Shelf 3"},
                     {"estimate",
                      {{"warp", warp},
                       {"warp_low", 0.8 * warp},
                       {"warp_high", 1.2 * warp},
                       {"weft", weft},
                       {"weft_low", 0.8 * weft},
                       {"weft_high", 1.2 * weft},
                       {"misfit_mm", 1.5},
                       {"swatch_weight_g", uniform(5, 40)},
                       {"thickness_mm", uniform(0.1, 2)}}}}};
        }
        if (name == "fabric.rename") {
            return {name, {{"fabric", fab}, {"name", "Fabraic áéíóú"}}};
        }
        if (name == "fabric.assign" || project.assignments.empty()) {
            return {"fabric.assign", {{"pieces", json::array({piece})}, {"fabric", fab}}};
        }
        if (name == "fabric.unassign") {
            return {name,
                    {{"pieces", json::array({project.assignments.begin()->first.to_string()})}}};
        }
        return {name, {{"fabric", fab}}}; // fabric.delete, fabric.clear_bias
    }
    if (name.starts_with("motion.")) {
        const Movement& motion = project.motion;
        if (name == "motion.set") {
            return {name, {{"fade_s", uniform(0, 1)}, {"fps", frame_rates.at(index(4))}}};
        }
        if (name.ends_with("_recording") && !motion.recordings.empty()) {
            json args{{"recording", motion.recordings[0].id.to_string()}};
            if (name == "motion.set_recording") {
                args["bones"] = {{"hips", "Bip01"}, {"head", "Skull"}};
            }
            return {name, args};
        }
        if (name == "motion.import" || name.ends_with("_recording")) {
            return {"motion.import",
                    {{"name", "Walk"}, {"file", "walk.bvh"}, {"bones", {{"hips", "Pelvis"}}}}};
        }
        if (name == "motion.set_runway") {
            return {name, {{"character", "elderly"}}};
        }
        if (name == "motion.add_step" || motion.steps.empty()) {
            return {"motion.add_step", {{"clip", "walk_angry"}, {"seconds", uniform(1, 9)}}};
        }
        json args{{"step", motion.steps[index(motion.steps.size())].id.to_string()}};
        if (name == "motion.set_step") {
            args["position"] = index(motion.steps.size());
            args["seconds"] = uniform(1, 9);
        }
        return {name, args};
    }
    const auto near_origin = [&](double r) { return pt(uniform(-r, r), uniform(-r, r)); };
    const auto point3 = [&](double lo, double hi) {
        return json::array({uniform(lo, hi), uniform(lo, hi), uniform(lo, hi)});
    };
    const bool builtin = project.scene.body.source == BodySource::builtin;
    if (name == "body.set_pose" && !builtin) {
        name = "body.set_parameters"; // which brings the built-in body back
    }
    if (name == "body.set_transform" && builtin) {
        name = "body.import";
    }
    if (name == "body.import") {
        // Arrangement points belong to the built-in body: such a placement is replaced first.
        for (const Placement& placed : project.scene.placements) {
            if (placed.arrangement) {
                return {"piece.place",
                        {{"piece", placed.piece.to_string()},
                         {"position_mm", point3(-500, 500)},
                         {"rotation_deg", point3(-180, 180)}}};
            }
        }
        return {name, {{"file", index(2) == 0 ? "bodies/form.obj" : "bodies/form.glb"}}};
    }
    if (name == "body.set_transform") {
        return {name,
                {{"position_mm", point3(-100, 100)},
                 {"rotation_deg", point3(-180, 180)},
                 {"scale", uniform(0.5, 2)}}};
    }
    if (name == "body.set_parameters") {
        return {name, {{"parameters", {{"height", uniform(0, 1)}}}}};
    }
    if (name == "body.fit") {
        return {name,
                {{"parameters", {{"height", uniform(0, 1)}, {"weight", uniform(0, 1)}}},
                 {"measurements", {{"waist", uniform(600, 900)}, {"hip", uniform(800, 1200)}}}}};
    }
    if (name == "body.set_pose") {
        const std::vector<const char*> poses{"a", "t", "relaxed"};
        return {name, {{"pose", poses[index(3)]}}};
    }
    if (name == "scene.set_simulation") {
        const std::vector<const char*> qualities{"draft", "normal", "fine"};
        json args{{"quality", qualities[index(3)]}, {"solver", index(2) == 0 ? "auto" : "cpu"}};
        if (index(2) == 0) {
            args["particle_distance_mm"] = uniform(3, 30);
            args["substeps"] = 1 + static_cast<int>(index(20));
            args["global_damping"] = uniform(0, 1);
        }
        return {name, args};
    }
    if (name == "block.add") {
        // Of a built-in body only; and the project is kept small enough for the time it takes.
        if (builtin && project.pieces.size() < 12) {
            return {
                name,
                {{"kind", std::array{"bodice", "bodice_sleeves", "skirt", "trousers"}[index(4)]}}};
        }
        return {"piece.delete", {{"piece", pick(project.pieces)}}}; // until there is room
    }
    if (name == "pattern.steps") {
        if (!project.pieces.empty()) {
            const json move{{"command", "piece.move"},
                            {"arguments",
                             {{"piece", pick(project.pieces)}, {"offset", pt(uniform(-9, 9), 3)}}}};
            const json add{{"command", "piece.create_rectangle"},
                           {"arguments",
                            {{"name", "S"}, {"origin", pt(0, 0)}, {"width", 40}, {"height", 30}}}};
            return {name, {{"steps", json::array({move, add})}}};
        }
        name = "piece.move";
    }
    if (name == "sample.add") {
        if (project.pieces.size() < 12) {
            const auto samples = sample_ids();
            return {name, {{"sample", samples[index(samples.size())]}}};
        }
        return {"piece.delete", {{"piece", pick(project.pieces)}}};
    }
    if (name == "pin.delete" && !project.pins.empty()) {
        return {name, {{"pin", pick(project.pins)}}};
    }
    if (name == "tack.delete" && !project.tacks.empty()) {
        return {name, {{"tack", pick(project.tacks)}}};
    }
    if (name.starts_with("background.")) {
        if (name == "background.add" || project.backgrounds.empty()) {
            return {"background.add",
                    {{"image", "maps/bg.png"},
                     {"origin", near_origin(100)},
                     {"mm_per_pixel", uniform(0.1, 1)}}};
        }
        const std::string bg = pick(project.backgrounds);
        if (name == "background.set") {
            return {name, {{"background", bg}, {"opacity", uniform(0, 1)}, {"locked", true}}};
        }
        return {name, {{"background", bg}}};
    }

    const Piece& p = project.pieces[index(project.pieces.size())];
    const std::string piece = p.id.to_string();
    const Node& node = p.outline[index(p.outline.size())];
    const std::string nid = node.id.to_string();
    const auto near = [&](Vec2 v, double r) {
        return pt(v.x + uniform(-r, r), v.y + uniform(-r, r));
    };
    // A straight outline edge, for darts and folds; the random node when there is none.
    std::vector<std::size_t> lines;
    for (std::size_t i = 0; i < p.outline.size(); ++i) {
        if (p.outline[i].segment == SegmentKind::line) {
            lines.push_back(i);
        }
    }
    const std::size_t straight = lines.empty() ? 0 : lines[index(lines.size())];

    if (name == "piece.move") {
        return {name, {{"piece", piece}, {"offset", pt(uniform(-50, 50), uniform(-50, 50))}}};
    }
    // A cloth point at an outline node: on the piece whatever its shape.
    const auto cloth = [&](const Piece& q) {
        const Vec2 at = q.outline[index(q.outline.size())].position;
        return json{{"piece", q.id.to_string()}, {"point_mm", pt(at.x, at.y)}};
    };
    if (name.starts_with("pin.")) {
        json args{{"at", cloth(p)}};
        if (index(2) == 0) {
            args["world_mm"] = point3(-500, 500);
        }
        return {"pin.add", args};
    }
    if (name.starts_with("tack.")) {
        const json b = index(2) == 0 ? cloth(project.pieces[index(project.pieces.size())])
                                     : json{{"body_mm", point3(-300, 300)}};
        return {"tack.add", {{"a", cloth(p)}, {"b", b}}};
    }
    if (name == "piece.place") {
        json args{{"piece", piece},
                  {"position_mm", point3(-500, 500)},
                  {"rotation_deg", point3(-180, 180)},
                  {"layer", static_cast<int>(index(10))}};
        if (index(2) == 0) {
            args["wrap_radius_mm"] = uniform(100, 300);
        }
        if (builtin && index(2) == 0) {
            args["arrangement"] = std::string(arrangement_names[index(arrangement_names.size())]);
        }
        return {name, args};
    }
    if (name == "piece.slash" || name == "piece.add_pleats" || name == "piece.add_fullness") {
        const std::size_t half = p.outline.size() / 2;
        const std::size_t from = index(p.outline.size());
        const std::size_t to = (from + half) % p.outline.size();
        const auto edge = [&](std::size_t i) { return p.outline[i].id.to_string(); };
        if (name == "piece.add_fullness") {
            return {name,
                    {{"piece", piece},
                     {"from", edge(from)},
                     {"to", edge(to)},
                     {"count", 1 + static_cast<int>(index(3))},
                     {"open_from_mm", uniform(0, 30)},
                     {"open_to_mm", uniform(1, 30)}}};
        }
        json args{{"piece", piece},
                  {"from", {{"edge", edge(from)}, {"fraction", uniform(0.3, 0.7)}}},
                  {"to", {{"edge", edge(to)}, {"fraction", uniform(0.3, 0.7)}}}};
        if (name == "piece.slash") {
            args["open_from_mm"] = uniform(1, 30);
            args["open_to_mm"] = uniform(0, 30);
        } else {
            args["kind"] = std::array{"knife", "box", "inverted", "tuck"}[index(4)];
            args["count"] = 1 + static_cast<int>(index(2));
            args["depth_mm"] = uniform(1, 10);
            args["spacing_mm"] = uniform(20, 25);
        }
        return {name, args};
    }
    if (name == "piece.freeze") {
        return {name, {{"piece", piece}, {"frozen", index(3) != 0}}};
    }
    if (name == "piece.rotate") {
        return {name,
                {{"piece", piece},
                 {"centre", near(node.position, 10)},
                 {"degrees", uniform(-180, 180)}}};
    }
    if (name == "piece.delete" || name == "piece.unlink" || name == "fold.clear" ||
        name == "grainline.clear") {
        if (name == "piece.unlink" && !p.symmetry) {
            name = "piece.mirror";
        } else if (name == "fold.clear" && !p.fold_edge) {
            name = "fold.set";
        } else if (name == "grainline.clear" && !p.grainline) {
            name = "grainline.set";
        } else {
            return {name, {{"piece", piece}}};
        }
    }
    if (name == "piece.mirror") {
        double right = -1e9;
        for (const Node& n : p.outline) {
            right = std::max(right, n.position.x);
        }
        return {name,
                {{"piece", piece},
                 {"axis_start", pt(right + 20, 0)},
                 {"axis_end", pt(right + 20, 1)},
                 {"linked", index(2) == 0}}};
    }
    if (name == "piece.unfold") {
        if (p.fold_edge && !p.symmetry) {
            return {name, {{"piece", piece}}};
        }
        name = "fold.set";
    }
    if (name == "fold.set") {
        return {name, {{"piece", piece}, {"edge", p.outline[straight].id.to_string()}}};
    }
    if (name == "grainline.set") {
        return {name,
                {{"piece", piece},
                 {"start", near(node.position, 20)},
                 {"end", near(node.position, 80)}}};
    }
    if (name == "map.stroke") {
        return {name,
                {{"piece", piece},
                 {"channel", "stiffness"},
                 {"operation", "add"},
                 {"points", json::array({near(node.position, 50), near(node.position, 50)})},
                 {"radius_mm", uniform(5, 60)},
                 {"hardness", uniform(0, 1)},
                 {"strength", uniform(0, 1)},
                 {"value", uniform(0.05, 20)}}};
    }
    if (name == "map.fill") {
        return {name, {{"piece", piece}, {"channel", "density"}, {"value", uniform(0.05, 20)}}};
    }
    if (name == "map.gradient") {
        return {name,
                {{"piece", piece},
                 {"channel", "shrink"},
                 {"from", near(node.position, 20)},
                 {"to", near(node.position, 80)},
                 {"from_value", uniform(0.8, 1)},
                 {"to_value", uniform(1, 1.2)}}};
    }
    if (name == "print.set") {
        return {name,
                {{"piece", piece},
                 {"offset_mm", {uniform(-50, 50), uniform(-50, 50)}},
                 {"scale", uniform(0.5, 2)}}};
    }
    if (name == "print.reset") {
        return {name, {{"piece", piece}}};
    }
    if (name == "map.clear") {
        return {name, {{"piece", piece}, {"channel", "density"}}};
    }
    if ((name == "interfacing.set" || name == "interfacing.delete") &&
        !project.interfacing.empty()) {
        json args{{"interfacing", pick(project.interfacing)}};
        if (name == "interfacing.set") {
            args["bending_warp"] = uniform(1, 100);
        }
        return {name, args};
    }
    if (name.starts_with("interfacing.")) {
        return {"interfacing.add", {{"piece", piece}, {"preset", "medium_fusible"}}};
    }
    if (name == "piece.set_name") {
        return {name, {{"piece", piece}, {"name", "Piece áéíóú"}}};
    }
    if (name == "piece.set_quantity") {
        return {name, {{"piece", piece}, {"quantity", 1 + static_cast<int>(index(4))}}};
    }
    if (name == "piece.set_seam_allowance") {
        return {name, {{"piece", piece}, {"seam_allowance", uniform(0, 20)}}};
    }
    if (name == "node.insert") {
        return {name, {{"piece", piece}, {"node", nid}, {"fraction", uniform(0.05, 0.95)}}};
    }
    if (name == "node.move") {
        return {name, {{"piece", piece}, {"node", nid}, {"position", near(node.position, 5)}}};
    }
    if (name == "node.delete") {
        return {name, {{"piece", piece}, {"node", nid}}};
    }
    if (name == "segment.set_kind") {
        return {name,
                {{"piece", piece}, {"node", nid}, {"kind", index(2) == 0 ? "line" : "cubic"}}};
    }
    if (name == "segment.set_handles") {
        // Aim at a curved segment when the piece has one; a straight one is refused.
        const auto cubic = std::find_if(p.outline.begin(), p.outline.end(), [](const Node& n) {
            return n.segment == SegmentKind::cubic;
        });
        if (cubic == p.outline.end()) {
            return {"segment.set_kind", {{"piece", piece}, {"node", nid}, {"kind", "cubic"}}};
        }
        return {name,
                {{"piece", piece},
                 {"node", cubic->id.to_string()},
                 {"handle_out", near(cubic->handle_out, 3)},
                 {"handle_in", near(cubic->handle_in, 3)}}};
    }
    if (name == "edge.set_length") {
        return {name, {{"piece", piece}, {"node", nid}, {"length", uniform(10, 300)}}};
    }
    if (name == "edge.set_seam_allowance") {
        return {name, {{"piece", piece}, {"edge", nid}, {"seam_allowance", uniform(0, 30)}}};
    }
    if (name == "dart.delete" && !p.darts.empty()) {
        return {name, {{"piece", piece}, {"dart", pick(p.darts)}}};
    }
    if (name == "dart.set_width" && !p.darts.empty()) {
        const Dart& d = p.darts[index(p.darts.size())];
        const auto at = [&p](const Uuid& id) {
            return std::find_if(p.outline.begin(), p.outline.end(),
                                [&id](const Node& n) { return n.id == id; })
                ->position;
        };
        return {name,
                {{"piece", piece},
                 {"dart", d.id.to_string()},
                 {"width_mm", distance(at(d.leg_a), at(d.leg_b)) * uniform(0.7, 1.3)}}};
    }
    if (name.starts_with("dart.")) {
        // A dart a fifth of the edge wide, its apex inside the piece (left of the edge).
        const Node& a = p.outline[straight];
        const Vec2 b = p.outline[(straight + 1) % p.outline.size()].position;
        const Vec2 d = b - a.position;
        const Vec2 mid = a.position + 0.5 * d;
        return {"dart.add",
                {{"piece", piece},
                 {"edge", a.id.to_string()},
                 {"fraction", 0.5},
                 {"width", 0.2 * std::hypot(d.x, d.y)},
                 {"apex", pt(mid.x - 0.3 * d.y, mid.y + 0.3 * d.x)}}};
    }
    if (name == "notch.move" && !p.notches.empty()) {
        return {name,
                {{"piece", piece},
                 {"notch", pick(p.notches)},
                 {"edge", nid},
                 {"fraction", uniform(0, 1)}}};
    }
    if (name == "notch.delete" && !p.notches.empty()) {
        return {name, {{"piece", piece}, {"notch", pick(p.notches)}}};
    }
    if (name.starts_with("notch.")) {
        return {"notch.add",
                {{"piece", piece}, {"edge", nid}, {"fraction", uniform(0, 1)}, {"kind", "v"}}};
    }
    if (name == "internal.delete" && !p.internals.empty()) {
        return {name, {{"piece", piece}, {"internal", pick(p.internals)}}};
    }
    const auto fold_line = std::find_if(p.internals.begin(), p.internals.end(),
                                        [](const Path& l) { return l.kind == PathKind::fold; });
    if (name == "path.set_fold" && fold_line != p.internals.end()) {
        return {name,
                {{"piece", piece},
                 {"path", fold_line->id.to_string()},
                 {"fold_angle_deg", uniform(-180, 180)},
                 {"fold_strength", uniform(0.05, 20)}}};
    }
    if (name.starts_with("internal.") || name == "path.set_fold") {
        return {"internal.add",
                {{"piece", piece},
                 {"kind", name == "path.set_fold" || index(2) == 0 ? "fold" : "mark"},
                 {"points", json::array({near(node.position, 30), near(node.position, 30)})}}};
    }
    if (name == "point.move" && !p.points.empty()) {
        return {
            name,
            {{"piece", piece}, {"point", pick(p.points)}, {"position", near(node.position, 20)}}};
    }
    if (name == "point.delete" && !p.points.empty()) {
        return {name, {{"piece", piece}, {"point", pick(p.points)}}};
    }
    if (name.starts_with("point.")) {
        return {"point.add",
                {{"piece", piece}, {"position", near(node.position, 20)}, {"kind", "mark"}}};
    }
    if (name == "hole.delete" && !p.holes.empty()) {
        return {name, {{"piece", piece}, {"hole", pick(p.holes)}}};
    }
    // hole.add, and hole.delete on a piece without holes.
    const Vec2 c = node.position;
    return {"hole.add",
            {{"piece", piece},
             {"points", json::array({pt(c.x, c.y), pt(c.x + 5, c.y), pt(c.x, c.y + 5)})}}};
}
} // namespace

TEST_CASE("FR-PAT-11: 200 commands, 200 undos and 200 redos are byte-identical (M1 A3)") {
    Document doc(Project{}, UuidSource(20261207));
    std::mt19937_64 rng(42);
    std::vector<std::string> states{to_json(doc.project())};
    std::size_t attempts = 0;
    std::map<std::string, int> succeeded;
    std::vector<std::string> names;
    for (const CommandInfo& c : list_commands()) {
        names.push_back(c.name);
    }
    while (doc.undo_count() < 200 && attempts < 20'000) {
        ++attempts;
        // Three draws in four favour a command that has not yet succeeded, so all are covered.
        std::vector<std::string> pending;
        std::copy_if(names.begin(), names.end(), std::back_inserter(pending),
                     [&](const std::string& n) { return succeeded[n] == 0; });
        const std::vector<std::string>& pool = !pending.empty() && rng() % 4 != 0 ? pending : names;
        const std::string wanted = pool[rng() % pool.size()];
        const auto [name, args] = command_for(wanted, doc.project(), rng);
        if (!doc.run(name, args.dump())) {
            states.push_back(to_json(doc.project()));
            ++succeeded[name];
        }
    }
    REQUIRE(doc.undo_count() == 200);
    for (const std::string& name : names) {
        INFO(name);
        CHECK(succeeded[name] > 0);
    }
    MESSAGE("200 commands from " << attempts << " attempts; final project " << states.back().size()
                                 << " bytes");

    for (std::size_t i = 200; i > 0; --i) {
        REQUIRE(doc.undo());
        REQUIRE(to_json(doc.project()) == states[i - 1]);
    }
    CHECK_FALSE(doc.can_undo());
    for (std::size_t i = 1; i <= 200; ++i) {
        REQUIRE(doc.redo());
        REQUIRE(to_json(doc.project()) == states[i]);
    }

    // Replaying the recorded commands on a fresh document gives the same bytes (M1 A2).
    Document replay;
    for (const CommandRecord& r : doc.history()) {
        REQUIRE_FALSE(replay.run(r.name, r.args_json).has_value());
    }
    CHECK(to_json(replay.project()) == states.back());
    CHECK(replay.project() == doc.project()); // the painted values too
    CHECK(replay.history() == doc.history());

    // And the saved file reads back to the same project, whose painted values are in the container.
    Message error;
    std::optional<Project> read = from_json(states.back(), error);
    REQUIRE(read.has_value());
    REQUIRE(read->maps.size() == doc.project().maps.size());
    for (std::size_t i = 0; i < read->maps.size(); ++i) {
        read->maps[i].texels = doc.project().maps[i].texels;
    }
    CHECK(*read == doc.project());
}

TEST_CASE("ADR 0003: deleting a piece drops its seams and fabric assignment, undo restores them") {
    Document doc = rectangle_document();
    ok(doc, "piece.create_rectangle",
       {{"name", "Back"}, {"origin", pt(150, 0)}, {"width", 100}, {"height", 200}});
    Project project = doc.project();
    const Piece& front = project.pieces[0];
    const Piece& back = project.pieces[1];
    // Front's right side (segment 1, going up) to back's left side (segment 3, going down).
    project.seams.push_back(
        {UuidSource(5).next(),
         {{front.id, {front.outline[1].id, 0.0}, {front.outline[1].id, 1.0}, false}},
         {{back.id, {back.outline[3].id, 0.0}, {back.outline[3].id, 1.0}, false}}});
    ProjectFabric fabric;
    fabric.id = UuidSource(6).next();
    fabric.fabric.name = "Calico";
    fabric.fabric.parameters = {.density_g_m2 = 150,
                                .thickness_mm = 0.35,
                                .stretch_warp_n_m = 5000,
                                .stretch_weft_n_m = 4000,
                                .shear_n_m = 60,
                                .compression_ratio = 0.1,
                                .bending_warp_un_m = 15,
                                .bending_weft_un_m = 12,
                                .bending_bias_un_m = std::nullopt,
                                .bend_stiffening = 0,
                                .strain_limit_percent = 10,
                                .damping = 0.1,
                                .friction_body = 0.4,
                                .friction_cloth = 0.3,
                                .air_drag = 0.02};
    project.fabrics.push_back(fabric);
    project.assignments[front.id] = fabric.id;
    project.assignments[back.id] = fabric.id;
    REQUIRE_FALSE(validate(project).has_value());
    const std::string before = to_json(project);

    Document sewn(project, UuidSource(8));
    ok(sewn, "piece.delete", {{"piece", project.pieces[1].id.to_string()}});
    CHECK(sewn.project().seams.empty());
    CHECK(sewn.project().assignments.size() == 1);
    CHECK(sewn.project().fabrics.size() == 1); // the fabric stays in the project
    ok(sewn, "piece.delete", {{"piece", project.pieces[0].id.to_string()}});
    CHECK(sewn.project().assignments.empty());
    CHECK(sewn.undo());
    CHECK(sewn.undo());
    CHECK(to_json(sewn.project()) == before);
}

namespace {

std::string fabric_id(const Document& doc, std::size_t i) {
    return doc.project().fabrics.at(i).id.to_string();
}

} // namespace

TEST_CASE("FR-FAB-02, FR-FAB-03: add a preset, assign it, unassign it, each undoes") {
    Document doc = rectangle_document();
    const std::string piece = id_of(last_piece(doc));
    ok(doc, "fabric.add_preset", {{"preset", "denim"}});
    REQUIRE(doc.project().fabrics.size() == 1);
    CHECK(doc.project().fabrics[0].fabric == fabric::find_preset("denim")->fabric);
    ok(doc, "fabric.add_preset", {{"preset", "satin"}, {"name", "Sról"}});
    CHECK(doc.project().fabrics[1].fabric.name == "Sról");
    CHECK(key_of(doc, "fabric.add_preset", R"({"preset": "tweed"})") == "command.error.bad_value");

    const std::string denim = fabric_id(doc, 0);
    ok(doc, "fabric.assign", {{"pieces", json::array({piece})}, {"fabric", denim}});
    CHECK(doc.project().assignments.at(last_piece(doc).id).to_string() == denim);
    CHECK(key_of(doc, "fabric.assign",
                 json{{"pieces", json::array({denim})}, {"fabric", denim}}.dump()) ==
          "command.error.not_found");
    CHECK(key_of(doc, "fabric.assign",
                 json{{"pieces", json::array({piece})}, {"fabric", piece}}.dump()) ==
          "command.error.not_found");
    CHECK(key_of(doc, "fabric.assign", json{{"pieces", json::array()}, {"fabric", denim}}.dump()) ==
          "command.error.bad_value");
    ok(doc, "fabric.unassign", {{"pieces", json::array({piece})}});
    CHECK(doc.project().assignments.empty());

    CHECK(doc.undo());
    CHECK(doc.project().assignments.size() == 1);
    CHECK(doc.undo());
    CHECK(doc.project().assignments.empty());
    CHECK(doc.undo());
    CHECK(doc.project().fabrics.size() == 1);
    CHECK(doc.undo());
    CHECK(doc.project().fabrics.empty());
}

TEST_CASE(
    "FR-AI-01: an estimate from a photo sets the bending values with their evidence, and undo "
    "takes it back in one step") {
    Document doc = rectangle_document();
    ok(doc, "fabric.add_preset", {{"preset", "poplin"}});
    const std::string id = fabric_id(doc, 0);
    ok(doc, "fabric.set", {{"fabric", id}, {"parameter", fabric::bias_key}, {"value", 9}});
    const fabric::Fabric before = doc.project().fabrics[0].fabric;
    json args{{"fabric", id},
              {"date", "2026-12-24"},
              {"swatch", "Shelf 3"},
              {"image", "images/drape.png"},
              {"estimate",
               {{"warp", 8.0},
                {"warp_low", 7.0},
                {"warp_high", 9.5},
                {"weft", 5.0},
                {"weft_low", 4.0},
                {"weft_high", 6.0},
                {"misfit_mm", 1.25},
                {"swatch_weight_g", 9.0},
                {"thickness_mm", 0.25}}}};
    ok(doc, "fabric.measure_by_photo", args);
    const fabric::Fabric& f = doc.project().fabrics[0].fabric;
    CHECK(f.parameters.density_g_m2 == doctest::Approx(9.0 / 0.0706858).epsilon(1e-4));
    CHECK(f.parameters.thickness_mm == 0.25);
    CHECK(f.parameters.bending_warp_un_m == 8.0);
    CHECK(f.parameters.bending_weft_un_m == 5.0);
    CHECK_FALSE(f.parameters.bending_bias_un_m.has_value());
    CHECK(f.parameters.stretch_warp_n_m == before.parameters.stretch_warp_n_m);
    CHECK(f.measured.at("bending_weft_un_m") ==
          fabric::Measurement{"2026-12-24", "Shelf 3",
                              fabric::PhotoEvidence{"images/drape.png", 1.25, 4.0, 6.0}});
    CHECK_FALSE(f.measured.at("density_g_m2").photo.has_value());
    CHECK(fabric::images_of(f) == std::vector<std::string>{"images/drape.png"});

    // The project keeps the evidence; a fabric file, which holds no pictures, drops the photo.
    Message error;
    const auto again = from_json(pattern::to_json(doc.project()), error);
    REQUIRE_MESSAGE(again.has_value(), error.key);
    CHECK(again->fabrics[0].fabric == f);
    const auto alone = fabric::from_fufab(fabric::to_fufab(f), error);
    REQUIRE_MESSAGE(alone.has_value(), error.key);
    CHECK(alone->measured.at("bending_weft_un_m").photo ==
          fabric::PhotoEvidence{"", 1.25, 4.0, 6.0});

    CHECK(doc.undo());
    CHECK(doc.project().fabrics[0].fabric == before);

    args["estimate"].erase("weft_low");
    CHECK(key_of(doc, "fabric.measure_by_photo", args.dump()) == "command.error.missing");
    args["estimate"]["weft_low"] = 7.0; // above weft_high
    CHECK(key_of(doc, "fabric.measure_by_photo", args.dump()) != "");
    CHECK(doc.project().fabrics[0].fabric == before);
}

TEST_CASE("FR-FAB-04: measuring a fabric sets and marks the values its readings give") {
    Document doc = rectangle_document();
    ok(doc, "fabric.add_preset", {{"preset", "poplin"}});
    const std::string id = fabric_id(doc, 0);
    const auto args = [&](json readings) {
        return json{{"fabric", id},
                    {"date", "2026-12-24"},
                    {"swatch", "Shelf 3"},
                    {"readings", std::move(readings)}};
    };
    ok(doc, "fabric.measure",
       args({{"swatch_width_mm", 100}, {"swatch_length_mm", 200}, {"swatch_weight_g", 2.5}}));
    const auto current = [&doc]() -> const fabric::Fabric& {
        return doc.project().fabrics[0].fabric;
    };
    CHECK(current().parameters.density_g_m2 == doctest::Approx(125.0));
    CHECK(current().measured.size() == 1);
    CHECK(current().measured.at("density_g_m2") == fabric::Measurement{"2026-12-24", "Shelf 3"});

    const std::string before = to_json(doc.project());
    CHECK(key_of(doc, "fabric.measure", args({{"swatch_weight_g", 2.5}}).dump()) ==
          "fabric.measure.error.incomplete");
    CHECK(key_of(doc, "fabric.measure", args({{"colour", 1}}).dump()) == "command.error.bad_value");
    json no_swatch = args({{"thickness_mm", 0.2}});
    no_swatch["swatch"] = "";
    CHECK(key_of(doc, "fabric.measure", no_swatch.dump()) == "project.error.bad_value");
    CHECK(to_json(doc.project()) == before);
    CHECK(doc.undo());
    CHECK(current() == fabric::find_preset("poplin")->fabric);
}

TEST_CASE("FR-FAB-02: add a fabric from its JSON, bad fabrics are refused") {
    Document doc = rectangle_document();
    json f = json::parse(fabric::to_fufab(fabric::default_fabric()));
    f.erase("schema");
    f["name"] = "Lab calico";
    f["measured"] = {{"density_g_m2", {{"date", "2026-12-08"}, {"swatch", "Shelf 3"}}},
                     {"thickness_mm", {{"date", "2026-12-08"}, {"swatch", "Shelf 3"}}}};
    ok(doc, "fabric.add", {{"fabric", f}});
    REQUIRE(doc.project().fabrics.size() == 1);
    CHECK(doc.project().fabrics[0].fabric.measured.size() == 2);

    json missing = f;
    missing["parameters"].erase("damping");
    const std::optional<Message> m = doc.run("fabric.add", json{{"fabric", missing}}.dump());
    REQUIRE(m.has_value());
    CHECK(m->key == "command.error.missing");
    CHECK(m->args == std::vector<std::pair<std::string, std::string>>{
                         {"command", "fabric.add"}, {"field", "fabric.parameters.damping"}});
    json out_of_range = f;
    out_of_range["parameters"]["damping"] = 5;
    CHECK(key_of(doc, "fabric.add", json{{"fabric", out_of_range}}.dump()) ==
          "project.error.bad_value");
    CHECK(key_of(doc, "fabric.add", R"({"fabric": 3})") == "command.error.wrong_type");
    CHECK(doc.project().fabrics.size() == 1);
}

TEST_CASE("FR-FAB-02: set, clear the bias and rename, a measured value edited by hand is "
          "provisional again") {
    Document doc = rectangle_document();
    json f = json::parse(fabric::to_fufab(fabric::default_fabric()));
    f.erase("schema");
    f["measured"] = {{"density_g_m2", {{"date", "2026-12-08"}, {"swatch", "Shelf 3"}}},
                     {"thickness_mm", {{"date", "2026-12-08"}, {"swatch", "Shelf 3"}}}};
    f["parameters"]["bending_bias_un_m"] = 14;
    ok(doc, "fabric.add", {{"fabric", f}});
    const std::string id = fabric_id(doc, 0);
    const auto current = [&doc]() -> const fabric::Fabric& {
        return doc.project().fabrics[0].fabric;
    };

    // The same value again is no change, so it stays measured.
    ok(doc, "fabric.set", {{"fabric", id}, {"parameter", "density_g_m2"}, {"value", 150}});
    CHECK(current().measured.size() == 2);
    ok(doc, "fabric.rename", {{"fabric", id}, {"name", "Calico, lab stock"}});
    CHECK(current().name == "Calico, lab stock");
    CHECK(current().measured.size() == 2);

    ok(doc, "fabric.set", {{"fabric", id}, {"parameter", "density_g_m2"}, {"value", 160}});
    CHECK(current().parameters.density_g_m2 == 160);
    CHECK_FALSE(current().measured.contains("density_g_m2"));
    CHECK(current().measured.contains("thickness_mm")); // untouched, so still measured
    CHECK(doc.undo());
    CHECK(current().measured.size() == 2);
    CHECK(current().measured.at("density_g_m2").swatch == "Shelf 3");

    ok(doc, "fabric.clear_bias", {{"fabric", id}});
    CHECK_FALSE(current().parameters.bending_bias_un_m.has_value());
    ok(doc, "fabric.set", {{"fabric", id}, {"parameter", "bending_bias_un_m"}, {"value", 9.5}});
    CHECK(current().parameters.bending_bias_un_m == 9.5);

    // Ranges are those of docs/formats/fabric.md; a refused edit changes nothing.
    const std::string before = to_json(doc.project());
    CHECK(key_of(doc, "fabric.set",
                 json{{"fabric", id}, {"parameter", "damping"}, {"value", 1.5}}.dump()) ==
          "project.error.bad_value");
    CHECK(key_of(doc, "fabric.set",
                 json{{"fabric", id}, {"parameter", "colour"}, {"value", 1}}.dump()) ==
          "command.error.bad_value");
    CHECK(key_of(doc, "fabric.rename", json{{"fabric", id}, {"name", ""}}.dump()) ==
          "project.error.bad_value");
    CHECK(key_of(doc, "fabric.set",
                 json{{"fabric", id_of(last_piece(doc))}, {"parameter", "damping"}, {"value", 0.2}}
                     .dump()) == "command.error.not_found");
    CHECK(to_json(doc.project()) == before);
}

TEST_CASE("FR-FAB-02: deleting a fabric returns its pieces to the default fabric") {
    Document doc = rectangle_document();
    ok(doc, "piece.create_rectangle",
       {{"name", "Back"}, {"origin", pt(150, 0)}, {"width", 100}, {"height", 200}});
    const std::string front = id_of(doc.project().pieces[0]);
    const std::string back = id_of(doc.project().pieces[1]);
    ok(doc, "fabric.add_preset", {{"preset", "denim"}});
    ok(doc, "fabric.add_preset", {{"preset", "satin"}});
    ok(doc, "fabric.assign", {{"pieces", json::array({front})}, {"fabric", fabric_id(doc, 0)}});
    ok(doc, "fabric.assign", {{"pieces", json::array({back})}, {"fabric", fabric_id(doc, 1)}});
    const std::string before = to_json(doc.project());
    ok(doc, "fabric.delete", {{"fabric", fabric_id(doc, 0)}});
    REQUIRE(doc.project().fabrics.size() == 1);
    REQUIRE(doc.project().assignments.size() == 1);
    CHECK(doc.project().assignments.begin()->first.to_string() == back);
    CHECK(doc.undo());
    CHECK(to_json(doc.project()) == before);
}

namespace {

// Runs a command, then checks that undo returns the project's exact bytes from before and redo
// those from after.
void undoable(Document& doc, const std::string& name, const json& args) {
    const std::string before = to_json(doc.project());
    ok(doc, name, args);
    const std::string after = to_json(doc.project());
    CHECK(after != before);
    REQUIRE(doc.undo());
    CHECK(to_json(doc.project()) == before);
    REQUIRE(doc.redo());
    CHECK(to_json(doc.project()) == after);
}

json cloth(const std::string& piece, double u, double v) {
    return {{"piece", piece}, {"point_mm", pt(u, v)}};
}

json xyz(double x, double y, double z) {
    return json::array({x, y, z});
}

// Front (0,0)-(100,200) and Back (150,0)-(250,200), sewn side to side.
Document two_pieces() {
    Document doc = rectangle_document();
    ok(doc, "piece.create_rectangle",
       {{"name", "Back"}, {"origin", pt(150, 0)}, {"width", 100}, {"height", 200}});
    const Piece& front = doc.project().pieces[0];
    const Piece& back = doc.project().pieces[1];
    const auto run = [](const Piece& p, std::size_t i) {
        const std::string edge = p.outline[i].id.to_string();
        return json::array({{{"piece", p.id.to_string()},
                             {"from", {{"edge", edge}, {"fraction", 0.0}}},
                             {"to", {{"edge", edge}, {"fraction", 1.0}}}}});
    };
    ok(doc, "seam.create", {{"a", run(front, 1)}, {"b", run(back, 3)}});
    return doc;
}

} // namespace

TEST_CASE("ADR 0005, FR-SEW-05, FR-SEW-09, FR-SIM-06: each drape command undoes and redoes "
          "byte-identically") {
    Document doc = two_pieces();
    const std::string front = id_of(doc.project().pieces[0]);
    const std::string back = id_of(doc.project().pieces[1]);
    const std::string seam = doc.project().seams[0].id.to_string();

    undoable(doc, "seam.set_welded", {{"seam", seam}, {"welded", true}});
    CHECK(doc.project().seams[0].welded);

    undoable(doc, "pin.add", {{"at", cloth(front, 0, 200)}, {"world_mm", xyz(0, 1500, 100)}});
    undoable(doc, "pin.add", {{"at", cloth(back, 200, 100)}});
    REQUIRE(doc.project().pins.size() == 2);
    CHECK(doc.project().pins[0].world_mm == Point3{0, 1500, 100});
    CHECK(doc.project().pins[0].at.point_mm == Vec2{0, 200});
    CHECK_FALSE(doc.project().pins[1].world_mm.has_value());
    undoable(doc, "pin.delete", {{"pin", doc.project().pins[1].id.to_string()}});

    undoable(doc, "tack.add", {{"a", cloth(front, 50, 50)}, {"b", cloth(back, 200, 50)}});
    undoable(doc, "tack.add",
             {{"a", cloth(front, 50, 150)}, {"b", {{"body_mm", xyz(0, 1300, 90)}}}});
    REQUIRE(doc.project().tacks.size() == 2);
    CHECK(std::get<BodyPoint>(doc.project().tacks[1].b).body_mm == Point3{0, 1300, 90});
    undoable(doc, "tack.delete", {{"tack", doc.project().tacks[0].id.to_string()}});

    undoable(doc, "piece.place",
             {{"piece", front},
              {"position_mm", xyz(0, 1100, 150)},
              {"rotation_deg", xyz(0, 0, 0)},
              {"wrap_radius_mm", 160}});
    // Placing a placed piece again replaces its placement.
    undoable(
        doc, "piece.place",
        {{"piece", front}, {"position_mm", xyz(0, 1050, 140)}, {"rotation_deg", xyz(0, 180, 0)}});
    REQUIRE(doc.project().scene.placements.size() == 1);
    CHECK(doc.project().scene.placements[0].rotation_deg == Point3{0, 180, 0});
    CHECK_FALSE(doc.project().scene.placements[0].wrap_radius_mm.has_value());
    // A bend over the shoulder (FR-AVA-06): its height and radius go together.
    undoable(doc, "piece.place",
             {{"piece", front},
              {"position_mm", xyz(0, 1050, 140)},
              {"rotation_deg", xyz(0, 0, 0)},
              {"bend_height_mm", 80},
              {"bend_radius_mm", 60}});
    CHECK(doc.project().scene.placements[0].bend == Bend{80, 60});

    undoable(doc, "piece.freeze", {{"piece", back}, {"frozen", true}});
    CHECK(doc.project().scene.frozen == std::vector<Uuid>{doc.project().pieces[1].id});
    ok(doc, "piece.freeze", {{"piece", back}, {"frozen", true}}); // already frozen: no change
    CHECK(doc.project().scene.frozen.size() == 1);
    undoable(doc, "piece.freeze", {{"piece", back}, {"frozen", false}});
    CHECK(doc.project().scene.frozen.empty());

    undoable(doc, "body.import", {{"file", "bodies/form.obj"}});
    CHECK(doc.project().scene.body.scale == 0.001);
    undoable(doc, "body.import", {{"file", "bodies/form.GLB"}}); // glTF and FBX: in metres
    CHECK(doc.project().scene.body.scale == 1.0);
    undoable(doc, "body.import", {{"file", "bodies/form.fbx"}});
    CHECK(doc.project().scene.body.scale == 1.0);
    undoable(doc, "body.import", {{"file", "bodies/form.obj"}, {"scale", 0.01}});
    undoable(doc, "body.set_parameters", {{"parameters", json::object()}});
    CHECK(doc.project().scene.body == Body{});

    undoable(doc, "scene.set_simulation",
             {{"quality", "fine"}, {"solver", "cpu"}, {"substeps", 10}, {"iterations", 20}});
    const Simulation& sim = doc.project().scene.simulation;
    CHECK(sim.quality == Quality::fine);
    CHECK(sim.solver == SolverChoice::cpu);
    CHECK(sim.overrides.substeps == 10);
    CHECK_FALSE(sim.overrides.particle_distance_mm.has_value());
    // Settings are replaced as a whole: overrides left out go back to the preset's values.
    undoable(doc, "scene.set_simulation",
             {{"quality", "draft"}, {"solver", "auto"}, {"particle_distance_mm", 20}});
    CHECK(doc.project().scene.simulation.overrides ==
          SimulationOverrides{.particle_distance_mm = 20.0,
                              .substeps = std::nullopt,
                              .iterations = std::nullopt,
                              .gravity_m_s2 = std::nullopt,
                              .air_damping = std::nullopt,
                              .global_damping = std::nullopt});

    // The saved file reads back to the same project.
    Message error;
    const std::optional<Project> read = from_json(to_json(doc.project()), error);
    REQUIRE_MESSAGE(read.has_value(), error.key);
    CHECK(*read == doc.project());
}

TEST_CASE("ADR 0005: drape commands refuse bad arguments and changes nothing") {
    Document doc = two_pieces();
    const std::string front = id_of(doc.project().pieces[0]);
    const std::string before = to_json(doc.project());
    const std::string nobody = "0b7a3c5e-1f2d-4c3b-9a8e-7d6c5b4a3f2e";
    const auto key = [&doc](const std::string& name, const json& args) {
        return key_of(doc, name, args.dump());
    };

    CHECK(key("pin.add", {{"at", cloth(nobody, 0, 0)}}) == "command.error.not_found");
    CHECK(key("pin.add", {{"at", cloth(front, 120, 0)}}) == "project.error.outside_piece");
    CHECK(key("pin.add", {{"at", {{"piece", front}}}}) == "command.error.bad_value");
    CHECK(key("pin.add", {{"at", cloth(front, 0, 0)}, {"world_mm", pt(0, 0)}}) ==
          "command.error.bad_value");
    CHECK(key("pin.add", {{"at", 3}}) == "command.error.wrong_type");
    CHECK(key("pin.delete", {{"pin", nobody}}) == "command.error.not_found");
    CHECK(key("tack.add", {{"a", cloth(front, 0, 0)}, {"b", cloth(nobody, 0, 0)}}) ==
          "command.error.not_found");
    CHECK(key("tack.add",
              {{"a", cloth(front, 0, 0)}, {"b", {{"body_mm", xyz(0, 0, 0)}, {"piece", front}}}}) ==
          "command.error.bad_value");
    CHECK(key("tack.add", {{"a", cloth(front, 0, 0)}, {"b", cloth(front, -5, 0)}}) ==
          "project.error.outside_piece");
    CHECK(key("tack.delete", {{"tack", nobody}}) == "command.error.not_found");
    CHECK(key("piece.place", {{"piece", front},
                              {"position_mm", xyz(0, 0, 0)},
                              {"rotation_deg", xyz(0, 400, 0)}}) == "command.error.bad_value");
    CHECK(key("piece.place", {{"piece", front},
                              {"position_mm", xyz(0, 0, 0)},
                              {"rotation_deg", xyz(0, 0, 0)},
                              {"wrap_radius_mm", 0}}) == "command.error.bad_value");
    CHECK(key("piece.place", {{"piece", front},
                              {"position_mm", xyz(0, 0, 0)},
                              {"rotation_deg", xyz(0, 0, 0)},
                              {"bend_height_mm", 80}}) == "command.error.missing");
    CHECK(key("piece.place", {{"piece", front},
                              {"position_mm", xyz(0, 0, 0)},
                              {"rotation_deg", xyz(0, 0, 0)},
                              {"bend_height_mm", 80},
                              {"bend_radius_mm", 0}}) == "command.error.bad_value");
    CHECK(key("piece.place",
              {{"piece", nobody}, {"position_mm", xyz(0, 0, 0)}, {"rotation_deg", xyz(0, 0, 0)}}) ==
          "command.error.not_found");
    CHECK(key("piece.freeze", {{"piece", nobody}, {"frozen", true}}) == "command.error.not_found");
    CHECK(key("body.import", json::object()) == "command.error.missing");
    CHECK(key("body.import", {{"file", "../a.obj"}}) == "project.error.bad_value");
    CHECK(key("body.import", {{"file", "a.stl"}}) == "project.error.bad_value");
    CHECK(key("body.import", {{"file", "a.obj"}, {"scale", 0}}) == "command.error.bad_value");
    CHECK(key("body.import", {{"file", 3}}) == "command.error.wrong_type");
    CHECK(key("scene.set_simulation", {{"quality", "ultra"}, {"solver", "auto"}}) ==
          "command.error.bad_value");
    CHECK(key("scene.set_simulation", {{"quality", "fine"}, {"solver", "gpu"}}) ==
          "command.error.bad_value");
    CHECK(key("scene.set_simulation", {{"quality", "fine"}}) == "command.error.missing");
    for (const auto& [field, value] :
         std::vector<std::pair<std::string, json>>{{"particle_distance_mm", 2},
                                                   {"particle_distance_mm", 31},
                                                   {"substeps", 0},
                                                   {"substeps", 101},
                                                   {"iterations", 0},
                                                   {"gravity_m_s2", -1},
                                                   {"air_damping", 11},
                                                   {"global_damping", 101},
                                                   {"global_damping", -0.5}}) {
        CAPTURE(field);
        CHECK(key("scene.set_simulation",
                  {{"quality", "fine"}, {"solver", "auto"}, {field, value}}) ==
              "command.error.bad_value");
    }
    CHECK(
        key("scene.set_simulation", {{"quality", "fine"}, {"solver", "auto"}, {"substeps", 2.5}}) ==
        "command.error.wrong_type");
    CHECK(key("seam.set_welded", {{"seam", nobody}, {"welded", true}}) ==
          "command.error.not_found");
    CHECK(to_json(doc.project()) == before);
}

TEST_CASE("ADR 0005: deleting a piece removes its pins, tacks, placement and frozen entry in one "
          "undoable step") {
    Document doc = two_pieces();
    const std::string front = id_of(doc.project().pieces[0]);
    const std::string back = id_of(doc.project().pieces[1]);
    ok(doc, "pin.add", {{"at", cloth(front, 10, 10)}});
    ok(doc, "pin.add", {{"at", cloth(back, 160, 10)}});
    ok(doc, "tack.add", {{"a", cloth(front, 20, 20)}, {"b", cloth(back, 170, 20)}}); // across
    ok(doc, "tack.add", {{"a", cloth(back, 180, 30)}, {"b", cloth(front, 30, 30)}}); // across
    ok(doc, "tack.add", {{"a", cloth(front, 40, 40)}, {"b", {{"body_mm", xyz(0, 1, 2)}}}});
    ok(doc, "tack.add", {{"a", cloth(back, 190, 40)}, {"b", {{"body_mm", xyz(0, 1, 2)}}}});
    for (const std::string& piece : {front, back}) {
        ok(doc, "piece.place",
           {{"piece", piece}, {"position_mm", xyz(0, 1000, 100)}, {"rotation_deg", xyz(0, 0, 0)}});
        ok(doc, "piece.freeze", {{"piece", piece}, {"frozen", true}});
    }
    const std::string before = to_json(doc.project());
    const std::size_t steps = doc.undo_count();

    ok(doc, "piece.delete", {{"piece", back}});
    const Project& after = doc.project();
    const Uuid kept = after.pieces[0].id;
    REQUIRE(after.pins.size() == 1);
    CHECK(after.pins[0].at.piece == kept);
    REQUIRE(after.tacks.size() == 1); // only the front-to-body tack is left
    CHECK(std::holds_alternative<BodyPoint>(after.tacks[0].b));
    REQUIRE(after.scene.placements.size() == 1);
    CHECK(after.scene.placements[0].piece == kept);
    CHECK(after.scene.frozen == std::vector<Uuid>{kept});
    CHECK(after.seams.empty());
    CHECK(doc.undo_count() == steps + 1);

    REQUIRE(doc.undo());
    CHECK(to_json(doc.project()) == before);
    ok(doc, "piece.delete", {{"piece", front}});
    CHECK(doc.project().pins.size() == 1);
    CHECK(doc.project().tacks.size() == 1);
    CHECK(doc.project().scene.placements.size() == 1);
    CHECK(doc.project().scene.frozen.size() == 1);
}

TEST_CASE("ADR 0005, D8: moving a piece carries its pins and tacks, an edit that would leave one "
          "off its piece is refused") {
    Document doc = two_pieces();
    const std::string front = id_of(doc.project().pieces[0]);
    ok(doc, "pin.add", {{"at", cloth(front, 100, 200)}}); // the top right corner
    ok(doc, "tack.add",
       {{"a", cloth(front, 50, 100)}, {"b", cloth(id_of(doc.project().pieces[1]), 200, 100)}});
    ok(doc, "piece.move", {{"piece", front}, {"offset", pt(-30, 5)}});
    CHECK(doc.project().pins[0].at.point_mm == Vec2{70, 205});
    CHECK(doc.project().tacks[0].a.point_mm == Vec2{20, 105});
    CHECK(std::get<ClothPoint>(doc.project().tacks[0].b).point_mm == Vec2{200, 100}); // other piece
    ok(doc, "piece.rotate", {{"piece", front}, {"centre", pt(0, 0)}, {"degrees", 90}});
    CHECK(distance(doc.project().pins[0].at.point_mm, Vec2{-205, 70}) < 1e-9);

    // Moving the corner node inwards would leave the pin off the cloth: refused, nothing changes.
    const std::string before = to_json(doc.project());
    const Piece& p = doc.project().pieces[0];
    const auto corner = std::find_if(p.outline.begin(), p.outline.end(), [&](const Node& n) {
        return distance(n.position, doc.project().pins[0].at.point_mm) < 1e-9;
    });
    REQUIRE(corner != p.outline.end());
    const std::optional<Message> refused = doc.run(
        "node.move", json{{"piece", front},
                          {"node", corner->id.to_string()},
                          {"position", pt(corner->position.x + 10, corner->position.y - 10)}}
                         .dump());
    REQUIRE(refused.has_value());
    CHECK(refused->key == "project.error.outside_piece");
    CHECK(refused->args ==
          std::vector<std::pair<std::string, std::string>>{{"path", "pins[0].at.point_mm"}});
    CHECK(to_json(doc.project()) == before);
    // Without the pin the same edit is fine.
    ok(doc, "pin.delete", {{"pin", doc.project().pins[0].id.to_string()}});
    ok(doc, "node.move",
       {{"piece", front},
        {"node", corner->id.to_string()},
        {"position", pt(corner->position.x + 10, corner->position.y - 10)}});
}

TEST_CASE("ADR 0005, FR-PAT-05: a linked partner's pins follow it when its pair moves") {
    Document doc = rectangle_document(); // (0,0)-(100,200)
    const std::string front = id_of(last_piece(doc));
    ok(doc, "piece.mirror",
       {{"piece", front}, {"axis_start", pt(120, 0)}, {"axis_end", pt(120, 1)}, {"linked", true}});
    const std::string partner = id_of(last_piece(doc)); // (140,0)-(240,200)
    ok(doc, "pin.add", {{"at", cloth(partner, 200, 50)}});
    ok(doc, "piece.move", {{"piece", front}, {"offset", pt(-10, 20)}});
    // The partner, mirrored in x = 120, moves by (+10, 20).
    CHECK(distance(doc.project().pins[0].at.point_mm, Vec2{210, 70}) < 1e-9);
    ok(doc, "piece.rotate", {{"piece", front}, {"centre", pt(0, 0)}, {"degrees", 30}});
    Message error;
    CHECK(from_json(to_json(doc.project()), error).has_value());
}

TEST_CASE("FR-AVA-01, FR-AVA-02, FR-AVA-05, FR-AVA-07, ADR 0007: each body command undoes and "
          "redoes byte-identically") {
    Document doc = two_pieces();
    undoable(doc, "body.set_parameters", {{"parameters", {{"height", 0.4}}}});
    undoable(doc, "body.set_parameters", {{"parameters", {{"weight", 0.75}}}});
    const Body& shaped = doc.project().scene.body;
    CHECK(shaped.parameters == std::map<std::string, double>{{"height", 0.4}, {"weight", 0.75}});

    undoable(doc, "body.set_pose", {{"pose", "t"}});
    CHECK(doc.project().scene.body.pose == Pose::t);

    // A fit runs on the targets and stores them and its result as one step, replacing both:
    // every parameter, with the ones given held (FR-AVA-02).
    const json fit_args{{"parameters", {{"height", 0.1}}},
                        {"measurements", {{"waist", 700.0}, {"hip", 960.0}}}};
    undoable(doc, "body.fit", fit_args);
    const Body fitted = doc.project().scene.body;
    CHECK(fitted.parameters.size() == body_parameter_names().size());
    CHECK(fitted.parameters.at("height") == 0.1);
    CHECK(fitted.parameters.at("weight") != 0.75); // fitted again from its default
    CHECK(fitted.measurements == std::map<std::string, double>{{"hip", 960.0}, {"waist", 700.0}});
    CHECK(fitted.pose == Pose::t); // kept
    CHECK(doc.history().back().name == "body.fit");
    // The same targets give the same body, whatever it was before; parameters are optional.
    ok(doc, "body.set_parameters", {{"parameters", {{"gender", 1.0}}}});
    ok(doc, "body.fit", fit_args);
    CHECK(doc.project().scene.body == fitted);
    ok(doc, "body.fit", {{"measurements", {{"height", 1700.0}}}});
    CHECK(doc.project().scene.body.parameters.at("height") != 0.1);
    // A pose given with the fit is set in the same step (a preset loads as one undo).
    const std::size_t steps = doc.history().size();
    ok(doc, "body.fit", {{"measurements", {{"height", 1700.0}}}, {"pose", "relaxed"}});
    CHECK(doc.project().scene.body.pose == Pose::relaxed);
    CHECK(doc.history().size() == steps + 1);

    // An imported avatar starts untransformed; the gizmo then places it.
    undoable(doc, "body.import", {{"file", "bodies/avatar.glb"}, {"scale", 0.01}});
    CHECK(doc.project().scene.body.source == BodySource::mesh);
    CHECK(doc.project().scene.body.file == "bodies/avatar.glb");
    CHECK(doc.project().scene.body.scale == 0.01);
    CHECK_FALSE(doc.project().scene.body.transform.has_value());
    undoable(doc, "body.set_transform",
             {{"position_mm", xyz(0, 10, -20)}, {"rotation_deg", xyz(0, 180, 0)}, {"scale", 1.1}});
    CHECK(doc.project().scene.body.transform == BodyTransform{{0, 10, -20}, {0, 180, 0}, 1.1});

    // Shaping brings the built-in body back, at its defaults apart from what is given.
    undoable(doc, "body.set_parameters", {{"parameters", {{"height", 0.2}}}});
    Body expected;
    expected.parameters = {{"height", 0.2}};
    CHECK(doc.project().scene.body == expected);

    Message error;
    const std::optional<Project> read = from_json(to_json(doc.project()), error);
    REQUIRE_MESSAGE(read.has_value(), error.key);
    CHECK(*read == doc.project());
}

TEST_CASE("FR-AVA-01, FR-AVA-05, FR-AVA-07, ADR 0007: body commands refuse bad arguments and "
          "change nothing") {
    Document doc = two_pieces();
    const std::string before = to_json(doc.project());
    const auto key = [&doc](const std::string& name, const json& args) {
        return key_of(doc, name, args.dump());
    };
    CHECK(key("body.set_parameters", {{"parameters", {{"wingspan", 0.1}}}}) ==
          "command.error.bad_value");
    CHECK(key("body.set_parameters", {{"parameters", {{"height", 1.5}}}}) ==
          "command.error.bad_value");
    CHECK(key("body.set_parameters", {{"parameters", {{"height", "tall"}}}}) ==
          "command.error.wrong_type");
    CHECK(key("body.set_parameters", {{"parameters", json::array()}}) ==
          "command.error.wrong_type");
    CHECK(key("body.fit", {{"parameters", json::object()}}) == "command.error.missing");
    CHECK(key("body.fit", {{"parameters", json::object()}, {"measurements", {{"chest", 900}}}}) ==
          "command.error.bad_value");
    CHECK(key("body.fit", {{"parameters", json::object()}, {"measurements", {{"waist", 0.5}}}}) ==
          "command.error.bad_value");
    CHECK(key("body.set_pose", {{"pose", "sitting"}}) == "command.error.bad_value");
    CHECK(key("body.set_transform",
              {{"position_mm", xyz(0, 0, 0)}, {"rotation_deg", xyz(0, 0, 0)}, {"scale", 1}}) ==
          "command.error.imported_body");
    ok(doc, "body.import", {{"file", "bodies/form.obj"}});
    const std::string imported = to_json(doc.project());
    CHECK(key("body.set_pose", {{"pose", "t"}}) == "command.error.builtin_body");
    CHECK(key("body.set_transform",
              {{"position_mm", xyz(0, 0, 0)}, {"rotation_deg", xyz(0, 0, 0)}, {"scale", 0}}) ==
          "command.error.bad_value");
    CHECK(key("body.set_transform",
              {{"position_mm", xyz(0, 0, 0)}, {"rotation_deg", xyz(0, 400, 0)}, {"scale", 1}}) ==
          "command.error.bad_value");
    CHECK(to_json(doc.project()) == imported);
    REQUIRE(doc.undo());
    CHECK(to_json(doc.project()) == before);

    // An arrangement point needs the built-in body: on importing, a piece at one is placed plainly
    // where it was (tests/app/body_test.cpp checks the place).
    const std::string front = id_of(doc.project().pieces[0]);
    ok(doc, "piece.place",
       {{"piece", front},
        {"position_mm", xyz(0, 0, 20)},
        {"rotation_deg", xyz(0, 0, 0)},
        {"arrangement", "front_bodice"}});
    ok(doc, "body.import", {{"file", "bodies/form.obj"}});
    REQUIRE(doc.project().scene.placements.size() == 1);
    CHECK_FALSE(doc.project().scene.placements[0].arrangement);
    CHECK(doc.project().scene.placements[0].wrap_radius_mm);
}

TEST_CASE("FR-SEW-06, FR-SEW-07, FR-SEW-08, FR-SEW-10, FR-AVA-06, ADR 0007: each construction "
          "command undoes and redoes byte-identically") {
    Document doc = two_pieces();
    const std::string front = id_of(doc.project().pieces[0]);
    const std::string seam = doc.project().seams[0].id.to_string();

    // FR-SEW-06: stiffness on any seam, a fold only once it is welded; replaced as a whole.
    undoable(doc, "seam.set_properties", {{"seam", seam}, {"stiffness", 5}});
    CHECK(doc.project().seams[0].stiffness == 5.0);
    CHECK(key_of(doc, "seam.set_properties", json{{"seam", seam}, {"fold_angle_deg", 90}}.dump()) ==
          "project.error.bad_value");
    ok(doc, "seam.set_welded", {{"seam", seam}, {"welded", true}});
    undoable(doc, "seam.set_properties",
             {{"seam", seam}, {"fold_angle_deg", -45}, {"fold_strength", 2}});
    const Seam& folded = doc.project().seams[0];
    CHECK(folded.stiffness == 1.0);
    CHECK(folded.fold_angle_deg == -45.0);
    CHECK(folded.fold_strength == 2.0);

    // FR-SEW-07: a fold line's rest angle and strength.
    ok(doc, "internal.add",
       {{"piece", front}, {"kind", "fold"}, {"points", json::array({pt(50, 10), pt(50, 190)})}});
    const std::string line = doc.project().pieces[0].internals[0].id.to_string();
    undoable(doc, "path.set_fold",
             {{"piece", front}, {"path", line}, {"fold_angle_deg", 90}, {"fold_strength", 3}});
    CHECK(doc.project().pieces[0].internals[0].fold_angle_deg == 90.0);
    undoable(doc, "path.set_fold", {{"piece", front}, {"path", line}});
    CHECK_FALSE(doc.project().pieces[0].internals[0].fold_strength.has_value());

    // FR-SEW-08: an elastic along the top edge, changed, deleted.
    const std::string top = node_id(doc.project().pieces[0], 2);
    const json run{{"piece", front},
                   {"from", {{"edge", top}, {"fraction", 0.0}}},
                   {"to", {{"edge", top}, {"fraction", 1.0}}}};
    undoable(doc, "elastic.add", {{"run", run}, {"ratio", 0.7}});
    REQUIRE(doc.project().elastics.size() == 1);
    CHECK(doc.project().elastics[0].ratio == 0.7);
    CHECK(doc.project().elastics[0].strength_n == 20.0);
    const std::string elastic = doc.project().elastics[0].id.to_string();
    undoable(doc, "elastic.set", {{"elastic", elastic}, {"strength_n", 35}});
    CHECK(doc.project().elastics[0].strength_n == 35.0);
    CHECK(doc.project().elastics[0].ratio == 0.7);
    json half = run;
    half["to"]["fraction"] = 0.5;
    undoable(doc, "elastic.set", {{"elastic", elastic}, {"run", half}, {"ratio", 0.9}});
    CHECK(doc.project().elastics[0].run.to.fraction == 0.5);
    undoable(doc, "elastic.delete", {{"elastic", elastic}});
    CHECK(doc.project().elastics.empty());

    // FR-SEW-10 and FR-AVA-06: a layer and an arrangement point.
    undoable(doc, "piece.place",
             {{"piece", front},
              {"position_mm", xyz(0, 10, 15)},
              {"rotation_deg", xyz(0, 0, 0)},
              {"arrangement", "back_bodice"},
              {"layer", 3}});
    CHECK(doc.project().scene.placements[0].arrangement == "back_bodice");
    CHECK(doc.project().scene.placements[0].layer == 3);

    Message error;
    const std::optional<Project> read = from_json(to_json(doc.project()), error);
    REQUIRE_MESSAGE(read.has_value(), error.key);
    CHECK(*read == doc.project());
}

TEST_CASE("FR-SEW-06, FR-SEW-07, FR-SEW-08, FR-SEW-10, ADR 0007: construction commands refuse bad "
          "arguments and change nothing") {
    Document doc = two_pieces();
    const std::string front = id_of(doc.project().pieces[0]);
    const std::string seam = doc.project().seams[0].id.to_string();
    const std::string nobody = "0b7a3c5e-1f2d-4c3b-9a8e-7d6c5b4a3f2e";
    ok(doc, "internal.add",
       {{"piece", front}, {"kind", "mark"}, {"points", json::array({pt(50, 10), pt(50, 190)})}});
    const std::string mark = doc.project().pieces[0].internals[0].id.to_string();
    const std::string before = to_json(doc.project());
    const auto key = [&doc](const std::string& name, const json& args) {
        return key_of(doc, name, args.dump());
    };
    const std::string top = node_id(doc.project().pieces[0], 2);
    const json run{{"piece", front},
                   {"from", {{"edge", top}, {"fraction", 0.0}}},
                   {"to", {{"edge", top}, {"fraction", 1.0}}}};

    CHECK(key("seam.set_properties", {{"seam", nobody}}) == "command.error.not_found");
    CHECK(key("seam.set_properties", {{"seam", seam}, {"stiffness", 0.01}}) ==
          "command.error.bad_value");
    CHECK(key("seam.set_properties", {{"seam", seam}, {"stiffness", 25}}) ==
          "command.error.bad_value");
    CHECK(key("seam.set_properties", {{"seam", seam}, {"fold_angle_deg", 200}}) ==
          "command.error.bad_value");
    CHECK(key("seam.set_properties", {{"seam", seam}, {"fold_strength", "x"}}) ==
          "command.error.wrong_type");
    CHECK(key("path.set_fold", {{"piece", front}, {"path", mark}, {"fold_angle_deg", 10}}) ==
          "command.error.bad_value"); // not a fold line
    CHECK(key("path.set_fold", {{"piece", front}, {"path", nobody}}) == "command.error.not_found");
    CHECK(key("path.set_fold", {{"piece", nobody}, {"path", mark}}) == "command.error.not_found");
    CHECK(key("elastic.add", {{"run", run}}) == "command.error.missing");
    CHECK(key("elastic.add", {{"run", run}, {"ratio", 0.2}}) == "command.error.bad_value");
    CHECK(key("elastic.add", {{"run", run}, {"ratio", 0.5}, {"strength_n", 0}}) ==
          "command.error.bad_value");
    CHECK(key("elastic.add", {{"run", run}, {"ratio", 0.5}, {"strength_n", 1001}}) ==
          "project.error.bad_value");
    CHECK(key("elastic.add", {{"run", json::array({run})}, {"ratio", 0.5}}) ==
          "command.error.wrong_type");
    json short_run = run;
    short_run["to"]["fraction"] = 0.00001;
    CHECK(key("elastic.add", {{"run", short_run}, {"ratio", 0.5}}) == "project.error.seam");
    json elsewhere = run;
    elsewhere["piece"] = nobody;
    CHECK(key("elastic.add", {{"run", elsewhere}, {"ratio", 0.5}}) == "command.error.not_found");
    CHECK(key("elastic.delete", {{"elastic", nobody}}) == "command.error.not_found");
    CHECK(key("elastic.set", {{"elastic", nobody}, {"ratio", 0.5}}) == "command.error.not_found");
    CHECK(key("piece.place", {{"piece", front},
                              {"position_mm", xyz(0, 0, 0)},
                              {"rotation_deg", xyz(0, 0, 0)},
                              {"arrangement", "hat"}}) == "command.error.bad_value");
    CHECK(key("piece.place", {{"piece", front},
                              {"position_mm", xyz(0, 0, 0)},
                              {"rotation_deg", xyz(0, 0, 0)},
                              {"layer", 10}}) == "command.error.bad_value");
    CHECK(key("piece.place", {{"piece", front},
                              {"position_mm", xyz(0, 0, 0)},
                              {"rotation_deg", xyz(0, 0, 0)},
                              {"layer", 1.5}}) == "command.error.wrong_type");
    CHECK(to_json(doc.project()) == before);
}

TEST_CASE("FR-SEW-08, ADR 0007: elastics go with their piece or path and follow edits to their "
          "edge, in the same undoable step") {
    Document doc = two_pieces();
    const std::string front = id_of(doc.project().pieces[0]);
    const std::string back = id_of(doc.project().pieces[1]);
    ok(doc, "internal.add",
       {{"piece", front}, {"kind", "mark"}, {"points", json::array({pt(20, 20), pt(20, 180)})}});
    const Path& line = doc.project().pieces[0].internals[0];
    const std::string line_id = line.id.to_string();
    const json on_line{{"piece", front},
                       {"from", {{"edge", line.nodes[0].id.to_string()}, {"fraction", 0.0}}},
                       {"to", {{"edge", line.nodes[0].id.to_string()}, {"fraction", 1.0}}}};
    const std::string top = node_id(doc.project().pieces[0], 2);
    const json on_top{{"piece", front},
                      {"from", {{"edge", top}, {"fraction", 0.2}}},
                      {"to", {{"edge", top}, {"fraction", 0.8}}}};
    const std::string back_top = node_id(doc.project().pieces[1], 2);
    const json on_back{{"piece", back},
                       {"from", {{"edge", back_top}, {"fraction", 0.0}}},
                       {"to", {{"edge", back_top}, {"fraction", 1.0}}}};
    ok(doc, "elastic.add", {{"run", on_line}, {"ratio", 0.8}});
    ok(doc, "elastic.add", {{"run", on_top}, {"ratio", 0.8}});
    ok(doc, "elastic.add", {{"run", on_back}, {"ratio", 0.8}});
    REQUIRE(doc.project().elastics.size() == 3);

    // Splitting the edge keeps the elastic on the same stretch of cloth (60 mm of the top).
    ok(doc, "node.insert", {{"piece", front}, {"node", top}, {"fraction", 0.5}});
    const Elastic& moved = doc.project().elastics[1];
    const Piece& piece = doc.project().pieces[0];
    const std::optional<std::vector<SegmentSpan>> spans = covered_spans(piece, moved.run);
    REQUIRE(spans.has_value());
    const std::optional<TrackSegment> track = find_segment(piece, moved.run.from.edge);
    REQUIRE(track.has_value());
    CHECK(spans_length(track->track, *spans) == doctest::Approx(60.0));

    // Deleting the internal line takes its elastic; deleting a piece takes the piece's.
    const std::string before = to_json(doc.project());
    ok(doc, "internal.delete", {{"piece", front}, {"internal", line_id}});
    CHECK(doc.project().elastics.size() == 2);
    REQUIRE(doc.undo());
    CHECK(to_json(doc.project()) == before);
    ok(doc, "piece.delete", {{"piece", front}});
    REQUIRE(doc.project().elastics.size() == 1);
    CHECK(doc.project().elastics[0].run.piece == doc.project().pieces[0].id);
    REQUIRE(doc.undo());
    CHECK(to_json(doc.project()) == before);
}

namespace {

// The angle, radians, between u and the unit vector `axis`.
double angle_to(Vec2 u, Vec2 axis) {
    return std::acos(std::clamp(dot(u, axis) / std::hypot(u.x, u.y), -1.0, 1.0));
}

} // namespace

TEST_CASE("FR-PAT-04, ADR 0007: dart.set_width turns both legs about the apex, symmetrically about "
          "the dart's axis") {
    Document doc(Project{}, UuidSource(5));
    ok(doc, "piece.create_rectangle",
       {{"name", "Skirt"}, {"origin", pt(0, 0)}, {"width", 200}, {"height", 300}});
    const std::string piece = id_of(last_piece(doc));
    // An uneven dart on the top edge: its apex is off the centre of its opening.
    ok(doc, "dart.add",
       {{"piece", piece},
        {"edge", node_id(last_piece(doc), 2)},
        {"fraction", 0.5},
        {"width", 30},
        {"apex", pt(110, 180)}});
    const Dart dart = last_piece(doc).darts[0];
    const auto position = [&doc](const Uuid& id) {
        return find_outline_node(doc.project().pieces[0], id)->position;
    };
    const Vec2 apex = position(dart.apex);
    const Vec2 a0 = position(dart.leg_a);
    const Vec2 b0 = position(dart.leg_b);
    const double ra = distance(a0, apex);
    const double rb = distance(b0, apex);
    REQUIRE(std::abs(ra - rb) > 1.0);
    const Vec2 u0 = a0 - apex;
    const Vec2 v0 = b0 - apex;
    const Vec2 sum = (1.0 / ra) * u0 + (1.0 / rb) * v0;
    const Vec2 axis = (1.0 / std::hypot(sum.x, sum.y)) * sum;

    for (const double width : {50.0, 20.0, 2.0 * std::abs(ra - rb), 30.0}) {
        CAPTURE(width);
        undoable(doc, "dart.set_width",
                 {{"piece", piece}, {"dart", dart.id.to_string()}, {"width_mm", width}});
        const Vec2 a = position(dart.leg_a);
        const Vec2 b = position(dart.leg_b);
        CHECK(position(dart.apex) == apex);
        CHECK(std::abs(distance(a, b) - width) < 1e-6);
        CHECK(std::abs(distance(a, apex) - ra) < 1e-9);
        CHECK(std::abs(distance(b, apex) - rb) < 1e-9);
        // Each leg makes the same angle with the axis, on its own side of it.
        CHECK(std::abs(angle_to(a - apex, axis) - angle_to(b - apex, axis)) < 1e-9);
        CHECK(cross(axis, a - apex) * cross(axis, u0) > 0.0);
        CHECK(cross(axis, b - apex) * cross(axis, v0) > 0.0);
    }

    // Widths the legs cannot reach, and a result that would cut a pin off the cloth.
    const std::string before = to_json(doc.project());
    const auto key = [&](double width) {
        return key_of(
            doc, "dart.set_width",
            json{{"piece", piece}, {"dart", dart.id.to_string()}, {"width_mm", width}}.dump());
    };
    CHECK(key(ra + rb + 1.0) == "command.error.dart_width");
    CHECK(key(0.5 * std::abs(ra - rb)) == "command.error.dart_width");
    CHECK(key(0.0) == "command.error.bad_value");
    CHECK(key_of(doc, "dart.set_width",
                 json{{"piece", piece}, {"dart", piece}, {"width_mm", 10}}.dump()) ==
          "command.error.not_found");
    ok(doc, "pin.add", {{"at", cloth(piece, 130, 290)}}); // in the dart's mouth once opened wide
    CHECK(key(100.0) == "project.error.outside_piece");
    REQUIRE(doc.undo());
    CHECK(to_json(doc.project()) == before);
}

TEST_CASE("FR-IMP-01, FR-IMP-02, FR-APP-10: pattern.add brings in whole pieces and the seams "
          "between them as one step, and refuses what a project file could not hold") {
    // Two sewn rectangles, written as a project file writes them.
    Document source;
    for (const double x : {0.0, 200.0}) {
        ok(source, "piece.create_rectangle",
           {{"name", "Panel"}, {"origin", pt(x, 0)}, {"width", 100.0}, {"height", 300.0}});
    }
    const auto whole_edge = [&](std::size_t piece, std::size_t edge) {
        const Piece& p = source.project().pieces[piece];
        return json{{"piece", id_of(p)},
                    {"from", {{"edge", node_id(p, edge)}, {"fraction", 0.0}}},
                    {"to", {{"edge", node_id(p, edge)}, {"fraction", 1.0}}}};
    };
    ok(source, "seam.create",
       {{"a", json::array({whole_edge(0, 1)})}, {"b", json::array({whole_edge(1, 3)})}});
    const json file = json::parse(to_json(source.project()));

    Document doc;
    ok(doc, "pattern.add", {{"pieces", file["pieces"]}, {"seams", file["seams"]}});
    CHECK(doc.project().pieces == source.project().pieces);
    CHECK(doc.project().seams == source.project().seams);

    // Pieces traced over a picture come with it.
    const json picture{{"id", "7c1e5b0a-3d2f-4c6b-8a9e-0f1d2c3b4a5e"},
                       {"image", "images/photo.png"},
                       {"origin", pt(5, 6)},
                       {"mm_per_pixel", 0.5},
                       {"rotation_degrees", 0.0},
                       {"opacity", 0.6},
                       {"locked", true},
                       {"visible", true}};
    Document traced;
    ok(traced, "pattern.add",
       {{"pieces", file["pieces"]}, {"backgrounds", json::array({picture})}});
    REQUIRE(traced.project().backgrounds.size() == 1);
    CHECK(traced.project().backgrounds[0].image == "images/photo.png");
    REQUIRE(traced.undo());
    CHECK(traced.project() == Project{});

    const auto refused = [&doc](const json& args) {
        const Project before = doc.project();
        const std::string key = key_of(doc, "pattern.add", args.dump());
        CHECK(doc.project() == before);
        return key;
    };
    CHECK(refused({{"pieces", file["pieces"]}}) == "project.error.duplicate_id");
    REQUIRE(doc.undo());
    CHECK(doc.project() == Project{});
    CHECK(refused({{"pieces", json::array()}}) == "command.error.bad_value");
    CHECK(refused({{"pieces", json::array({1})}}) == "command.error.bad_value");
    CHECK(refused({{"pieces", json::array({json::object()})}}) == "project.error.missing");
    CHECK(refused({{"pieces", json::array({file["pieces"][0]})}, {"seams", file["seams"]}}) ==
          "project.error.bad_reference");
}
