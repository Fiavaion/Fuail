// FR-IMP-03, FR-IMP-05, NFR-QUAL-06: from photos and scans of paper to outlines (M5 criteria C2 to
// C4 and C6; C1 is with the other printed pages in paper_test.cpp).
#include "synthetic_camera.hpp"

#include <fuail/core/digitise.hpp>
#include <fuail/core/geometry.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <functional>
#include <numbers>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace fuail;
using digitise::FlatPicture;
using digitise::Sheet;
using digitise::TracedPaper;
using pattern::Node;
using pattern::SegmentKind;
using pattern::Vec2;

constexpr double degree = std::numbers::pi / 180.0;

Node line(double x, double y) {
    Node n;
    n.position = {x, y};
    return n;
}

Node curve(double x, double y, Vec2 out, Vec2 in) {
    Node n = line(x, y);
    n.segment = SegmentKind::cubic;
    n.handle_out = out;
    n.handle_in = in;
    return n;
}

// Six pieces a student brings: every node is a corner, except where a curve runs on.
struct Paper {
    const char* name;
    std::vector<Node> outline;
    std::vector<std::size_t> smooth; // the nodes that are no corner
};

std::vector<Paper> papers() {
    return {
        {"waistband", {line(0, 0), line(700, 0), line(700, 80), line(0, 80)}, {}},
        {"bodice front",
         {line(0, 0), line(240, 0), curve(255, 210, {205, 225}, {200, 300}), line(215, 380),
          curve(90, 400, {85, 345}, {50, 320}), line(0, 320)},
         {}},
        {"sleeve",
         {line(60, 0), line(340, 0), curve(400, 420, {330, 440}, {290, 560}),
          curve(200, 560, {110, 560}, {70, 440}), line(0, 420)},
         {3}},
        {"collar",
         {curve(0, 0, {120, 25}, {300, 25}), line(420, 0), curve(450, 75, {320, 100}, {100, 100}),
          line(-30, 75)},
         {}},
        {"skirt quarter",
         {curve(0, 0, {200, 0}, {380, 15}), line(520, 60), curve(330, 650, {240, 615}, {110, 610}),
          line(0, 610)},
         {}},
        {"pocket",
         {line(50, 0), curve(110, 0, {138, 0}, {160, 22}), line(160, 50), line(160, 190),
          line(0, 190), curve(0, 50, {0, 22}, {22, 0})},
         {0, 1, 2, 5}},
    };
}

Vec2 turned(Vec2 p, double angle, Vec2 shift) {
    const double c = std::cos(angle);
    const double s = std::sin(angle);
    return shift + Vec2{c * p.x - s * p.y, s * p.x + c * p.y};
}

std::vector<Node> placed(std::vector<Node> outline, double angle, Vec2 shift) {
    for (Node& n : outline) {
        n.position = turned(n.position, angle, shift);
        n.handle_out = turned(n.handle_out, angle, shift);
        n.handle_in = turned(n.handle_in, angle, shift);
    }
    return outline;
}

double distance(Vec2 a, Vec2 b) {
    return std::hypot(a.x - b.x, a.y - b.y);
}

// Points along one segment of an outline, without the last.
std::vector<Vec2> along(const std::vector<Node>& outline, std::size_t i) {
    const pattern::Cubic c = segment_curve(outline[i], outline[(i + 1) % outline.size()]);
    std::vector<Vec2> out;
    constexpr int steps = 200;
    for (int k = 0; k < steps; ++k) {
        out.push_back(point_at(c, static_cast<double>(k) / steps));
    }
    return out;
}

std::vector<Vec2> along(const std::vector<Node>& outline) {
    std::vector<Vec2> out;
    for (std::size_t i = 0; i < outline.size(); ++i) {
        const std::vector<Vec2> part = along(outline, i);
        out.insert(out.end(), part.begin(), part.end());
    }
    return out;
}

double length(const std::vector<Node>& outline, std::size_t from, std::size_t to) {
    double sum = 0.0;
    for (std::size_t i = from; i != to; i = (i + 1) % outline.size()) {
        std::vector<Vec2> part = along(outline, i);
        part.push_back(outline[(i + 1) % outline.size()].position);
        for (std::size_t k = 0; k + 1 < part.size(); ++k) {
            sum += distance(part[k], part[k + 1]);
        }
    }
    return sum;
}

double off_line(const std::vector<Vec2>& closed, Vec2 p) {
    double best = 1e9;
    for (std::size_t i = 0; i < closed.size(); ++i) {
        const Vec2 a = closed[i];
        const Vec2 d = closed[(i + 1) % closed.size()] - a;
        const double t = std::clamp(dot(p - a, d) / std::max(dot(d, d), 1e-12), 0.0, 1.0);
        best = std::min(best, distance(p, a + t * d));
    }
    return best;
}

// Lays the outline on the true one without changing its size.
std::vector<Node> laid_on(const std::vector<Node>& outline, const std::vector<Vec2>& from,
                          const std::vector<Vec2>& to) {
    Vec2 a;
    Vec2 b;
    const double share = 1.0 / static_cast<double>(from.size());
    for (std::size_t i = 0; i < from.size(); ++i) {
        a = a + share * from[i];
        b = b + share * to[i];
    }
    double x = 0.0;
    double y = 0.0;
    for (std::size_t i = 0; i < from.size(); ++i) {
        x += dot(from[i] - a, to[i] - b);
        y += cross(from[i] - a, to[i] - b);
    }
    const double angle = std::atan2(y, x);
    return placed(outline, angle, b - turned(a, angle, {}));
}

// What a student would see comparing the traced outline with the paper.
struct Comparison {
    double worst_corner = 0.0; // mm
    double worst_length = 0.0; // mm, of the edges from corner to corner
    int edits = 0;             // points to add, move or delete
};

// `near` is the traced outline about where it belongs on the table.
Comparison compare(const Paper& paper, const std::vector<Node>& truth,
                   const std::vector<Node>& traced, const std::vector<Node>& near) {
    std::vector<std::size_t> corners;
    for (std::size_t i = 0; i < truth.size(); ++i) {
        if (std::ranges::find(paper.smooth, i) == paper.smooth.end()) {
            corners.push_back(i);
        }
    }
    std::vector<std::size_t> match;
    std::vector<Vec2> from;
    std::vector<Vec2> to;
    for (const std::size_t c : corners) {
        const auto nearest = std::ranges::min_element(
            near, {}, [&](const Node& n) { return distance(n.position, truth[c].position); });
        match.push_back(static_cast<std::size_t>(nearest - near.begin()));
        from.push_back(traced[match.back()].position);
        to.push_back(truth[c].position);
    }
    const std::vector<Node> laid = laid_on(traced, from, to);
    Comparison out;
    constexpr double close = 2.0;
    for (std::size_t i = 0; i < corners.size(); ++i) {
        const double off = distance(laid[match[i]].position, to[i]);
        out.worst_corner = std::max(out.worst_corner, off);
        out.edits += off > close ? 1 : 0;
        const std::size_t next = (i + 1) % corners.size();
        const double error =
            length(traced, match[i], match[next]) - length(truth, corners[i], corners[next]);
        out.worst_length = std::max(out.worst_length, std::abs(error));
    }
    const std::vector<Vec2> edge = along(truth);
    const std::vector<Vec2> found = along(laid);
    for (std::size_t i = 0; i < laid.size(); ++i) {
        if (std::ranges::find(match, i) != match.end()) {
            continue;
        }
        // A point off the paper's edge must be moved; one along a straight edge, deleted.
        bool on_straight = false;
        for (std::size_t k = 0; k < truth.size(); ++k) {
            const Vec2 a = truth[k].position;
            const Vec2 d = truth[(k + 1) % truth.size()].position - a;
            const double t = dot(laid[i].position - a, d) / dot(d, d);
            on_straight =
                on_straight || (truth[k].segment == SegmentKind::line && t > 0.02 && t < 0.98 &&
                                distance(laid[i].position, a + t * d) < close);
        }
        out.edits += on_straight || off_line(edge, laid[i].position) > close ? 1 : 0;
    }
    // Where the paper's edge is missed between points, a point must be added: one for each stretch.
    bool missed = false;
    for (const Vec2 p : edge) {
        const bool now = off_line(found, p) > close;
        out.edits += now && !missed ? 1 : 0;
        missed = now;
    }
    return out;
}

struct Case {
    std::size_t paper = 0;
    test::Shot shot;
    test::Light light;
    std::uint64_t seed = 0;
};

const Vec2 table_size{950.0, 800.0};

struct Result {
    std::string name;
    std::string error;
    double residual = 0.0;
    double likely = 0.0;
    Comparison off;
    std::size_t pieces = 0;
};

// The sheet of four, cut apart, a board near each corner of the table.
void lay_corners(test::Table& table) {
    const digitise::PrintedSheet page = digitise::printed_sheet(Sheet::corners);
    double top = 0.0; // of the boards
    for (const auto& black : page.black) {
        top = std::max(top, black[1].y);
    }
    constexpr double step = 96.0; // from one board to the next
    constexpr Vec2 cut{94.0, 94.0};
    const Vec2 far = table_size - cut - Vec2{4.0, 4.0};
    const std::array<Vec2, 4> places{Vec2{4.0, 4.0}, Vec2{far.x, 4.0}, Vec2{4.0, far.y}, far};
    for (std::size_t q = 0; q < places.size(); ++q) {
        const Vec2 low{10.0 + (q % 2 == 0 ? 0.0 : step), top + 5.0 - cut.y - (q < 2 ? 0.0 : step)};
        const auto put = [&](Vec2 from, Vec2 to, test::Colour colour) {
            from = places[q] + (from - low);
            to = places[q] + (to - low);
            table.fill(std::array{from, Vec2{to.x, from.y}, to, Vec2{from.x, to.y}}, colour);
        };
        put(low, low + cut, {244, 244, 242});
        for (const auto& [from, to] : page.black) {
            if (from.x >= low.x && from.y >= low.y && to.x <= low.x + cut.x &&
                to.y <= low.y + cut.y) {
                put(from, to, {28, 28, 30});
            }
        }
    }
}

struct Scene {
    Image photo;
    digitise::Camera camera;
    std::vector<Node> truth;
};

Scene scene_of(const Case& c) {
    const std::vector<Paper> all = papers();
    const Paper& paper = all[c.paper];
    constexpr std::array<test::Colour, 3> tables{
        test::Colour{120, 84, 58}, {70, 74, 80}, {178, 146, 108}};
    constexpr std::array<test::Colour, 2> sheets{test::Colour{236, 234, 228}, {205, 172, 128}};
    const std::size_t surface = c.seed % 3;
    // Brown paper on the pale wood would hide from anyone.
    const test::Colour colour = sheets[surface == 2 ? 0 : (c.seed / 3) % 2];
    test::Table table(table_size.x, table_size.y, tables[surface]);
    Scene out;
    const bool tall = c.paper == 0;
    out.truth = placed(paper.outline, tall ? 85.0 * degree : (c.seed % 5) * 3.0 * degree,
                       tall ? Vec2{250.0, 40.0} : Vec2{190.0, 60.0});
    table.fill(along(out.truth), colour);
    // The student's grain line and a label.
    const Vec2 middle = 0.25 * (out.truth[0].position + out.truth[1].position +
                                out.truth[2].position + out.truth[3].position);
    table.line(middle - Vec2{0, 25}, middle + Vec2{0, 25}, 0.8, {30, 40, 120});
    table.line(middle + Vec2{8, 0}, middle + Vec2{20, 0}, 0.8, {30, 40, 120});
    switch (c.seed % 4) {
    case 0:
    case 1:
        table.lay_sheet(Sheet::a4, {715.0, 220.0}, 2.0 * degree);
        break;
    case 2:
        lay_corners(table);
        break;
    default:
        if (c.paper == 0 || c.paper == 5) {
            table.lay_sheet(Sheet::a3, {500.0, 200.0}, -3.0 * degree);
        } else {
            table.lay_sheet(Sheet::a4, {715.0, 420.0}, -4.0 * degree);
        }
        break;
    }
    out.camera = test::camera_for(c.shot, table_size);
    out.photo = test::photograph(table, out.camera, c.light, c.seed);
    return out;
}

Result run(const Case& c) {
    const Paper paper = papers()[c.paper];
    const Scene scene = scene_of(c);
    Result r;
    r.name = paper.name;
    Message error;
    const std::optional<FlatPicture> flat =
        digitise::flatten_photo(scene.photo, digitise::check_line_mm, error);
    if (!flat) {
        r.error = error.key;
        return r;
    }
    r.residual = flat->residual_mm;
    UuidSource ids(1);
    const std::vector<TracedPaper> traced = digitise::trace_paper(*flat, ids, error);
    r.pieces = traced.size();
    if (traced.empty()) {
        r.error = error.key;
        return r;
    }
    r.likely = traced.front().error_mm;
    std::vector<Node> near = traced.front().outline;
    for (Node& n : near) {
        n.position = scene.camera.table_point(flat->camera->project(n.position).value_or(Vec2{}))
                         .value_or(Vec2{});
    }
    r.off = compare(paper, scene.truth, traced.front().outline, near);
    return r;
}

// Every case, several at a time.
std::vector<Result> run_all(const std::vector<Case>& cases) {
    std::vector<Result> out(cases.size());
    std::atomic<std::size_t> next = 0;
    std::vector<std::thread> threads;
    const unsigned count = std::clamp(std::thread::hardware_concurrency() / 2, 1U, 8U);
    for (unsigned t = 0; t < count; ++t) {
        threads.emplace_back([&] {
            for (std::size_t i = next++; i < cases.size(); i = next++) {
                out[i] = run(cases[i]);
            }
        });
    }
    for (std::thread& t : threads) {
        t.join();
    }
    return out;
}

std::vector<Case> sixty() {
    constexpr std::array<std::array<double, 2>, 3> lenses{
        std::array{0.0, 0.0}, {-0.08, 0.02}, {0.05, -0.02}};
    std::vector<Case> out;
    for (std::size_t i = 0; i < 60; ++i) {
        Case c;
        c.paper = i % 6;
        c.seed = 100 + i + i / 6;
        const auto n = static_cast<double>(i);
        c.shot.tilt = 35.0 * degree * std::fmod(n * 0.618, 1.0);
        c.shot.towards = 2.0 * std::numbers::pi * std::fmod(n * 0.382 + 0.1, 1.0);
        c.shot.roll = 20.0 * degree * (std::fmod(n * 0.271, 1.0) - 0.5);
        c.shot.focal = 0.68 + 0.25 * std::fmod(n * 0.453, 1.0);
        c.shot.k1 = lenses[(i / 6) % 3][0];
        c.shot.k2 = lenses[(i / 6) % 3][1];
        c.light.level = (i / 6) % 2 == 0 ? 0.95 : 0.55;
        out.push_back(c);
    }
    return out;
}

} // namespace

TEST_CASE(
    "FR-IMP-03, NFR-QUAL-06, M5 C2, C4: sixty photos of six pieces trace to the paper's size") {
    const std::vector<Result> results = run_all(sixty());
    int exact = 0;
    int easy = 0;
    int sure = 0;
    for (const Result& r : results) {
        CAPTURE(r.name);
        CAPTURE(r.residual);
        CAPTURE(r.likely);
        CAPTURE(r.off.worst_length);
        CAPTURE(r.off.worst_corner);
        CHECK(r.error == "");
        CHECK(r.pieces == 1); // not the sheets, and not the marks on the paper
        CHECK(r.residual < 0.1);
        // NFR-QUAL-06, or a warning.
        CHECK((r.off.worst_length < 2.0 || r.likely > digitise::warn_error_mm));
        // The warning is about the right size.
        CHECK(r.off.worst_length < std::max(1.0, r.likely));
        exact += r.off.worst_length < 2.0 ? 1 : 0;
        easy += r.off.worst_corner < 2.0 && r.off.edits <= 10 ? 1 : 0;
        sure += r.likely < digitise::warn_error_mm ? 1 : 0;
    }
    MESSAGE("within 2 mm: ", exact, "; few edits: ", easy, "; no warning: ", sure, " of 60");
    CHECK(exact >= 54);
    CHECK(easy >= 48);
}

namespace {

// A waistband-sized strip beside sheets that a test lays its own way.
struct Strip {
    static constexpr double length = 400.0;
    std::optional<FlatPicture> flat;
    std::vector<TracedPaper> traced;

    [[nodiscard]] double longest_edge() const {
        const std::vector<Node>& o = traced.at(0).outline;
        double best = 0.0;
        for (std::size_t i = 0; i < o.size(); ++i) {
            best = std::max(best, distance(o[i].position, o[(i + 1) % o.size()].position));
        }
        return best;
    }
};

Strip photograph_strip(const std::function<void(test::Table&)>& lay, double measured_line_mm) {
    test::Table table(600.0, 520.0, {70, 74, 80});
    table.fill(std::array{Vec2{60, 40}, Vec2{140, 40}, Vec2{140, 440}, Vec2{60, 440}},
               {236, 234, 228});
    lay(table);
    test::Shot shot;
    shot.tilt = 25.0 * degree;
    shot.towards = 0.5;
    const digitise::Camera camera = test::camera_for(shot, table.size);
    Strip out;
    Message error;
    out.flat = digitise::flatten_photo(photograph(table, camera, {}, 5), measured_line_mm, error);
    REQUIRE(out.flat.has_value());
    UuidSource ids(1);
    out.traced = digitise::trace_paper(*out.flat, ids, error);
    REQUIRE(out.traced.size() == 1);
    return out;
}

} // namespace

TEST_CASE("FR-IMP-03, PRD 4.2.1, M5 C3: a sheet that is not flat is warned about") {
    const Strip good =
        photograph_strip([](test::Table& t) { t.lay_sheet(Sheet::a4, {250, 100}, 0.0); }, 150.0);
    CHECK(good.flat->residual_mm < 0.1);
    CHECK(good.longest_edge() == doctest::Approx(Strip::length).epsilon(0.002));

    // The middle of the sheet stands 20 mm off the table, so the slanting camera sees it moved.
    const Strip bent = photograph_strip(
        [](test::Table& t) {
            t.lay_sheet(Sheet::a4, {250, 100}, 0.0, [](Vec2 p) {
                const double rise = 20.0 * std::sin(std::numbers::pi * p.y / 297.0);
                return p - rise * std::tan(25.0 * degree) * Vec2{std::cos(0.5), std::sin(0.5)};
            });
        },
        150.0);
    CHECK(bent.flat->residual_mm > digitise::warn_error_mm);
    CHECK(bent.traced[0].error_mm > digitise::warn_error_mm);
}

TEST_CASE("FR-IMP-03, M5 C3: a sheet printed small measures true once its line is measured") {
    const Strip strip = photograph_strip(
        [](test::Table& t) {
            t.lay_sheet(Sheet::a4, {250, 100}, 0.0, [](Vec2 p) { return 0.97 * p; });
        },
        0.97 * digitise::check_line_mm);
    CHECK(strip.flat->residual_mm < 0.1);
    CHECK(strip.longest_edge() == doctest::Approx(Strip::length).epsilon(0.002));
}

TEST_CASE("FR-IMP-05, M5 C6: a scan of known scale traces like a photo") {
    const std::vector<Paper> all = papers();
    const Paper& paper = all[5];
    test::Table table(210.0, 297.0, {60, 60, 64});
    const std::vector<Node> truth = placed(paper.outline, 0.05, {25.0, 40.0});
    table.fill(along(truth), {236, 234, 228});
    constexpr double mm = 25.4 / 150.0; // 150 dots to the inch
    Image scan{static_cast<std::uint32_t>(210.0 / mm), static_cast<std::uint32_t>(297.0 / mm), {}};
    for (std::uint32_t y = 0; y < scan.height; ++y) {
        for (std::uint32_t x = 0; x < scan.width; ++x) {
            for (const double c : table.at({(x + 0.5) * mm, (scan.height - y - 0.5) * mm})) {
                scan.rgba.push_back(static_cast<std::uint8_t>(std::lround(c)));
            }
            scan.rgba.push_back(255);
        }
    }
    const FlatPicture flat = digitise::flat_scan(std::move(scan), mm);
    CHECK(flat.residual_mm == 0.0);
    UuidSource ids(1);
    Message error;
    const std::vector<TracedPaper> traced = digitise::trace_paper(flat, ids, error);
    REQUIRE(traced.size() == 1);
    CHECK(traced[0].error_mm == 0.0);
    const Comparison off = compare(paper, truth, traced[0].outline, traced[0].outline);
    CHECK(off.worst_corner < 0.5);
    CHECK(off.worst_length < 0.5);
    CHECK(off.edits <= 10);
}

TEST_CASE("FR-IMP-03: a photo without a sheet, or with nothing but the sheet, says so") {
    test::Table table(600.0, 520.0, {70, 74, 80});
    const digitise::Camera camera = test::camera_for({}, table.size);
    Message error;
    CHECK(!digitise::flatten_photo(photograph(table, camera, {}, 1), 150.0, error).has_value());
    CHECK(error.key == "digitise.error.no_sheet");
    table.lay_sheet(Sheet::a4, {200, 100}, 0.1);
    const std::optional<FlatPicture> flat =
        digitise::flatten_photo(photograph(table, camera, {}, 1), 150.0, error);
    REQUIRE(flat.has_value());
    CHECK(error.key == "");
    UuidSource ids(1);
    CHECK(digitise::trace_paper(*flat, ids, error).empty());
    CHECK(error.key == "digitise.error.no_paper");
    CHECK(!digitise::flatten_photo({}, 150.0, error).has_value());
    CHECK(error.key == "digitise.error.failed");
    CHECK(digitise::trace_paper({}, ids, error).empty());
    CHECK(error.key == "digitise.error.failed");
}
