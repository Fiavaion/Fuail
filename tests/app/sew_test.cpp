// The Sew tool, driven as a student drives it: clicks and drags on edges, and the keyboard path
// (Tab, Space, Enter); seams selected, reversed, deleted and undone (FR-SEW-01 to 04; M2 prep
// criterion P8).
#include "editor/editor.hpp"
#include "editor/seams.hpp"

#include <fuail/core/sewing.hpp>

#include <doctest/doctest.h>

#include <cmath>
#include <optional>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <string>
#include <utility>
#include <vector>

using namespace fuail;
using namespace fuail::app::editor;
using fuail::pattern::Vec2;

namespace {

// Two 400 x 500 mm rectangles side by side, 100 mm apart: the first's right edge is x = 400,
// the second's left edge x = 500. 1 pixel per mm, so the pointer reaches 12 mm.
Editor two_pieces() {
    Editor e;
    e.set_piece_name_format("Piece {number}");
    e.view().set_canvas({0.0, 0.0}, {1200.0, 800.0});
    e.view().reset({450.0, 250.0}, 1.0);
    REQUIRE(e.key_press(Key::letter, {}, 'R'));
    e.click({0.0, 0.0});
    e.click({500.0, 0.0});
    REQUIRE(e.project().pieces.size() == 2);
    REQUIRE(e.key_press(Key::letter, {}, 'S'));
    REQUIRE(e.tool() == Tool::sew);
    return e;
}

void drag(Editor& e, Vec2 from, Vec2 to) {
    e.pointer_down(from);
    e.pointer_move(to);
    e.pointer_up(to);
}

std::string status_key(const Editor& e) {
    return e.status() ? e.status()->key : std::string();
}

bool near(Vec2 a, Vec2 b) {
    return std::hypot(a.x - b.x, a.y - b.y) < 1e-6;
}

pattern::SeamMeasure measure(const Editor& e, std::size_t i = 0) {
    REQUIRE(e.project().seams.size() > i);
    const std::optional<pattern::SeamMeasure> m =
        pattern::measure_seam(e.project(), e.project().seams[i]);
    REQUIRE(m);
    return *m;
}

} // namespace

TEST_CASE("FR-SEW-01: segment sewing by mouse: click an edge, Enter, click an edge, Enter") {
    Editor e = two_pieces();
    e.click({400.0, 250.0});
    CHECK(e.sew_draft().a.size() == 1);
    REQUIRE(e.key_press(Key::enter));
    CHECK(e.sew_draft().on_b);
    CHECK(e.hint() == std::string("app.hint.sew_b"));
    e.click({500.0, 250.0});
    REQUIRE(e.key_press(Key::enter));
    INFO(status_key(e));
    REQUIRE(e.project().seams.size() == 1);
    CHECK(e.sew_draft().empty());

    const pattern::Seam& seam = e.project().seams[0];
    CHECK(seam.a.size() == 1);
    CHECK(seam.a[0].from.fraction == 0.0);
    CHECK(seam.a[0].to.fraction == 1.0);
    CHECK(seam.a[0].piece == e.project().pieces[0].id);
    CHECK(seam.b[0].piece == e.project().pieces[1].id);
    CHECK(measure(e).length_a == doctest::Approx(500.0));
    CHECK(measure(e).mismatch == doctest::Approx(0.0));
    CHECK_FALSE(shows_mismatch(measure(e).mismatch));
    // Clicked edges give no direction, so side B is sewn the way that does not twist.
    CHECK_FALSE(measure(e).twisted);
    CHECK(seam.b[0].reversed);

    // The new seam is selected, and numbered.
    REQUIRE(e.selected_seam() != nullptr);
    CHECK(e.selected_seam()->id == seam.id);
    CHECK(e.selected_piece() == nullptr);
    CHECK(seam_number(e.project(), seam.id) == 1);
    CHECK(seams_on_piece(e.project(), e.project().pieces[1].id).size() == 1);

    REQUIRE(e.undo());
    CHECK(e.project().seams.empty());
    CHECK(e.selected_seam() == nullptr);
    REQUIRE(e.redo());
    CHECK(e.project().seams.size() == 1);
}

TEST_CASE("FR-SEW-02 FR-SEW-03: free sewing by dragging, 1:N, and the mismatch") {
    Editor e = two_pieces();
    // Side A: 200 mm of the first piece's right edge, dragged upwards.
    drag(e, {400.0, 100.0}, {400.0, 300.0});
    REQUIRE(e.sew_draft().a.size() == 1);
    const pattern::SeamRun run = e.sew_draft().a[0];
    CHECK_FALSE(run.reversed);
    CHECK(run.from.edge == run.to.edge);
    CHECK(run.from.fraction == doctest::Approx(0.2));
    CHECK(run.to.fraction == doctest::Approx(0.6));
    REQUIRE(e.key_press(Key::enter));
    // Side B: the second piece's left edge (500 mm) and its bottom edge (400 mm): 1:N.
    e.click({500.0, 250.0});
    e.click({700.0, 0.0});
    REQUIRE(e.sew_draft().b.size() == 2);
    REQUIRE(e.key_press(Key::enter));
    INFO(status_key(e));
    REQUIRE(e.project().seams.size() == 1);
    const pattern::SeamMeasure m = measure(e);
    CHECK(m.length_a == doctest::Approx(200.0));
    CHECK(m.length_b == doctest::Approx(900.0));
    CHECK(m.mismatch == doctest::Approx(-700.0));
    CHECK(shows_mismatch(m.mismatch));
    // A dragged stretch chose its direction: the tool changes nothing.
    CHECK_FALSE(e.project().seams[0].b[0].reversed);
}

TEST_CASE("FR-SEW-02: dragging backwards sews the stretch backwards") {
    Editor e = two_pieces();
    drag(e, {400.0, 300.0}, {400.0, 100.0});
    REQUIRE(e.sew_draft().a.size() == 1);
    const pattern::SeamRun run = e.sew_draft().a[0];
    CHECK(run.reversed);
    CHECK(run.from.fraction == doctest::Approx(0.2));
    CHECK(run.to.fraction == doctest::Approx(0.6));
    // Sewing order starts where the drag started.
    const std::optional<Vec2> start = run_point(e.project().pieces[0], run, 0.0);
    REQUIRE(start);
    CHECK(near(*start, {400.0, 300.0}));
}

TEST_CASE("FR-SEW-02: a drag round the corner at node 0 sews the short way, past node 0") {
    // The first piece's outline starts at its corner (0, 0): the left edge ends there and the
    // bottom edge starts there. Dragging from 100 mm up the left edge to 100 mm along the bottom
    // sews those 200 mm, not the other three sides; the reverse drag sews them backwards.
    for (const bool backwards : {false, true}) {
        CAPTURE(backwards);
        Editor e = two_pieces();
        const Vec2 on_left{0.0, 100.0};
        const Vec2 on_bottom{100.0, 0.0};
        drag(e, backwards ? on_bottom : on_left, backwards ? on_left : on_bottom);
        REQUIRE(e.sew_draft().a.size() == 1);
        const pattern::SeamRun run = e.sew_draft().a[0];
        CHECK(run.reversed == backwards);
        const std::optional<Vec2> start = run_point(e.project().pieces[0], run, 0.0);
        const std::optional<Vec2> end = run_point(e.project().pieces[0], run, 1.0);
        REQUIRE(start);
        REQUIRE(end);
        CHECK(near(*start, backwards ? on_bottom : on_left));
        CHECK(near(*end, backwards ? on_left : on_bottom));
        REQUIRE(e.key_press(Key::enter));
        e.click({500.0, 250.0});
        REQUIRE(e.key_press(Key::enter));
        INFO(status_key(e));
        CHECK(measure(e).length_a == doctest::Approx(200.0));
    }
}

TEST_CASE("FR-SEW-01 NFR-UX-03: segment sewing by keyboard: Tab picks, Space adds, Enter") {
    Editor mouse = two_pieces();
    mouse.click({400.0, 250.0});
    REQUIRE(mouse.key_press(Key::enter));
    mouse.click({500.0, 250.0});

    Editor keys = two_pieces();
    // The pieces have other UUIDs in the other editor, so edges are found by where they are.
    const auto pick = [&keys](Vec2 middle) {
        for (int i = 0;
             i < 20 && (!keys.sew_cursor() || !near(keys.sew_cursor()->position, middle)); ++i) {
            REQUIRE(keys.key_press(Key::tab));
        }
        REQUIRE(keys.sew_cursor());
        REQUIRE(keys.key_press(Key::space));
    };
    pick({400.0, 250.0});
    REQUIRE(keys.key_press(Key::enter));
    pick({500.0, 250.0});
    for (const bool b : {false, true}) {
        const auto& got = b ? keys.sew_draft().b : keys.sew_draft().a;
        const auto& want = b ? mouse.sew_draft().b : mouse.sew_draft().a;
        REQUIRE(got.size() == 1);
        CHECK(got[0].from.fraction == want[0].from.fraction);
        CHECK(got[0].to.fraction == want[0].to.fraction);
        CHECK(got[0].reversed == want[0].reversed);
        for (const double at : {0.0, 1.0}) {
            CHECK(
                near(*side_point(keys.project(), got, at), *side_point(mouse.project(), want, at)));
        }
    }
    REQUIRE(keys.key_press(Key::enter));
    CHECK(keys.project().seams.size() == 1);

    // Shift+Tab goes back.
    const Uuid at = keys.sew_cursor()->edge;
    REQUIRE(keys.key_press(Key::tab));
    REQUIRE(keys.key_press(Key::tab, {.shift = true, .ctrl = false}));
    CHECK(keys.sew_cursor()->edge == at);
}

TEST_CASE("FR-SEW-02 NFR-UX-03: a free stretch by typed start and end") {
    Editor e = two_pieces();
    e.click({400.0, 250.0});
    REQUIRE(e.set_draft_fraction(false, 0, false, 0.25));
    REQUIRE(e.set_draft_fraction(false, 0, true, 0.75));
    CHECK_FALSE(e.set_draft_fraction(false, 0, true, 0.0));
    CHECK(status_key(e) == "app.error.sew_fraction");
    CHECK_FALSE(e.set_draft_fraction(false, 0, false, 1.0));
    CHECK_FALSE(e.set_draft_fraction(true, 0, false, 0.5)); // side B has no stretch yet
    // A start after the end on one edge would sew round the whole outline: refused, unchanged.
    CHECK_FALSE(e.set_draft_fraction(false, 0, false, 0.8));
    CHECK(status_key(e) == "app.error.sew_order");
    CHECK_FALSE(e.set_draft_fraction(false, 0, true, 0.25));
    CHECK(status_key(e) == "app.error.sew_order");
    CHECK(e.sew_draft().a[0].from.fraction == doctest::Approx(0.25));
    CHECK(e.sew_draft().a[0].to.fraction == doctest::Approx(0.75));
    REQUIRE(e.key_press(Key::enter));
    e.click({500.0, 250.0});
    REQUIRE(e.key_press(Key::enter));
    CHECK(measure(e).length_a == doctest::Approx(250.0));
}

TEST_CASE("FR-SEW-04: Enter needs a stretch; Backspace and Escape take stretches back") {
    Editor e = two_pieces();
    REQUIRE(e.key_press(Key::enter));
    CHECK(status_key(e) == "app.error.sew_empty_side");
    CHECK_FALSE(e.sew_draft().on_b);

    e.click({400.0, 250.0});
    e.click({200.0, 0.0});
    REQUIRE(e.key_press(Key::backspace));
    CHECK(e.sew_draft().a.size() == 1);
    REQUIRE(e.key_press(Key::enter));
    REQUIRE(e.key_press(Key::backspace)); // side B is empty: back to side A
    CHECK_FALSE(e.sew_draft().on_b);

    REQUIRE(e.key_press(Key::escape)); // cancels the draft
    CHECK(e.sew_draft().empty());
    CHECK(e.tool() == Tool::sew);
    REQUIRE(e.key_press(Key::escape)); // then leaves the tool
    CHECK(e.tool() == Tool::select);
    CHECK(e.project().seams.empty());

    // A click off every edge says so.
    REQUIRE(e.key_press(Key::letter, {}, 'S'));
    e.click({200.0, 250.0});
    CHECK(status_key(e) == "app.error.no_edge");
    CHECK(e.sew_draft().empty());
}

TEST_CASE("FR-SEW-04: a stretch sewn to itself is refused in plain words; the draft stays") {
    Editor e = two_pieces();
    e.click({400.0, 250.0});
    REQUIRE(e.key_press(Key::enter));
    e.click({400.0, 250.0});
    REQUIRE(e.key_press(Key::enter));
    CHECK(e.project().seams.empty());
    CHECK(status_key(e) == "app.refusal.seam");
    CHECK(e.sew_draft().b.size() == 1);
}

TEST_CASE("FR-SEW-04: reverse and delete the selected seam, each undoable") {
    Editor e = two_pieces();
    e.click({400.0, 250.0});
    REQUIRE(e.key_press(Key::enter));
    e.click({500.0, 250.0});
    REQUIRE(e.key_press(Key::enter));
    const bool twisted = measure(e).twisted;
    const Vec2 b_start = *side_point(e.project(), e.project().seams[0].b, 0.0);

    CHECK_FALSE(twisted);
    REQUIRE(e.reverse_seam());
    CHECK(measure(e).twisted);
    CHECK(near(*side_point(e.project(), e.project().seams[0].b, 1.0), b_start));
    REQUIRE(e.undo());
    CHECK(measure(e).twisted == twisted);

    REQUIRE(e.key_press(Key::del));
    CHECK(e.project().seams.empty());
    CHECK(e.selected_seam() == nullptr);
    REQUIRE(e.undo());
    CHECK(e.project().seams.size() == 1);

    // Escape clears a seam selection.
    REQUIRE(e.key_press(Key::letter, {}, 'V'));
    e.select({.kind = SelectionKind::seam, .piece = {}, .item = e.project().seams[0].id});
    REQUIRE(e.selected_seam() != nullptr);
    REQUIRE(e.key_press(Key::escape));
    CHECK(e.selection().kind == SelectionKind::none);
}

TEST_CASE("FR-SEW-04 NFR-UX-03: clicking a seam selects it and Escape clears the selection") {
    Editor e = two_pieces();
    e.click({400.0, 250.0});
    REQUIRE(e.key_press(Key::enter));
    e.click({500.0, 250.0});
    REQUIRE(e.key_press(Key::enter));
    REQUIRE(e.project().seams.size() == 1);
    const Uuid seam = e.project().seams[0].id;

    // Sew tool, no seam being made: Escape clears the new seam's selection and keeps the tool.
    REQUIRE(e.key_press(Key::escape));
    CHECK(e.selection().kind == SelectionKind::none);
    CHECK(e.tool() == Tool::sew);
    // A click on a sewn stretch (8 mm off the line, inside the 12 mm reach) selects its seam and
    // starts nothing.
    e.click({408.0, 100.0});
    REQUIRE(e.selected_seam() != nullptr);
    CHECK(e.selected_seam()->id == seam);
    CHECK(e.sew_draft().empty());
    CHECK(status_key(e).empty());
    REQUIRE(e.key_press(Key::escape));
    CHECK(e.selection().kind == SelectionKind::none);
    CHECK(e.tool() == Tool::sew);
    // A click on an edge not yet sewn still starts a seam; once one is started, a click on a
    // sewn stretch adds it to the draft rather than selecting.
    e.click({200.0, 0.0});
    CHECK(e.sew_draft().a.size() == 1);
    e.click({400.0, 100.0});
    CHECK(e.sew_draft().a.size() == 2);
    CHECK(e.selection().kind == SelectionKind::none);
    REQUIRE(e.key_press(Key::escape)); // cancels the draft
    REQUIRE(e.key_press(Key::escape)); // leaves the Sew tool
    CHECK(e.tool() == Tool::select);

    // Select tool: a click on a stretch selects the edge under it; a click on one of the dashed
    // ties between the sides (here across the gap at y = 250) selects the seam.
    e.click({400.0, 100.0});
    CHECK(e.selection().kind == SelectionKind::edge);
    e.click({450.0, 255.0});
    REQUIRE(e.selected_seam() != nullptr);
    CHECK(e.selected_seam()->id == seam);
    REQUIRE(e.key_press(Key::escape));
    CHECK(e.selection().kind == SelectionKind::none);
    // Between ties, out of reach: nothing.
    e.click({450.0, 190.0});
    CHECK(e.selection().kind == SelectionKind::none);

    // The reach is in screen pixels, from the UI scale: 20 mm off a tie is out of reach at 100%
    // (12 px at 1 px per mm) and within it at 200% (24 px).
    e.click({450.0, 270.0});
    CHECK(e.selection().kind == SelectionKind::none);
    e.set_hit_radius(24.0);
    e.click({450.0, 270.0});
    REQUIRE(e.selected_seam() != nullptr);
    CHECK(e.selected_seam()->id == seam);
}

TEST_CASE("FR-SEW-04 NFR-UX-03: a twisted seam's label is never left out, however crowded") {
    // Four seams round the two pieces; the last is reversed, so it is twisted.
    Editor e = two_pieces();
    for (const auto& [a, b] : {std::pair<Vec2, Vec2>{{400.0, 250.0}, {500.0, 250.0}},
                               {{200.0, 500.0}, {700.0, 500.0}},
                               {{200.0, 0.0}, {700.0, 0.0}},
                               {{0.0, 250.0}, {900.0, 250.0}}}) {
        e.click(a);
        REQUIRE(e.key_press(Key::enter));
        e.click(b);
        REQUIRE(e.key_press(Key::enter));
        REQUIRE(e.key_press(Key::escape)); // clears the new seam's selection
    }
    REQUIRE(e.project().seams.size() == 4);
    e.select({.kind = SelectionKind::seam, .piece = {}, .item = e.project().seams[3].id});
    REQUIRE(e.reverse_seam());
    REQUIRE(measure(e, 3).twisted);
    REQUIRE(e.key_press(Key::escape));

    // The whole garment fitted into a small canvas, with label sizes as at 200% UI scale (32 px
    // font): one-line labels, and the twisted seam's three lines.
    e.view().set_canvas({0.0, 0.0}, {360.0, 220.0});
    e.view().reset({450.0, 250.0}, 0.35);
    constexpr double font = 32.0;
    const Vec2 plain{58.0, 30.0};
    const Vec2 warning{148.0, 74.0};
    const auto inside = [&e](const ScreenBox& box) {
        const Vec2 hi = e.view().canvas_min() + e.view().canvas_size();
        return box.min.x >= 0.0 && box.min.y >= 0.0 && box.max.x <= hi.x && box.max.y <= hi.y;
    };
    // As the canvas places them: the seams' tags first, then the label with a warning, then
    // the rest. The canvas is too small for every label, so some are left out; not the warning.
    std::vector<ScreenBox> taken;
    for (const pattern::Seam& seam : e.project().seams) {
        for (const auto* side : {&seam.a, &seam.b}) {
            const Vec2 at = e.view().to_screen(*side_point(e.project(), *side, 0.0));
            taken.push_back({at - Vec2{24.0, 30.0}, at + Vec2{24.0, 30.0}});
        }
    }
    const std::optional<LabelPlace> twisted =
        place_seam_label(e.project(), e.project().seams[3], e.view(), warning, font, taken, true);
    REQUIRE(twisted);
    CHECK(inside(twisted->box));
    taken.push_back(twisted->box);
    int left_out = 0;
    for (std::size_t i = 0; i < 3; ++i) {
        const std::optional<LabelPlace> place = place_seam_label(
            e.project(), e.project().seams[i], e.view(), plain, font, taken, false);
        if (place) {
            CHECK(inside(place->box));
            taken.push_back(place->box);
        } else {
            ++left_out;
        }
    }
    CHECK(left_out > 0);

    // With the whole canvas taken, a label without a warning is left out; one with a warning
    // still gets a place inside the canvas.
    const std::vector<ScreenBox> full{{{0.0, 0.0}, {360.0, 220.0}}};
    CHECK_FALSE(
        place_seam_label(e.project(), e.project().seams[0], e.view(), plain, font, full, false));
    const std::optional<LabelPlace> kept =
        place_seam_label(e.project(), e.project().seams[3], e.view(), warning, font, full, true);
    REQUIRE(kept);
    CHECK(inside(kept->box));
}

TEST_CASE("FR-SEW-03: points along a side follow its runs in sewing order") {
    Editor e = two_pieces();
    e.click({500.0, 250.0}); // left edge of the second piece: anticlockwise, so top to bottom
    e.click({700.0, 0.0});   // then its bottom edge, left to right
    const std::span<const pattern::SeamRun> side = e.sew_draft().a;
    const std::optional<Vec2> start = side_point(e.project(), side, 0.0);
    const std::optional<Vec2> joint = side_point(e.project(), side, 500.0 / 900.0);
    const std::optional<Vec2> end = side_point(e.project(), side, 1.0);
    REQUIRE(start);
    REQUIRE(joint);
    REQUIRE(end);
    CHECK(near(*start, {500.0, 500.0}));
    CHECK(near(*joint, {500.0, 0.0}));
    CHECK(near(*end, {900.0, 0.0}));
    CHECK(run_points(e.project().pieces[1], side[0], 4).size() == 5);
}
