// DXF-AAMA / ASTM D6673 import (FR-IMP-02, NFR-QUAL-05, NFR-QUAL-06; M1 criteria A1 and A5).
#include "../fuzz/mutator.hpp"
#include "corpus_check.hpp"

#include <fuail/core/dxf.hpp>
#include <fuail/core/geometry.hpp>

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <numbers>
#include <optional>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <sstream>
#include <string>
#include <vector>

using fuail::Message;
using fuail::UuidSource;
using namespace fuail::pattern;

namespace {

// Writes DXF group code / value pairs.
class Dxf {
public:
    Dxf& p(int code, const std::string& value) {
        text_ += std::to_string(code) + "\n" + value + "\n";
        return *this;
    }
    Dxf& n(int code, double value) {
        std::ostringstream s;
        s.precision(17);
        s << value;
        return p(code, s.str());
    }
    Dxf& xy(Vec2 v, int code = 10) { return n(code, v.x).n(code + 10, v.y); }

    Dxf& header_units(int insunits) {
        return p(0, "SECTION").p(2, "HEADER").p(9, "$INSUNITS").n(70, insunits).p(0, "ENDSEC");
    }
    Dxf& section(const std::string& name) { return p(0, "SECTION").p(2, name); }
    Dxf& endsec() { return p(0, "ENDSEC"); }
    Dxf& block(const std::string& name, Vec2 base = {}) {
        return p(0, "BLOCK").p(8, "1").p(2, name).n(70, 0).xy(base);
    }
    Dxf& endblk() { return p(0, "ENDBLK"); }
    Dxf& insert(const std::string& name, Vec2 at = {}, double sx = 1, double sy = 1,
                double rotation = 0) {
        return p(0, "INSERT").p(8, "1").p(2, name).xy(at).n(41, sx).n(42, sy).n(50, rotation);
    }
    // An R12 POLYLINE with VERTEX entities.
    Dxf& polyline(const std::string& layer, const std::vector<Vec2>& pts, bool closed = true) {
        p(0, "POLYLINE").p(8, layer).n(66, 1).n(70, closed ? 1 : 0);
        for (const Vec2 v : pts) {
            p(0, "VERTEX").p(8, layer).xy(v);
        }
        return p(0, "SEQEND");
    }
    Dxf& lwpolyline(const std::string& layer, const std::vector<Vec2>& pts,
                    const std::vector<double>& bulges, bool closed = true) {
        p(0, "LWPOLYLINE").p(8, layer).n(90, static_cast<double>(pts.size())).n(70, closed);
        for (std::size_t i = 0; i < pts.size(); ++i) {
            xy(pts[i]);
            if (bulges[i] != 0.0) {
                n(42, bulges[i]);
            }
        }
        return *this;
    }
    Dxf& line(const std::string& layer, Vec2 a, Vec2 b) {
        return p(0, "LINE").p(8, layer).xy(a).xy(b, 11);
    }
    Dxf& point(const std::string& layer, Vec2 a) { return p(0, "POINT").p(8, layer).xy(a); }
    Dxf& text(const std::string& layer, Vec2 a, const std::string& value) {
        return p(0, "TEXT").p(8, layer).xy(a).n(40, 2.5).p(1, value);
    }
    std::string str() { return text_ + "0\nEOF\n"; }

private:
    std::string text_;
};

// A file with one block "P" inserted at the origin, holding what `body` writes.
template <typename Body>
std::string one_piece(Body body, int insunits = 4) {
    Dxf d;
    d.header_units(insunits).section("BLOCKS").block("P");
    body(d);
    d.endblk().endsec().section("ENTITIES").insert("P").endsec();
    return d.str();
}

DxfImport must_import(const std::string& text) {
    UuidSource ids(1);
    Message error;
    std::optional<DxfImport> result = import_dxf(text, ids, error);
    REQUIRE_MESSAGE(result.has_value(), error.key);
    CHECK_FALSE(validate(Project{result->pieces, {}, {}, {}, {}}).has_value());
    return std::move(*result);
}

std::string import_error(const std::string& text) {
    UuidSource ids(1);
    Message error;
    CHECK_FALSE(import_dxf(text, ids, error).has_value());
    return error.key;
}

const std::vector<Vec2> rect_cw{{0, 0}, {0, 100}, {200, 100}, {200, 0}}; // clockwise on purpose

const Node& node_at(const Piece& piece, Vec2 p) {
    const auto it = std::find_if(piece.outline.begin(), piece.outline.end(), [p](const Node& n) {
        return std::hypot(n.position.x - p.x, n.position.y - p.y) < 1e-9;
    });
    REQUIRE(it != piece.outline.end());
    return *it;
}

bool has_warning(const DxfImport& r, const std::string& key) {
    return std::any_of(r.warnings.begin(), r.warnings.end(),
                       [&key](const Message& m) { return m.key == key; });
}

std::string read_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

} // namespace

TEST_CASE("FR-IMP-02: a rectangle block in millimetres becomes one anticlockwise piece") {
    const DxfImport r = must_import(one_piece([](Dxf& d) { d.polyline("1", rect_cw); }));
    REQUIRE(r.pieces.size() == 1);
    const Piece& piece = r.pieces[0];
    CHECK(piece.name == "P");
    CHECK(r.mm_per_unit == 1.0);
    CHECK(r.units_from_file);
    CHECK(piece.outline.size() == 4);
    CHECK(signed_area(piece.outline) == doctest::Approx(20000.0));
    CHECK(loop_length(piece.outline) == doctest::Approx(600.0));
    for (const Node& n : piece.outline) {
        CHECK(n.segment == SegmentKind::line);
        CHECK(n.seam_allowance == 0.0); // no sew line: the cut line is the outline
    }
    CHECK(r.warnings.empty());
}

TEST_CASE("FR-IMP-02: units come from $INSUNITS, $MEASUREMENT or the AAMA Units text") {
    const auto rect = [](Dxf& d) { d.polyline("1", rect_cw); };
    const DxfImport inches = must_import(one_piece(rect, 1));
    CHECK(inches.mm_per_unit == 25.4);
    CHECK(inches.units_from_file);
    CHECK(signed_area(inches.pieces[0].outline) == doctest::Approx(20000.0 * 25.4 * 25.4));

    const DxfImport cm = must_import(one_piece(rect, 5));
    CHECK(cm.mm_per_unit == 10.0);

    // No header at all: millimetres assumed, and the caller is told so.
    Dxf bare;
    bare.section("BLOCKS").block("P").polyline("1", rect_cw).endblk().endsec();
    bare.section("ENTITIES").insert("P").endsec();
    const DxfImport unknown = must_import(bare.str());
    CHECK(unknown.mm_per_unit == 1.0);
    CHECK_FALSE(unknown.units_from_file);

    // The AAMA style text wins over the header.
    Dxf text;
    text.header_units(4).section("BLOCKS").block("P").polyline("1", rect_cw).endblk().endsec();
    text.section("ENTITIES").text("1", {0, -20}, "Units: ENGLISH").insert("P").endsec();
    CHECK(must_import(text.str()).mm_per_unit == 25.4);

    Dxf measurement;
    measurement.section("HEADER").p(9, "$MEASUREMENT").n(70, 0).endsec();
    measurement.section("BLOCKS").block("P").polyline("1", rect_cw).endblk().endsec();
    measurement.section("ENTITIES").insert("P").endsec();
    CHECK(must_import(measurement.str()).mm_per_unit == 25.4);
}

TEST_CASE("FR-IMP-02: INSERT position, scale and rotation place the piece") {
    Dxf d;
    d.header_units(4).section("BLOCKS").block("P", {10, 10});
    d.polyline("1", {{10, 10}, {110, 10}, {110, 60}, {10, 60}});
    d.endblk().endsec().section("ENTITIES").insert("P", {500, 200}, 2, 1, 90).endsec();
    const DxfImport r = must_import(d.str());
    const Piece& piece = r.pieces[0];
    // (p - base) scaled by (2, 1), turned 90 degrees anticlockwise, moved to (500, 200).
    for (const Vec2 expected : std::vector<Vec2>{{500, 200}, {500, 400}, {450, 400}, {450, 200}}) {
        const bool found =
            std::any_of(piece.outline.begin(), piece.outline.end(), [&](const Node& n) {
                return std::abs(n.position.x - expected.x) < 1e-9 &&
                       std::abs(n.position.y - expected.y) < 1e-9;
            });
        CHECK_MESSAGE(found, expected.x << ", " << expected.y);
    }
    CHECK(signed_area(piece.outline) == doctest::Approx(200.0 * 50.0));
}

TEST_CASE("FR-IMP-02: curve points give a smooth outline through every point") {
    // A semicircle of radius 50 on a 100 mm base, sampled every 10 degrees; the arc's inner
    // samples are AAMA curve points (layer 3), the two base corners turn points (layer 2).
    std::vector<Vec2> pts{{-50, 0}, {50, 0}};
    std::vector<Vec2> curve;
    for (int deg = 10; deg < 180; deg += 10) {
        const double a = deg * std::numbers::pi / 180.0;
        curve.push_back({50 * std::cos(a), 50 * std::sin(a)});
    }
    pts.insert(pts.end(), curve.begin(), curve.end());
    const DxfImport r = must_import(one_piece([&](Dxf& d) {
        d.polyline("1", pts);
        d.point("2", {-50, 0}).point("2", {50, 0});
        for (const Vec2 c : curve) {
            d.point("3", c);
        }
    }));
    const Piece& piece = r.pieces[0];
    REQUIRE(piece.outline.size() == pts.size());
    for (const Vec2 v : pts) {
        node_at(piece, v); // every point stays a node, exactly
    }
    CHECK(node_at(piece, {-50, 0}).segment == SegmentKind::line); // the base stays straight
    for (std::size_t i = 0; i < piece.outline.size(); ++i) {
        const Node& n = piece.outline[i];
        const Node& prev = piece.outline[(i + piece.outline.size() - 1) % piece.outline.size()];
        if (n.position.y > 1.0) { // a curve point: the curve is smooth through it
            REQUIRE(n.segment == SegmentKind::cubic);
            REQUIRE(prev.segment == SegmentKind::cubic);
            CHECK(std::abs(cross(n.position - prev.handle_in, n.handle_out - n.position)) < 1e-9);
        }
        if (n.segment == SegmentKind::cubic) { // and close to the true circle
            const Cubic c = loop_segment(piece.outline, i);
            for (double t = 0.1; t < 1.0; t += 0.1) {
                const Vec2 q = point_at(c, t);
                CHECK(std::abs(std::hypot(q.x, q.y) - 50.0) < 0.05);
            }
        }
    }
    CHECK(loop_length(piece.outline) ==
          doctest::Approx(100.0 + 50.0 * std::numbers::pi).epsilon(1e-4));

    // Without curve points the same polyline stays straight segments.
    const DxfImport plain = must_import(one_piece([&](Dxf& d) { d.polyline("1", pts); }));
    for (const Node& n : plain.pieces[0].outline) {
        CHECK(n.segment == SegmentKind::line);
    }
}

TEST_CASE("FR-IMP-02: notches land on the nearest outline edge at an arc-length fraction") {
    const DxfImport r = must_import(one_piece([](Dxf& d) {
        d.polyline("1", rect_cw);
        d.point("4", {50, 0});                                // a point notch on the bottom edge
        d.line("4", {200, 30}, {195, 30});                    // a line notch on the right edge
        d.p(0, "POINT").p(8, "4").xy({120, 100}).n(50, 90.0); // Valentina's notch, with angle
    }));
    const Piece& piece = r.pieces[0];
    REQUIRE(piece.notches.size() == 3); // points first, then lines
    CHECK(piece.notches[0].edge == node_at(piece, {0, 0}).id);
    CHECK(piece.notches[0].fraction == doctest::Approx(0.25));
    CHECK(piece.notches[1].edge == node_at(piece, {200, 100}).id);
    CHECK(piece.notches[1].fraction == doctest::Approx(0.4));
    CHECK(piece.notches[2].edge == node_at(piece, {200, 0}).id);
    CHECK(piece.notches[2].fraction == doctest::Approx(0.3));
}

TEST_CASE("FR-IMP-02: the grainline is the longest straight line on layer 7") {
    const DxfImport r = must_import(one_piece([](Dxf& d) {
        d.polyline("1", rect_cw);
        d.line("7", {100, 10}, {100, 90});
        d.line("7", {100, 90}, {95, 80}).line("7", {100, 90}, {105, 80}); // the arrow head
    }));
    REQUIRE(r.pieces[0].grainline.has_value());
    CHECK(r.pieces[0].grainline->start == Vec2{100, 10});
    CHECK(r.pieces[0].grainline->end == Vec2{100, 90});
}

TEST_CASE("FR-IMP-02, FR-PAT-06: the sew line is preferred over the cut line") {
    const DxfImport r = must_import(one_piece([](Dxf& d) {
        d.polyline("1", {{-10, -10}, {210, -10}, {210, 110}, {-10, 110}}); // cut line
        d.polyline("14", rect_cw);                                         // stitch line
    }));
    const Piece& piece = r.pieces[0];
    CHECK(signed_area(piece.outline) == doctest::Approx(20000.0));
    for (const Node& n : piece.outline) {
        CHECK(n.seam_allowance == doctest::Approx(10.0));
    }
    CHECK(piece.internals.empty()); // the cut line is not kept as a line of its own
}

TEST_CASE("FR-IMP-02: unknown layers become internal marks with a warning") {
    const DxfImport r = must_import(one_piece([](Dxf& d) {
        d.polyline("1", rect_cw).line("POCKET", {20, 20}, {60, 20}).point("POCKET", {30, 30});
        d.line("POCKET", {20, 40}, {60, 40});
    }));
    const Piece& piece = r.pieces[0];
    REQUIRE(piece.internals.size() == 2);
    CHECK(piece.internals[0].kind == PathKind::mark);
    CHECK(piece.points.size() == 1);
    CHECK(piece.points[0].kind == PointKind::mark);
    REQUIRE(r.warnings.size() == 1); // once per layer
    CHECK(r.warnings[0].key == "dxf.warning.unknown_layer");
    CHECK(r.warnings[0].args.at(0).second == "POCKET");
}

TEST_CASE("FR-IMP-02: LWPOLYLINE bulges become arcs within 0.01 mm") {
    // A 100 x 50 rectangle whose bottom edge is a half circle of radius 50 below it.
    const std::vector<Vec2> pts{{0, 0}, {0, 50}, {100, 50}, {100, 0}};
    const DxfImport r = must_import(
        one_piece([&](Dxf& d) { d.lwpolyline("1", pts, {0, 0, 0, -1.0}); })); // clockwise arc
    const Piece& piece = r.pieces[0];
    CHECK(signed_area(piece.outline) ==
          doctest::Approx(5000.0 + 0.5 * std::numbers::pi * 2500.0).epsilon(1e-4));
    CHECK(loop_length(piece.outline) ==
          doctest::Approx(200.0 + 50.0 * std::numbers::pi).epsilon(1e-4));
    double worst = 0.0;
    for (std::size_t i = 0; i < piece.outline.size(); ++i) {
        if (piece.outline[i].segment != SegmentKind::cubic) {
            continue;
        }
        const Cubic c = loop_segment(piece.outline, i);
        for (int k = 0; k <= 100; ++k) {
            const Vec2 q = point_at(c, k / 100.0);
            worst = std::max(worst, std::abs(std::hypot(q.x - 50.0, q.y) - 50.0));
        }
    }
    CHECK(worst > 0.0);
    CHECK(worst < 0.01);
}

TEST_CASE("FR-IMP-02: ARC, CIRCLE cut-outs, drill holes, piece names and fold lines") {
    const DxfImport r = must_import(one_piece([](Dxf& d) {
        d.polyline("1", rect_cw);
        d.p(0, "CIRCLE").p(8, "11").xy({150, 50}).n(40, 10); // a hole
        d.point("13", {50, 50});                             // a drill hole
        d.p(0, "CIRCLE").p(8, "13").xy({60, 60}).n(40, 2);   // a drill drawn as a circle
        d.p(0, "ARC").p(8, "8").xy({100, 50}).n(40, 20).n(50, 0).n(51, 90); // internal line
        d.line("6", {0, 0}, {0, 100});                                      // on the left edge
        d.line("6", {100, 0}, {100, 100});                                  // not on an edge
        d.text("1", {10, 10}, "Piece Name: Back Bodice");
    }));
    const Piece& piece = r.pieces[0];
    CHECK(piece.name == "Back Bodice");
    REQUIRE(piece.holes.size() == 1);
    CHECK(signed_area(piece.holes[0].nodes) ==
          doctest::Approx(-std::numbers::pi * 100.0).epsilon(1e-3));
    REQUIRE(piece.points.size() == 2);
    CHECK(piece.points[0].kind == PointKind::drill);
    CHECK(piece.points[1].position == Vec2{60, 60});
    REQUIRE(piece.fold_edge.has_value());
    const Node* fold = find_outline_node(piece, *piece.fold_edge);
    REQUIRE(fold != nullptr);
    CHECK(fold->position.x == 0.0);
    const auto count = [&piece](PathKind kind) {
        return std::count_if(piece.internals.begin(), piece.internals.end(),
                             [kind](const Path& p) { return p.kind == kind; });
    };
    CHECK(count(PathKind::fold) == 1);
    CHECK(count(PathKind::mark) == 1);
    CHECK(has_warning(r, "dxf.warning.mirror_not_edge"));
}

TEST_CASE("FR-IMP-02, D13: names in a Windows-1252 file arrive as UTF-8 and save") {
    // Files before AutoCAD 2007 are in their code page; Seamly2D and Valentina write ANSI_1252.
    const auto named = [](const std::string& name) {
        return one_piece([&name](Dxf& d) {
            d.polyline("1", rect_cw);
            d.text("1", {10, 10}, "Piece Name: " + name);
        });
    };
    CHECK(must_import(named("C\xFAl \x93"
                            "Front\x94"))
              .pieces[0]
              .name == "C\xC3\xBAl \xE2\x80\x9C"
                       "Front\xE2\x80\x9D");
    // A UTF-8 file (AutoCAD 2007 and later) is read as it is.
    CHECK(must_import(named("C\xC3\xBAl")).pieces[0].name == "C\xC3\xBAl");
}
TEST_CASE("FR-IMP-02: a file without blocks gives one piece per closed boundary") {
    Dxf d;
    d.header_units(4).section("ENTITIES");
    d.polyline("1", rect_cw);
    d.polyline("1", {{300, 0}, {400, 0}, {400, 100}, {300, 100}});
    d.point("13", {350, 50});
    d.line("1", {0, 200}, {50, 200}).line("1", {50, 200}, {50, 250}).line("1", {50, 250}, {0, 200});
    d.endsec();
    const DxfImport r = must_import(d.str());
    REQUIRE(r.pieces.size() == 3); // the third drawn as separate lines, chained
    CHECK(r.pieces[0].points.empty());
    CHECK(r.pieces[1].points.size() == 1);
    CHECK(signed_area(r.pieces[2].outline) == doctest::Approx(1250.0));
}

TEST_CASE("FR-IMP-02: binary DXF, other files and empty drawings are refused with a key") {
    CHECK(import_error(std::string("AutoCAD Binary DXF\r\n\x1a\0", 22)) == "dxf.error.binary");
    CHECK(import_error("hello\n") == "dxf.error.syntax");
    CHECK(import_error("0\nLINE\n") == "dxf.error.not_dxf");
    CHECK(import_error("") == "dxf.error.not_dxf");
    CHECK(import_error("0\nSECTION\n2\nENTITIES\n0\nENDSEC\n0\nEOF\n") == "dxf.error.no_pieces");
    CHECK(import_error(one_piece([](Dxf& d) {
              d.p(0, "POINT").p(8, "1").p(10, "x1").p(20, "0");
          })) == "dxf.error.bad_number");
    CHECK(import_error("0\nSECTION\n2\n") == "dxf.error.syntax"); // a code without its value
}

TEST_CASE("NFR-QUAL-05: 10,000 mutated DXF files never crash the importer") {
    // M1 criterion A5 for DXF. Whatever is accepted must be a valid pattern.
    std::vector<std::string> seeds{
        one_piece([](Dxf& d) {
            d.polyline("1", {{-10, -10}, {210, -10}, {210, 110}, {-10, 110}});
            d.polyline("14", rect_cw).point("4", {50, 0}).line("7", {100, 10}, {100, 90});
            d.point("2", {0, 0}).point("3", {0, 50}).point("13", {50, 50});
            d.text("1", {10, 10}, "Piece Name: Front").line("6", {0, 0}, {0, 100});
        }),
        one_piece(
            [](Dxf& d) {
                d.lwpolyline("1", {{0, 0}, {0, 50}, {100, 50}, {100, 0}}, {0, 0.3, 0, -1.0});
                d.p(0, "CIRCLE").p(8, "11").xy({50, 25}).n(40, 5);
                d.p(0, "ARC").p(8, "8").xy({50, 25}).n(40, 20).n(50, 10).n(51, 200);
            },
            1)};
    const std::filesystem::path corpus{FUAIL_DXF_CORPUS_DIR};
    if (std::filesystem::is_directory(corpus)) {
        for (const auto& entry : std::filesystem::directory_iterator(corpus)) {
            if (entry.path().extension() == ".dxf") {
                seeds.push_back(read_file(entry.path()));
            }
        }
    }
    fuail::fuzz::Mutator mutator(20261207);
    int accepted = 0;
    for (int i = 0; i < 10000; ++i) {
        const std::string text = mutator.next(seeds);
        UuidSource ids(static_cast<std::uint64_t>(i));
        Message error;
        const std::optional<DxfImport> read = import_dxf(text, ids, error);
        if (read) {
            ++accepted;
            CHECK_FALSE(read->pieces.empty());
            CHECK_FALSE(validate(Project{read->pieces, {}, {}, {}, {}}).has_value());
        } else {
            CHECK_FALSE(error.key.empty());
        }
    }
    MESSAGE("accepted " << accepted << " of 10000 mutated files");
}

TEST_CASE("FR-IMP-02, NFR-QUAL-06: corpus DXF files match their measurements within 0.5 mm") {
    // M1 criterion A1 for DXF: tests/corpus/dxf/<name>.dxf with <name>.expect.json beside it;
    // see tests/corpus/README.md and corpus_check.hpp.
    const std::filesystem::path corpus{FUAIL_DXF_CORPUS_DIR};
    REQUIRE_MESSAGE(std::filesystem::is_directory(corpus), "no DXF corpus directory");
    int files = 0;
    for (const auto& entry : std::filesystem::directory_iterator(corpus)) {
        if (entry.path().extension() != ".dxf") {
            continue;
        }
        ++files;
        const std::string name = entry.path().filename().string();
        CAPTURE(name);
        std::filesystem::path sidecar = entry.path();
        sidecar.replace_extension(".expect.json");
        REQUIRE_MESSAGE(std::filesystem::exists(sidecar), "missing sidecar");
        const nlohmann::json expect = nlohmann::json::parse(read_file(sidecar));
        const DxfImport r = must_import(read_file(entry.path()));
        const double worst = fuail::test::check_corpus_pieces(r.pieces, expect);
        const std::string kind = expect.at("synthetic").get<bool>() ? "synthetic" : "exported";
        MESSAGE(name << " (" << kind << "): " << r.pieces.size() << " pieces, " << r.warnings.size()
                     << " warnings, largest error " << worst << " mm");
    }
    CHECK(files >= 10);
}

TEST_CASE("FR-IMP-02: loose pieces without a name are numbered from the string table") {
    Dxf d;
    d.header_units(4).section("ENTITIES");
    d.polyline("1", rect_cw);
    d.polyline("1", {{300, 0}, {400, 0}, {400, 100}, {300, 100}});
    d.text("1", {350, 50}, "Piece Name: Sleeve");
    d.endsec();
    const DxfImport r = must_import(d.str());
    REQUIRE(r.pieces.size() == 2);
    CHECK(r.pieces[0].name == "Piece 1");
    CHECK(r.pieces[1].name == "Sleeve");
    UuidSource ids(1);
    Message error;
    const std::optional<DxfImport> ga = import_dxf(d.str(), ids, error, fuail::i18n::Language::ga);
    REQUIRE(ga.has_value());
    CHECK(ga->pieces[0].name == "Píosa 1");
}

TEST_CASE("NFR-QUAL-05: geometry beyond 1e6 mm is left out with a warning") {
    // A huge cut line round a small sew line (once 1.55 GB): the piece keeps its stitch line.
    std::vector<Vec2> huge;
    std::vector<double> bulges;
    for (int i = 0; i < 12; ++i) {
        const double a = 2 * std::numbers::pi * i / 12;
        huge.push_back({4e10 * std::cos(a), 4e10 * std::sin(a)});
        bulges.push_back(-1.0);
    }
    Dxf d;
    d.header_units(4).section("ENTITIES").lwpolyline("14", rect_cw, {0, 0, 0, 0});
    d.lwpolyline("1", huge, bulges).endsec();
    const DxfImport r = must_import(d.str());
    REQUIRE(r.pieces.size() == 1);
    CHECK(signed_area(r.pieces[0].outline) == doctest::Approx(20000.0));
    CHECK(has_warning(r, "dxf.warning.out_of_range"));

    // A bulge whose arc leaves the range from in-range end points.
    const DxfImport arc = must_import(one_piece([](Dxf& p) {
        p.polyline("1", rect_cw);
        p.lwpolyline("8", {{10, 10}, {20, 10}}, {1e9, 0}, false);
    }));
    CHECK(arc.pieces[0].internals.empty());
    CHECK(has_warning(arc, "dxf.warning.out_of_range"));

    Dxf far;
    far.header_units(4).section("ENTITIES");
    far.polyline("1", {{0, 0}, {1e300, 0}, {1e300, 1e300}, {0, 1e300}}).endsec();
    CHECK(import_error(far.str()) == "dxf.error.no_pieces");
}

TEST_CASE("NFR-QUAL-05: hostile DXF files finish quickly with a result or an error") {
    // The review's probes; each once took seconds to minutes or gigabytes. Bounded at 2 s
    // (Release takes well under 1 s) so the check stays reliable on slow CI machines.
    const auto run = [](const std::string& text) {
        UuidSource ids(1);
        Message error;
        const auto start = std::chrono::steady_clock::now();
        const std::optional<DxfImport> r = import_dxf(text, ids, error);
        const double seconds =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        CHECK(seconds < 2.0);
        CHECK(r.has_value() != !error.key.empty());
        return r;
    };
    const auto circle = [](int n) {
        std::vector<Vec2> v;
        for (int i = 0; i < n; ++i) {
            const double a = 2 * std::numbers::pi * i / n;
            v.push_back({1000 * std::cos(a), 1000 * std::sin(a)});
        }
        return v;
    };

    Dxf lines; // 8000 separate LINEs on layer 1: chaining once restarted after every join
    lines.header_units(4).section("ENTITIES");
    for (int i = 0; i < 8000; ++i) {
        lines.line("1", {static_cast<double>(i), 0}, {i + 0.5, 0});
    }
    lines.polyline("1", {{0, 10}, {50, 10}, {50, 60}, {0, 60}}).endsec();
    CHECK(run(lines.str()).has_value());

    // 400 INSERTs of a 2000-vertex block: 800,000 nodes, over the budget.
    Dxf inserts;
    inserts.header_units(4).section("BLOCKS").block("P").polyline("1", circle(2000)).endblk();
    inserts.endsec().section("ENTITIES");
    for (int i = 0; i < 400; ++i) {
        inserts.insert("P");
    }
    inserts.endsec();
    UuidSource ids(1);
    Message error;
    CHECK_FALSE(run(inserts.str()).has_value());
    CHECK_FALSE(import_dxf(inserts.str(), ids, error).has_value());
    CHECK(error.key == "dxf.error.too_complex");

    // 300,000 repeats of one vertex: once erased one by one.
    std::vector<Vec2> dups{{0, 0}, {100, 0}};
    dups.insert(dups.end(), 300000, Vec2{100, 100});
    dups.push_back({0, 100});
    Dxf repeated;
    repeated.header_units(4).section("ENTITIES").polyline("1", dups).endsec();
    const std::optional<DxfImport> r = run(repeated.str());
    REQUIRE(r.has_value());
    CHECK(r->pieces[0].outline.size() == 4);

    // 20,000 curve points on a 20,000-vertex outline, and 4,000 notches on 4,000 vertices.
    for (const auto& [layer, n] : {std::pair<std::string, int>{"3", 20000}, {"4", 4000}}) {
        CAPTURE(layer);
        const std::vector<Vec2> outline = circle(n);
        Dxf marks;
        marks.header_units(4).section("ENTITIES").polyline("1", outline);
        for (const Vec2 p : outline) {
            marks.point(layer, p);
        }
        marks.endsec();
        const std::optional<DxfImport> m = run(marks.str());
        REQUIRE(m.has_value());
        CHECK(m->pieces[0].outline.size() == static_cast<std::size_t>(n));
    }
}
