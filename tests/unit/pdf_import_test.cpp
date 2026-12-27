#include "../fuzz/mutator.hpp"
#include "corpus_check.hpp"

#include <fuail/core/geometry.hpp>
#include <fuail/core/pattern_import.hpp>
#include <fuail/core/pattern_pdf.hpp>
#include <fuail/core/pdf_import.hpp>

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <miniz.h>
#include <optional>
#include <string>
#include <vector>

using namespace fuail;
using namespace fuail::pattern;
using io::pdf::Choice;
using io::pdf::Drawing;
using io::pdf::Pages;

namespace {

constexpr double pt = 25.4 / 72.0; // mm

std::string read_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

std::string stream(const std::string& body, const std::string& entries = "") {
    return "<</Length " + std::to_string(body.size()) + entries + ">>stream\n" + body +
           "\nendstream";
}

// A file of the pages' contents, each page 600 by 800 points unless `page` says otherwise.
// `more`: further objects, from number 100.
std::string pdf(const std::vector<std::string>& contents, const std::string& page = "",
                const std::string& more = "", const std::string& catalogue = "") {
    std::string kids;
    std::string objects;
    for (std::size_t i = 0; i < contents.size(); ++i) {
        const std::string number = std::to_string(10 + 2 * i);
        const std::string inside = std::to_string(11 + 2 * i);
        kids += number + " 0 R ";
        objects += number + " 0 obj<</Type/Page/Parent 2 0 R/Contents " + inside + " 0 R" + page +
                   ">>endobj\n" + inside + " 0 obj" + stream(contents[i]) + "endobj\n";
    }
    return "%PDF-1.7\n1 0 obj<</Type/Catalog/Pages 2 0 R" + catalogue + ">>endobj\n" +
           "2 0 obj<</Type/Pages/MediaBox[0 0 600 800]/Count " + std::to_string(contents.size()) +
           "/Kids[" + kids + "]>>endobj\n" + objects + more + "trailer<</Root 1 0 R>>\n%%EOF";
}

Drawing must_read(const std::string& bytes) {
    Message error;
    std::optional<Drawing> r = io::pdf::read(bytes, error);
    REQUIRE_MESSAGE(r.has_value(), error.key);
    return *std::move(r);
}

std::string read_error(const std::string& bytes) {
    Message error;
    CHECK_FALSE(io::pdf::read(bytes, error).has_value());
    return error.key;
}

std::vector<Piece> pieces_of(const Drawing& drawing, const Choice& choice) {
    UuidSource ids(1);
    Message error;
    const std::optional<io::pdf::Pieces> r = io::pdf::to_pieces(drawing, choice, ids, error);
    REQUIRE_MESSAGE(r.has_value(), error.key);
    return r->pieces;
}

std::vector<Piece> pieces_of(const Drawing& drawing) {
    return pieces_of(drawing, io::pdf::usual_choice(drawing));
}

Piece piece(std::uint64_t seed, const std::vector<Vec2>& corners) {
    UuidSource ids(seed);
    Piece out;
    out.id = ids.next();
    out.name = "Panel";
    for (const Vec2 p : corners) {
        Node n;
        n.id = ids.next();
        n.position = p;
        out.outline.push_back(n);
    }
    return out;
}

} // namespace

TEST_CASE("FR-IMP-04, NFR-QUAL-06: PDFs from pattern and drawing programs keep their size") {
    // M5 criterion C7: files by Inkscape and Valentina, single sheets and tiled on A4.
    int files = 0;
    for (const auto& entry : std::filesystem::directory_iterator(FUAIL_PDF_CORPUS_DIR)) {
        if (entry.path().extension() != ".pdf") {
            continue;
        }
        ++files;
        const std::string name = entry.path().filename().string();
        CAPTURE(name);
        std::filesystem::path sidecar = entry.path();
        sidecar.replace_extension(".expect.json");
        const Drawing drawing = must_read(read_file(entry.path()));
        CHECK(drawing.joined.has_value() == (drawing.pages.size() > 1));
        const std::vector<Piece> pieces = pieces_of(drawing);
        const double worst =
            test::check_corpus_pieces(pieces, nlohmann::json::parse(read_file(sidecar)));
        MESSAGE(name << ": " << drawing.pages.size() << " pages, " << pieces.size()
                     << " pieces, largest error " << worst << " mm");
    }
    CHECK(files == 9);
}

TEST_CASE("FR-IMP-04: a paper pattern printed by the app on A4 and A3 comes back whole") {
    // M5 criterion C7. The second piece is inside one page: only the marks join it on.
    Project project;
    project.pieces = {piece(1, {{0, 0}, {520, 30}, {560, 700}, {260, 640}, {20, 710}}),
                      piece(2, {{0, 0}, {60, 0}, {50, 90}})};
    project.pieces[0].outline[1].segment = SegmentKind::cubic;
    project.pieces[0].outline[1].handle_out = {620, 250};
    project.pieces[0].outline[1].handle_in = {480, 500};
    for (const io::Paper paper : {io::Paper::a4, io::Paper::a3}) {
        Message error;
        io::PatternPdfOptions options;
        options.paper = paper;
        const std::optional<io::PatternPdf> made = io::export_pattern_pdf(project, options, error);
        REQUIRE(made);
        const Drawing drawing = must_read(made->bytes);
        REQUIRE(drawing.joined);
        CHECK_FALSE((*drawing.joined)[0]); // the page of instructions
        CHECK(std::ranges::count_if(*drawing.joined, [](const auto& p) { return !p; }) == 1);
        const std::vector<Piece> back = pieces_of(drawing);
        REQUIRE(back.size() == 2);
        for (std::size_t i = 0; i < 2; ++i) {
            const auto same = std::ranges::min_element(back, {}, [&](const Piece& p) {
                return std::abs(signed_area(p.outline) - signed_area(project.pieces[i].outline));
            });
            CHECK(same->outline.size() == project.pieces[i].outline.size());
            CHECK(signed_area(same->outline) ==
                  doctest::Approx(signed_area(project.pieces[i].outline)).epsilon(1e-5));
            CHECK(std::abs(loop_length(same->outline) - loop_length(project.pieces[i].outline)) <
                  0.01);
        }
    }
}

TEST_CASE("FR-IMP-04: one size is chosen from a nested pattern by its layer, colour or dash") {
    const std::string more =
        "100 0 obj<</Type/OCG/Name(Size 10)>>endobj\n"
        "101 0 obj<</Type/OCG/Name<FEFF00530069007A0065002000310032>>>endobj\n" // UTF-16
        "102 0 obj<</Type/OCG/Name(Notes)>>endobj\n";
    const std::string page = "/Resources<</Properties<</A 100 0 R/B 101 0 R/C 102 0 R>>>>";
    const Drawing drawing = must_read(
        pdf({"/OC /A BDC 100 100 200 300 re S EMC /OC /B BDC 1 0 0 RG 90 90 220 330 re S EMC "
             "[6 3] 0 d 80 80 240 360 re S [] 0 d 0 0 1 RG 70 70 260 390 re S "
             "/OC /C BDC 300 300 100 100 re S EMC 0.5 g 10 10 20 20 re f"},
            page, more, "/OCProperties<</OCGs[100 0 R 101 0 R 102 0 R]/D<</OFF[102 0 R]>>>>"));
    REQUIRE(drawing.kinds.size() == 6);
    CHECK(drawing.kinds[0].layer == "Size 10");
    CHECK(drawing.kinds[1].layer == "Size 12");
    CHECK_FALSE(drawing.kinds[4].shown);
    CHECK(drawing.kinds[5].filled);
    const i18n::Translator tr;
    CHECK(io::pdf::describe(drawing.kinds[0], tr) == "Layer “Size 10”: Black, solid, 0.35 mm (1)");
    CHECK(io::pdf::describe(drawing.kinds[2], tr) == "Red, dashed, 0.35 mm (1)");
    CHECK(io::pdf::describe(drawing.kinds[3], tr) == "Blue, solid, 0.35 mm (1)");
    CHECK(io::pdf::describe(drawing.kinds[5], tr) == "Grey filled shapes (1)");
    Choice choice = io::pdf::usual_choice(drawing);
    CHECK(choice.kinds == std::vector<bool>{true, true, true, true, false, false});
    for (std::size_t i = 0; i < 4; ++i) {
        choice.kinds.assign(6, false);
        choice.kinds[i] = true;
        const std::vector<Piece> pieces = pieces_of(drawing, choice);
        REQUIRE(pieces.size() == 1);
        const double width = 200.0 + 20.0 * static_cast<double>(i);
        const double height = 300.0 + 30.0 * static_cast<double>(i);
        CHECK(signed_area(pieces[0].outline) == doctest::Approx(width * height * pt * pt));
        CHECK(pieces[0].internals.empty());
    }
}

TEST_CASE("FR-IMP-04: an outline drawn as loose lines, or cut at the edges of pages, is joined") {
    // Four lines in no order, two of them backwards, and a curve in two parts.
    const std::vector<Piece> loose = pieces_of(must_read(
        pdf({"100 100 m 300 100 l S 300 400 m 300 100 l S 100 400 m 100 100 l S "
             "100 400 m 100 500 200 500 200 450 c S 300 400 m 300 450 200 400 200 450 c S"})));
    REQUIRE(loose.size() == 1);
    CHECK(loose[0].outline.size() == 5);

    // A rectangle of 900 x 300 points over two pages, cut where the pages meet. Nothing is on
    // both, so the pages are set out by hand: 20 points of margin on every side.
    const Drawing cut = must_read(pdf(
        {"580 100 m 100 100 l 100 400 l 580 400 l S", "20 100 m 440 100 l 440 400 l 20 400 l S"}));
    CHECK_FALSE(cut.joined.has_value());
    Choice choice = io::pdf::usual_choice(cut);
    CHECK(choice.pages == Pages::apart);
    UuidSource ids(1);
    Message error;
    CHECK_FALSE(io::pdf::to_pieces(cut, choice, ids, error).has_value()); // two open halves
    choice.pages = Pages::by_hand;
    choice.grid = {.first_page = 0, .columns = 2, .down_first = false, .overlap = {40 * pt, 0.0}};
    const std::vector<Piece> whole = pieces_of(cut, choice);
    REQUIRE(whole.size() == 1);
    CHECK(signed_area(whole[0].outline) == doctest::Approx(900 * 300 * pt * pt).epsilon(1e-6));
}

TEST_CASE("FR-IMP-04: pages set out by hand go across or down from the page chosen") {
    std::vector<std::string> contents;
    for (int i = 0; i < 5; ++i) { // a square, larger on each page
        const std::string side = std::to_string(100 + 10 * i);
        contents.push_back("100 100 " + side + " " + side + " re S");
    }
    const Drawing drawing = must_read(pdf(contents));
    Choice choice = io::pdf::usual_choice(drawing);
    choice.pages = Pages::by_hand;
    choice.grid = {.first_page = 1, .columns = 2};
    for (const bool down : {false, true}) {
        choice.grid.down_first = down;
        std::vector<Piece> pieces = pieces_of(drawing, choice);
        REQUIRE(pieces.size() == 4);
        std::ranges::sort(pieces, {}, [](const Piece& p) { return signed_area(p.outline); });
        const Vec2 step = outline_bounds(pieces[1]).low - outline_bounds(pieces[0]).low;
        CHECK(step.x == doctest::Approx(down ? 0.0 : 600 * pt));
        CHECK(step.y == doctest::Approx(down ? -800 * pt : 0.0));
        const Vec2 last = outline_bounds(pieces[3]).low - outline_bounds(pieces[0]).low;
        CHECK(last.x == doctest::Approx(600 * pt));
        CHECK(last.y == doctest::Approx(-800 * pt));
    }
}

TEST_CASE("FR-IMP-04: page size, rotation, units, forms and packed streams are followed") {
    const auto bounds = [](const std::string& bytes) {
        const std::vector<Piece> pieces = pieces_of(must_read(bytes));
        REQUIRE(pieces.size() == 1);
        const Extent box = outline_bounds(pieces[0]);
        return (1.0 / pt) * (box.high - box.low);
    };
    const std::string wide = "100 100 200 50 re S";
    CHECK(bounds(pdf({wide})).x == doctest::Approx(200.0));
    CHECK(bounds(pdf({wide}, "/Rotate 90")).x == doctest::Approx(50.0));
    CHECK(bounds(pdf({wide}, "/Rotate -90")).y == doctest::Approx(200.0));
    CHECK(bounds(pdf({wide}, "/UserUnit 10")).x == doctest::Approx(2000.0));
    CHECK(bounds(pdf({"q 2 0 0 3 0 0 cm 50 50 100 20 re S Q 5000 5000 10 10 re S"})).y ==
          doctest::Approx(60.0)); // the second is off the page
    // A page turned by a quarter: up becomes right.
    const Drawing turned = must_read(pdf({"100 100 m 100 300 l S"}, "/Rotate 90"));
    CHECK(turned.pages[0].width == doctest::Approx(800 * pt));
    CHECK(turned.pages[0].paths[0].parts[0].segments[0].p3.x == doctest::Approx(300 * pt));

    // A form with a matrix, inside a content stream packed twice.
    const std::string content = "q 1 0 0 1 100 100 cm /Fm Do Q (not ) S) Tj BI /W 1 ID x S EI\n";
    mz_ulong size = mz_compressBound(static_cast<mz_ulong>(content.size()));
    std::string packed(size, '\0');
    REQUIRE(mz_compress(reinterpret_cast<unsigned char*>(packed.data()), &size,
                        reinterpret_cast<const unsigned char*>(content.data()),
                        static_cast<mz_ulong>(content.size())) == MZ_OK);
    packed.resize(size);
    std::string hex;
    for (const char c : packed) {
        constexpr const char* digits = "0123456789ABCDEF";
        hex += digits[(static_cast<unsigned char>(c) >> 4) & 0xF];
        hex += digits[static_cast<unsigned char>(c) & 0xF];
    }
    const std::string file =
        "%PDF-1.7\n1 0 obj<</Type/Catalog/Pages 2 0 R>>endobj\n"
        "2 0 obj<</Type/Pages/Kids[3 0 R]/MediaBox[0 0 600 800]>>endobj\n"
        "3 0 obj<</Type/Page/Contents[4 0 R]/Resources<</XObject<</Fm 5 0 R>>>>>>endobj\n"
        "4 0 obj" +
        stream(hex + ">", "/Filter[/ASCIIHexDecode/FlateDecode]") + "endobj\n5 0 obj" +
        stream("0 0 100 100 re S", "/Type/XObject/Subtype/Form/Matrix[0.5 0 0 2 0 0]") + "endobj\n";
    CHECK(bounds(file).x == doctest::Approx(50.0));
    CHECK(bounds(file).y == doctest::Approx(200.0));

    // An update at the end of the file replaces the page's contents.
    CHECK(bounds(pdf({wide}) + "\n11 0 obj" + stream("100 100 300 50 re S") +
                 "endobj\ntrailer<</Root 1 0 R>>")
              .x == doctest::Approx(300.0));
}

TEST_CASE("NFR-QUAL-05: a PDF that cannot be used is refused with its reason") {
    CHECK(read_error("") == "pdf_import.error.not_pdf");
    CHECK(read_error("GIF89a") == "pdf_import.error.not_pdf");
    CHECK(read_error("%PDF-1.7\n") == "pdf_import.error.no_lines");
    CHECK(read_error(pdf({"BT (only words) Tj ET"})) == "pdf_import.error.no_lines");
    CHECK(read_error(pdf({"0 0 10 10 re S"}) + "\ntrailer<</Root 1 0 R/Encrypt 9 0 R>>") ==
          "pdf_import.error.locked");
    // Pages and forms that hold themselves.
    CHECK(read_error("%PDF-1.7\n1 0 obj<</Type/Catalog/Pages 2 0 R>>endobj\n"
                     "2 0 obj<</Type/Pages/Kids[2 0 R 2 0 R]>>endobj") ==
          "pdf_import.error.no_lines");
    const Drawing loop = must_read(
        pdf({"/F Do 10 10 50 50 re S"}, "/Resources<</XObject<</F 100 0 R>>>>",
            "100 0 obj" + stream("/F Do", "/Subtype/Form/Resources<</XObject<</F 100 0 R>>>>") +
                "endobj\n"));
    CHECK(loop.kinds.size() == 1);
    // No line closes.
    UuidSource ids(1);
    Message error;
    const Drawing line = must_read(pdf({"10 10 m 50 50 l S"}));
    CHECK_FALSE(io::pdf::to_pieces(line, io::pdf::usual_choice(line), ids, error).has_value());
    CHECK(error.key == "pdf_import.error.no_pieces");
}

TEST_CASE("FR-IMP-04: an outline drawn twice, or alike on two pages, is no frame") {
    const std::string outline = "100 100 200 300 re S ";
    const auto pieces = [](const Drawing& drawing) {
        UuidSource ids(1);
        Message error;
        const auto read = io::pdf::to_pieces(drawing, io::pdf::usual_choice(drawing), ids, error);
        REQUIRE_MESSAGE(read, error.key);
        return read->pieces.size();
    };
    CHECK(pieces(must_read(pdf({outline + outline}))) == 1);
    CHECK(pieces(must_read(pdf({outline + outline + "350 100 100 100 re S"}))) == 2);
    CHECK(pieces(must_read(pdf({outline, outline + "350 100 100 100 re S"}))) == 3);
    // On three pages it is one.
    CHECK(pieces(must_read(pdf({outline, outline, outline + "350 100 100 100 re S"}))) == 1);
}

TEST_CASE("NFR-QUAL-05: small PDFs made to take long or fill the memory are read or refused soon") {
    const auto packed = [](const std::string& text) {
        mz_ulong size = mz_compressBound(static_cast<mz_ulong>(text.size()));
        std::string out(size, '\0');
        REQUIRE(mz_compress(reinterpret_cast<unsigned char*>(out.data()), &size,
                            reinterpret_cast<const unsigned char*>(text.data()),
                            static_cast<mz_ulong>(text.size())) == MZ_OK);
        out.resize(size);
        return out;
    };
    const auto repeated = [](const std::string& text, int times) {
        std::string out;
        for (int i = 0; i < times; ++i) {
            out += text;
        }
        return out;
    };
    std::string index;
    for (int i = 0; i < 200; ++i) {
        index += std::to_string(1000 + i) + " 0 ";
    }
    std::string fan;
    for (int i = 0; i < 40'000; ++i) {
        fan +=
            "300 400 m " + std::to_string(i % 600) + " " + std::to_string(401 + i / 600) + " l S ";
    }
    std::vector<std::string> pages;
    for (int i = 0; i < 1500; ++i) {
        pages.emplace_back(i % 2 == 0 ? "480 100 100 100 re S" : "5 100 100 100 re S");
    }
    const std::string zeros = packed(packed(std::string(50'000'000, '\0')));
    const std::map<std::string, std::string> files{
        {"objects that share their text",
         pdf({"0 0 100 100 re S"}, "",
             "5 0 obj" +
                 stream(packed(index + "[" + repeated("0 ", 100'000) + "]"),
                        "/Type/ObjStm/Filter/FlateDecode/N 200/First " +
                            std::to_string(index.size())) +
                 "endobj\n")},
        {"an array of ten million numbers",
         pdf({"0 0 100 100 re S"}, "/Contents 100 0 R",
             "100 0 obj" +
                 stream(packed("[" + repeated("0 ", 10'000'000) + "] pop 0 0 100 100 re S"),
                        "/Filter/FlateDecode") +
                 "endobj\n")},
        {"nothing but trailers", "%PDF-1.7\n" + repeated("trailer[", 20'000)},
        {"many lines from one point", pdf({fan})},
        {"many pages", pdf(pages)},
        {"one stream many times over",
         pdf({"0 0 100 100 re S"}, "/Contents[" + repeated("100 0 R ", 50) + "]",
             "100 0 obj" + stream(zeros, "/Filter[/FlateDecode/FlateDecode]") + "endobj\n")},
    };
    for (const auto& [name, bytes] : files) {
        CAPTURE(name);
        const auto start = std::chrono::steady_clock::now();
        UuidSource ids(1);
        Message error;
        const bool read = io::import_pattern("x.pdf", bytes, ids, error).has_value();
        CHECK(read == error.key.empty());
        // Seconds at the most; a slow build machine gets more.
        CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(20));
    }
}

TEST_CASE("NFR-QUAL-05: 10,000 mutated PDFs never crash the importer") {
    // M5 criterion C21 for PDFs. Whatever is accepted must be a valid pattern.
    std::vector<std::string> seeds{
        pdf({"100 100 200 300 re S 50 50 m 60 700 l 300 700 l h S",
             "20 100 m 440 100 l 440 400 l 20 400 l S"}),
        pdf({"/OC /A BDC q 1 0 0 1 9 9 cm /F Do Q EMC [3 1] 0 d 1 0 0 RG 9 9 99 99 re S"},
            "/Rotate 90/Resources<</Properties<</A 101 0 R>>/XObject<</F 100 0 R>>>>",
            "100 0 obj" + stream("0 0 99 99 re S", "/Subtype/Form") +
                "endobj\n101 0 obj<</Type/OCG/Name(Size)>>endobj\n")};
    for (const auto& entry : std::filesystem::directory_iterator(FUAIL_PDF_CORPUS_DIR)) {
        if (entry.path().extension() == ".pdf" && entry.file_size() < 5000) {
            seeds.push_back(read_file(entry.path()));
        }
    }
    fuzz::Mutator mutator(20261225);
    int accepted = 0;
    for (int i = 0; i < 10000; ++i) {
        UuidSource ids(static_cast<std::uint64_t>(i));
        Message error;
        const std::optional<io::PatternImport> read =
            io::import_pattern("x.pdf", mutator.next(seeds), ids, error);
        if (read) {
            ++accepted;
            CHECK_FALSE(read->pieces.empty());
            Project all;
            all.pieces = read->pieces;
            CHECK_FALSE(validate(all).has_value());
        } else {
            CHECK_FALSE(error.key.empty());
        }
    }
    CHECK(accepted > 1000); // a damaged file is read as far as it goes
    MESSAGE("accepted " << accepted << " of 10000 mutated files");
}
