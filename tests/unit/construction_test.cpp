// Cut lines, measuring, mirroring, snapping, darts and symmetric pieces (FR-PAT-04, FR-PAT-05,
// FR-PAT-06, FR-PAT-07, FR-PAT-12).
#include <fuail/core/commands.hpp>
#include <fuail/core/construction.hpp>
#include <fuail/core/project_json.hpp>

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <string>
#include <vector>

using namespace fuail;
using namespace fuail::pattern;
using nlohmann::json;

namespace {

Piece polygon(const std::vector<Vec2>& points, double seam_allowance) {
    UuidSource ids(5);
    Piece p;
    p.id = ids.next();
    for (const Vec2& v : points) {
        Node n;
        n.id = ids.next();
        n.position = v;
        n.seam_allowance = seam_allowance;
        p.outline.push_back(n);
    }
    return p;
}

double area(const std::vector<Vec2>& poly) {
    double a = 0.0;
    for (std::size_t i = 0; i < poly.size(); ++i) {
        a += cross(poly[i], poly[(i + 1) % poly.size()]);
    }
    return 0.5 * a;
}

double distance(Vec2 a, Vec2 b) {
    return std::hypot(a.x - b.x, a.y - b.y);
}

bool has_point(const std::vector<Vec2>& poly, Vec2 p, double tolerance = 1e-9) {
    return std::any_of(poly.begin(), poly.end(),
                       [&](Vec2 q) { return distance(p, q) <= tolerance; });
}

void ok(Document& doc, const std::string& name, const json& args) {
    const std::optional<Message> error = doc.run(name, args.dump());
    INFO(name << " " << args.dump() << " -> " << (error ? error->key : std::string("ok")));
    REQUIRE_FALSE(error.has_value());
}

json pt(double x, double y) {
    return json::array({x, y});
}

} // namespace

TEST_CASE("FR-PAT-06: the cut line of a rectangle is the rectangle grown by its allowances") {
    Piece rect = polygon({{0, 0}, {100, 0}, {100, 200}, {0, 200}}, 10.0);
    std::vector<Vec2> cut = cut_line(rect);
    REQUIRE(cut.size() == 4);
    CHECK(has_point(cut, {-10, -10}));
    CHECK(has_point(cut, {110, -10}));
    CHECK(has_point(cut, {110, 210}));
    CHECK(has_point(cut, {-10, 210}));
    CHECK(area(cut) == doctest::Approx(120.0 * 220.0));

    // A deeper hem allowance on the bottom edge only.
    rect.outline[0].seam_allowance = 30.0;
    cut = cut_line(rect);
    CHECK(has_point(cut, {-10, -30}));
    CHECK(has_point(cut, {110, -30}));
    CHECK(area(cut) == doctest::Approx(120.0 * 240.0));

    // No allowance at all: the stitch line itself.
    cut = cut_line(polygon({{0, 0}, {100, 0}, {100, 200}, {0, 200}}, 0.0));
    CHECK(area(cut) == doctest::Approx(20000.0));
}

TEST_CASE("FR-PAT-06: inside corners are trimmed and sharp points cut square") {
    // An L shape: the allowances meet at (60, 60) inside the corner at (50, 50).
    const Piece ell = polygon({{0, 0}, {100, 0}, {100, 50}, {50, 50}, {50, 100}, {0, 100}}, 10.0);
    const std::vector<Vec2> cut = cut_line(ell);
    CHECK(has_point(cut, {60, 60}));
    CHECK(area(cut) == doctest::Approx(120.0 * 70.0 + 70.0 * 50.0));

    // A 10 degree point: the mitre would reach 115 mm past it, so it is cut square instead.
    const double a = 10.0 * std::numbers::pi / 180.0;
    const Piece spike = polygon({{0, 0}, {300, 0}, {300 * std::cos(a), 300 * std::sin(a)}}, 10.0);
    for (const Vec2& p : cut_line(spike)) {
        CHECK(std::min({distance(p, {0, 0}), distance(p, {300, 0}),
                        distance(p, {300 * std::cos(a), 300 * std::sin(a)})}) <= 40.0 + 1e-9);
    }
}

TEST_CASE("FR-PAT-06: the cut line of a circle is a larger circle") {
    Document doc(Project{}, UuidSource(9));
    ok(doc, "piece.create_circle", {{"name", "C"}, {"centre", pt(0, 0)}, {"radius", 50}});
    Piece circle = doc.project().pieces[0];
    for (Node& n : circle.outline) {
        n.seam_allowance = 10.0;
    }
    const std::vector<Vec2> cut = cut_line(circle, 0.01);
    CHECK(cut.size() > 16);
    for (const Vec2& p : cut) {
        // The cubic circle is within 0.03% of round; its offset follows it.
        CHECK(std::hypot(p.x, p.y) == doctest::Approx(60.0).epsilon(5e-4));
    }
}

TEST_CASE("FR-PAT-06: a curve tighter than its seam allowance leaves no loop in the cut line") {
    // A back neck: it starts with a bend of about 3 mm radius, cut 10 mm away.
    Piece p = polygon({{0, 0}, {200, 0}, {200, 100}, {150, 110}, {50, 110}, {0, 100}}, 10.0);
    p.outline[3].segment = SegmentKind::cubic;
    p.outline[3].handle_out = {147, 95};
    p.outline[3].handle_in = {53, 95};
    const std::vector<Vec2> cut = cut_line(p);
    for (std::size_t i = 0; i < cut.size(); ++i) {
        const Vec2 q = cut[i];
        CAPTURE(q.x);
        CAPTURE(q.y);
        double nearest = 1e9;
        for (std::size_t e = 0; e < p.outline.size(); ++e) {
            nearest = std::min(nearest, closest_point(loop_segment(p.outline, e), q).distance);
        }
        CHECK(nearest > 9.9);
        // It crosses itself nowhere.
        const Vec2 r = cut[(i + 1) % cut.size()] - q;
        for (std::size_t j = i + 2; j < cut.size(); ++j) {
            const Vec2 a = cut[j];
            const Vec2 s = cut[(j + 1) % cut.size()] - a;
            const double denominator = cross(r, s);
            if ((j + 1) % cut.size() == i || denominator == 0.0) {
                continue;
            }
            const double u = cross(a - q, s) / denominator;
            const double v = cross(a - q, r) / denominator;
            CHECK_FALSE((u > 0.0 && u < 1.0 && v > 0.0 && v < 1.0));
        }
    }
}

TEST_CASE("FR-PAT-07: distance along the outline") {
    const Piece rect = polygon({{0, 0}, {100, 0}, {100, 200}, {0, 200}}, 0.0);
    const auto d = [&](std::size_t a, double fa, std::size_t b, double fb) {
        return outline_distance(rect, {rect.outline[a].id, fa}, {rect.outline[b].id, fb});
    };
    CHECK(d(0, 0.5, 1, 0.5).value() == doctest::Approx(150.0));
    CHECK(d(1, 0.5, 0, 0.5).value() == doctest::Approx(450.0)); // the long way round
    CHECK(d(2, 0.25, 2, 0.25).value() == doctest::Approx(0.0));
    CHECK_FALSE(outline_distance(rect, {rect.id, 0.0}, {rect.outline[0].id, 0.0}).has_value());
}

TEST_CASE("FR-PAT-05: mirroring twice with the same mask gives back the piece") {
    Document doc(Project{}, UuidSource(3));
    ok(doc, "piece.create_polygon",
       {{"name", "P"}, {"points", json::array({pt(0, 0), pt(80, 10), pt(90, 120), pt(10, 100)})}});
    const std::string piece = doc.project().pieces[0].id.to_string();
    const std::string edge = doc.project().pieces[0].outline[1].id.to_string();
    ok(doc, "segment.set_kind", {{"piece", piece}, {"node", edge}, {"kind", "cubic"}});
    ok(doc, "notch.add", {{"piece", piece}, {"edge", edge}, {"fraction", 0.3}, {"kind", "v"}});
    ok(doc, "grainline.set", {{"piece", piece}, {"start", pt(40, 20)}, {"end", pt(45, 100)}});
    const Piece original = doc.project().pieces[0];
    const Uuid mask = uuid_mask(UuidSource(77).next());

    const Piece once = mirrored(original, {200, 0}, {200, 1}, mask);
    Project with_both{{original, once}, {}, {}, {}, {}};
    CHECK_FALSE(validate(with_both).has_value());
    CHECK(signed_area(once.outline) == doctest::Approx(signed_area(original.outline)));
    // The notch is still on the mirrored curve at the mirrored place.
    const auto notch_at = [](const Piece& p) {
        const Notch& n = p.notches[0];
        for (std::size_t i = 0; i < p.outline.size(); ++i) {
            if (p.outline[i].id == n.edge) {
                const Cubic c = loop_segment(p.outline, i);
                return point_at(c, parameter_at_fraction(c, n.fraction));
            }
        }
        return Vec2{};
    };
    CHECK(distance(notch_at(once), reflect(notch_at(original), {200, 0}, {200, 1})) < 1e-6);

    const Piece twice = mirrored(once, {200, 0}, {200, 1}, mask);
    CHECK(twice.id == original.id);
    REQUIRE(twice.outline.size() == original.outline.size());
    for (std::size_t i = 0; i < twice.outline.size(); ++i) {
        CHECK(twice.outline[i].id == original.outline[i].id);
        CHECK(distance(twice.outline[i].position, original.outline[i].position) < 1e-9);
    }
    CHECK(twice.notches[0].edge == original.notches[0].edge);
    CHECK(twice.notches[0].fraction == doctest::Approx(original.notches[0].fraction));
}

TEST_CASE("FR-PAT-12: snapping prefers points, then edges, guides, angles and the grid") {
    Document doc(Project{}, UuidSource(4));
    ok(doc, "piece.create_rectangle",
       {{"name", "R"}, {"origin", pt(0, 0)}, {"width", 100}, {"height", 200}});
    const Project& project = doc.project();
    SnapSettings s;
    s.radius_mm = 3.0;

    std::optional<Snap> hit = snap(project, {101, 1.5}, s);
    REQUIRE(hit.has_value());
    CHECK(hit->kind == SnapKind::point);
    CHECK(hit->position == Vec2{100, 0});
    CHECK(hit->target == project.pieces[0].outline[1].id);

    hit = snap(project, {101.5, 50}, s);
    REQUIRE(hit.has_value());
    CHECK(hit->kind == SnapKind::edge);
    CHECK(distance(hit->position, {100, 50}) < 1e-9);
    CHECK(hit->target == project.pieces[0].outline[1].id);
    CHECK(hit->fraction == doctest::Approx(0.25));

    CHECK_FALSE(snap(project, {150, 50}, s).has_value());
    s.vertical_guides = {151.0};
    hit = snap(project, {150, 50}, s);
    REQUIRE(hit.has_value());
    CHECK(hit->kind == SnapKind::guide);
    CHECK(hit->position == Vec2{151, 50});

    s.vertical_guides.clear();
    s.from = Vec2{150, 0};
    hit = snap(project, {170, 21}, s); // about 46 degrees -> 45
    REQUIRE(hit.has_value());
    CHECK(hit->kind == SnapKind::angle);
    CHECK(hit->position.y - 0.0 == doctest::Approx(hit->position.x - 150.0));

    s.from.reset();
    s.grid = true;
    hit = snap(project, {153, 47}, s);
    REQUIRE(hit.has_value());
    CHECK(hit->kind == SnapKind::grid);
    CHECK(hit->position == Vec2{150, 50});
}

TEST_CASE("FR-PAT-04: a dart is cut into an edge and closed again") {
    Document doc(Project{}, UuidSource(6));
    ok(doc, "piece.create_rectangle",
       {{"name", "Bodice"}, {"origin", pt(0, 0)}, {"width", 100}, {"height", 200}});
    const std::string piece = doc.project().pieces[0].id.to_string();
    const std::string bottom = doc.project().pieces[0].outline[0].id.to_string();
    ok(doc, "notch.add", {{"piece", piece}, {"edge", bottom}, {"fraction", 0.8}, {"kind", "slit"}});
    ok(doc, "dart.add",
       {{"piece", piece},
        {"edge", bottom},
        {"fraction", 0.5},
        {"width", 20},
        {"apex", pt(50, 80)}});
    const Piece& p = doc.project().pieces[0];
    REQUIRE(p.outline.size() == 7);
    REQUIRE(p.darts.size() == 1);
    CHECK(p.outline[1].position == Vec2{40, 0});
    CHECK(p.outline[2].position == Vec2{50, 80});
    CHECK(p.outline[3].position == Vec2{60, 0});
    CHECK(p.darts[0].leg_a == p.outline[1].id);
    CHECK(p.darts[0].apex == p.outline[2].id);
    CHECK(p.darts[0].leg_b == p.outline[3].id);
    // The notch at 80 mm now sits on the edge after the dart, at the same place.
    CHECK(p.notches[0].edge == p.outline[3].id);
    CHECK(p.notches[0].fraction == doctest::Approx(0.5)); // 20 mm along 40 mm
    CHECK(signed_area(p.outline) == doctest::Approx(20000.0 - 0.5 * 20.0 * 80.0));

    // A dart wider than the edge, or over a notch, is refused.
    CHECK(doc.run("dart.add", json{{"piece", piece},
                                   {"edge", p.outline[0].id.to_string()},
                                   {"fraction", 0.5},
                                   {"width", 60},
                                   {"apex", pt(20, 50)}}
                                  .dump())
              ->key == "command.error.bad_value");

    ok(doc, "dart.delete", {{"piece", piece}, {"dart", p.darts[0].id.to_string()}});
    const Piece& closed = doc.project().pieces[0];
    CHECK(closed.outline.size() == 5); // leg_a stays as a node on the straight edge
    CHECK(closed.darts.empty());
    CHECK(signed_area(closed.outline) == doctest::Approx(20000.0));
}

TEST_CASE("FR-PAT-05: linked symmetric pieces follow each other's edits") {
    Document doc(Project{}, UuidSource(8));
    ok(doc, "piece.create_polygon",
       {{"name", "Left front"},
        {"points", json::array({pt(10, 0), pt(90, 0), pt(80, 150), pt(20, 140)})}});
    const std::string left = doc.project().pieces[0].id.to_string();
    ok(doc, "piece.mirror",
       {{"piece", left}, {"axis_start", pt(0, 0)}, {"axis_end", pt(0, 1)}, {"linked", true}});
    REQUIRE(doc.project().pieces.size() == 2);
    const std::string right = doc.project().pieces[1].id.to_string();
    ok(doc, "piece.set_name", {{"piece", right}, {"name", "Right front"}});

    // Moving a node on the left moves its mirror on the right.
    const Uuid corner = doc.project().pieces[0].outline[2].id;
    ok(doc, "node.move",
       {{"piece", left}, {"node", corner.to_string()}, {"position", pt(85, 160)}});
    const auto right_node = [&](const Uuid& id) {
        const Piece& r = doc.project().pieces[1];
        const Uuid mask = xor_uuid(doc.project().pieces[0].id, r.id);
        for (const Node& n : r.outline) {
            if (n.id == xor_uuid(id, mask)) {
                return n.position;
            }
        }
        return Vec2{std::nan(""), 0};
    };
    CHECK(distance(right_node(corner), {-85, 160}) < 1e-9);
    CHECK(doc.project().pieces[1].name == "Right front");

    // And the other way: a notch added on the right appears on the left.
    const Piece& r = doc.project().pieces[1];
    ok(doc, "notch.add",
       {{"piece", right},
        {"edge", r.outline[0].id.to_string()},
        {"fraction", 0.5},
        {"kind", "slit"}});
    CHECK(doc.project().pieces[0].notches.size() == 1);
    CHECK_FALSE(validate(doc.project()).has_value());

    // The pair survives a save and reload.
    Message error;
    const std::optional<Project> reread = from_json(to_json(doc.project()), error);
    REQUIRE(reread.has_value());
    CHECK(*reread == doc.project());

    // Deleting one piece unlinks the other; undo brings the pair back.
    ok(doc, "piece.delete", {{"piece", left}});
    CHECK_FALSE(doc.project().pieces[0].symmetry.has_value());
    REQUIRE(doc.undo());
    CHECK(doc.project().pieces[1].symmetry.has_value());
    ok(doc, "piece.unlink", {{"piece", right}});
    CHECK_FALSE(doc.project().pieces[0].symmetry.has_value());
}

TEST_CASE("FR-PAT-05: a piece cut on the fold unfolds into the whole piece") {
    Document doc(Project{}, UuidSource(10));
    ok(doc, "piece.create_rectangle",
       {{"name", "Back"}, {"origin", pt(0, 0)}, {"width", 100}, {"height", 200}});
    const Piece& half = doc.project().pieces[0];
    const std::string piece = half.id.to_string();
    const std::string fold = half.outline[3].id.to_string(); // (0,200) -> (0,0)
    const std::string top = half.outline[2].id.to_string();  // (100,200) -> (0,200)
    ok(doc, "segment.set_kind", {{"piece", piece}, {"node", top}, {"kind", "cubic"}});
    ok(doc, "segment.set_handles",
       {{"piece", piece}, {"node", top}, {"handle_out", pt(70, 230)}, {"handle_in", pt(30, 180)}});
    ok(doc, "notch.add", {{"piece", piece}, {"edge", top}, {"fraction", 0.25}, {"kind", "slit"}});
    ok(doc, "notch.add", {{"piece", piece}, {"edge", fold}, {"fraction", 0.5}, {"kind", "slit"}});
    ok(doc, "fold.set", {{"piece", piece}, {"edge", fold}});
    const double half_area = signed_area(doc.project().pieces[0].outline);
    const double half_length = loop_length(doc.project().pieces[0].outline) - 200.0;

    ok(doc, "piece.unfold", {{"piece", piece}});
    const Piece& whole = doc.project().pieces[0];
    CHECK_FALSE(whole.fold_edge.has_value());
    CHECK(whole.outline.size() == 6);
    CHECK(signed_area(whole.outline) == doctest::Approx(2.0 * half_area));
    CHECK(loop_length(whole.outline) == doctest::Approx(2.0 * half_length));
    REQUIRE(whole.notches.size() == 2); // the top notch and its mirror
    CHECK(whole.points.size() == 1);    // the fold notch, kept as a marked point at (0, 100)
    CHECK(distance(whole.points[0].position, {0, 100}) < 1e-9);
    REQUIRE(whole.internals.size() == 1); // the old fold line, as a mark
    CHECK_FALSE(validate(doc.project()).has_value());
    REQUIRE(doc.undo());
    CHECK(doc.project().pieces[0].fold_edge.has_value());
}
