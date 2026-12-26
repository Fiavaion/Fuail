// The pattern window's editor, driven as a student drives it: tool keys, clicks at pattern
// positions and typed values (FR-PAT-02 to 08, 11, 12; M1 criterion A2).
#include "editor/editor.hpp"

#include <fuail/core/geometry.hpp>
#include <fuail/core/project_json.hpp>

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
using fuail::pattern::Vec2;

namespace {

// 1 pixel per mm on an 800 x 600 canvas, so the 12 px pointer reach is 12 mm.
Editor make_editor() {
    Editor e;
    e.set_piece_name_format("Piece {number}");
    e.view().set_canvas({0.0, 0.0}, {800.0, 600.0});
    e.view().reset({250.0, 250.0}, 1.0);
    return e;
}

void press(Editor& e, char letter, Modifiers mods = {}) {
    REQUIRE(e.key_press(Key::letter, mods, letter));
}

std::string work_path(const char* name) {
    return (std::filesystem::path(FUAIL_TEST_WORK_DIR) / name).string();
}

std::vector<char> file_bytes(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

std::string status_key(const Editor& e) {
    return e.status() ? e.status()->key : std::string();
}

} // namespace

TEST_CASE("FR-PAT-02 FR-PAT-04 FR-PAT-06 FR-PAT-08 M1-A2: draw a bodice front with the 2D tools, "
          "save, reload, identical") {
    Editor e = make_editor();

    // The outline, corner by corner with the polygon tool; Enter closes it.
    press(e, 'P');
    for (const Vec2 p :
         {Vec2{0, 0}, Vec2{220, 0}, Vec2{220, 300}, Vec2{180, 440}, Vec2{70, 450}, Vec2{0, 430}}) {
        e.click(p);
    }
    REQUIRE(e.key_press(Key::enter));
    REQUIRE(e.project().pieces.size() == 1);
    CHECK(e.project().pieces[0].outline.size() == 6);
    REQUIRE(e.set_piece_name("Bodice front"));

    // A waist dart: type its width, click where it opens on the edge, then click its point.
    press(e, 'D');
    e.options().dart_width = 30.0;
    e.click({110.0, 0.5});
    CHECK(e.pending_edge().has_value());
    e.click({110.0, 120.0});
    INFO(status_key(e));
    REQUIRE(e.project().pieces[0].darts.size() == 1);
    CHECK(e.project().pieces[0].outline.size() == 9);

    // Two notches: side seam and centre front.
    press(e, 'N');
    e.click({220.5, 200.0});
    e.click({-0.5, 200.0});
    CHECK(e.project().pieces[0].notches.size() == 2);

    // The grainline, from two clicks inside the piece.
    press(e, 'G');
    e.click({60.0, 100.0});
    e.click({60.0, 350.0});
    REQUIRE(e.project().pieces[0].grainline.has_value());
    CHECK(e.project().pieces[0].grainline->end == Vec2{60.0, 350.0});

    // Seam allowance: 10 mm all round, typed for the piece, then 15 mm on the side seam.
    press(e, 'V');
    e.click({150.0, 200.0});
    REQUIRE(e.selection().kind == SelectionKind::piece);
    REQUIRE(e.set_piece_seam_allowance(10.0));
    e.click({220.0, 100.0});
    REQUIRE(e.selection().kind == SelectionKind::edge);
    REQUIRE(e.set_edge_seam_allowance(15.0));
    const pattern::Piece& bodice = e.project().pieces[0];
    CHECK(pattern::find_outline_node(bodice, e.selection().item)->seam_allowance == 15.0);
    CHECK(bodice.outline.front().seam_allowance == 10.0);
    CHECK(e.dirty());

    // Save, reload: the same project.json, and saving again gives the same file.
    const std::string first = work_path("a2_bodice.fuail");
    const std::string second = work_path("a2_bodice_again.fuail");
    REQUIRE_FALSE(e.save(first).has_value());
    CHECK_FALSE(e.dirty());
    Editor reloaded = make_editor();
    REQUIRE_FALSE(reloaded.open(first).has_value());
    CHECK(pattern::to_json(reloaded.project()) == pattern::to_json(e.project()));
    CHECK(reloaded.project() == e.project());
    REQUIRE_FALSE(reloaded.save(second).has_value());
    CHECK(file_bytes(first) == file_bytes(second));
    CHECK_FALSE(file_bytes(first).empty());
}

TEST_CASE("FR-PAT-11: undo and redo through the editor's keys") {
    Editor e = make_editor();
    press(e, 'R');
    e.click({0.0, 0.0});
    REQUIRE(e.project().pieces.size() == 1);
    CHECK(e.project().pieces[0].name == "Piece 1");
    press(e, 'Z', {.shift = false, .ctrl = true});
    CHECK(e.project().pieces.empty());
    press(e, 'Y', {.shift = false, .ctrl = true});
    CHECK(e.project().pieces.size() == 1);
    press(e, 'Z', {.shift = false, .ctrl = true});
    press(e, 'Z', {.shift = true, .ctrl = true});
    CHECK(e.project().pieces.size() == 1);
}

TEST_CASE("FR-PAT-02: a drag previews live and commits one command on release") {
    Editor e = make_editor();
    press(e, 'R');
    e.click({0.0, 0.0}); // 400 x 500
    press(e, 'V');
    const std::string before = pattern::to_json(e.project());

    e.pointer_down({400.0, 500.0}); // the top-right corner
    REQUIRE(e.selection().kind == SelectionKind::node);
    e.pointer_move({430.0, 520.0}, {.shift = true, .ctrl = false});
    CHECK(e.dragging() == DragKind::node);
    CHECK(pattern::to_json(e.project()) == before); // nothing committed yet
    CHECK(e.display().pieces[0].outline[2].position == Vec2{430.0, 520.0});
    e.pointer_up({430.0, 520.0});
    CHECK(e.project().pieces[0].outline[2].position == Vec2{430.0, 520.0});
    REQUIRE(e.undo());
    CHECK(pattern::to_json(e.project()) == before);
}

TEST_CASE("FR-PAT-12: clicks snap to the grid and to existing points") {
    Editor e = make_editor();
    e.snapping().grid = true;
    e.snapping().grid_mm = 10.0;
    press(e, 'P');
    for (const Vec2 p : {Vec2{1.2, 2.3}, Vec2{98.7, -3.0}, Vec2{102.0, 61.0}}) {
        e.click(p);
    }
    REQUIRE(e.key_press(Key::enter));
    REQUIRE(e.project().pieces.size() == 1);
    for (const pattern::Node& n : e.project().pieces[0].outline) {
        CHECK(std::fmod(std::abs(n.position.x), 10.0) == doctest::Approx(0.0));
        CHECK(std::fmod(std::abs(n.position.y), 10.0) == doctest::Approx(0.0));
    }

    // A rectangle dragged out to within reach of a corner ends exactly on it.
    e.snapping().grid = false;
    press(e, 'R');
    e.pointer_down({200.0, 200.0});
    e.pointer_up({105.0, 63.0}); // 5 mm from the corner at (100, 60)
    REQUIRE(e.project().pieces.size() == 2);
    const pattern::Piece& r = e.project().pieces[1];
    CHECK(r.outline[0].position == Vec2{100.0, 60.0});
}

TEST_CASE("FR-PAT-04: a tool refuses an invalid action and changes nothing") {
    Editor e = make_editor();
    press(e, 'R');
    e.options().rectangle_width = 100.0;
    e.options().rectangle_height = 100.0;
    e.click({0.0, 0.0});
    const std::string before = pattern::to_json(e.project());
    const std::size_t undo_count = e.project().pieces.size();

    // A dart wider than its edge.
    press(e, 'D');
    e.options().dart_width = 150.0;
    e.click({50.0, 0.0});
    e.click({50.0, 50.0});
    CHECK(status_key(e) == "app.refusal.value"); // in garment words, not the command's
    CHECK(pattern::to_json(e.project()) == before);

    // A grainline started outside every piece.
    press(e, 'G');
    e.click({300.0, 300.0});
    CHECK(status_key(e) == "app.error.outside_piece");
    CHECK(e.pending_points().empty());

    // A notch away from any edge.
    press(e, 'N');
    e.click({50.0, 50.0});
    CHECK(status_key(e) == "app.error.no_edge");
    CHECK(pattern::to_json(e.project()) == before);
    CHECK(e.project().pieces.size() == undo_count);
}

TEST_CASE(
    "FR-PAT-09, FR-SEW-11: two clicks slash a piece or put pleats in it, and a refusal says why") {
    Editor e = make_editor();
    press(e, 'R');
    e.options().rectangle_width = 200.0;
    e.options().rectangle_height = 100.0;
    e.click({0.0, 0.0});
    const std::string before = pattern::to_json(e.project());
    const auto wide = [&] {
        const auto [low, high] = std::ranges::minmax(e.project().pieces[0].outline, {},
                                                     [](const auto& n) { return n.position.x; });
        return high.position.x - low.position.x;
    };

    press(e, 'X');
    e.options().open_from = 30.0;
    e.options().open_to = 30.0;
    e.click({100.0, 0.0});
    REQUIRE(e.pending_edge().has_value());
    CHECK(std::string(e.hint()) == "app.hint.slash_end");
    e.click({100.0, 100.0});
    CHECK_FALSE(e.pending_edge().has_value());
    CHECK(wide() == doctest::Approx(230.0));
    CHECK(e.selection().kind == SelectionKind::piece);
    REQUIRE(e.undo());
    CHECK(pattern::to_json(e.project()) == before);

    // More cuts share the opening between the two edges clicked.
    e.options().cuts = 3;
    e.click({60.0, 0.0});
    e.click({60.0, 100.0});
    CHECK(e.project().pieces[0].outline.size() == 4 + 3 * 4);
    CHECK(wide() == doctest::Approx(230.0));
    REQUIRE(e.undo());

    // A click close to a corner means the corner, so no sliver of an edge is left.
    e.options().cuts = 1;
    e.options().open_to = 0.0;
    e.click({2.0, 0.0});
    e.click({200.0, 98.0});
    CHECK(e.project().pieces[0].outline.size() == 5);
    REQUIRE(e.undo());

    press(e, 'E');
    e.options().pleats = 2;
    e.options().pleat_depth = 10.0;
    e.click({60.0, 100.0});
    e.click({60.0, 0.0});
    CHECK(wide() == doctest::Approx(240.0));
    CHECK(e.project().seams.size() == 4);
    REQUIRE(e.undo());
    CHECK(pattern::to_json(e.project()) == before);

    // Both clicks on one edge; pleats wider than the piece.
    e.click({60.0, 0.0});
    e.click({120.0, 0.0});
    CHECK(status_key(e) == "app.refusal.cut_end");
    e.options().pleats = 50;
    e.click({60.0, 100.0});
    e.click({60.0, 0.0});
    CHECK(status_key(e) == "app.refusal.cut_line");
    CHECK(pattern::to_json(e.project()) == before);
}

TEST_CASE("FR-PAT-07: the tape measure reads straight and along the outline") {
    Editor e = make_editor();
    press(e, 'R');
    e.options().rectangle_width = 100.0;
    e.options().rectangle_height = 200.0;
    e.click({0.0, 0.0});
    press(e, 'T');
    e.click({50.0, 0.0});
    e.click({100.0, 100.0});
    REQUIRE(e.tape().has_value());
    CHECK(e.tape()->straight == doctest::Approx(std::hypot(50.0, 100.0)));
    REQUIRE(e.tape()->along.has_value());
    CHECK(*e.tape()->along == doctest::Approx(150.0));
}

TEST_CASE("FR-PAT-05: mirror a selected piece, linked") {
    Editor e = make_editor();
    press(e, 'R');
    e.options().rectangle_width = 100.0;
    e.click({0.0, 0.0});
    press(e, 'M');
    e.click({50.0, 50.0}); // selects the piece
    e.click({-20.0, 0.0});
    e.click({-20.0, 100.0});
    REQUIRE(e.project().pieces.size() == 2);
    CHECK(e.project().pieces[0].symmetry.has_value());
    CHECK(e.project().pieces[1].symmetry.has_value());
}

TEST_CASE("NFR-UX-03: keyboard selection, nudging and drawing with the keyboard cursor") {
    Editor e = make_editor();
    press(e, 'R');
    e.options().rectangle_width = 100.0;
    e.options().rectangle_height = 100.0;
    e.click({0.0, 0.0});
    e.click({300.0, 0.0});
    press(e, 'V');
    e.key_press(Key::escape);
    e.key_press(Key::escape);
    REQUIRE(e.selection().kind == SelectionKind::none);

    REQUIRE(e.key_press(Key::tab));
    CHECK(e.selection().piece == e.project().pieces[0].id);
    REQUIRE(e.key_press(Key::tab));
    CHECK(e.selection().piece == e.project().pieces[1].id);
    REQUIRE(e.key_press(Key::enter)); // into the piece's points
    REQUIRE(e.selection().kind == SelectionKind::node);
    CHECK(e.selection().item == e.project().pieces[1].outline[0].id);
    REQUIRE(e.key_press(Key::tab));
    CHECK(e.selection().item == e.project().pieces[1].outline[1].id);
    REQUIRE(e.key_press(Key::up)); // one grid step, one command
    CHECK(e.project().pieces[1].outline[1].position == Vec2{400.0, 10.0});
    REQUIRE(e.key_press(Key::escape));
    CHECK(e.selection().kind == SelectionKind::piece);

    // Drawing tools: the arrows move a cursor and Space clicks.
    press(e, 'I');
    e.view().reset({50.0, 50.0}, 1.0);
    REQUIRE(e.key_press(Key::right));
    REQUIRE(e.key_press(Key::space));
    REQUIRE(e.project().pieces[0].points.size() == 1);
    CHECK(e.project().pieces[0].points[0].position == Vec2{60.0, 50.0});
}

TEST_CASE("FR-PAT-04: Delete on a dart's point removes the whole dart") {
    Editor e = make_editor();
    press(e, 'R');
    e.options().rectangle_width = 100.0;
    e.options().rectangle_height = 100.0;
    e.click({0.0, 0.0});
    press(e, 'D');
    e.click({50.0, 0.0});
    e.click({50.0, 40.0});
    REQUIRE(e.project().pieces[0].darts.size() == 1);
    press(e, 'V');
    e.click({50.0, 40.0});
    REQUIRE(e.selected_dart() != nullptr);
    REQUIRE(e.key_press(Key::del));
    CHECK(e.project().pieces[0].darts.empty());
    // dart.delete keeps the first leg's node on the closed edge.
    CHECK(e.project().pieces[0].outline.size() == 5);
}

TEST_CASE("NFR-UX-03: Space clicks only once the arrow keys have placed the keyboard cursor") {
    Editor e = make_editor();
    press(e, 'R');
    CHECK_FALSE(e.key_press(Key::space)); // left for panning with the mouse
    CHECK(e.project().pieces.empty());
}

TEST_CASE("FR-PAT-10: a starter block is added sewn and placed, as one step") {
    Editor e = make_editor();
    REQUIRE(
        e.add_block("bodice_sleeves", {.front = "Tosach", .back = "Cúl", .sleeve = "Muinchille"}));
    REQUIRE(e.project().pieces.size() == 4);
    CHECK(e.project().pieces[2].name == "Muinchille");
    CHECK(e.project().scene.placements.size() == 4);
    CHECK_FALSE(e.project().seams.empty());
    CHECK_FALSE(e.status().has_value());
    REQUIRE(e.undo());
    CHECK(e.project().pieces.empty());
}

TEST_CASE("FR-APP-02: a narrower panel still shows every piece, unless the view was moved") {
    Editor e = make_editor();
    press(e, 'P');
    for (const Vec2 p : {Vec2{0, 0}, Vec2{500, 0}, Vec2{500, 400}, Vec2{0, 400}}) {
        e.click(p);
    }
    REQUIRE(e.key_press(Key::enter));
    REQUIRE(e.key_press(Key::fit_all));
    const double wide = e.view().scale();

    e.view().set_canvas({0.0, 0.0}, {300.0, 600.0});
    e.fit_if_pending();
    CHECK(e.view().scale() < wide);
    CHECK(e.view().to_screen({0.0, 0.0}).x > 0.0);
    CHECK(e.view().to_screen({500.0, 0.0}).x < 300.0);

    e.view().zoom_at({150.0, 300.0}, 2.0);
    const double zoomed = e.view().scale();
    e.view().set_canvas({0.0, 0.0}, {800.0, 600.0});
    e.fit_if_pending();
    CHECK(e.view().scale() == zoomed);
}

TEST_CASE("FR-APP-06: a sample is opened, and another put on with it as one step") {
    Editor e = make_editor();
    e.open_sample("shirt");
    const std::size_t shirt = e.project().pieces.size();
    CHECK_FALSE(e.dirty());
    REQUIRE(e.add_sample("lined_jacket"));
    CHECK(e.project().pieces.size() > shirt);
    CHECK_FALSE(e.status());
    REQUIRE(e.undo());
    CHECK(e.project().pieces.size() == shirt);

    // The skirt is arranged for the body in another pose than the shirt: it is added, with a note.
    REQUIRE(e.add_sample("circle_skirt"));
    REQUIRE(e.status());
    CHECK(e.status()->key == "app.note.sample_pose");
}
