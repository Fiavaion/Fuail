// Pattern model, geometry and project.json (ADR 0002, FR-PAT-01, FR-PAT-03, FR-PAT-07,
// FR-PAT-08, FR-APP-01, NFR-ENG-03).
#include "../fuzz/mutator.hpp"

#include <fuail/core/geometry.hpp>
#include <fuail/core/project_json.hpp>

#include <doctest/doctest.h>

#include <cctype>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <string>
#include <vector>

using fuail::Message;
using fuail::Uuid;
using fuail::UuidSource;
using namespace fuail::pattern;

namespace {

Node line_node(UuidSource& ids, double x, double y, double seam_allowance = 0.0) {
    Node n;
    n.id = ids.next();
    n.position = {x, y};
    n.seam_allowance = seam_allowance;
    return n;
}

// A circle of radius r from four cubics (the usual 0.5523 handle length), anticlockwise.
std::vector<Node> circle(UuidSource& ids, double r) {
    const double k = 0.5522847498307936 * r;
    const std::vector<Vec2> at{{r, 0}, {0, r}, {-r, 0}, {0, -r}};
    const std::vector<Vec2> tangent{{0, 1}, {-1, 0}, {0, -1}, {1, 0}};
    std::vector<Node> nodes;
    for (std::size_t i = 0; i < 4; ++i) {
        Node n;
        n.id = ids.next();
        n.position = at[i];
        n.segment = SegmentKind::cubic;
        n.handle_out = at[i] + k * tangent[i];
        n.handle_in = at[(i + 1) % 4] - k * tangent[(i + 1) % 4];
        nodes.push_back(n);
    }
    return nodes;
}

// A bodice-like piece with a dart, a notch, a grainline, a hole, an internal line and a point.
Project sample_project(std::uint64_t seed = 7) {
    UuidSource ids(seed);
    Piece p;
    p.id = ids.next();
    p.name = "Bodice front";
    p.quantity = 2;
    p.outline = {line_node(ids, 0, 0, 10),    line_node(ids, 100, 0, 10),
                 line_node(ids, 110, 80, 10), line_node(ids, 120, 0, 10),
                 line_node(ids, 220, 0, 15),  line_node(ids, 220, 300, 10),
                 line_node(ids, 0, 300, 0)};
    p.outline[5].segment = SegmentKind::cubic; // a curved neckline
    p.outline[5].handle_out = {150, 340};
    p.outline[5].handle_in = {60, 320};
    p.darts.push_back({ids.next(), p.outline[1].id, p.outline[2].id, p.outline[3].id});
    p.notches.push_back({ids.next(), p.outline[4].id, 0.5, NotchKind::v});
    p.grainline = Grainline{{110, 120}, {110, 260}};
    p.fold_edge = p.outline[6].id; // centre front, straight
    Hole hole{ids.next(), circle(ids, 5)};
    for (Node& n : hole.nodes) {
        n.position = n.position + Vec2{60, 200};
        n.handle_out = n.handle_out + Vec2{60, 200};
        n.handle_in = n.handle_in + Vec2{60, 200};
    }
    reverse_loop(hole.nodes); // holes run clockwise
    p.holes.push_back(hole);
    p.internals.push_back(
        {ids.next(), PathKind::fold, false, {line_node(ids, 30, 20), line_node(ids, 30, 280)}});
    p.points.push_back({ids.next(), {160, 150}, PointKind::drill});
    Project project;
    project.pieces.push_back(p);
    project.backgrounds.push_back(
        {ids.next(), "backgrounds/photo.png", {-10, -20}, 0.25, 1.5, 0.6, true, true});
    return project;
}

} // namespace

TEST_CASE("ADR 0002: UUIDs round-trip as text and carry the version 4 bits") {
    UuidSource ids(1);
    const Uuid id = ids.next();
    const std::string text = id.to_string();
    CHECK(text.size() == 36);
    CHECK(text[14] == '4');
    CHECK(Uuid::parse(text) == id);
    std::string upper = text;
    for (char& c : upper) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    CHECK(Uuid::parse(upper) == id);
    CHECK_FALSE(Uuid::parse(text.substr(1)).has_value());
    CHECK_FALSE(Uuid::parse("0000000g-0000-4000-8000-000000000000").has_value());
    CHECK_FALSE(Uuid::parse("00000000000000004000800000000000000-").has_value());
    UuidSource same(1);
    CHECK(same.next() == id);
    CHECK(ids.next() != id);
}

TEST_CASE("FR-PAT-07: segment lengths, areas and arc-length fractions") {
    UuidSource ids(2);
    const Node a = line_node(ids, 0, 0);
    const Node b = line_node(ids, 30, 40);
    CHECK(length(segment_curve(a, b)) == doctest::Approx(50.0).epsilon(1e-12));

    const std::vector<Node> round = circle(ids, 100);
    // The four-cubic circle is within 0.03% of a true circle.
    CHECK(loop_length(round) == doctest::Approx(2 * std::numbers::pi * 100).epsilon(3e-4));
    CHECK(signed_area(round) == doctest::Approx(std::numbers::pi * 100 * 100).epsilon(3e-4));

    // Exact arc length of one cubic against a fine polyline.
    const Cubic c = loop_segment(round, 0);
    double polyline = 0;
    for (int i = 0; i < 200000; ++i) {
        const Vec2 d = point_at(c, (i + 1) / 200000.0) - point_at(c, i / 200000.0);
        polyline += std::hypot(d.x, d.y);
    }
    CHECK(length(c) == doctest::Approx(polyline).epsilon(1e-9));
    for (const double f : {0.1, 0.25, 0.5, 0.9}) {
        CHECK(length_to(c, parameter_at_fraction(c, f)) ==
              doctest::Approx(f * length(c)).epsilon(1e-9));
    }

    const Project project = sample_project();
    const Piece& piece = project.pieces[0];
    CHECK(signed_area(piece.outline) > 0);
    CHECK(signed_area(piece.holes[0].nodes) < 0);
}

TEST_CASE("FR-PAT-01: reversing a loop keeps its shape and its seam allowances in place") {
    Project project = sample_project();
    std::vector<Node> outline = project.pieces[0].outline;
    const double area = signed_area(outline);
    const double total = loop_length(outline);
    std::vector<Node> reversed = outline;
    reverse_loop(reversed);
    CHECK(signed_area(reversed) == doctest::Approx(-area).epsilon(1e-12));
    CHECK(loop_length(reversed) == doctest::Approx(total).epsilon(1e-12));
    CHECK(reversed[0].id == outline[0].id);
    // The stretch from outline[4] to outline[5] (15 mm allowance) now starts at outline[5].
    CHECK(reversed[2].id == outline[5].id);
    CHECK(reversed[2].seam_allowance == 15.0);
    reverse_loop(reversed);
    CHECK(reversed == outline);
}

TEST_CASE("FR-PAT-01: flattening stays within its tolerance") {
    UuidSource ids(3);
    const std::vector<Node> round = circle(ids, 100);
    const std::vector<Vec2> points = flatten_loop(round, 0.05);
    CHECK(points.size() > 8);
    for (std::size_t i = 0; i < points.size(); ++i) {
        const Vec2 mid = 0.5 * (points[i] + points[(i + 1) % points.size()]);
        // The chord midpoint is within tolerance of the circle (and so of the curve, which is
        // within 0.03% of it).
        CHECK(std::abs(std::hypot(mid.x, mid.y) - 100.0) < 0.05 + 0.03);
    }
}

TEST_CASE("NFR-ENG-03: project.json round-trips to the same bytes") {
    const Project project = sample_project();
    REQUIRE_FALSE(validate(project).has_value());
    const std::string text = to_json(project);
    Message error;
    const std::optional<Project> read = from_json(text, error);
    REQUIRE_MESSAGE(read.has_value(), error.key);
    CHECK(*read == project);
    CHECK(to_json(*read) == text);
    CHECK(text.find("\"schema\": 1") != std::string::npos);
    CHECK(text.back() == '\n');
}

TEST_CASE("D13: names must be valid UTF-8, which project.json requires") {
    CHECK(is_utf8(""));
    CHECK(is_utf8("C\xC3\xBAl, \xE2\x80\x9C"
                  "Front\xE2\x80\x9D \xF0\x9F\xA7\xB5"));
    CHECK_FALSE(is_utf8("C\xFAl"));           // Windows-1252, not UTF-8
    CHECK_FALSE(is_utf8("\xC0\xAF"));         // overlong "/"
    CHECK_FALSE(is_utf8("\xED\xA0\x80"));     // a UTF-16 surrogate
    CHECK_FALSE(is_utf8("\xF4\x90\x80\x80")); // past U+10FFFF
    CHECK_FALSE(is_utf8("\xE2\x80"));         // cut short
    CHECK_FALSE(is_utf8("\x80"));             // a stray continuation byte
    Project project = sample_project();
    project.pieces[0].name = "C\xFAl";
    const std::optional<Message> problem = validate(project);
    REQUIRE(problem.has_value());
    CHECK(problem->key == "project.error.bad_value");
}
TEST_CASE("FR-APP-01: the project reader rejects bad files with a string-table key") {
    const std::string good = to_json(sample_project());
    const auto rejects = [](const std::string& text, const std::string& key) {
        Message error;
        const bool read = from_json(text, error).has_value();
        CHECK_FALSE(read);
        CHECK(error.key == key);
    };
    const auto replaced = [&good](const std::string& from, const std::string& to) {
        std::string text = good;
        const std::size_t at = text.find(from);
        REQUIRE(at != std::string::npos);
        text.replace(at, from.size(), to);
        return text;
    };
    rejects("", "project.error.not_json");
    rejects("{", "project.error.not_json");
    rejects("[]", "project.error.wrong_type");
    rejects(replaced("\"schema\": 1", "\"schema\": 2"), "project.error.schema");
    rejects(replaced("\"units\": \"mm\"", "\"units\": \"in\""), "project.error.bad_value");
    rejects(replaced("\"quantity\": 2", "\"quantity\": 2, \"colour\": 3"),
            "project.error.unknown_field");
    rejects(replaced("\"quantity\": 2", "\"quantity\": 0"), "project.error.bad_value");
    rejects(replaced("\"quantity\": 2", "\"quantity\": \"2\""), "project.error.wrong_type");
    rejects(replaced("\"kind\": \"v\"", "\"kind\": \"w\""), "project.error.bad_value");

    const Project sample = sample_project();
    const Piece& piece = sample.pieces[0];
    // A notch on an edge that does not exist.
    rejects(replaced("\"edge\": \"" + piece.outline[4].id.to_string(),
                     "\"edge\": \"" + Uuid{}.to_string()),
            "project.error.bad_reference");
    // The same UUID twice.
    Project duplicate = sample_project();
    duplicate.pieces[0].points[0].id = duplicate.pieces[0].outline[0].id;
    rejects(to_json(duplicate), "project.error.duplicate_id");

    Project clockwise = sample_project();
    reverse_loop(clockwise.pieces[0].outline);
    rejects(to_json(clockwise), "project.error.winding");

    Project handles = sample_project();
    handles.pieces[0].outline[0].handle_out = {1, 1}; // a line segment with a handle
    CHECK(validate(handles).has_value());

    Project dart = sample_project();
    std::swap(dart.pieces[0].darts[0].leg_a, dart.pieces[0].darts[0].leg_b);
    CHECK(validate(dart).has_value());

    Project fold = sample_project();
    fold.pieces[0].fold_edge = fold.pieces[0].outline[5].id; // a curved edge cannot be a fold
    CHECK(validate(fold).has_value());

    // Coordinates beyond 10 km would make areas overflow to NaN; refused at once.
    Project huge = sample_project();
    huge.pieces[0].outline[0].position = {1e308, -1e308};
    huge.pieces[0].outline[2].position = {-1e308, 1e308};
    rejects(to_json(huge), "project.error.bad_value");
    Project far = sample_project();
    far.pieces[0].points[0].position = {0, 1.5e7};
    rejects(to_json(far), "project.error.bad_value");

    // An open internal line has no segment after its last node.
    Project open_end = sample_project();
    REQUIRE_FALSE(open_end.pieces[0].internals.empty());
    Node& last = open_end.pieces[0].internals[0].nodes.back();
    REQUIRE_FALSE(open_end.pieces[0].internals[0].closed);
    last.segment = SegmentKind::cubic;
    last.handle_out = last.position;
    last.handle_in = last.position;
    CHECK(validate(open_end).has_value());

    // A dart needs three distinct nodes, so not on a two-node outline.
    Project lens = sample_project();
    Piece& p = lens.pieces[0];
    p.outline.resize(2);
    p.outline[0].segment = SegmentKind::cubic;
    p.outline[0].handle_out = p.outline[0].position + Vec2{0, -50};
    p.outline[0].handle_in = p.outline[1].position + Vec2{0, -50};
    p.notches.clear();
    p.fold_edge.reset();
    p.darts = {{p.darts[0].id, p.outline[0].id, p.outline[1].id, p.outline[0].id}};
    CHECK(validate(lens).has_value());
    p.darts.clear();
    const std::optional<Message> lens_problem = validate(lens);
    INFO((lens_problem ? lens_problem->key : std::string("valid")));
    CHECK_FALSE(lens_problem.has_value()); // the lens itself is fine
}

TEST_CASE("NFR-QUAL-05: 10,000 mutated project files never crash the reader") {
    // M1 criterion A5 for the project reader. Whatever it accepts must be valid and round-trip.
    std::vector<std::string> seeds{to_json(sample_project(7)), to_json(sample_project(8)),
                                   to_json(Project{})};
    fuail::fuzz::Mutator mutator(20261207);
    int accepted = 0;
    for (int i = 0; i < 10000; ++i) {
        const std::string text = mutator.next(seeds);
        Message error;
        const std::optional<Project> read = from_json(text, error);
        if (read) {
            ++accepted;
            CHECK_FALSE(validate(*read).has_value());
            Message again;
            CHECK(from_json(to_json(*read), again) == read);
        } else {
            CHECK_FALSE(error.key.empty());
        }
    }
    MESSAGE("accepted " << accepted << " of 10000 mutated files");
}
