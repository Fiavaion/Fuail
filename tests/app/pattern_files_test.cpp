// Patterns in and out of the app, and pictures behind the pattern (FR-IMP-01, 02, 07, FR-EXP-05,
// 06; M5 criterion C22).
#include "editor/editor.hpp"
#include "editor/pattern_files.hpp"

#include <fuail/core/geometry.hpp>
#include <fuail/core/image.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <string>
#include <vector>

using namespace fuail;
using namespace fuail::app::editor;

namespace {

std::string work_path(const char* name) {
    return (std::filesystem::path(FUAIL_TEST_WORK_DIR) / name).string();
}

std::string written(const char* name, const std::string& text) {
    std::string path = work_path(name);
    std::ofstream(path, std::ios::binary) << text;
    return path;
}

std::string contents(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

Editor make_editor() {
    Editor e;
    e.view().set_canvas({0.0, 0.0}, {800.0, 600.0});
    e.view().reset({250.0, 250.0}, 1.0);
    return e;
}

// A 200 x 300 px rectangle with no unit, so its size is a guess.
const std::string plain_svg = "<svg xmlns=\"http://www.w3.org/2000/svg\"><path id=\"front\" "
                              "d=\"M0 0H200V300H0Z\" fill=\"none\" stroke=\"black\"/></svg>";

Image grey(std::uint32_t width, std::uint32_t height) {
    return {width, height, std::vector<std::uint8_t>(std::size_t{4} * width * height, 0x80)};
}

struct Box {
    Vec2 lo{1e9, 1e9};
    Vec2 hi{-1e9, -1e9};
};

Box box_of(const pattern::Piece& piece) {
    Box b;
    for (const pattern::Node& n : piece.outline) {
        b.lo = {std::min(b.lo.x, n.position.x), std::min(b.lo.y, n.position.y)};
        b.hi = {std::max(b.hi.x, n.position.x), std::max(b.hi.y, n.position.y)};
    }
    return b;
}

} // namespace

TEST_CASE("FR-IMP-06 M5-C8: a GarmentCode file brings its pieces and its sewing in one step") {
    Message error;
    const std::optional<PatternDraft> draft = PatternDraft::read(
        FUAIL_GARMENTCODE_CORPUS_DIR "/shirt_mean_specification.json", i18n::Language::en, error);
    REQUIRE(draft);
    CHECK(draft->scale_from_file());
    Editor e = make_editor();
    REQUIRE(e.add_pattern(draft->pieces(), {}, draft->seams()));
    CHECK(e.project().pieces.size() == 8);
    CHECK(e.project().seams.size() == 18);
    REQUIRE(e.undo());
    CHECK(e.project().pieces.empty());
    CHECK(e.project().seams.empty());
}

TEST_CASE("FR-IMP-04 M5-C7: one kind of line and another page layout are chosen from a PDF") {
    Message error;
    const i18n::Language en = i18n::Language::en;
    std::optional<PatternDraft> draft =
        PatternDraft::read(FUAIL_PDF_CORPUS_DIR "/valentina_multi_inch_tiled_a4.pdf", en, error);
    REQUIRE(draft);
    REQUIRE(draft->pdf() != nullptr);
    CHECK(draft->scale_from_file());
    CHECK(draft->pieces().size() == 3);
    CHECK(draft->choice().pages == io::pdf::Pages::joined);
    const io::pdf::Choice usual = draft->choice();

    // With no kind of line chosen there is nothing to bring in, and the dialog can go on.
    io::pdf::Choice choice = usual;
    choice.kinds.assign(choice.kinds.size(), false);
    CHECK_FALSE(draft->choose(choice, en, error));
    CHECK(error.key == "pdf_import.error.no_pieces");
    CHECK(draft->pieces().empty());

    // A size typed for one choice does not carry over to the next.
    REQUIRE(draft->choose(usual, en, error));
    REQUIRE(draft->pieces().size() == 3);
    const double own_size = draft->high().x - draft->low().x;
    REQUIRE(draft->set_distance(2.0 * draft->distance_mm()));
    choice = usual;
    choice.pages = io::pdf::Pages::by_hand;
    choice.grid = {0, 5, false, {}};
    (void)draft->choose(choice, en, error);
    CHECK(draft->choice().grid.columns == 5);
    REQUIRE(draft->choose(usual, en, error));
    CHECK(draft->high().x - draft->low().x == doctest::Approx(own_size));
    Editor e = make_editor();
    REQUIRE(e.add_pattern(draft->pieces()));
    CHECK(e.project().pieces.size() == 3);
}

TEST_CASE("FR-IMP-01 M5-C22: an SVG of unknown size is resized by a distance the student knows, "
          "then added as one undoable step") {
    Message error;
    std::optional<PatternDraft> draft =
        PatternDraft::read(written("plain.svg", plain_svg), i18n::Language::en, error);
    REQUIRE(draft);
    CHECK_FALSE(draft->scale_from_file());
    CHECK(draft->end(0).x < draft->end(1).x);

    // Two clicks near the ends of the left edge, which is really 450 mm long.
    const Vec2 lo = draft->low();
    const Vec2 hi = draft->high();
    draft->pick(0, {lo.x + 3.0, lo.y - 2.0});
    draft->pick(1, {lo.x - 1.0, hi.y + 4.0});
    CHECK(draft->distance_mm() == doctest::Approx(hi.y - lo.y));
    CHECK_FALSE(draft->set_distance(0.0));
    REQUIRE(draft->set_distance(450.0));
    CHECK(draft->distance_mm() == doctest::Approx(450.0));
    CHECK(draft->high().x - draft->low().x == doctest::Approx(300.0));

    // Stepping goes round every corner and back.
    const Vec2 before = draft->end(0);
    draft->step(0, false);
    CHECK(draft->end(0) != before);
    draft->step(0, true);
    CHECK(draft->end(0) == before);
    for (int i = 0; i < 4; ++i) {
        draft->step(0, true);
    }
    CHECK(draft->end(0) == before);

    Editor e = make_editor();
    REQUIRE(e.add_pattern(draft->pieces()));
    REQUIRE(e.project().pieces.size() == 1);
    CHECK(box_of(e.project().pieces[0]).hi.x - box_of(e.project().pieces[0]).lo.x ==
          doctest::Approx(300.0));

    // A second import lies clear of the first.
    std::optional<PatternDraft> again =
        PatternDraft::read(work_path("plain.svg"), i18n::Language::en, error);
    REQUIRE(again);
    REQUIRE(e.add_pattern(again->pieces()));
    REQUIRE(e.project().pieces.size() == 2);
    CHECK(box_of(e.project().pieces[1]).lo.x > box_of(e.project().pieces[0]).hi.x);
    REQUIRE(e.undo());
    CHECK(e.project().pieces.size() == 1);
    REQUIRE(e.undo());
    CHECK(e.project().pieces.empty());
}

TEST_CASE("M5-C22: a file that is no pattern is refused with a reason") {
    Message error;
    CHECK_FALSE(PatternDraft::read(work_path("nowhere.svg"), i18n::Language::en, error));
    CHECK(error.key == "app.file.error.read");
    CHECK_FALSE(PatternDraft::read(written("notes.txt", "hello"), i18n::Language::en, error));
    CHECK(error.key == "import.error.format");
    CHECK_FALSE(PatternDraft::read(written("broken.svg", "<svg"), i18n::Language::en, error));
    CHECK_FALSE(error.key.empty());
}

TEST_CASE("FR-EXP-05 FR-EXP-06 M5-C22: the pattern is written as SVG, DXF and PDF, and the first "
          "two import again at the same size") {
    Editor e = make_editor();
    REQUIRE(e.key_press(Key::letter, {}, 'R'));
    e.click({250.0, 250.0});
    REQUIRE(e.project().pieces.size() == 1);
    const Box drawn = box_of(e.project().pieces[0]);

    std::size_t pages = 9;
    for (const PatternFormat format : {PatternFormat::svg, PatternFormat::dxf}) {
        const std::string path = work_path(format == PatternFormat::svg ? "out.svg" : "out.dxf");
        CHECK_FALSE(save_pattern(e.project(), format, {}, path, pages));
        CHECK(pages == 0);
        Message error;
        const std::optional<PatternDraft> back =
            PatternDraft::read(path, i18n::Language::en, error);
        REQUIRE(back);
        CHECK(back->scale_from_file());
        CHECK(std::abs((back->high().x - back->low().x) - (drawn.hi.x - drawn.lo.x)) < 0.01);
        CHECK(std::abs((back->high().y - back->low().y) - (drawn.hi.y - drawn.lo.y)) < 0.01);
    }
    const std::string pdf = work_path("out.pdf");
    CHECK_FALSE(save_pattern(e.project(), PatternFormat::pdf, {}, pdf, pages));
    CHECK(pages > 1);
    CHECK(contents(pdf).starts_with("%PDF-"));

    const std::optional<Message> empty =
        save_pattern(pattern::Project{}, PatternFormat::pdf, {}, pdf, pages);
    REQUIRE(empty);
    CHECK(empty->key == "app.export.error.empty");
}

TEST_CASE("FR-IMP-07 M5-C22: a picture is laid behind the pattern at 1:1, sized with the tape, "
          "dragged when unlocked, and saved with the project") {
    Editor e = make_editor();
    REQUIRE(e.add_background("C:/photos/front.jpg", grey(400, 200), 800.0));
    REQUIRE(e.project().backgrounds.size() == 1);
    const auto picture = [&e] { return e.project().backgrounds.at(0); };
    CHECK(picture().image == "images/front.png");
    CHECK(picture().mm_per_pixel == doctest::Approx(2.0));
    CHECK(picture().locked);
    std::optional<std::array<Vec2, 4>> corners = e.background_corners(picture());
    REQUIRE(corners);
    CHECK((*corners)[2] == Vec2{800.0, 400.0});

    // 100 mm on the tape is really 250 mm: the picture grows about the tape's start.
    CHECK_FALSE(e.scale_background_by_tape(picture(), 250.0));
    REQUIRE(e.key_press(Key::letter, {}, 'T'));
    e.click({100.0, 100.0});
    e.click({200.0, 100.0});
    REQUIRE(e.tape());
    CHECK_FALSE(e.scale_background_by_tape(picture(), -1.0));
    REQUIRE(e.scale_background_by_tape(picture(), 250.0));
    CHECK(picture().mm_per_pixel == doctest::Approx(5.0));
    CHECK(picture().origin.x == doctest::Approx(-150.0));
    CHECK(picture().origin.y == doctest::Approx(-150.0));
    CHECK(e.tape()->straight == doctest::Approx(250.0));
    CHECK(e.tape()->end.x == doctest::Approx(350.0));

    // Locked, a drag leaves it alone; unlocked, it follows as one step.
    const auto drag = [&e] {
        REQUIRE(e.key_press(Key::letter, {}, 'V'));
        e.pointer_down({300.0, 300.0});
        e.pointer_move({330.0, 310.0});
        e.pointer_move({350.0, 320.0});
        e.pointer_up({350.0, 320.0});
    };
    drag();
    CHECK(picture().origin.x == doctest::Approx(-150.0));
    pattern::Background free = picture();
    free.locked = false;
    REQUIRE(e.set_background(free));
    drag();
    CHECK(picture().origin.x == doctest::Approx(-100.0));
    CHECK(picture().origin.y == doctest::Approx(-130.0));
    REQUIRE(e.undo());
    CHECK(picture().origin.x == doctest::Approx(-150.0));

    // Turned a quarter, it goes up and to the left of its corner.
    pattern::Background turned = picture();
    turned.origin = {};
    turned.rotation_degrees = 90.0;
    REQUIRE(e.set_background(turned));
    corners = e.background_corners(picture());
    REQUIRE(corners);
    CHECK((*corners)[1].x == doctest::Approx(0.0));
    CHECK((*corners)[1].y == doctest::Approx(2000.0));
    CHECK((*corners)[3].x == doctest::Approx(-1000.0));

    const std::string path = work_path("picture.fuail");
    REQUIRE_FALSE(e.save(path));
    Editor reopened = make_editor();
    REQUIRE_FALSE(reopened.open(path));
    CHECK(reopened.project() == e.project());
    CHECK(reopened.background_corners(reopened.project().backgrounds.at(0)));

    REQUIRE(e.delete_background(picture().id));
    CHECK(e.project().backgrounds.empty());
}

TEST_CASE("FR-IMP-03, FR-IMP-07: traced pieces lie on their picture, wherever they are put") {
    Editor e = make_editor();
    const auto traced_piece = [] {
        UuidSource ids;
        pattern::Piece piece;
        piece.id = ids.next();
        piece.name = "Traced";
        for (const Vec2 p : {Vec2{100, 50}, {300, 50}, {300, 450}, {100, 450}}) {
            pattern::Node n;
            n.id = ids.next();
            n.position = p;
            piece.outline.push_back(n);
        }
        return piece;
    };
    // 4097 x 3001 pixels of 0.2 mm; the picture is kept smaller, its odd last row left out.
    const Image photo = grey(4097, 3001);
    for (int round = 0; round < 2; ++round) {
        REQUIRE(e.add_traced({traced_piece()}, "C:/photos/front.jpg", photo, 0.2));
        const pattern::Piece& piece = e.project().pieces.back();
        const pattern::Background& b = e.project().backgrounds.back();
        const auto corners = e.background_corners(b);
        REQUIRE(corners.has_value());
        const Vec2 top_left = (*corners)[3];
        CHECK(piece.outline[0].position.x - top_left.x == doctest::Approx(100.0));
        CHECK(top_left.y - piece.outline[0].position.y == doctest::Approx(3001 * 0.2 - 50.0));
        CHECK((*corners)[1].x - top_left.x == doctest::Approx(4097 * 0.2).epsilon(0.002));
    }
    // The second lies beside the first, and each is one step to undo.
    CHECK(e.project().pieces[1].outline[0].position.x > 300.0);
    e.undo();
    CHECK(e.project().pieces.size() == 1);
    CHECK(e.project().backgrounds.size() == 1);
}
