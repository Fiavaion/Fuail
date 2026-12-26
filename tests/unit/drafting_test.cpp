// The drafting tools: slash and spread, fullness, pleats and tucks (FR-PAT-09, FR-SEW-11; M5 C12
// and C14).
#include "pressed.hpp"

#include <fuail/core/commands.hpp>
#include <fuail/core/geometry.hpp>
#include <fuail/core/mesh.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/project_json.hpp>
#include <fuail/core/property_maps.hpp>
#include <fuail/core/sewing.hpp>

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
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

std::string refused(Document& doc, const std::string& name, const json& args) {
    const std::optional<Message> error = doc.run(name, args.dump());
    return error ? error->key : std::string();
}

json at(const Piece& p, std::size_t edge, double fraction) {
    return {{"edge", p.outline[edge].id.to_string()}, {"fraction", fraction}};
}

double edge_length(const Piece& p, const Uuid& edge) {
    const auto s = find_segment(p, edge);
    REQUIRE(s.has_value());
    return length(loop_segment(s->track.nodes, s->segment));
}

double distance(Vec2 a, Vec2 b) {
    return std::hypot(b.x - a.x, b.y - a.y);
}

// A piece 200 wide and 300 high: node 0 at the lower left, edge 0 along the bottom, 1 up the
// right, 2 along the top, 3 down the left. The right edge is a curve.
Document rectangle() {
    Document doc;
    ok(doc, "piece.create_rectangle",
       {{"name", "Front"}, {"origin", {0.0, 0.0}}, {"width", 200.0}, {"height", 300.0}});
    const Piece& p = doc.project().pieces[0];
    const std::string id = p.id.to_string();
    const std::string right = p.outline[1].id.to_string();
    ok(doc, "segment.set_kind", {{"piece", id}, {"node", right}, {"kind", "cubic"}});
    ok(doc, "segment.set_handles",
       {{"piece", id},
        {"node", right},
        {"handle_out", {230.0, 100.0}},
        {"handle_in", {230.0, 200.0}}});
    return doc;
}

double shoelace(const Piece& p) {
    return signed_area(p.outline);
}

} // namespace

TEST_CASE("FR-PAT-09, M5 C12: slash and spread opens a piece by the widths asked for and carries "
          "everything on it, in one undo step") {
    Document doc = rectangle();
    const std::string id = doc.project().pieces[0].id.to_string();
    const Uuid piece = doc.project().pieces[0].id;
    const Uuid right = doc.project().pieces[0].outline[1].id;
    const double curved = edge_length(doc.project().pieces[0], right);
    ok(doc, "notch.add",
       {{"piece", id}, {"edge", right.to_string()}, {"fraction", 0.5}, {"kind", "slit"}});
    ok(doc, "point.add", {{"piece", id}, {"position", {150.0, 150.0}}, {"kind", "drill"}});
    ok(doc, "point.add", {{"piece", id}, {"position", {20.0, 150.0}}, {"kind", "drill"}});
    ok(doc, "pin.add", {{"at", {{"piece", id}, {"point_mm", {150.0, 290.0}}}}});
    // Painted stiff on the right only.
    ok(doc, "map.stroke",
       {{"piece", id},
        {"channel", "bending_warp"},
        {"operation", "set"},
        {"points", json::array({{150.0, 150.0}})},
        {"radius_mm", 20.0},
        {"hardness", 1.0},
        {"strength", 1.0},
        {"value", 8.0}});
    // A second piece sewn to the curved edge and to the part of the hem right of the cut.
    ok(doc, "piece.create_rectangle",
       {{"name", "Side"}, {"origin", {600.0, 0.0}}, {"width", 100.0}, {"height", 300.0}});
    const Piece other = doc.project().pieces[1];
    const auto run = [](const std::string& p, const json& from, const json& to) {
        return json{{"piece", p}, {"from", from}, {"to", to}};
    };
    const Piece was = doc.project().pieces[0];
    ok(doc, "seam.create",
       {{"a", {run(id, at(was, 1, 0.0), at(was, 1, 1.0))}},
        {"b", {run(other.id.to_string(), at(other, 3, 0.0), at(other, 3, 1.0))}}});
    ok(doc, "seam.create",
       {{"a", {run(id, at(was, 0, 0.75), at(was, 0, 1.0))}},
        {"b", {run(other.id.to_string(), at(other, 0, 0.0), at(other, 0, 0.5))}}});
    const std::string before = pattern::to_json(doc.project());

    ok(doc, "piece.slash",
       {{"piece", id},
        {"from", at(was, 0, 0.5)},
        {"to", at(was, 2, 0.5)},
        {"open_from_mm", 60.0},
        {"open_to_mm", 20.0}});
    const Piece& p = doc.project().pieces[0];
    REQUIRE(p.outline.size() == 8);
    // The openings, straight across.
    CHECK(distance(p.outline[1].position, p.outline[2].position) == doctest::Approx(60.0));
    CHECK(distance(p.outline[5].position, p.outline[6].position) == doctest::Approx(20.0));
    CHECK(distance(p.outline[1].position, {100.0, 0.0}) < 1e-9);
    // Both sides of the cut keep its length, and the curve its own.
    CHECK(distance(p.outline[1].position, p.outline[6].position) == doctest::Approx(300.0));
    CHECK(distance(p.outline[2].position, p.outline[5].position) == doctest::Approx(300.0));
    CHECK(edge_length(p, right) == doctest::Approx(curved).epsilon(1e-9));
    CHECK(shoelace(p) - shoelace(was) == doctest::Approx(40.0 * std::sqrt(9e4 - 400.0)));
    // What lies right of the cut went with it, and what lies left stayed.
    const auto far_from = [&](Vec2 q) { return distance(q, p.outline[2].position); };
    CHECK(far_from(p.points[0].position) == doctest::Approx(std::hypot(50.0, 150.0)));
    CHECK(p.points[1].position == Vec2{20.0, 150.0});
    CHECK(far_from(doc.project().pins[0].at.point_mm) == doctest::Approx(std::hypot(50.0, 290.0)));
    CHECK(p.notches[0].edge == right);
    CHECK(p.notches[0].fraction == doctest::Approx(0.5));
    const fabric::PieceSampler paint(doc.project(), p);
    CHECK(paint.painted(Channel::bending_warp, p.points[0].position) ==
          doctest::Approx(8.0).epsilon(0.01));
    CHECK(paint.painted(Channel::bending_warp, {110.0, 150.0}) == doctest::Approx(1.0));
    // The seams keep their stretches.
    for (const auto& [seam, long_mm] : {std::pair{0, curved}, std::pair{1, 50.0}}) {
        const auto m = measure_seam(doc.project(), doc.project().seams[seam]);
        REQUIRE(m.has_value());
        CHECK(m->length_a == doctest::Approx(long_mm));
    }
    CHECK(doc.project().seams[0].a[0].from == EdgePoint{right, 0.0});
    CHECK(piece == p.id);
    CHECK(doc.undo());
    CHECK(pattern::to_json(doc.project()) == before);
}

TEST_CASE("FR-PAT-09: a slash opened at one end only turns about the other") {
    Document doc = rectangle();
    const Piece was = doc.project().pieces[0];
    const std::string id = was.id.to_string();
    ok(doc, "piece.slash",
       {{"piece", id},
        {"from", at(was, 0, 0.5)},
        {"to", at(was, 2, 0.5)},
        {"open_from_mm", 80.0},
        {"open_to_mm", 0.0}});
    const Piece& p = doc.project().pieces[0];
    REQUIRE(p.outline.size() == 7);
    CHECK(distance(p.outline[1].position, p.outline[2].position) == doctest::Approx(80.0));
    CHECK(p.outline[5].position == Vec2{100.0, 300.0});
    // From corner to corner, no edge is split.
    CHECK(doc.undo());
    ok(doc, "piece.slash",
       {{"piece", id},
        {"from", at(was, 0, 0.0)},
        {"to", at(was, 2, 0.0)},
        {"open_from_mm", 30.0},
        {"open_to_mm", 0.0}});
    CHECK(doc.project().pieces[0].outline.size() == 5);
}

TEST_CASE(
    "FR-PAT-09: a seam that ends a hair past the slashed corner does not take the opening in") {
    Document doc = rectangle();
    const std::string id = doc.project().pieces[0].id.to_string();
    ok(doc, "piece.create_rectangle",
       {{"name", "Side"}, {"origin", {600.0, 0.0}}, {"width", 100.0}, {"height", 300.0}});
    const Piece was = doc.project().pieces[0];
    const Piece other = doc.project().pieces[1];
    ok(doc, "seam.create",
       {{"a", {{{"piece", id}, {"from", at(was, 0, 0.25)}, {"to", at(was, 1, 1e-12)}}}},
        {"b",
         {{{"piece", other.id.to_string()},
           {"from", at(other, 0, 0.0)},
           {"to", at(other, 0, 1.0)}}}}});
    ok(doc, "piece.slash",
       {{"piece", id},
        {"from", at(was, 1, 0.0)},
        {"to", at(was, 3, 0.5)},
        {"open_from_mm", 40.0},
        {"open_to_mm", 0.0}});
    const auto m = measure_seam(doc.project(), doc.project().seams[0]);
    REQUIRE(m.has_value());
    CHECK(m->length_a == doctest::Approx(150.0));
}

TEST_CASE("FR-PAT-09: what cannot be slashed is refused, with the reason") {
    Document doc = rectangle();
    const Piece p = doc.project().pieces[0];
    const std::string id = p.id.to_string();
    const auto cut = [&](const json& from, const json& to, double open) {
        return refused(doc, "piece.slash",
                       {{"piece", id},
                        {"from", from},
                        {"to", to},
                        {"open_from_mm", open},
                        {"open_to_mm", 0.0}});
    };
    const std::string before = pattern::to_json(doc.project());
    CHECK(cut(at(p, 0, 0.2), at(p, 0, 0.8), 20.0) == "command.error.cut_end");
    CHECK(cut(at(p, 0, 0.5), at(p, 2, 0.5), 0.0) == "command.error.cut_width");
    CHECK(cut(at(p, 0, 0.5), at(p, 2, 0.5), 400.0) == "command.error.cut_width");
    CHECK(cut({{"edge", id}, {"fraction", 0.5}}, at(p, 2, 0.5), 20.0) == "command.error.cut_end");
    ok(doc, "hole.add",
       {{"piece", id}, {"points", {{90, 140}, {110, 140}, {110, 160}, {90, 160}}}});
    CHECK(cut(at(p, 0, 0.5), at(p, 2, 0.5), 20.0) == "command.error.cut_line");
    CHECK(doc.undo());
    ok(doc, "fold.set", {{"piece", id}, {"edge", p.outline[3].id.to_string()}});
    CHECK(cut(at(p, 0, 0.5), at(p, 3, 0.5), 20.0) == "command.error.cut_end");
    CHECK(doc.undo());
    ok(doc, "dart.add",
       {{"piece", id},
        {"edge", p.outline[0].id.to_string()},
        {"fraction", 0.5},
        {"width", 20.0},
        {"apex", {100.0, 100.0}}});
    const Uuid leg = doc.project().pieces[0].darts[0].leg_a;
    CHECK(cut({{"edge", leg.to_string()}, {"fraction", 0.5}}, at(p, 2, 0.5), 20.0) ==
          "command.error.cut_end");
    CHECK(doc.undo());
    CHECK(pattern::to_json(doc.project()) == before);
}

TEST_CASE("FR-PAT-05, FR-PAT-09: a linked partner is spread as the mirror image, with its seams") {
    Document doc = rectangle();
    const std::string id = doc.project().pieces[0].id.to_string();
    ok(doc, "piece.mirror",
       {{"piece", id}, {"axis_start", {-20.0, 0.0}}, {"axis_end", {-20.0, 1.0}}, {"linked", true}});
    const Piece q = doc.project().pieces[1];
    ok(doc, "pin.add", {{"at", {{"piece", q.id.to_string()}, {"point_mm", {-190.0, 290.0}}}}});
    ok(doc, "piece.create_rectangle",
       {{"name", "Side"}, {"origin", {600.0, 0.0}}, {"width", 100.0}, {"height", 300.0}});
    const Piece other = doc.project().pieces[2];
    // The partner's curved edge: the image of the first piece's.
    std::size_t curve = 0;
    while (q.outline[curve].segment != SegmentKind::cubic) {
        ++curve;
    }
    ok(doc, "seam.create",
       {{"a",
         {{{"piece", q.id.to_string()}, {"from", at(q, curve, 0.0)}, {"to", at(q, curve, 1.0)}}}},
        {"b",
         {{{"piece", other.id.to_string()},
           {"from", at(other, 3, 0.0)},
           {"to", at(other, 3, 1.0)}}}}});
    const SeamRun sewn = doc.project().seams[0].a[0];
    const Piece was = doc.project().pieces[0];
    ok(doc, "piece.slash",
       {{"piece", id},
        {"from", at(was, 0, 0.5)},
        {"to", at(was, 2, 0.5)},
        {"open_from_mm", 100.0},
        {"open_to_mm", 100.0}});
    CHECK(shoelace(doc.project().pieces[1]) == doctest::Approx(shoelace(doc.project().pieces[0])));
    CHECK(doc.project().seams[0].a[0] == sewn);
    CHECK(doc.project().pins[0].at.point_mm.x == doctest::Approx(-290.0));
}

TEST_CASE("FR-PAT-09: fullness is shared evenly between the slashes") {
    Document doc = rectangle();
    const Piece was = doc.project().pieces[0];
    ok(doc, "piece.add_fullness",
       {{"piece", was.id.to_string()},
        {"from", was.outline[0].id.to_string()},
        {"to", was.outline[2].id.to_string()},
        {"count", 4},
        {"open_from_mm", 120.0},
        {"open_to_mm", 0.0}});
    const Piece& p = doc.project().pieces[0];
    // Four hinges on the top, four openings of 30 mm in the hem.
    REQUIRE(p.outline.size() == 4 + 4 + 8);
    double hem = 0.0;
    for (std::size_t i = 0; i < 9; ++i) {
        const double l = distance(p.outline[i].position, p.outline[i + 1].position);
        CHECK(l == doctest::Approx(i % 2 == 1 ? 30.0 : (i == 0 || i == 8 ? 25.0 : 50.0)));
        hem += l;
    }
    CHECK(hem == doctest::Approx(320.0));
}

TEST_CASE("FR-SEW-11, M5 C14: pleats and tucks open the piece, draw the folds and sew them flat") {
    struct Case {
        const char* kind;
        double opened;            // depths, for each
        std::vector<double> fold; // depths from the line
        std::vector<double> angle;
        std::size_t seams;
    };
    for (const Case& c :
         {Case{"knife", 2, {0, 1}, {180, -180}, 2}, Case{"tuck", 2, {1, 2}, {180, -180}, 1},
          Case{"inverted", 4, {0, 1, 3, 4}, {180, -180, -180, 180}, 4},
          Case{"box", 4, {0, 1, 3, 4}, {-180, 180, 180, -180}, 4}}) {
        CAPTURE(c.kind);
        Document doc;
        ok(doc, "piece.create_rectangle",
           {{"name", "Front"}, {"origin", {0.0, 0.0}}, {"width", 300.0}, {"height", 200.0}});
        const Piece was = doc.project().pieces[0];
        const std::string before = pattern::to_json(doc.project());
        const double depth = 20.0;
        // From the top edge, which runs right to left, so that later pleats go to the left.
        ok(doc, "piece.add_pleats",
           {{"piece", was.id.to_string()},
            {"kind", c.kind},
            {"from", at(was, 2, 0.25)},
            {"to", at(was, 0, 0.75)},
            {"count", 3},
            {"depth_mm", depth},
            {"spacing_mm", 60.0}});
        const Piece& p = doc.project().pieces[0];
        CHECK(shoelace(p) - shoelace(was) == doctest::Approx(3 * c.opened * depth * 200.0));
        std::vector<const Path*> folds;
        for (const Path& path : p.internals) {
            if (path.kind == PathKind::fold) {
                folds.push_back(&path);
            }
            CHECK(path.nodes[0].position.y == doctest::Approx(200.0));
            CHECK(path.nodes[1].position.y == doctest::Approx(0.0));
        }
        REQUIRE(folds.size() == 3 * c.fold.size());
        CHECK(doc.project().seams.size() == 3 * c.seams);
        // The last pleat is drawn first; the line of pleat k has moved by the openings before it.
        for (std::size_t k = 0; k < 3; ++k) {
            const double line = 225.0 - (60.0 + c.opened * depth) * static_cast<double>(2 - k);
            for (std::size_t i = 0; i < c.fold.size(); ++i) {
                const Path& fold = *folds[k * c.fold.size() + i];
                CHECK(fold.nodes[0].position.x == doctest::Approx(line - depth * c.fold[i]));
                CHECK(fold.fold_angle_deg == c.angle[i]);
                CHECK(fold.fold_strength == 2.0);
            }
        }
        for (const Seam& seam : doc.project().seams) {
            const auto m = measure_seam(doc.project(), seam);
            REQUIRE(m.has_value());
            CHECK(m->length_a == doctest::Approx(std::string(c.kind) == "tuck" ? 200.0 : depth));
            CHECK(m->mismatch == doctest::Approx(0.0));
            CHECK_FALSE(m->twisted);
            if (std::string(c.kind) != "tuck") { // sewn along lines, with cloth on both sides
                Seam turned = seam;
                turned.b[0].reversed = !turned.b[0].reversed;
                CHECK(measure_seam(doc.project(), turned)->twisted);
            }
        }
        // The mesher takes it, folds and shared stretches of sewing included.
        Message error;
        const auto meshed =
            mesh::mesh_project(doc.project(), {.particle_distance_mm = 10.0}, error);
        CHECK_MESSAGE(meshed.has_value(), error.key);
        CHECK(doc.undo());
        CHECK(pattern::to_json(doc.project()) == before);
    }
}

TEST_CASE("FR-SEW-11: pleats that do not fit are refused, and a tuck can be sewn part of the way") {
    Document doc;
    ok(doc, "piece.create_rectangle",
       {{"name", "Front"}, {"origin", {0.0, 0.0}}, {"width", 300.0}, {"height", 200.0}});
    const Piece was = doc.project().pieces[0];
    json args{{"piece", was.id.to_string()}, {"kind", "knife"}, {"from", at(was, 2, 0.25)},
              {"to", at(was, 0, 0.75)},      {"count", 3},      {"depth_mm", 70.0},
              {"spacing_mm", 60.0},          {"turned", false}};
    CHECK(refused(doc, "piece.add_pleats", args) == "command.error.cut_width");
    args["depth_mm"] = 20.0;
    args["count"] = 6; // the sixth line is past the left edge
    CHECK(refused(doc, "piece.add_pleats", args) == "command.error.cut_line");
    CHECK(doc.project().pieces[0] == was);
    args["count"] = 1;
    args["kind"] = "tuck";
    args["stitched_mm"] = 80.0;
    ok(doc, "piece.add_pleats", args);
    const auto m = measure_seam(doc.project(), doc.project().seams[0]);
    REQUIRE(m.has_value());
    CHECK(m->length_a == doctest::Approx(80.0));
    CHECK(m->length_b == doctest::Approx(80.0));
}

TEST_CASE("FR-SEW-11: a seam along the pleated edge passes over the pleats, on a linked partner "
          "too") {
    Document doc;
    ok(doc, "piece.create_rectangle",
       {{"name", "Front"}, {"origin", {0.0, 0.0}}, {"width", 300.0}, {"height", 200.0}});
    const std::string id = doc.project().pieces[0].id.to_string();
    ok(doc, "piece.create_rectangle",
       {{"name", "Band"}, {"origin", {0.0, 300.0}}, {"width", 300.0}, {"height", 30.0}});
    ok(doc, "piece.mirror",
       {{"piece", id}, {"axis_start", {-20.0, 0.0}}, {"axis_end", {-20.0, 1.0}}, {"linked", true}});
    const auto sew = [&](std::size_t piece, std::size_t edge) {
        const Piece& p = doc.project().pieces[piece];
        const Piece& band = doc.project().pieces[1];
        ok(doc, "seam.create",
           {{"a",
             {{{"piece", p.id.to_string()}, {"from", at(p, edge, 0.0)}, {"to", at(p, edge, 1.0)}}}},
            {"b",
             {{{"piece", band.id.to_string()},
               {"from", at(band, 0, 0.0)},
               {"to", at(band, 0, 1.0)}}}}});
    };
    // The partner's top edge is the one whose two ends are up there.
    const Piece q = doc.project().pieces[2];
    std::size_t top = 0;
    while (q.outline[top].position.y < 199.0 ||
           q.outline[(top + 1) % q.outline.size()].position.y < 199.0) {
        ++top;
    }
    sew(0, 2);
    const Piece was = doc.project().pieces[0];
    ok(doc, "seam.delete", {{"seam", doc.project().seams[0].id.to_string()}});
    sew(2, top);
    ok(doc, "piece.add_pleats",
       {{"piece", id},
        {"kind", "box"},
        {"from", at(was, 2, 0.25)},
        {"to", at(was, 0, 0.75)},
        {"count", 2},
        {"depth_mm", 15.0},
        {"spacing_mm", 60.0}});
    const Project& p = doc.project();
    CHECK(shoelace(p.pieces[0]) == doctest::Approx((300.0 + 2 * 60.0) * 200.0));
    CHECK(shoelace(p.pieces[2]) == doctest::Approx(shoelace(p.pieces[0])));
    // The band's seam, and four for each pleat of each piece.
    REQUIRE(p.seams.size() == 1 + 2 * 2 * 4);
    for (const Seam& seam : p.seams) {
        const auto m = measure_seam(p, seam);
        REQUIRE(m.has_value());
        CHECK(m->mismatch == doctest::Approx(0.0));
        CHECK(m->length_a == doctest::Approx(&seam == &p.seams[0] ? 300.0 : 15.0));
    }
    CHECK(std::ranges::count_if(p.seams, [&](const Seam& s) {
              return s.a[0].piece == p.pieces[2].id && s.b[0].piece == p.pieces[2].id;
          }) == 8);
}

TEST_CASE("FR-PAT-09: walking a seam reads where the notches of its two sides meet") {
    Document doc;
    ok(doc, "piece.create_rectangle",
       {{"name", "Front"}, {"origin", {0.0, 0.0}}, {"width", 100.0}, {"height", 200.0}});
    ok(doc, "piece.create_rectangle",
       {{"name", "Back"}, {"origin", {300.0, 0.0}}, {"width", 100.0}, {"height", 210.0}});
    const Piece a = doc.project().pieces[0];
    const Piece b = doc.project().pieces[1];
    // The front's right side upwards, the back's left side upwards: that one runs down.
    const auto notch = [&](const Piece& p, std::size_t edge, double fraction) {
        ok(doc, "notch.add",
           {{"piece", p.id.to_string()},
            {"edge", p.outline[edge].id.to_string()},
            {"fraction", fraction},
            {"kind", "slit"}});
    };
    notch(a, 1, 0.75); // 150 mm up
    notch(a, 1, 0.25); // 50 mm up
    notch(a, 0, 0.5);  // not on the seam
    notch(b, 3, 0.25); // 157.5 mm up
    ok(doc, "seam.create",
       {{"a", {{{"piece", a.id.to_string()}, {"from", at(a, 1, 0.0)}, {"to", at(a, 1, 1.0)}}}},
        {"b",
         {{{"piece", b.id.to_string()},
           {"from", at(b, 3, 0.0)},
           {"to", at(b, 3, 1.0)},
           {"reversed", true}}}}});
    const std::vector<WalkedNotch> walk = walk_seam(doc.project(), doc.project().seams[0]);
    REQUIRE(walk.size() == 2);
    CHECK(walk[0].a.value_or(0.0) == doctest::Approx(50.0));
    CHECK_FALSE(walk[0].b.has_value());
    CHECK(walk[1].a.value_or(0.0) == doctest::Approx(150.0));
    CHECK(walk[1].b.value_or(0.0) == doctest::Approx(157.5));
}

TEST_CASE("FR-SEW-07, FR-SEW-11: cloth starts folded along lines pressed flat across it") {
    Document doc;
    ok(doc, "piece.create_rectangle",
       {{"name", "Front"}, {"origin", {0.0, 0.0}}, {"width", 300.0}, {"height", 200.0}});
    const std::string id = doc.project().pieces[0].id.to_string();
    const auto line = [&](Vec2 a, Vec2 b, double angle) {
        ok(doc, "internal.add",
           {{"piece", id}, {"kind", "fold"}, {"points", {{a.x, a.y}, {b.x, b.y}}}});
        ok(doc, "path.set_fold",
           {{"piece", id},
            {"path", doc.project().pieces[0].internals.back().id.to_string()},
            {"fold_angle_deg", angle}});
    };
    const auto pressed = [&] { return PressedFolds(doc.project().pieces[0], 2.0); };
    line({100.0, 0.0}, {100.0, 200.0}, 90.0);  // not flat
    line({150.0, 0.0}, {150.0, 100.0}, 180.0); // ends inside the piece
    CHECK_FALSE(pressed().any());
    // A knife pleat 40 deep: under at 200, back at 240.
    line({200.0, 0.0}, {200.0, 200.0}, 180.0);
    line({240.0, 0.0}, {240.0, 200.0}, -180.0);
    const PressedFolds f = pressed();
    REQUIRE(f.any());
    CHECK(distance(f({50.0, 70.0}).at, {50.0, 70.0}) < 1e-9);
    CHECK(distance(f({230.0, 70.0}).at, {170.0, 70.0}) < 1e-9);
    CHECK(distance(f({290.0, 70.0}).at, {210.0, 70.0}) < 1e-9);
    CHECK(distance(f.centre(), {110.0, 100.0}) < 1e-9);
    // Three layers at one place, each 2 mm behind the last, whichever way the whole leans.
    const double top = f({180.0, 70.0}).lift;
    CHECK(f({220.0, 70.0}).lift - top == doctest::Approx(-2.0));
    CHECK(f({260.0, 70.0}).lift - top == doctest::Approx(-4.0));
    // The creases join up with both layers.
    CHECK(f({200.0, 70.0}).lift - f({199.0, 70.0}).lift == doctest::Approx(-1.0).epsilon(0.05));
    // Lines that cross cannot be pressed.
    line({0.0, 100.0}, {300.0, 100.0}, 180.0);
    CHECK_FALSE(pressed().any());
}
