// Sewing: seam commands, seams kept on their stretch through edits, and seam measurement
// (FR-SEW-01 to 04, ADR 0003; M2 prep criteria P2 to P4).
#include <fuail/core/commands.hpp>
#include <fuail/core/geometry.hpp>
#include <fuail/core/project_json.hpp>
#include <fuail/core/sewing.hpp>

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <cmath>
#include <numbers>
#include <optional>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <string>
#include <vector>

using namespace fuail;
using namespace fuail::pattern;
using nlohmann::json;

namespace {

void ok(Document& doc, const std::string& name, const json& args) {
    const std::optional<Message> error = doc.run(name, args.dump());
    INFO(name << " " << args.dump() << " -> " << (error ? error->key : std::string("ok")));
    REQUIRE_FALSE(error.has_value());
}

std::string key_of(Document& doc, const std::string& name, const json& args) {
    const std::optional<Message> error = doc.run(name, args.dump());
    return error ? error->key : std::string();
}

json pt(double x, double y) {
    return json::array({x, y});
}

json run(const Uuid& piece, const Uuid& from, double f0, const Uuid& to, double f1,
         bool reversed = false) {
    return {{"piece", piece.to_string()},
            {"from", {{"edge", from.to_string()}, {"fraction", f0}}},
            {"to", {{"edge", to.to_string()}, {"fraction", f1}}},
            {"reversed", reversed}};
}

// A whole segment as a run.
json segment_run(const Piece& p, std::size_t i, bool reversed = false) {
    return run(p.id, p.outline[i].id, 0.0, p.outline[i].id, 1.0, reversed);
}

// Where an edge point lies in the layout; NaN if its edge is not a segment of the piece.
Vec2 place(const Piece& piece, const EdgePoint& at) {
    const std::optional<TrackSegment> s = find_segment(piece, at.edge);
    if (!s) {
        return {std::nan(""), std::nan("")};
    }
    const Cubic c = loop_segment(s->track.nodes, s->segment);
    return point_at(c, parameter_at_fraction(c, at.fraction));
}

double distance(Vec2 a, Vec2 b) {
    return std::hypot(a.x - b.x, a.y - b.y);
}

const Piece& piece_named(const Document& doc, const std::string& name) {
    for (const Piece& p : doc.project().pieces) {
        if (p.name == name) {
            return p;
        }
    }
    FAIL("no piece called " << name);
    return doc.project().pieces.front();
}

// Front (100 x 200 at the origin) and Back (100 x 200 at x = 150).
Document two_pieces() {
    Document doc(Project{}, UuidSource(11));
    ok(doc, "piece.create_rectangle",
       {{"name", "Front"}, {"origin", pt(0, 0)}, {"width", 100}, {"height", 200}});
    ok(doc, "piece.create_rectangle",
       {{"name", "Back"}, {"origin", pt(150, 0)}, {"width", 100}, {"height", 200}});
    return doc;
}

SeamMeasure measured(const Document& doc, std::size_t seam = 0) {
    REQUIRE(doc.project().seams.size() > seam);
    const std::optional<SeamMeasure> m = measure_seam(doc.project(), doc.project().seams[seam]);
    REQUIRE(m.has_value());
    return *m;
}

// The run ends of every seam, as layout positions, in a fixed order.
std::vector<Vec2> run_ends(const Project& project) {
    std::vector<Vec2> out;
    for (const Seam& seam : project.seams) {
        for (const auto* side : {&seam.a, &seam.b}) {
            for (const SeamRun& r : *side) {
                const Piece* p = find_piece(project, r.piece);
                REQUIRE(p != nullptr);
                out.push_back(place(*p, r.from));
                out.push_back(place(*p, r.to));
            }
        }
    }
    return out;
}

} // namespace

TEST_CASE("FR-SEW-01, FR-SEW-02, FR-SEW-03, FR-SEW-04: seam commands, each undoable") {
    Document doc = two_pieces();
    const Piece front = piece_named(doc, "Front");
    const Piece back = piece_named(doc, "Back");
    std::vector<std::string> states{to_json(doc.project())};

    // Segment sewing: Front's right side to Back's left side, bottom to bottom.
    ok(doc, "seam.create",
       {{"a", json::array({segment_run(front, 1)})},
        {"b", json::array({segment_run(back, 3, true)})}});
    states.push_back(to_json(doc.project()));
    REQUIRE(doc.project().seams.size() == 1);
    const Seam created = doc.project().seams[0];
    CHECK(created.a.size() == 1);
    CHECK(created.b[0].reversed);
    const std::string seam = created.id.to_string();

    // Free sewing, 1:N: the middle of Front's right side to two stretches of Back's left side.
    ok(doc, "seam.set_runs",
       {{"seam", seam},
        {"a", json::array({run(front.id, front.outline[1].id, 0.25, front.outline[1].id, 0.75)})},
        {"b", json::array({run(back.id, back.outline[3].id, 0.0, back.outline[3].id, 0.25),
                           run(back.id, back.outline[3].id, 0.5, back.outline[3].id, 1.0)})}});
    states.push_back(to_json(doc.project()));
    CHECK(doc.project().seams[0].b.size() == 2);
    CHECK(doc.project().seams[0].id == created.id);

    ok(doc, "seam.reverse", {{"seam", seam}});
    states.push_back(to_json(doc.project()));
    const Seam reversed = doc.project().seams[0];
    REQUIRE(reversed.b.size() == 2);
    CHECK(reversed.b[0].from.fraction == 0.5); // the runs swap order...
    CHECK(reversed.b[0].reversed);             // ...and each turns round
    CHECK(reversed.b[1].reversed);

    ok(doc, "seam.delete", {{"seam", seam}});
    states.push_back(to_json(doc.project()));
    CHECK(doc.project().seams.empty());

    for (std::size_t i = states.size() - 1; i > 0; --i) {
        REQUIRE(doc.undo());
        CHECK(to_json(doc.project()) == states[i - 1]);
    }
    for (std::size_t i = 1; i < states.size(); ++i) {
        REQUIRE(doc.redo());
        CHECK(to_json(doc.project()) == states[i]);
    }

    // Refusals: malformed sides, runs off the pattern, seams that do not exist.
    const json a = json::array({segment_run(front, 1)});
    const json b = json::array({segment_run(back, 3)});
    CHECK(key_of(doc, "seam.create", {{"a", "front"}, {"b", b}}) == "command.error.wrong_type");
    CHECK(key_of(doc, "seam.create", {{"a", json::array()}, {"b", b}}) ==
          "command.error.bad_value");
    CHECK(key_of(doc, "seam.create",
                 {{"a", json::array(
                            {run(front.id, front.outline[1].id, 1.0, front.outline[1].id, 1.0)})},
                  {"b", b}}) == "command.error.bad_value"); // `from` is in [0, 1)
    json extra = segment_run(front, 1);
    extra["colour"] = "red";
    CHECK(key_of(doc, "seam.create", {{"a", json::array({extra})}, {"b", b}}) ==
          "command.error.bad_value");
    CHECK(key_of(doc, "seam.create", {{"a", a}}) == "command.error.missing");
    CHECK(key_of(doc, "seam.create",
                 {{"a",
                   json::array({run(back.id, front.outline[1].id, 0.0, front.outline[1].id, 1.0)})},
                  {"b", b}}) == "project.error.bad_reference"); // Front's edge, Back's piece
    CHECK(key_of(doc, "seam.create", {{"a", a}, {"b", a}}) == "project.error.bad_value"); // overlap
    CHECK(key_of(doc, "seam.reverse", {{"seam", front.id.to_string()}}) ==
          "command.error.not_found");
    CHECK(key_of(doc, "seam.delete", {{"seam", front.id.to_string()}}) ==
          "command.error.not_found");
    CHECK(key_of(doc, "seam.set_runs", {{"seam", front.id.to_string()}, {"a", a}, {"b", b}}) ==
          "command.error.not_found");

    // The run lists have a JSON schema.
    for (const CommandInfo& c : list_commands()) {
        if (c.name == "seam.create") {
            const json schema = json::parse(c.schema_json);
            const json& item = schema["properties"]["a"]["items"];
            CHECK(item["required"] == json::array({"piece", "from", "to"}));
            CHECK(item["properties"]["from"]["properties"]["fraction"]["exclusiveMaximum"] == 1.0);
            CHECK(item["properties"]["to"]["properties"]["fraction"]["exclusiveMinimum"] == 0.0);
        }
    }
}

TEST_CASE("FR-SEW-01 (P3): splitting and merging a sewn segment keeps the run ends in place") {
    Document doc = two_pieces();
    const Piece front = piece_named(doc, "Front");
    const Piece back = piece_named(doc, "Back");
    const std::string fid = front.id.to_string();
    // Front's right side curved; its middle half sewn to Back's left side.
    ok(doc, "segment.set_kind",
       {{"piece", fid}, {"node", front.outline[1].id.to_string()}, {"kind", "cubic"}});
    ok(doc, "segment.set_handles",
       {{"piece", fid},
        {"node", front.outline[1].id.to_string()},
        {"handle_out", pt(115, 60)},
        {"handle_in", pt(112, 140)}});
    ok(doc, "seam.create",
       {{"a", json::array({run(front.id, front.outline[1].id, 0.25, front.outline[1].id, 0.75)})},
        {"b", json::array({segment_run(back, 3, true)})}});
    const std::vector<Vec2> before = run_ends(doc.project());
    const double half = 0.5 * length(loop_segment(piece_named(doc, "Front").outline, 1));

    // Splits inside the stretch, before it and after it.
    for (const double f : {0.5, 0.1, 0.9}) {
        CAPTURE(f);
        const Piece now = piece_named(doc, "Front");
        const Uuid edge = doc.project().seams[0].a[0].from.edge;
        ok(doc, "node.insert", {{"piece", fid}, {"node", edge.to_string()}, {"fraction", f}});
        const std::vector<Vec2> after = run_ends(doc.project());
        REQUIRE(after.size() == before.size());
        for (std::size_t i = 0; i < after.size(); ++i) {
            CHECK(distance(after[i], before[i]) < 1e-6);
        }
        CHECK(now.outline.size() + 1 == piece_named(doc, "Front").outline.size());
    }
    CHECK(measured(doc).length_a == doctest::Approx(half).epsilon(1e-9));

    // Merging the added nodes away again: the ends stay on the merged curve within 0.5 mm.
    while (piece_named(doc, "Front").outline.size() > 4) {
        const Piece now = piece_named(doc, "Front");
        ok(doc, "node.delete", {{"piece", fid}, {"node", now.outline[2].id.to_string()}});
        const std::vector<Vec2> after = run_ends(doc.project());
        REQUIRE(after.size() == before.size());
        for (std::size_t i = 0; i < after.size(); ++i) {
            CHECK(distance(after[i], before[i]) < 0.5);
        }
    }
    const Seam& seam = doc.project().seams[0];
    CHECK(seam.a[0].from.edge == front.outline[1].id);
    CHECK(seam.a[0].to.edge == front.outline[1].id);
    CHECK(seam.a[0].from.fraction < seam.a[0].to.fraction);
}

TEST_CASE("FR-SEW-01 (P3): straight edges split and merge exactly; ends at nodes stay valid") {
    Document doc = two_pieces();
    const Piece front = piece_named(doc, "Front");
    const Piece back = piece_named(doc, "Back");
    const std::string fid = front.id.to_string();
    ok(doc, "seam.create",
       {{"a", json::array({segment_run(front, 1)})},
        {"b", json::array({segment_run(back, 3, true)})}});
    const std::vector<Vec2> before = run_ends(doc.project());
    ok(doc, "node.insert",
       {{"piece", fid}, {"node", front.outline[1].id.to_string()}, {"fraction", 0.3}});
    std::vector<Vec2> after = run_ends(doc.project());
    for (std::size_t i = 0; i < after.size(); ++i) {
        CHECK(distance(after[i], before[i]) < 1e-6);
    }
    // The run's end, at the top corner, is now fraction 1 of the added node's segment.
    const Piece split = piece_named(doc, "Front");
    CHECK(doc.project().seams[0].a[0].to == EdgePoint{split.outline[2].id, 1.0});
    CHECK(measured(doc).length_a == doctest::Approx(200.0).epsilon(1e-12));

    ok(doc, "node.delete", {{"piece", fid}, {"node", split.outline[2].id.to_string()}});
    after = run_ends(doc.project());
    for (std::size_t i = 0; i < after.size(); ++i) {
        CHECK(distance(after[i], before[i]) < 1e-9);
    }
    CHECK(doc.project().seams[0].a[0] ==
          SeamRun{front.id, {front.outline[1].id, 0.0}, {front.outline[1].id, 1.0}, false});
}

TEST_CASE("FR-SEW-03, FR-PAT-04 (P3, P4): a dart added inside a sewn stretch is left out of it") {
    Document doc = two_pieces();
    const Piece front = piece_named(doc, "Front");
    const Piece back = piece_named(doc, "Back");
    // Front's bottom edge (left to right) sewn to Back's bottom edge.
    ok(doc, "seam.create",
       {{"a", json::array({segment_run(front, 0)})},
        {"b", json::array({segment_run(back, 0, true)})}});
    const std::vector<Vec2> before = run_ends(doc.project());
    ok(doc, "dart.add",
       {{"piece", front.id.to_string()},
        {"edge", front.outline[0].id.to_string()},
        {"fraction", 0.5},
        {"width", 20},
        {"apex", pt(50, 60)}});
    const std::vector<Vec2> after = run_ends(doc.project());
    for (std::size_t i = 0; i < after.size(); ++i) {
        CHECK(distance(after[i], before[i]) < 1e-6);
    }
    const SeamMeasure m = measured(doc);
    CHECK(m.length_a == doctest::Approx(80.0).epsilon(1e-12));
    CHECK(m.length_b == doctest::Approx(100.0).epsilon(1e-12));
    CHECK(m.mismatch == doctest::Approx(-20.0).epsilon(1e-12));

    // Deleting the dart closes the edge again; the seam measures the whole edge.
    ok(doc, "dart.delete",
       {{"piece", front.id.to_string()},
        {"dart", piece_named(doc, "Front").darts[0].id.to_string()}});
    CHECK(measured(doc).length_a == doctest::Approx(100.0).epsilon(1e-12));
}

TEST_CASE("FR-SEW-02 (P3): deleting a piece, hole or internal line removes its runs") {
    Document doc = two_pieces();
    const Piece front = piece_named(doc, "Front");
    const Piece back = piece_named(doc, "Back");
    const std::string fid = front.id.to_string();
    ok(doc, "hole.add",
       {{"piece", fid}, {"points", json::array({pt(30, 30), pt(70, 30), pt(70, 70), pt(30, 70)})}});
    ok(doc, "internal.add",
       {{"piece", fid}, {"kind", "mark"}, {"points", json::array({pt(20, 100), pt(80, 100)})}});
    const Piece p = piece_named(doc, "Front");
    const Hole& hole = p.holes[0];
    const Path& line = p.internals[0];
    // Seam 1: the hole to Back's top edge. Seam 2: the line and Front's left side to Back's right
    // side, so deleting the line leaves seam 2 with one run on side a.
    ok(doc, "seam.create",
       {{"a", json::array({run(p.id, hole.nodes[0].id, 0.0, hole.nodes[3].id, 1.0)})},
        {"b", json::array({segment_run(back, 2)})}});
    ok(doc, "seam.create",
       {{"a",
         json::array({run(p.id, line.nodes[0].id, 0.0, line.nodes[0].id, 1.0), segment_run(p, 3)})},
        {"b", json::array({segment_run(back, 1, true)})}});
    REQUIRE(doc.project().seams.size() == 2);
    const std::string all = to_json(doc.project());

    ok(doc, "hole.delete", {{"piece", fid}, {"hole", hole.id.to_string()}});
    REQUIRE(doc.project().seams.size() == 1);
    ok(doc, "internal.delete", {{"piece", fid}, {"internal", line.id.to_string()}});
    REQUIRE(doc.project().seams.size() == 1);
    CHECK(doc.project().seams[0].a.size() == 1);
    CHECK(doc.project().seams[0].a[0].from.edge == p.outline[3].id);
    ok(doc, "piece.delete", {{"piece", back.id.to_string()}});
    CHECK(doc.project().seams.empty());
    REQUIRE(doc.undo());
    REQUIRE(doc.undo());
    REQUIRE(doc.undo());
    CHECK(to_json(doc.project()) == all);
}

TEST_CASE("FR-PAT-05 (P3): editing one piece of a linked pair keeps seams on its partner") {
    Document doc = two_pieces();
    const Piece front = piece_named(doc, "Front");
    const Piece back = piece_named(doc, "Back");
    // A linked mirror image of Front, to the left of it.
    ok(doc, "piece.mirror",
       {{"piece", front.id.to_string()},
        {"axis_start", pt(-10, 0)},
        {"axis_end", pt(-10, 1)},
        {"linked", true}});
    const Piece& left = doc.project().pieces.back();
    REQUIRE(left.symmetry.has_value());
    // The partner's edge that mirrors Front's right side: the one at x = -120.
    std::size_t mirrored = 0;
    for (std::size_t i = 0; i < left.outline.size(); ++i) {
        const Cubic c = loop_segment(left.outline, i);
        if (std::abs(c.p0.x + 120) < 1e-9 && std::abs(c.p3.x + 120) < 1e-9) {
            mirrored = i;
        }
    }
    REQUIRE(std::abs(left.outline[mirrored].position.x + 120) < 1e-9);
    ok(doc, "seam.create",
       {{"a", json::array(
                  {run(left.id, left.outline[mirrored].id, 0.2, left.outline[mirrored].id, 0.8)})},
        {"b", json::array({segment_run(back, 1, true)})}});
    const std::vector<Vec2> before = run_ends(doc.project());
    ok(doc, "node.insert",
       {{"piece", front.id.to_string()},
        {"node", front.outline[1].id.to_string()},
        {"fraction", 0.5}});
    REQUIRE(doc.project().pieces.back().outline.size() == 5); // the partner was rebuilt
    std::vector<Vec2> after = run_ends(doc.project());
    REQUIRE(after.size() == before.size());
    for (std::size_t i = 0; i < after.size(); ++i) {
        CHECK(distance(after[i], before[i]) < 1e-6);
    }
    ok(doc, "node.delete",
       {{"piece", front.id.to_string()},
        {"node", piece_named(doc, "Front").outline[2].id.to_string()}});
    after = run_ends(doc.project());
    for (std::size_t i = 0; i < after.size(); ++i) {
        CHECK(distance(after[i], before[i]) < 0.5);
    }
}

namespace {

// Length of a segment's stretch between two arc-length fractions by a fine polyline: an
// independent reference for the measured lengths.
double polyline_length(const Cubic& c, double f0, double f1) {
    constexpr int steps = 200'000;
    const double t0 = parameter_at_fraction(c, f0);
    const double t1 = parameter_at_fraction(c, f1);
    double total = 0.0;
    Vec2 prev = point_at(c, t0);
    for (int i = 1; i <= steps; ++i) {
        const Vec2 next = point_at(c, t0 + (t1 - t0) * i / steps);
        total += distance(prev, next);
        prev = next;
    }
    return total;
}

} // namespace

TEST_CASE("FR-SEW-03, FR-SEW-04 (P4): seam lengths, mismatch and twist against analytic values") {
    Document doc = two_pieces();
    const Piece front = piece_named(doc, "Front");
    const Piece back = piece_named(doc, "Back");
    const std::string fid = front.id.to_string();
    // A curved edge on Back's top, a square hole and an internal line on Front.
    ok(doc, "segment.set_kind",
       {{"piece", back.id.to_string()},
        {"node", back.outline[2].id.to_string()},
        {"kind", "cubic"}});
    ok(doc, "segment.set_handles",
       {{"piece", back.id.to_string()},
        {"node", back.outline[2].id.to_string()},
        {"handle_out", pt(220, 260)},
        {"handle_in", pt(170, 230)}});
    ok(doc, "hole.add",
       {{"piece", fid}, {"points", json::array({pt(30, 30), pt(70, 30), pt(70, 70), pt(30, 70)})}});
    ok(doc, "internal.add",
       {{"piece", fid}, {"kind", "mark"}, {"points", json::array({pt(20, 120), pt(80, 120)})}});
    const Piece f = piece_named(doc, "Front");
    const Piece b = piece_named(doc, "Back");
    const Cubic top = loop_segment(b.outline, 2);
    const double curve_part = polyline_length(top, 0.2, 0.7);

    struct Case {
        const char* name;
        json a;
        json b;
        double length_a;
        double length_b;
        bool twisted; // as given; reversing side b flips it
    };
    const Uuid hole0 = f.holes[0].nodes[0].id;
    const Uuid line0 = f.internals[0].nodes[0].id;
    const std::vector<Case> cases{
        {"straight, bottom to bottom", json::array({segment_run(f, 1)}),
         json::array({segment_run(b, 3, true)}), 200.0, 200.0, false},
        {"straight, top to bottom", json::array({segment_run(f, 1)}),
         json::array({segment_run(b, 3)}), 200.0, 200.0, true},
        {"curved, free sewing", json::array({segment_run(f, 1)}),
         json::array({run(b.id, b.outline[2].id, 0.2, b.outline[2].id, 0.7)}), 200.0, curve_part,
         true},
        {"1:N gathered", json::array({segment_run(f, 1)}),
         json::array({run(b.id, b.outline[0].id, 0.0, b.outline[0].id, 0.5, true),
                      run(b.id, b.outline[3].id, 0.5, b.outline[3].id, 1.0, true)}),
         200.0, 150.0, false},
        {"past node 0", json::array({run(f.id, f.outline[3].id, 0.5, f.outline[0].id, 0.5)}),
         json::array({segment_run(b, 1, true)}), 150.0, 200.0, false},
        {"a hole, one side", json::array({run(f.id, hole0, 0.0, hole0, 1.0)}),
         json::array({segment_run(b, 3), segment_run(b, 0)}), 40.0, 300.0, true},
        {"a whole hole loop", json::array({run(f.id, hole0, 0.5, hole0, 0.5)}),
         json::array({segment_run(b, 1, true)}), 160.0, 200.0, false},
        {"an internal line", json::array({run(f.id, line0, 0.0, line0, 1.0)}),
         json::array({segment_run(b, 1)}), 60.0, 200.0, false},
    };
    for (const Case& c : cases) {
        CAPTURE(c.name);
        Document sewn = doc;
        ok(sewn, "seam.create", {{"a", c.a}, {"b", c.b}});
        const SeamMeasure m = measured(sewn);
        CHECK(std::abs(m.length_a - c.length_a) < 0.01);
        CHECK(std::abs(m.length_b - c.length_b) < 0.01);
        CHECK(std::abs(m.mismatch - (c.length_a - c.length_b)) < 0.01);
        CHECK(m.twisted == c.twisted);
        // Reversing sews side b the other way: same lengths, the twist flips, except that an
        // internal line is never twisted.
        ok(sewn, "seam.reverse", {{"seam", sewn.project().seams[0].id.to_string()}});
        const SeamMeasure r = measured(sewn);
        CHECK(r.length_a == doctest::Approx(m.length_a).epsilon(1e-12));
        CHECK(r.length_b == doctest::Approx(m.length_b).epsilon(1e-12));
        const bool internal = std::string(c.name) == "an internal line";
        CHECK(r.twisted == (!c.twisted && !internal));
        // Between layers one piece lies over the other, so neither way is twisted.
        ok(sewn, "piece.place",
           {{"piece", b.id.to_string()},
            {"position_mm", json::array({0, 0, 0})},
            {"rotation_deg", json::array({0, 0, 0})},
            {"layer", 1}});
        CHECK_FALSE(measured(sewn).twisted);
        ok(sewn, "seam.reverse", {{"seam", sewn.project().seams[0].id.to_string()}});
        CHECK_FALSE(measured(sewn).twisted);
    }
}
