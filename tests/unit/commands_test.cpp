// Edit commands, the registry and undo (ADR 0002, FR-PAT-02, FR-PAT-11, FR-APP-10; M1 criteria
// A2 and A3).
#include <fuail/core/commands.hpp>
#include <fuail/core/geometry.hpp>
#include <fuail/core/project_json.hpp>

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <map>
#include <numbers>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <random>
#include <string>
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

TEST_CASE("FR-PAT-11: undo and redo; a new command discards the redo list") {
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
    if (project.pieces.empty() && !name.starts_with("piece.create") &&
        !name.starts_with("background.")) {
        name = "piece.create_rectangle";
    }
    if (name.starts_with("seam.")) {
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
    const auto near_origin = [&](double r) { return pt(uniform(-r, r), uniform(-r, r)); };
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
    if (name.starts_with("internal.")) {
        return {"internal.add",
                {{"piece", piece},
                 {"kind", "mark"},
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
        // Every other draw favours a command that has not yet succeeded, so all are covered.
        std::vector<std::string> pending;
        std::copy_if(names.begin(), names.end(), std::back_inserter(pending),
                     [&](const std::string& n) { return succeeded[n] == 0; });
        const std::vector<std::string>& pool = !pending.empty() && rng() % 2 == 0 ? pending : names;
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
    CHECK(replay.history() == doc.history());

    // And the saved file reads back to the same project.
    Message error;
    const std::optional<Project> read = from_json(states.back(), error);
    REQUIRE(read.has_value());
    CHECK(*read == doc.project());
}

TEST_CASE("ADR 0003: deleting a piece drops its seams and fabric assignment; undo restores them") {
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
