#include "../fuzz/mutator.hpp"
#include "corpus_check.hpp"

#include <fuail/core/garmentcode.hpp>
#include <fuail/core/geometry.hpp>

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <numbers>
#include <optional>
#include <string>
#include <vector>

using namespace fuail;
using namespace fuail::pattern;

namespace {

std::string read_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

GarmentCodeImport must_import(const std::string& text) {
    UuidSource ids(1);
    Message error;
    std::optional<GarmentCodeImport> r = import_garmentcode(text, ids, error);
    REQUIRE_MESSAGE(r.has_value(), error.key);
    Project all;
    all.pieces = r->pieces;
    all.seams = r->seams;
    CHECK_FALSE(validate(all).has_value());
    return *std::move(r);
}

std::string import_error(const std::string& text) {
    UuidSource ids(1);
    Message error;
    CHECK_FALSE(import_garmentcode(text, ids, error).has_value());
    return error.key;
}

// A 10 by 20 rectangle; `edge` is put in its first edge, `more` after the panel.
std::string rectangle(const std::string& edge = "", const std::string& more = "",
                      const std::string& properties = R"({"units_in_meter": 100})") {
    return R"({"pattern": {"panels": {"left_front": {"vertices": [[0,0],[10,0],[10,20],[0,20]],
        "edges": [{"endpoints": [0,1])" +
           edge + R"(}, {"endpoints": [1,2]}, {"endpoints": [2,3]}, {"endpoints": [3,0]}]}},
        "stitches": [])" +
           more + "}, \"properties\": " + properties + "}";
}

const Piece& named(const std::vector<Piece>& pieces, const std::string& name) {
    const auto it = std::ranges::find(pieces, name, &Piece::name);
    REQUIRE(it != pieces.end());
    return *it;
}

// Where an end of a seam side is, from the low corner of its piece.
Vec2 at(const std::vector<Piece>& pieces, const SeamRun& side, const EdgePoint& end) {
    const auto piece = std::ranges::find(pieces, side.piece, &Piece::id);
    REQUIRE(piece != pieces.end());
    const auto node = std::ranges::find(piece->outline, end.edge, &Node::id);
    REQUIRE(node != piece->outline.end());
    const auto i = static_cast<std::size_t>(node - piece->outline.begin());
    const Vec2 p = end.fraction == 0.0 ? node->position
                                       : piece->outline[(i + 1) % piece->outline.size()].position;
    return p - outline_bounds(*piece).low;
}

double off(Vec2 p, const nlohmann::json& want) {
    return std::hypot(p.x - want.at(0).get<double>(), p.y - want.at(1).get<double>());
}

} // namespace

TEST_CASE("FR-IMP-06, NFR-QUAL-06: GarmentCode files give their panels, darts and seams") {
    // M5 criterion C8, against tests/corpus/sources/measure_garmentcode.py.
    int files = 0;
    for (const auto& entry : std::filesystem::directory_iterator(FUAIL_GARMENTCODE_CORPUS_DIR)) {
        const std::string name = entry.path().filename().string();
        const std::size_t tail = name.find("_specification.json");
        if (tail == std::string::npos) {
            continue;
        }
        CAPTURE(name);
        ++files;
        const nlohmann::json expect = nlohmann::json::parse(
            read_file(entry.path().parent_path() / (name.substr(0, tail) + ".expect.json")));
        const GarmentCodeImport r = must_import(read_file(entry.path()));
        CHECK(r.warnings.empty());
        CHECK(r.units_from_file);
        const double worst = test::check_corpus_pieces(r.pieces, expect);
        std::size_t darts = 0;
        for (const Piece& p : r.pieces) {
            darts += p.darts.size();
        }
        CHECK(darts == expect.at("darts").get<std::size_t>());
        const nlohmann::json& seams = expect.at("seams");
        REQUIRE(r.seams.size() == seams.size());
        double out = 0.0;
        for (std::size_t i = 0; i < seams.size(); ++i) {
            const nlohmann::json& want = seams[i];
            const SeamRun& a = r.seams[i].a.at(0);
            const SeamRun& b = r.seams[i].b.at(0);
            CAPTURE(want.dump());
            CHECK(a.piece == named(r.pieces, want.at("a").get<std::string>()).id);
            CHECK(b.piece == named(r.pieces, want.at("b").get<std::string>()).id);
            // The four ends, each in the order the seam pairs them; the whole seam may run
            // either way.
            Vec2 a0 = at(r.pieces, a, a.from);
            Vec2 a1 = at(r.pieces, a, a.to);
            Vec2 b0 = at(r.pieces, b, b.from);
            Vec2 b1 = at(r.pieces, b, b.to);
            if (a.reversed) {
                std::swap(a0, a1);
            }
            if (b.reversed) {
                std::swap(b0, b1);
            }
            if (off(a0, want.at("a_from")) > off(a1, want.at("a_from"))) {
                std::swap(a0, a1);
                std::swap(b0, b1);
            }
            if (!want.at("clear").get<bool>() &&
                off(b0, want.at("b_from")) > off(b1, want.at("b_from"))) {
                std::swap(b0, b1); // the file's placement does not say which way it goes
            }
            out = std::max({out, off(a0, want.at("a_from")), off(a1, want.at("a_to")),
                            off(b0, want.at("b_from")), off(b1, want.at("b_to"))});
            CHECK(off(b0, want.at("b_from")) < 0.5);
        }
        CHECK(out < 0.5);
        MESSAGE(name << ": " << r.pieces.size() << " pieces, " << darts << " darts, "
                     << r.seams.size() << " seams, largest error " << std::max(worst, out)
                     << " mm");
    }
    CHECK(files == 4);
}

TEST_CASE("FR-IMP-06: each kind of GarmentCode curve bulges the way the file says") {
    // The first edge runs along the bottom, left to right: its right is below the panel.
    const auto area = [](const std::string& curvature,
                         const std::string& properties = R"({"units_in_meter": 100})") {
        const GarmentCodeImport r =
            must_import(rectangle(R"(, "curvature": )" + curvature, "", properties));
        return signed_area(r.pieces.at(0).outline) - 20000.0;
    };
    // A parabola encloses two thirds of its control triangle's half: 100 mm wide, 50 mm high.
    const double hollow = -100.0 * 50.0 / 3.0;
    CHECK(area(R"({"type": "quadratic", "params": [[0.5, 0.5]]})") == doctest::Approx(hollow));
    CHECK(area("[0.5, 0.5]") == doctest::Approx(hollow)); // the older form
    CHECK(area(R"([5, 5])", R"({"units_in_meter": 100, "curvature_coords": "absolute"})") ==
          doctest::Approx(hollow));
    CHECK(area(R"({"type": "cubic", "params": [[0.25, -0.1], [0.75, -0.1]]})") > 0.0);
    const double half_circle = 0.5 * std::numbers::pi * 50.0 * 50.0;
    CHECK(area(R"({"type": "circle", "params": [5, 0, 1]})") ==
          doctest::Approx(half_circle).epsilon(1e-4));
    CHECK(area(R"({"type": "circle", "params": [5, false, false]})") ==
          doctest::Approx(-half_circle).epsilon(1e-4));
    // Radius 60 mm: the small segment, and the rest of the circle.
    const double angle = 2.0 * std::asin(50.0 / 60.0);
    const double segment = 0.5 * 3600.0 * (angle - std::sin(angle));
    CHECK(area(R"({"type": "circle", "params": [6, 0, 1]})") ==
          doctest::Approx(segment).epsilon(1e-4));
    CHECK(area(R"({"type": "circle", "params": [6, 1, 1]})") ==
          doctest::Approx(std::numbers::pi * 3600.0 - segment).epsilon(1e-4));
}

TEST_CASE("FR-IMP-06: units, clockwise panels and right_wrong stitches") {
    const GarmentCodeImport metres = must_import(rectangle("", "", R"({"units_in_meter": 1000})"));
    CHECK(outline_bounds(metres.pieces[0]).high.x == doctest::Approx(10.0));
    CHECK(metres.pieces[0].name == "left front");
    const GarmentCodeImport unsaid = must_import(rectangle("", "", "{}"));
    CHECK_FALSE(unsaid.units_from_file);
    REQUIRE(unsaid.warnings.size() == 1);
    CHECK(unsaid.warnings[0].key == "garmentcode.warning.units");
    CHECK(outline_bounds(unsaid.pieces[0]).high.x == doctest::Approx(100.0));

    // Two rectangles sewn along their x = 10 edges, the second one gone round clockwise or not.
    const auto pair = [](bool clockwise, bool right_wrong) {
        const std::string second = clockwise ? R"([{"endpoints": [0,3]}, {"endpoints": [3,2]},
                {"endpoints": [2,1]}, {"endpoints": [1,0]}])"
                                             : R"([{"endpoints": [0,1]}, {"endpoints": [1,2]},
                {"endpoints": [2,3]}, {"endpoints": [3,0]}])";
        const std::string corners = R"("vertices": [[0,0],[10,0],[10,20],[0,20]], "edges": )";
        return must_import(
            R"({"pattern": {"panels": {"a": {)" + corners +
            R"([{"endpoints": [0,1]}, {"endpoints": [1,2]}, {"endpoints": [2,3]},
                {"endpoints": [3,0]}]}, "b": {)" +
            corners + second +
            R"(}}, "stitches": [[{"panel": "a", "edge": 1}, {"panel": "b", "edge": )" +
            (clockwise ? "2" : "1") + "}" + (right_wrong ? R"(, "right_wrong")" : "") +
            R"(]]}, "properties": {"units_in_meter": 100}})");
    };
    const auto together = [](const GarmentCodeImport& r) { // the bottom ends meet
        REQUIRE(r.seams.size() == 1);
        CHECK(signed_area(r.pieces[1].outline) > 0.0);
        const SeamRun& a = r.seams[0].a.at(0);
        const SeamRun& b = r.seams[0].b.at(0);
        const double ya = at(r.pieces, a, a.reversed ? a.to : a.from).y;
        const double yb = at(r.pieces, b, b.reversed ? b.to : b.from).y;
        return std::abs(ya - yb) < 1.0;
    };
    // End to start, as the edges run in the file.
    CHECK_FALSE(together(pair(false, false)));
    CHECK(together(pair(false, true)));
    CHECK(together(pair(true, false)));
    CHECK_FALSE(together(pair(true, true)));
}

TEST_CASE("NFR-QUAL-05: a damaged GarmentCode file is refused or read with a warning") {
    CHECK(import_error("") == "garmentcode.error.json");
    CHECK(import_error("{\"pattern\":") == "garmentcode.error.json");
    CHECK(import_error("[1, 2]") == "garmentcode.error.not_pattern");
    CHECK(import_error(R"({"pattern": {"panels": []}})") == "garmentcode.error.not_pattern");
    CHECK(import_error(R"({"pattern": {"panels": {}}})") == "garmentcode.error.empty");
    // One panel whose edges do not close, and stitches to panels and edges that are not there.
    const std::string bad = R"({"pattern": {"panels": {
        "good": {"vertices": [[0,0],[10,0],[10,20]],
                 "edges": [{"endpoints": [0,1]}, {"endpoints": [1,2]}, {"endpoints": [2,0]}]},
        "open": {"vertices": [[0,0],[10,0],[10,20]],
                 "edges": [{"endpoints": [0,1]}, {"endpoints": [1,2]}]}},
        "stitches": [[{"panel": "good", "edge": 0}, {"panel": "open", "edge": 0}],
                     [{"panel": "good", "edge": 9}, {"panel": "good", "edge": 1}],
                     [{"panel": "good", "edge": 1}, {"panel": "good", "edge": 1}], 5]},
        "properties": {"units_in_meter": 100}})";
    const GarmentCodeImport r = must_import(bad);
    CHECK(r.pieces.size() == 1);
    CHECK(r.seams.empty());
    REQUIRE(r.warnings.size() == 2);
    CHECK(r.warnings[0].key == "garmentcode.warning.panel");
    CHECK(r.warnings[0].args.at(0).second == "open");
    CHECK(r.warnings[1].key == "garmentcode.warning.stitches");
    CHECK(r.warnings[1].args.at(0).second == "4");
}

TEST_CASE("NFR-QUAL-05: 10,000 mutated GarmentCode files never crash the importer") {
    // M5 criterion C21 for JSON. Whatever is accepted must be a valid pattern.
    std::vector<std::string> seeds{
        rectangle(R"(, "curvature": {"type": "circle", "params": [6, 0, 1]})"),
        rectangle(R"(, "curvature": [0.5, 0.5])", "", "{}")};
    for (const auto& entry : std::filesystem::directory_iterator(FUAIL_GARMENTCODE_CORPUS_DIR)) {
        if (entry.path().filename().string().ends_with("_specification.json")) {
            seeds.push_back(read_file(entry.path()));
        }
    }
    fuzz::Mutator mutator(20261224);
    int accepted = 0;
    for (int i = 0; i < 10000; ++i) {
        UuidSource ids(static_cast<std::uint64_t>(i));
        Message error;
        const std::optional<GarmentCodeImport> read =
            import_garmentcode(mutator.next(seeds), ids, error);
        if (read) {
            ++accepted;
            Project all;
            all.pieces = read->pieces;
            all.seams = read->seams;
            CHECK_FALSE(read->pieces.empty());
            CHECK_FALSE(validate(all).has_value());
        } else {
            CHECK_FALSE(error.key.empty());
        }
    }
    CHECK(accepted > 100); // the mutations reach past the JSON reader
    MESSAGE("accepted " << accepted << " of 10000 mutated files");
}
