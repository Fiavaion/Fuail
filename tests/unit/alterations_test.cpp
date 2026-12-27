// The fit tutor's alterations on a front cut as a left and a right piece (FR-AI-02 stage 2). Where
// the two are linked, an edit to either changes both (FR-PAT-05), so what they are sewn to has to
// change on both sides too.
#include <fuail/core/alterations.hpp>
#include <fuail/core/commands.hpp>
#include <fuail/core/fit.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/sewing.hpp>
#include <fuail/core/uuid.hpp>

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <vector>

namespace {

using namespace fuail;
using fit::AlterationKind;
using fit::FindingKind;
using nlohmann::json;
using pattern::Vec2;

// Two fronts 200 mm wide that meet at x = 0 and a back of 400 mm, all 600 mm long: the pieces 0, 1
// and 2. Seam 0 is the centre front; seams 1 and 2 are the sides, of piece 0 and of piece 1.
pattern::Project dress(bool linked) {
    UuidSource ids(7);
    pattern::Document doc{pattern::Project{}};
    const auto run = [&](const char* command, const json& arguments) {
        REQUIRE_FALSE(doc.run(command, arguments.dump()));
    };
    const auto rectangle = [&](double x, double width) {
        run("piece.create_rectangle", {{"id", ids.next().to_string()},
                                       {"name", "Front"},
                                       {"origin", {x, 0.0}},
                                       {"width", width},
                                       {"height", 600.0}});
    };
    rectangle(0.0, 200.0);
    run("piece.mirror", {{"piece", doc.project().pieces[0].id.to_string()},
                         {"id", ids.next().to_string()},
                         {"axis_start", {0.0, 0.0}},
                         {"axis_end", {0.0, 600.0}},
                         {"linked", linked}});
    rectangle(500.0, 400.0);
    pattern::Project out = doc.project();
    // The upright edge of a piece at x, sewn from the bottom up.
    const auto upright = [&](const pattern::Piece& piece, double x) {
        const std::size_t n = piece.outline.size();
        for (std::size_t e = 0; e < n; ++e) {
            const Vec2 a = piece.outline[e].position;
            const Vec2 b = piece.outline[(e + 1) % n].position;
            if (a.x == x && b.x == x) {
                const Uuid& edge = piece.outline[e].id;
                return std::vector<pattern::SeamRun>{
                    {piece.id, {edge, 0.0}, {edge, 1.0}, a.y > b.y}};
            }
        }
        FAIL("no such edge");
        return std::vector<pattern::SeamRun>{};
    };
    const auto sew = [&](std::size_t a, double at_a, std::size_t b, double at_b) {
        pattern::Seam seam;
        seam.id = ids.next();
        seam.a = upright(out.pieces[a], at_a);
        seam.b = upright(out.pieces[b], at_b);
        out.seams.push_back(seam);
    };
    sew(0, 0.0, 1, 0.0);
    sew(0, 200.0, 2, 500.0);
    sew(1, -200.0, 2, 900.0);
    REQUIRE_FALSE(pattern::validate(out));
    return out;
}

fit::Finding on(const pattern::Project& project, std::size_t piece, FindingKind kind, Vec2 at,
                double amount) {
    fit::Finding f;
    f.kind = kind;
    f.at_piece = project.pieces[piece].id;
    f.at_mm = at;
    f.amount = amount;
    f.pieces = {project.pieces[piece].id};
    return f;
}

struct Size {
    double width = 0.0;
    double hem = 0.0; // the width between the two lowest corners
    double length = 0.0;
};
Size size(const pattern::Piece& piece) {
    const auto [left, right] =
        std::ranges::minmax(piece.outline, {}, [](const pattern::Node& n) { return n.position.x; });
    const auto [low, high] =
        std::ranges::minmax(piece.outline, {}, [](const pattern::Node& n) { return n.position.y; });
    std::vector<double> bottom;
    for (const pattern::Node& n : piece.outline) {
        if (n.position.y < 100.0) {
            bottom.push_back(n.position.x);
        }
    }
    return {right.position.x - left.position.x,
            *std::ranges::max_element(bottom) - *std::ranges::min_element(bottom),
            high.position.y - low.position.y};
}

// The pattern with the one alteration made.
pattern::Project altered(const pattern::Project& project, const fit::Finding& finding,
                         fit::Alteration& made) {
    fit::Report report;
    report.findings = {finding};
    const std::vector<fit::Alteration> all = fit::alterations(project, report, UuidSource(8));
    REQUIRE(all.size() == 1);
    made = all.front();
    REQUIRE_FALSE(made.steps.empty());
    pattern::Document doc(project);
    REQUIRE_FALSE(doc.run("pattern.steps", fit::steps_json(made)));
    for (const pattern::Seam& seam : doc.project().seams) {
        const auto measure = pattern::measure_seam(doc.project(), seam);
        REQUIRE(measure);
        CHECK(std::abs(measure->mismatch) < 0.5);
    }
    return doc.project();
}

} // namespace

TEST_CASE("FR-AI-02, FR-PAT-05: letting out one of a linked pair lets out all round") {
    const pattern::Project before = dress(true);
    for (const std::size_t piece : {0U, 1U}) {
        CAPTURE(piece);
        fit::Alteration a;
        const pattern::Project after = altered(
            before, on(before, piece, FindingKind::strain, {piece == 0 ? 150.0 : -150.0, 300.0}, 0),
            a);
        CHECK(a.pieces.size() == 3);
        CHECK(a.seams.size() == 3);
        double more = 0.0;
        for (std::size_t i = 0; i < 3; ++i) {
            more += size(after.pieces[i]).width - size(before.pieces[i]).width;
        }
        CHECK(more == doctest::Approx(a.amount));
        CHECK(a.amount >= 20.0);
    }
}

TEST_CASE("FR-AI-02: length is folded out all the way round, linked or not") {
    for (const bool linked : {true, false}) {
        const pattern::Project before = dress(linked);
        for (const std::size_t piece : {0U, 1U}) {
            CAPTURE(linked);
            CAPTURE(piece);
            fit::Alteration a;
            const pattern::Project after = altered(before,
                                                   on(before, piece, FindingKind::extra_length,
                                                      {piece == 0 ? 100.0 : -100.0, 300.0}, 24.0),
                                                   a);
            CHECK(a.pieces.size() == 3);
            for (const pattern::Piece& p : after.pieces) {
                CHECK(size(p).length == doctest::Approx(576.0));
            }
        }
    }
}

TEST_CASE("FR-AI-02, FR-PAT-05: the hem of either of a linked pair can be levelled") {
    const pattern::Project before = dress(true);
    for (const std::size_t piece : {0U, 1U}) {
        CAPTURE(piece);
        fit::Alteration a;
        const pattern::Project after = altered(
            before, on(before, piece, FindingKind::hem, {piece == 0 ? 100.0 : -100.0, 0.0}, 12.0),
            a);
        CHECK(a.pieces.size() == 2);
        for (const std::size_t i : {0U, 1U}) {
            const auto& outline = after.pieces[i].outline;
            CHECK(std::ranges::any_of(outline, [](const pattern::Node& n) {
                return std::abs(n.position.y - 12.0) < 1e-6;
            }));
        }
    }
}

TEST_CASE("FR-AI-02, FR-PAT-05: width moved across one side seam moves across the other too") {
    const pattern::Project before = dress(true);
    for (const std::size_t piece : {0U, 1U, 2U}) {
        CAPTURE(piece);
        const Vec2 at = piece == 0   ? Vec2{200.0, 300.0}
                        : piece == 1 ? Vec2{-200.0, 300.0}
                                     : Vec2{500.0, 300.0};
        fit::Finding f = on(before, piece, FindingKind::side_seam, at, 2.0);
        f.pieces = {before.pieces[piece == 1 ? 1 : 0].id, before.pieces[2].id}; // front, back
        fit::Alteration a;
        const pattern::Project after = altered(before, f, a);
        CHECK(a.seams.size() == 2);
        const double more = std::round(600.0 * std::tan(2.0 * 3.14159265358979 / 180.0));
        CHECK(a.amount == doctest::Approx(more));
        CHECK(size(after.pieces[0]).hem == doctest::Approx(200.0 + more));
        CHECK(size(after.pieces[1]).hem == doctest::Approx(200.0 + more));
        CHECK(size(after.pieces[2]).hem == doctest::Approx(400.0 - 2.0 * more));
    }
}
