// SVG import and export (FR-IMP-01, FR-EXP-05, NFR-QUAL-05, M1 criteria A1 and A5).
#include "../fuzz/mutator.hpp"
#include "corpus_check.hpp"

#include <fuail/core/geometry.hpp>
#include <fuail/core/svg.hpp>

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <numbers>
#include <optional>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <sstream>
#include <string>
#include <vector>

using fuail::Message;
using fuail::UuidSource;
using fuail::io::export_svg;
using fuail::io::import_svg;
using fuail::io::SvgImport;
using namespace fuail::pattern;

namespace {

constexpr double pi = std::numbers::pi;

std::string svg_mm(const std::string& body, double w = 420, double h = 297) {
    return "<svg xmlns=\"http://www.w3.org/2000/svg\" "
           "xmlns:inkscape=\"http://www.inkscape.org/namespaces/inkscape\" width=\"" +
           std::to_string(w) + "mm\" height=\"" + std::to_string(h) + "mm\" viewBox=\"0 0 " +
           std::to_string(w) + " " + std::to_string(h) + "\">" + body + "</svg>";
}

SvgImport must_import(const std::string& text) {
    UuidSource ids(1);
    Message error;
    std::optional<SvgImport> result = import_svg(text, ids, error);
    REQUIRE_MESSAGE(result.has_value(), error.key);
    for (const Piece& p : result->pieces) {
        REQUIRE_FALSE(validate(Project{{p}, {}, {}, {}, {}}).has_value());
    }
    return *result;
}

std::string import_error(const std::string& text) {
    UuidSource ids(1);
    Message error;
    const std::optional<SvgImport> result = import_svg(text, ids, error);
    CHECK_FALSE(result.has_value());
    return error.key;
}

struct Box {
    double min_x, min_y, max_x, max_y;
    [[nodiscard]] double width() const { return max_x - min_x; }
    [[nodiscard]] double height() const { return max_y - min_y; }
};

Box bounds(const std::vector<Node>& loop) {
    Box b{std::numeric_limits<double>::max(), std::numeric_limits<double>::max(),
          std::numeric_limits<double>::lowest(), std::numeric_limits<double>::lowest()};
    for (const Vec2 p : flatten_loop(loop, 1e-5)) {
        b.min_x = std::min(b.min_x, p.x);
        b.min_y = std::min(b.min_y, p.y);
        b.max_x = std::max(b.max_x, p.x);
        b.max_y = std::max(b.max_y, p.y);
    }
    return b;
}

bool has_node(const std::vector<Node>& loop, Vec2 p, double tol = 1e-9) {
    return std::any_of(loop.begin(), loop.end(), [&](const Node& n) {
        return std::abs(n.position.x - p.x) <= tol && std::abs(n.position.y - p.y) <= tol;
    });
}

bool near(Vec2 a, Vec2 b, double tol) {
    return std::hypot(a.x - b.x, a.y - b.y) <= tol;
}

// A segment of the loop equal to `c` in either direction.
bool has_segment(const std::vector<Node>& loop, const Cubic& c, double tol = 1e-9) {
    for (std::size_t i = 0; i < loop.size(); ++i) {
        const Cubic s = loop_segment(loop, i);
        if ((near(s.p0, c.p0, tol) && near(s.p1, c.p1, tol) && near(s.p2, c.p2, tol) &&
             near(s.p3, c.p3, tol)) ||
            (near(s.p0, c.p3, tol) && near(s.p1, c.p2, tol) && near(s.p2, c.p1, tol) &&
             near(s.p3, c.p0, tol))) {
            return true;
        }
    }
    return false;
}

// Largest distance from sampled points of the loop to a circle.
double circle_deviation(const std::vector<Node>& loop, Vec2 centre, double r) {
    double worst = 0.0;
    for (std::size_t i = 0; i < loop.size(); ++i) {
        const Cubic c = loop_segment(loop, i);
        for (int k = 0; k <= 64; ++k) {
            const Vec2 p = point_at(c, k / 64.0);
            worst = std::max(worst, std::abs(std::hypot(p.x - centre.x, p.y - centre.y) - r));
        }
    }
    return worst;
}

std::string read_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream s;
    s << in.rdbuf();
    return s.str();
}

} // namespace

TEST_CASE("FR-IMP-01: a 100 x 200 mm rectangle in a mm document") {
    const SvgImport r =
        must_import(svg_mm("<rect x=\"10\" y=\"20\" width=\"100\" height=\"200\"/>"));
    CHECK(r.scale_from_file);
    CHECK(r.mm_per_user_unit == 1.0);
    CHECK(r.warnings.empty());
    REQUIRE(r.pieces.size() == 1);
    const Piece& p = r.pieces[0];
    CHECK(p.name == "Piece 1");
    CHECK(p.outline.size() == 4);
    CHECK(signed_area(p.outline) == doctest::Approx(20000.0)); // anticlockwise
    CHECK(loop_length(p.outline) == doctest::Approx(600.0));
    const Box b = bounds(p.outline);
    CHECK(b.min_x == doctest::Approx(10.0));
    CHECK(b.max_x == doctest::Approx(110.0));
    CHECK(b.max_y == doctest::Approx(-20.0)); // SVG y down becomes model y up
    CHECK(b.min_y == doctest::Approx(-220.0));
}

TEST_CASE("FR-IMP-01: the same rectangle in px with a viewBox and nested transforms") {
    // 400 px wide = 400 * 25.4 / 96 mm; one user unit is a px. 100 mm = 377.95275590551181 px,
    // drawn at half size inside scale(2), then rotated and moved.
    const std::string text =
        "<svg xmlns=\"http://www.w3.org/2000/svg\" "
        "xmlns:inkscape=\"http://www.inkscape.org/namespaces/inkscape\" width=\"400px\" "
        "height=\"600px\" viewBox=\"0 0 400 600\">"
        "<g inkscape:label=\"Front\" transform=\"translate(50 60) rotate(30)\">"
        "<g transform=\"matrix(2 0 0 2 0 0)\">"
        "<rect width=\"188.97637795275591\" height=\"377.95275590551181\"/>"
        "</g></g></svg>";
    const SvgImport r = must_import(text);
    CHECK_FALSE(r.scale_from_file);
    CHECK(r.mm_per_user_unit == doctest::Approx(25.4 / 96.0));
    REQUIRE(r.pieces.size() == 1);
    const Piece& p = r.pieces[0];
    CHECK(p.name == "Front");
    CHECK(signed_area(p.outline) == doctest::Approx(20000.0));
    CHECK(loop_length(p.outline) == doctest::Approx(600.0));
    // The first corner sits at the translation; the first edge runs at -30 degrees (y flipped).
    const double s = 25.4 / 96.0;
    CHECK(has_node(p.outline, {50 * s, -60 * s}, 1e-9));
    CHECK(has_node(p.outline, {50 * s + 100 * std::cos(pi / 6), -60 * s - 100 * std::sin(pi / 6)},
                   1e-9));
}

TEST_CASE("FR-IMP-01: a circle's area and perimeter, and arcs within 0.01 mm") {
    const SvgImport r = must_import(svg_mm("<circle cx=\"60\" cy=\"70\" r=\"40\"/>"
                                           "<circle cx=\"5000\" cy=\"5000\" r=\"2000\"/>"
                                           "<ellipse cx=\"0\" cy=\"0\" rx=\"30\" ry=\"10\"/>"));
    REQUIRE(r.pieces.size() == 3);
    const Piece& small = r.pieces[0];
    CHECK(std::abs(signed_area(small.outline) - pi * 1600.0) < 2 * pi * 40 * 0.01);
    CHECK(std::abs(loop_length(small.outline) - 2 * pi * 40) < 2 * pi * 0.01);
    CHECK(circle_deviation(small.outline, {60, -70}, 40) < 0.01);
    const Piece& large = r.pieces[1];
    CHECK(circle_deviation(large.outline, {5000, -5000}, 2000) < 0.01);
    CHECK(std::abs(loop_length(large.outline) - 2 * pi * 2000) < 2 * pi * 0.01);
    const Box b = bounds(r.pieces[2].outline);
    CHECK(b.width() == doctest::Approx(60.0).epsilon(1e-9)); // the extremes are nodes
    CHECK(b.height() == doctest::Approx(20.0).epsilon(1e-9));
    CHECK(std::abs(signed_area(r.pieces[2].outline) - pi * 300) < 2 * pi * 30 * 0.01);
}

TEST_CASE("FR-IMP-01: a path using every command, absolute and relative") {
    // Endpoints in SVG coordinates (y down): (0,0) h (100,0) v (100,50) H (150,50) V (150,0)
    // L (200,0) l (200,100) C (160,140) S (100,140) Q (60,140) T (20,140) A (0,120) a (0,100) z.
    const std::string d = "M 0 0 h 100 v 50 H 150 V 0 L 200 0 l 0 100 "
                          "C 200 120 180 140 160 140 S 120 120 100 140 Q 80 160 60 140 T 20 140 "
                          "A 20 20 0 0 1 0 120 a 10 10 0 1 0 0 -20 z";
    const SvgImport r = must_import(svg_mm("<path d=\"" + d + "\"/>"));
    REQUIRE(r.pieces.size() == 1);
    const std::vector<Node>& o = r.pieces[0].outline;
    CHECK(signed_area(o) > 0.0);
    for (const Vec2 p : std::vector<Vec2>{{0, 0},
                                          {100, 0},
                                          {100, -50},
                                          {150, -50},
                                          {150, 0},
                                          {200, 0},
                                          {200, -100},
                                          {160, -140},
                                          {100, -140},
                                          {60, -140},
                                          {20, -140},
                                          {0, -120},
                                          {0, -100}}) {
        CHECK_MESSAGE(has_node(o, p, 1e-9), p.x, ", ", p.y);
    }
    CHECK(has_segment(o, {{200, -100}, {200, -120}, {180, -140}, {160, -140}}));
    // S reflects the previous second control point (180,140) about (160,140).
    CHECK(has_segment(o, {{160, -140}, {140, -140}, {120, -120}, {100, -140}}));
    // Q (80,160) as a cubic: controls two thirds of the way to it.
    const Vec2 q0{100, -140};
    const Vec2 q{80, -160};
    const Vec2 q3{60, -140};
    CHECK(has_segment(o, {q0, q0 + (2.0 / 3.0) * (q - q0), q3 + (2.0 / 3.0) * (q - q3), q3}));
    // T reflects (80,160) about (60,140) to (40,120).
    const Vec2 t{40, -120};
    const Vec2 t3{20, -140};
    CHECK(has_segment(o, {q3, q3 + (2.0 / 3.0) * (t - q3), t3 + (2.0 / 3.0) * (t - t3), t3}));
    // The arcs: the first is centred on (20,120), the half circle on (0,110), bulging right.
    int first_arc = 0;
    int half_circle = 0;
    for (std::size_t i = 0; i < o.size(); ++i) {
        const Vec2 mid = point_at(loop_segment(o, i), 0.5);
        if (mid.x > 0 && mid.x < 20 && mid.y > -140 && mid.y < -120) {
            ++first_arc;
            CHECK(std::abs(std::hypot(mid.x - 20, mid.y + 120) - 20) < 0.01);
        } else if (mid.x > 0 && mid.x < 10.01 && mid.y > -120 && mid.y < -100) {
            ++half_circle;
            CHECK(std::abs(std::hypot(mid.x, mid.y + 110) - 10) < 0.01);
        }
    }
    CHECK(first_arc >= 1);
    CHECK(half_circle >= 2);
}

TEST_CASE("FR-IMP-01: implicit repeats and compact numbers in path data") {
    const SvgImport r = must_import(svg_mm(
        "<path d=\"M0,0 10,0 10,10 0,10z\"/>"   // pairs after M are lines
        "<path d=\"m20 0 1e1 0 0 10-10 0z\"/>"  // relative, exponent, sign as separator
        "<path d=\"M40,0H50V.5.5 10L40 10Z\"/>" // ".5.5" is 0.5 then 0.5
        "<path d=\"M60 0l10 0 0 10 -10 0Zm20 0h10v10h-10z\"/>" // two subpaths, two pieces
        "<path d=\"M100 0h10v10h-10z l5 5 1 0\"/>")); // drawing on after z starts at the start
    REQUIRE(r.pieces.size() == 6);
    for (const Piece& p : r.pieces) {
        CHECK(signed_area(p.outline) == doctest::Approx(100.0));
    }
    CHECK(has_node(r.pieces[2].outline, {50, -0.5}));
    CHECK(has_node(r.pieces[4].outline, {80, 0})); // m after z is relative to the start
    REQUIRE(r.pieces[5].internals.size() == 1);    // the open tail lies inside the square
    CHECK(r.pieces[5].internals[0].nodes[0].position == Vec2{100, 0});
    CHECK(r.pieces[5].internals[0].nodes[2].position == Vec2{106, -5});
}

TEST_CASE("FR-IMP-01: holes, internal lines, and shapes outside every piece") {
    const SvgImport r = must_import(svg_mm(
        "<g inkscape:label=\"Bodice\">"
        "<path d=\"M 0 0 H 200 V 300 H 0 Z M 50 50 H 80 V 80 H 50 Z\"/>" // outline and a hole
        "<circle id=\"pocket\" cx=\"150\" cy=\"200\" r=\"10\"/>"         // a region
        "<line x1=\"100\" y1=\"20\" x2=\"100\" y2=\"280\"/>"             // a mark line
        "<polyline points=\"0,150 30,160 60,150\"/>"                     // touches the outline
        "</g>"
        "<rect id=\"sleeve\" x=\"300\" y=\"0\" width=\"100\" height=\"150\"/>"
        "<line id=\"stray\" x1=\"250\" y1=\"0\" x2=\"250\" y2=\"100\"/>"));
    REQUIRE(r.pieces.size() == 2);
    const Piece& bodice = r.pieces[0];
    CHECK(bodice.name == "Bodice");
    // A subpath of the outline's own path is a hole; a separate closed shape is a region.
    REQUIRE(bodice.holes.size() == 1);
    CHECK(signed_area(bodice.holes[0].nodes) == doctest::Approx(-900.0)); // clockwise
    REQUIRE(bodice.internals.size() == 3);
    CHECK(bodice.internals[0].kind == PathKind::region);
    CHECK(bodice.internals[0].closed);
    CHECK(std::abs(signed_area(bodice.internals[0].nodes)) ==
          doctest::Approx(pi * 100).epsilon(1e-3));
    CHECK(bodice.internals[1].kind == PathKind::mark);
    CHECK_FALSE(bodice.internals[1].closed);
    CHECK(r.pieces[1].name == "sleeve");
    CHECK(r.pieces[1].holes.empty());
    REQUIRE(r.warnings.size() == 2);
    CHECK(r.warnings[0].key == "svg.warning.region");
    CHECK(r.warnings[0].args[0].second == "pocket");
    CHECK(r.warnings[1].key == "svg.warning.outside_piece");
    CHECK(r.warnings[1].args[0].second == "stray");
}

TEST_CASE("FR-IMP-01: units, viewBox and root size") {
    const auto check_scale = [](const std::string& root, double expected, bool from_file) {
        CAPTURE(root);
        const SvgImport r = must_import(root + "<rect width=\"1\" height=\"1\"/></svg>");
        CHECK(r.mm_per_user_unit == doctest::Approx(expected).epsilon(1e-12));
        CHECK(r.scale_from_file == from_file);
    };
    const std::string ns = "<svg xmlns=\"http://www.w3.org/2000/svg\" ";
    check_scale(ns + "width=\"10in\" height=\"10in\" viewBox=\"0 0 10 10\">", 25.4, true);
    check_scale(ns + "width=\"612pt\" height=\"792pt\" viewBox=\"0 0 612 792\">", 25.4 / 72, true);
    check_scale(ns + "width=\"21cm\" height=\"29.7cm\" viewBox=\"0 0 210 297\">", 1.0, true);
    check_scale(ns + "width=\"6pc\" viewBox=\"0 0 1 1\">", 25.4, true);
    check_scale(ns + "width=\"100mm\" viewBox=\"0 0 50 80\">", 2.0, true);
    check_scale(ns + "height=\"100mm\" viewBox=\"0,0,50,50\">", 2.0, true);
    // Without a viewBox, user units are CSS px whatever the page size says.
    check_scale(ns + "width=\"210mm\" height=\"297mm\">", 25.4 / 96, true);
    check_scale(ns + ">", 25.4 / 96, false);
    check_scale(ns + "width=\"100%\" height=\"100%\" viewBox=\"0 0 100 100\">", 25.4 / 96, false);
    check_scale(ns + "width=\"200\" height=\"200px\" viewBox=\"0 0 100 100\">", 2 * 25.4 / 96,
                false);
    // A non-uniform viewBox fits ("meet"): the smaller scale wins.
    check_scale(ns + "width=\"100mm\" height=\"300mm\" viewBox=\"0 0 100 100\">", 1.0, true);
    // A prefixed root.
    const SvgImport prefixed = must_import(
        "<svg:svg xmlns:svg=\"http://www.w3.org/2000/svg\" width=\"1mm\" viewBox=\"0 0 1 1\">"
        "<svg:rect width=\"1\" height=\"1\"/></svg:svg>");
    CHECK(prefixed.pieces.size() == 1);

    // Lengths with units inside the drawing go through CSS px.
    const SvgImport mm = must_import(svg_mm("<rect width=\"10mm\" height=\"1in\"/>", 100, 100));
    CHECK(signed_area(mm.pieces[0].outline) == doctest::Approx(10 * 96 / 25.4 * 96).epsilon(1e-9));

    CHECK(import_error(ns + "><rect") == "svg.error.not_xml");
    CHECK(import_error("<html/>") == "svg.error.not_svg");
    CHECK(import_error(svg_mm("")) == "svg.error.no_pieces");
    CHECK(import_error(ns + "viewBox=\"0 0 -1 10\"><rect width=\"1\" height=\"1\"/></svg>") ==
          "svg.error.bad_size");
    CHECK(import_error(ns + "viewBox=\"0 0 10\"><rect width=\"1\" height=\"1\"/></svg>") ==
          "svg.error.bad_size");
    CHECK(import_error(ns + "width=\"0mm\"><rect width=\"1\" height=\"1\"/></svg>") ==
          "svg.error.bad_size");
}

TEST_CASE("FR-IMP-01: transforms, hidden and ignored elements") {
    const SvgImport r = must_import(
        svg_mm("<rect width=\"10\" height=\"20\" transform=\"rotate(90 0 0)\"/>"
               "<rect width=\"10\" height=\"10\" transform=\"skewX(45)\"/>"
               "<rect width=\"10\" height=\"10\" transform=\"skewY(30) scale(2,3)\"/>"
               "<rect width=\"10\" height=\"10\" transform=\"matrix(1,0,0,1,500,0)translate(5)\"/>"
               "<rect width=\"10\" height=\"10\" transform=\"rotate(180,100,100)\"/>"
               "<rect width=\"10\" height=\"10\" display=\"none\"/>"
               "<g style=\"stroke:red; display : none\"><rect width=\"10\" height=\"10\"/></g>"
               "<defs><rect id=\"r\" width=\"10\" height=\"10\"/></defs>"
               "<symbol><rect width=\"10\" height=\"10\"/></symbol>"
               "<clipPath><rect width=\"10\" height=\"10\"/></clipPath>"
               "<mask><rect width=\"10\" height=\"10\"/></mask>"
               "<text x=\"0\" y=\"0\">Front</text>"
               "<use id=\"copy\" href=\"#r\"/>"
               "<rect id=\"bad\" width=\"10\" height=\"10\" transform=\"wobble(3)\"/>"
               "<rect width=\"10\" height=\"10\" rx=\"3\" transform=\"translate(800 0)\"/>"
               "<rect width=\"20\" height=\"10\" rx=\"50\" transform=\"translate(900 0)\"/>"));
    REQUIRE(r.pieces.size() == 7);
    Box b = bounds(r.pieces[0].outline); // rotate(90): x in [-20, 0], SVG y in [0, 10]
    CHECK(b.min_x == doctest::Approx(-20.0));
    CHECK(b.max_x == doctest::Approx(0.0));
    CHECK(b.min_y == doctest::Approx(-10.0));
    CHECK(signed_area(r.pieces[1].outline) == doctest::Approx(100.0)); // shear keeps area
    CHECK(bounds(r.pieces[1].outline).width() == doctest::Approx(20.0));
    CHECK(signed_area(r.pieces[2].outline) == doctest::Approx(600.0));
    CHECK(bounds(r.pieces[3].outline).min_x == doctest::Approx(505.0));
    b = bounds(r.pieces[4].outline);
    CHECK(b.min_x == doctest::Approx(190.0));
    CHECK(b.max_y == doctest::Approx(-190.0));
    // Rounded corners: ry follows rx; radii clamp to half the side, so 20 x 10 with rx 50 is
    // an ellipse.
    CHECK(std::abs(signed_area(r.pieces[5].outline) - (100.0 - (4.0 - pi) * 9.0)) < 40 * 0.01);
    CHECK(std::abs(signed_area(r.pieces[6].outline) - pi * 50.0) < 60 * 0.01);
    CHECK(bounds(r.pieces[6].outline).height() == doctest::Approx(10.0));
    REQUIRE(r.warnings.size() == 2);
    CHECK(r.warnings[0].key == "svg.warning.use_ignored");
    CHECK(r.warnings[1].key == "svg.warning.bad_transform");
    CHECK(r.warnings[1].args[0].second == "bad");
}

TEST_CASE("FR-IMP-01: names, unique ids and the Irish piece name") {
    const std::string text = svg_mm("<rect inkscape:label=\"Back\" id=\"r1\" width=\"5\" "
                                    "height=\"5\"/><rect id=\"r2\" x=\"10\" width=\"5\" "
                                    "height=\"5\"/><rect x=\"20\" width=\"5\" height=\"5\"/>");
    UuidSource ids(3);
    Message error;
    const std::optional<SvgImport> r = import_svg(text, ids, error, fuail::i18n::Language::ga);
    REQUIRE(r.has_value());
    REQUIRE(r->pieces.size() == 3);
    CHECK(r->pieces[0].name == "Back");
    CHECK(r->pieces[1].name == "r2");
    CHECK(r->pieces[2].name == "Píosa 3");
    CHECK_FALSE(
        validate(Project{r->pieces, {}, {}, {}, {}}).has_value()); // ids unique across pieces
}

TEST_CASE("FR-IMP-01: two-point scale confirmation") {
    using fuail::io::rescale;
    using fuail::io::scale_factor;
    CHECK(scale_factor({0, 0}, {3, 4}, 10.0) == doctest::Approx(2.0));
    CHECK_FALSE(scale_factor({1, 1}, {1, 1}, 10.0).has_value());
    CHECK_FALSE(scale_factor({0, 0}, {3, 4}, 0.0).has_value());
    CHECK_FALSE(scale_factor({0, 0}, {3, 4}, -5.0).has_value());
    CHECK_FALSE(scale_factor({0, 0}, {3, 4}, std::nan("")).has_value());
    CHECK_FALSE(scale_factor({0, 0}, {3, 4}, std::numeric_limits<double>::infinity()).has_value());

    // An unscaled px file: the user clicks the rectangle's top corners and types 100 mm.
    SvgImport r = must_import("<svg xmlns=\"http://www.w3.org/2000/svg\"><path d=\"M 10 10 h 50 "
                              "v 80 h -50 z M 20 20 h 10 v 10 h -10 z\"/><line x1=\"35\" "
                              "y1=\"40\" x2=\"35\" y2=\"80\"/></svg>");
    CHECK_FALSE(r.scale_from_file);
    const std::vector<Node>& o = r.pieces[0].outline;
    const Box before = bounds(o);
    const std::optional<double> k =
        scale_factor({before.min_x, before.max_y}, {before.max_x, before.max_y}, 100.0);
    REQUIRE(k.has_value());
    rescale(r.pieces, *k);
    const Box after = bounds(r.pieces[0].outline);
    CHECK(after.width() == doctest::Approx(100.0));
    CHECK(after.height() == doctest::Approx(160.0));
    CHECK(after.min_x == doctest::Approx(before.min_x * *k)); // about the origin
    CHECK(signed_area(r.pieces[0].holes[0].nodes) == doctest::Approx(-400.0));
    CHECK(r.pieces[0].internals[0].nodes[1].position.y == doctest::Approx(-160.0));
    CHECK_FALSE(validate(Project{r.pieces, {}, {}, {}, {}}).has_value());
}

TEST_CASE("FR-EXP-05: export then import gives back every part of the pieces") {
    UuidSource ids(11);
    const SvgImport first = must_import(
        svg_mm("<path inkscape:label=\"Skirt &amp; hem\" d=\"M 0 0 H 300 C 320 100 310 200 300 300 "
               "Q 150 350 0 300 Z M 100 100 a 20 20 0 1 0 40 0 a 20 20 0 1 0 -40 0 Z\"/>"
               "<line x1=\"150\" y1=\"50\" x2=\"150\" y2=\"250\"/>"
               "<circle id=\"pocket\" cx=\"500\" cy=\"100\" r=\"60\"/>"));
    Project project{first.pieces, {}, {}, {}, {}};
    Piece& skirt = project.pieces[0];
    skirt.grainline = Grainline{{200, -60}, {200, -240}};
    skirt.notches.push_back({ids.next(), skirt.outline[1].id, 0.5, NotchKind::slit});
    skirt.notches.push_back({ids.next(), skirt.outline[2].id, 0.25, NotchKind::v});
    // A region (an interfacing patch) and a fold line, besides the imported mark line.
    const auto node = [&ids](Vec2 p) {
        Node n;
        n.id = ids.next();
        n.position = p;
        return n;
    };
    Path region{ids.next(), PathKind::region, true, {}};
    for (const Vec2 p : std::vector<Vec2>{{220, -40}, {280, -40}, {280, -90}, {220, -90}}) {
        region.nodes.push_back(node(p));
    }
    skirt.internals.push_back(region);
    skirt.internals.push_back(
        Path{ids.next(), PathKind::fold, false, {node({50, -20}), node({50, -280})}});
    REQUIRE_FALSE(validate(project).has_value());

    const std::string svg = export_svg(project);
    CHECK(svg.find("mm\" height=\"") != std::string::npos);
    CHECK(svg.find("inkscape:label=\"Skirt &amp; hem\"") != std::string::npos);
    CHECK(svg.find("marker-end=\"url(#fuail-arrow)\"") != std::string::npos);
    CHECK(svg.find(">pocket</text>") != std::string::npos);

    const SvgImport again = must_import(svg);
    CHECK(again.scale_from_file);
    CHECK(again.mm_per_user_unit == doctest::Approx(1.0));
    CHECK(again.warnings.empty());
    REQUIRE(again.pieces.size() == project.pieces.size());
    for (std::size_t i = 0; i < project.pieces.size(); ++i) {
        const Piece& a = project.pieces[i];
        const Piece& b = again.pieces[i];
        CAPTURE(a.name);
        CHECK(b.name == a.name);
        CHECK(signed_area(b.outline) == doctest::Approx(signed_area(a.outline)));
        REQUIRE(b.outline.size() == a.outline.size());
        for (std::size_t n = 0; n < a.outline.size(); ++n) {
            const Cubic ca = loop_segment(a.outline, n);
            const Cubic cb = loop_segment(b.outline, n);
            CHECK(near(ca.p0, cb.p0, 0.01));
            CHECK(near(ca.p1, cb.p1, 0.01));
            CHECK(near(ca.p2, cb.p2, 0.01));
        }
        REQUIRE(b.holes.size() == a.holes.size());
        for (std::size_t h = 0; h < a.holes.size(); ++h) {
            CHECK(signed_area(b.holes[h].nodes) == doctest::Approx(signed_area(a.holes[h].nodes)));
        }
        REQUIRE(b.internals.size() == a.internals.size());
        for (std::size_t k = 0; k < a.internals.size(); ++k) {
            const Path& pa = a.internals[k];
            const Path& pb = b.internals[k];
            CHECK(pb.kind == pa.kind);
            CHECK(pb.closed == pa.closed);
            REQUIRE(pb.nodes.size() == pa.nodes.size());
            for (std::size_t n = 0; n < pa.nodes.size(); ++n) {
                CHECK(near(pb.nodes[n].position, pa.nodes[n].position, 1e-9));
            }
        }
        CHECK(b.grainline.has_value() == a.grainline.has_value());
        if (a.grainline && b.grainline) {
            CHECK(near(b.grainline->start, a.grainline->start, 1e-9));
            CHECK(near(b.grainline->end, a.grainline->end, 1e-9));
        }
        REQUIRE(b.notches.size() == a.notches.size());
        for (std::size_t k = 0; k < a.notches.size(); ++k) {
            const Notch& na = a.notches[k];
            const Notch& nb = b.notches[k];
            const auto index = [](const Piece& p, const fuail::Uuid& id) {
                return std::find_if(p.outline.begin(), p.outline.end(),
                                    [&id](const Node& n) { return n.id == id; }) -
                       p.outline.begin();
            };
            CHECK(index(b, nb.edge) == index(a, na.edge));
            CHECK(nb.fraction == doctest::Approx(na.fraction).epsilon(1e-6));
            CHECK(nb.kind == na.kind);
        }
    }
}

TEST_CASE("NFR-QUAL-05: 10,000 mutated SVG files never crash the importer") {
    // M1 criterion A5 for SVG. Whatever it accepts must validate.
    std::vector<std::string> seeds{
        svg_mm("<g transform=\"translate(5,5) rotate(10)\"><path d=\"M 0 0 h 100 v 50 Q 50 80 0 "
               "50 z m 20 10 a 5 5 0 1 0 10 0 a 5 5 0 1 0 -10 0 z\"/><line x1=\"10\" y1=\"10\" "
               "x2=\"50\" y2=\"20\"/></g><circle cx=\"200\" cy=\"50\" r=\"30\"/><ellipse "
               "rx=\"4\" ry=\"2\"/><polygon points=\"300,0 350,0 340,40\"/><rect x=\"1\" "
               "width=\"9\" height=\"9\" rx=\"2\" transform=\"skewX(10) scale(2)\"/>"),
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"612pt\" height=\"792pt\" viewBox=\"0 0 "
        "612 792\"><g transform=\"matrix(1 0 0 1 36 36)\"><path d=\"M0,0c1.5.5,3-2,4,4s5,5,6,6t1 "
        "1z\"/><polyline points=\"1,1 2,2 3,1\"/></g></svg>"};
    // In name order: directory order differs between file systems, and the mutated cases
    // must be the same on every platform.
    const std::filesystem::path dir = FUAIL_SVG_CORPUS_DIR;
    std::error_code ec;
    std::vector<std::filesystem::path> files;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (entry.path().extension() == ".svg") {
            files.push_back(entry.path());
        }
    }
    std::sort(files.begin(), files.end());
    for (const std::filesystem::path& file : files) {
        seeds.push_back(read_file(file));
    }
    {
        UuidSource ids(5);
        Message error;
        const std::optional<SvgImport> r = import_svg(seeds[0], ids, error);
        REQUIRE(r.has_value());
        seeds.push_back(export_svg(Project{r->pieces, {}, {}, {}, {}}));
    }
    fuail::fuzz::Mutator mutator(20261207);
    int accepted = 0;
    for (int i = 0; i < 10000; ++i) {
        const std::string text = mutator.next(seeds);
        UuidSource ids(static_cast<std::uint64_t>(i));
        Message error;
        const std::optional<SvgImport> read = import_svg(text, ids, error);
        if (read) {
            ++accepted;
            CHECK_FALSE(read->pieces.empty());
            CHECK_FALSE(validate(Project{read->pieces, {}, {}, {}, {}}).has_value());
            CHECK(std::isfinite(read->mm_per_user_unit));
            // And the export of whatever was accepted reads back with the same pieces.
            UuidSource again_ids(1);
            Message again_error;
            const std::optional<SvgImport> again = import_svg(
                export_svg(Project{read->pieces, {}, {}, {}, {}}), again_ids, again_error);
            CHECK_MESSAGE(again.has_value(), "case ", i, ": ", again_error.key);
            if (again) {
                CHECK_MESSAGE(again->pieces.size() == read->pieces.size(), "case ", i, ": ",
                              read->pieces.size(), " pieces, ", again->pieces.size(),
                              " after export");
            }
        } else {
            CHECK_FALSE(error.key.empty());
        }
    }
    MESSAGE("accepted " << accepted << " of 10000 mutated files");
}

TEST_CASE("FR-IMP-01, NFR-QUAL-06: import corpus within 0.5 mm (M1 criterion A1)") {
    // Every tests/corpus/svg/<name>.svg has a <name>.expect.json sidecar of true measurements;
    // see tests/corpus/README.md and corpus_check.hpp.
    const std::filesystem::path dir = FUAIL_SVG_CORPUS_DIR;
    REQUIRE_MESSAGE(std::filesystem::is_directory(dir), "no SVG corpus directory at ",
                    dir.string());
    int files = 0;
    for (const auto& entry : std::filesystem::directory_iterator(dir)) {
        const std::filesystem::path svg = entry.path();
        if (svg.extension() != ".svg") {
            continue;
        }
        ++files;
        CAPTURE(svg.filename().string());
        std::filesystem::path sidecar = svg;
        sidecar.replace_extension(".expect.json");
        REQUIRE_MESSAGE(std::filesystem::exists(sidecar), "missing sidecar");
        const nlohmann::json expect = nlohmann::json::parse(read_file(sidecar));
        const SvgImport r = must_import(read_file(svg));
        const double worst = fuail::test::check_corpus_pieces(r.pieces, expect);
        const std::string kind = expect.value("synthetic", false) ? " (synthetic)" : "";
        MESSAGE(svg.filename().string()
                << kind << ": " << r.pieces.size() << " pieces, " << r.warnings.size()
                << " warnings, largest error " << worst << " mm");
    }
    CHECK(files >= 10);
}

TEST_CASE("FR-IMP-01, FR-PAT-06: a stitch line inside a cut line gives the seam allowance") {
    // Cut line 120 x 220, stitch line 100 x 200 inset by 10 mm, as separate elements.
    const SvgImport r = must_import(svg_mm("<rect id=\"cut\" width=\"120\" height=\"220\"/>"
                                           "<rect id=\"stitch\" x=\"10\" y=\"10\" width=\"100\" "
                                           "height=\"200\"/>"));
    REQUIRE(r.pieces.size() == 1);
    const Piece& p = r.pieces[0];
    CHECK(p.name == "cut");
    CHECK(signed_area(p.outline) == doctest::Approx(20000.0));
    CHECK(p.holes.empty());
    CHECK(p.internals.empty());
    for (const Node& n : p.outline) {
        CHECK(n.seam_allowance == doctest::Approx(10.0));
    }
    REQUIRE(r.warnings.size() == 1);
    CHECK(r.warnings[0].key == "svg.warning.stitch_line");
    CHECK(r.warnings[0].args[0].second == "stitch");
    CHECK(r.warnings[0].args[1].second == "cut");

    // Different allowances per edge still count as an inset: 15 mm at the hem, 10 elsewhere.
    const SvgImport hem =
        must_import(svg_mm("<rect width=\"120\" height=\"225\"/>"
                           "<rect x=\"10\" y=\"10\" width=\"100\" height=\"200\"/>"));
    REQUIRE(hem.pieces.size() == 1);
    double largest = 0.0;
    for (const Node& n : hem.pieces[0].outline) {
        largest = std::max(largest, n.seam_allowance);
    }
    CHECK(largest == doctest::Approx(15.0));

    // An inner shape off to one side is not an inset: a region, with its own warning.
    const SvgImport pocket = must_import(
        svg_mm("<rect width=\"120\" height=\"220\"/><rect id=\"p\" x=\"10\" y=\"10\" width=\"40\" "
               "height=\"40\"/>"));
    REQUIRE(pocket.pieces[0].internals.size() == 1);
    CHECK(pocket.pieces[0].internals[0].kind == PathKind::region);
    CHECK(pocket.pieces[0].outline[0].seam_allowance == 0.0);
    REQUIRE(pocket.warnings.size() == 1);
    CHECK(pocket.warnings[0].key == "svg.warning.region");
}

TEST_CASE("FR-IMP-01, FR-PAT-06: Seamly2D's SVG export with seam allowance (corpus)") {
    // Seamly2D draws the stitch and cut lines as separate paths; before this was read as a
    // 10 mm ring with the whole bodice as its hole.
    const SvgImport r = must_import(
        read_file(std::filesystem::path(FUAIL_SVG_CORPUS_DIR) / "seamly2d_bodice_sa_mm.svg"));
    REQUIRE(r.pieces.size() == 1);
    const Piece& p = r.pieces[0];
    CHECK(p.name == "Bodice");
    CHECK(p.holes.empty());
    CHECK(std::abs(signed_area(p.outline)) == doctest::Approx(75450.0).epsilon(1e-4));
    for (const Node& n : p.outline) {
        CHECK(n.seam_allowance == doctest::Approx(10.0).epsilon(0.01));
    }
    REQUIRE(r.warnings.size() == 1);
    CHECK(r.warnings[0].key == "svg.warning.stitch_line");
}

TEST_CASE("FR-IMP-01: switch, conditional attributes and nested svg viewports") {
    // Only the first child of a switch whose conditions pass is drawn; foreignObject and
    // requiredExtensions never pass, requiredFeatures and systemLanguage do.
    const SvgImport sw = must_import(svg_mm(
        "<switch><foreignObject><rect width=\"5\" height=\"5\"/></foreignObject>"
        "<rect requiredExtensions=\"http://example.org/x\" width=\"6\" height=\"6\"/>"
        "<g systemLanguage=\"ga\" requiredFeatures=\"http://www.w3.org/TR/SVG11/feature#Shape\">"
        "<rect id=\"drawn\" width=\"10\" height=\"10\"/></g>"
        "<rect id=\"second\" x=\"50\" width=\"10\" height=\"10\"/></switch>"
        "<rect requiredExtensions=\"\" x=\"100\" width=\"10\" height=\"10\"/>"));
    REQUIRE(sw.pieces.size() == 1);
    CHECK(sw.pieces[0].name == "drawn");

    // Nested svg: x/y move it, its viewBox scales it into width x height (xMidYMid meet by
    // default, so the 10 x 20 box in a 40 x 40 viewport scales by 2 and centres in x).
    const SvgImport nested = must_import(
        svg_mm("<svg x=\"10\" y=\"10\"><rect width=\"10\" height=\"10\"/></svg>"
               "<svg x=\"100\" y=\"0\" width=\"40\" height=\"40\" viewBox=\"0 0 10 20\">"
               "<rect width=\"10\" height=\"20\"/></svg>"
               "<svg x=\"200\" width=\"40\" height=\"40\" viewBox=\"0 0 10 20\" "
               "preserveAspectRatio=\"none\"><rect width=\"10\" height=\"20\"/></svg>"
               "<svg x=\"300\" width=\"10%\" height=\"40\" viewBox=\"0 0 10 20\" "
               "preserveAspectRatio=\"xMinYMax slice\"><rect width=\"10\" height=\"20\"/></svg>"));
    REQUIRE(nested.pieces.size() == 4);
    Box b = bounds(nested.pieces[0].outline);
    CHECK(b.min_x == doctest::Approx(10.0));
    CHECK(b.max_y == doctest::Approx(-10.0));
    b = bounds(nested.pieces[1].outline);
    CHECK(b.min_x == doctest::Approx(110.0));
    CHECK(b.width() == doctest::Approx(20.0));
    CHECK(b.height() == doctest::Approx(40.0));
    b = bounds(nested.pieces[2].outline);
    CHECK(b.width() == doctest::Approx(40.0));
    CHECK(b.height() == doctest::Approx(40.0));
    // 10% of the 420 mm page is 42 wide; slice takes the larger scale, 4.2; xMin keeps x.
    b = bounds(nested.pieces[3].outline);
    CHECK(b.min_x == doctest::Approx(300.0));
    CHECK(b.width() == doctest::Approx(42.0));
    CHECK(b.height() == doctest::Approx(84.0));
    CHECK(b.min_y == doctest::Approx(-40.0)); // yMax: the bottom of the box at the viewport's
}

TEST_CASE("FR-IMP-01: Adobe Illustrator px are 72 to the inch") {
    // Detected from the i: namespace or from the generator comment.
    const std::string body = "<rect width=\"72\" height=\"144\"/></svg>";
    const SvgImport ns = must_import("<svg xmlns=\"http://www.w3.org/2000/svg\" "
                                     "xmlns:i=\"http://ns.adobe.com/AdobeIllustrator/10.0/\" "
                                     "width=\"720px\" height=\"720px\" viewBox=\"0 0 720 720\">" +
                                     body);
    CHECK(ns.px_per_inch == 72.0);
    CHECK_FALSE(ns.scale_from_file);
    CHECK(ns.mm_per_user_unit == doctest::Approx(25.4 / 72.0));
    CHECK(bounds(ns.pieces[0].outline).width() == doctest::Approx(25.4));
    REQUIRE(ns.warnings.size() == 1);
    CHECK(ns.warnings[0].key == "svg.warning.illustrator_px");

    const SvgImport comment = must_import(
        "<?xml version=\"1.0\"?><!-- Generator: Adobe Illustrator 28.0.0, SVG Export Plug-In -->"
        "<svg xmlns=\"http://www.w3.org/2000/svg\">" +
        body);
    CHECK(comment.px_per_inch == 72.0);
    CHECK(bounds(comment.pieces[0].outline).height() == doctest::Approx(50.8));

    // Physical units need no assumption and no warning; other files stay at 96.
    const SvgImport pt = must_import("<svg xmlns=\"http://www.w3.org/2000/svg\" xmlns:i=\"x\" "
                                     "width=\"720pt\" height=\"720pt\" viewBox=\"0 0 720 720\">" +
                                     body);
    CHECK(pt.scale_from_file);
    CHECK(pt.warnings.empty());
    const SvgImport plain = must_import("<svg xmlns=\"http://www.w3.org/2000/svg\">" + body);
    CHECK(plain.px_per_inch == 96.0);
    CHECK(bounds(plain.pieces[0].outline).width() == doctest::Approx(19.05));
}

TEST_CASE("FR-IMP-01: an Affinity artboard rectangle is the page, not a piece") {
    // 210 x 297 mm page; an unfilled rectangle the size of the page round two pieces.
    const std::string page = "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"210mm\" "
                             "height=\"297mm\" viewBox=\"0 0 210 297\">";
    const SvgImport r = must_import(
        page + "<rect id=\"Artboard1\" x=\"0\" y=\"0\" width=\"210\" height=\"297\" "
               "style=\"fill:none;\"/><rect x=\"10\" y=\"10\" width=\"50\" height=\"50\"/>"
               "<rect x=\"100\" y=\"10\" width=\"50\" height=\"80\"/></svg>");
    REQUIRE(r.pieces.size() == 2);
    CHECK(r.pieces[0].holes.empty());
    REQUIRE(r.warnings.size() == 1);
    CHECK(r.warnings[0].key == "svg.warning.artboard");
    CHECK(r.warnings[0].args[0].second == "Artboard1");

    // Filled, or the only shape, or not the page size: kept as a piece.
    CHECK(must_import(page + "<rect width=\"210\" height=\"297\"/><rect x=\"10\" y=\"10\" "
                             "width=\"50\" height=\"50\"/></svg>")
              .pieces.size() == 1);
    CHECK(must_import(page + "<rect fill=\"none\" width=\"210\" height=\"297\"/></svg>")
              .pieces.size() == 1);
    CHECK(must_import(page + "<rect fill=\"none\" width=\"200\" height=\"297\"/><rect x=\"10\" "
                             "y=\"10\" width=\"50\" height=\"50\"/></svg>")
              .pieces.size() == 1);
}

TEST_CASE("NFR-QUAL-05: hostile SVG files finish quickly with a result or an error") {
    // The review's probes: each once took minutes or gigabytes. Bounded at 2 s (Release takes
    // well under 0.2 s) so the check stays reliable on slow CI machines.
    const auto run = [](const std::string& text) {
        UuidSource ids(1);
        Message error;
        const auto start = std::chrono::steady_clock::now();
        const std::optional<SvgImport> r = import_svg(text, ids, error);
        const double seconds =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        CHECK(seconds < 2.0);
        CHECK(r.has_value() != !error.key.empty());
        return r ? std::string() : error.key;
    };
    const std::string page = "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"1000mm\" "
                             "height=\"1000mm\" viewBox=\"0 0 1000 1000\">";
    std::string body;
    for (int i = 0; i < 1600; ++i) {
        body += "<circle r=\"1e20\"/>"; // once 597 MB
    }
    CHECK(run(page + body + "<rect x=\"1\" y=\"1\" width=\"10\" height=\"10\"/></svg>").empty());
    body.clear();
    for (int i = 0; i < 16000; ++i) { // disjoint rectangles: once 23 s of containment tests
        body += "<rect x=\"" + std::to_string((i % 300) * 3) + "\" y=\"" +
                std::to_string((i / 300) * 3) + "\" width=\"" + std::to_string(1.0 + i * 1e-5) +
                "\" height=\"1\"/>";
    }
    CHECK(run(page + body + "</svg>").empty());
    std::string d = "M0 0";
    for (int i = 0; i < 1000; ++i) {
        d += "C0 3.7e6 1 -3.7e6 1 0"; // in range, but each flattens to thousands of points
    }
    CHECK(run("<svg xmlns=\"http://www.w3.org/2000/svg\"><path d=\"" + d + "z\"/></svg>") ==
          "svg.error.too_complex");
    d = "M0 0";
    for (int i = 0; i < 250000; ++i) {
        d += "l1 0"; // more segments than the budget
    }
    CHECK(run(page + "<path d=\"" + d + "\"/></svg>") == "svg.error.too_complex");
    std::string open;
    std::string close;
    for (int i = 0; i < 1000; ++i) {
        open += "<g>";
        close += "</g>";
    }
    CHECK(run(page + open + "<rect width=\"5\" height=\"5\"/>" + close +
              "<rect x=\"1\" y=\"1\" width=\"10\" height=\"10\"/></svg>")
              .empty());
}
