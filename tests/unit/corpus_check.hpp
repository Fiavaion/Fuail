// Checks imported pieces against a corpus sidecar, <name>.expect.json (M1 criterion A1,
// FR-IMP-01, FR-IMP-02, NFR-QUAL-06). Shared by the SVG and DXF tests.
#pragma once

#include <fuail/core/geometry.hpp>
#include <fuail/core/pattern.hpp>

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <optional>
#include <string>
#include <vector>

namespace fuail::test {

struct PieceMeasure {
    double width = 0.0;
    double height = 0.0;
    double perimeter = 0.0;
    double area = 0.0;
};

inline PieceMeasure measure(const pattern::Piece& piece) {
    double min_x = std::numeric_limits<double>::infinity();
    double min_y = min_x;
    double max_x = -min_x;
    double max_y = -min_x;
    for (const pattern::Vec2 p : pattern::flatten_loop(piece.outline, 1e-4)) {
        min_x = std::min(min_x, p.x);
        min_y = std::min(min_y, p.y);
        max_x = std::max(max_x, p.x);
        max_y = std::max(max_y, p.y);
    }
    return {max_x - min_x, max_y - min_y, pattern::loop_length(piece.outline),
            std::abs(pattern::signed_area(piece.outline))};
}

// Matches each expected piece to a different imported piece: by name when the sidecar names it,
// else by the nearest area, else by the nearest width, height and perimeter. Checks the
// bounding box and perimeter within 0.5 mm, the area within 0.5 mm along the perimeter, and the
// hole, internal line and notch counts when the sidecar gives them. Returns the largest length
// error, in mm.
inline double check_corpus_pieces(const std::vector<pattern::Piece>& pieces,
                                  const nlohmann::json& expect) {
    constexpr double tolerance = 0.5;
    const nlohmann::json& wanted = expect.at("pieces");
    CHECK(pieces.size() == wanted.size());
    std::vector<PieceMeasure> got;
    for (const pattern::Piece& p : pieces) {
        got.push_back(measure(p));
    }
    std::vector<bool> used(pieces.size(), false);
    double worst = 0.0;
    for (const nlohmann::json& e : wanted) {
        const PieceMeasure want{e.at("width").get<double>(), e.at("height").get<double>(),
                                e.at("perimeter").get<double>(), e.value("area", 0.0)};
        std::optional<std::size_t> match;
        if (e.contains("name")) {
            const std::string name = e.at("name").get<std::string>();
            for (std::size_t i = 0; i < pieces.size() && !match; ++i) {
                if (!used[i] && pieces[i].name == name) {
                    match = i;
                }
            }
            CHECK_MESSAGE(match.has_value(), "no imported piece named ", name);
        }
        if (!match) {
            double best = std::numeric_limits<double>::infinity();
            for (std::size_t i = 0; i < pieces.size(); ++i) {
                const PieceMeasure& m = got[i];
                const double score = e.contains("area")
                                         ? std::abs(m.area - want.area)
                                         : std::hypot(m.width - want.width, m.height - want.height,
                                                      m.perimeter - want.perimeter);
                if (!used[i] && score < best) {
                    best = score;
                    match = i;
                }
            }
        }
        REQUIRE_MESSAGE(match.has_value(), "more expected pieces than imported");
        used[*match] = true;
        const pattern::Piece& piece = pieces[*match];
        const PieceMeasure& m = got[*match];
        CAPTURE(piece.name);
        const double error =
            std::max({std::abs(m.width - want.width), std::abs(m.height - want.height),
                      std::abs(m.perimeter - want.perimeter)});
        worst = std::max(worst, error);
        CHECK(error <= tolerance);
        if (e.contains("area")) {
            CHECK(std::abs(m.area - want.area) <= tolerance * want.perimeter);
        }
        if (e.contains("holes")) {
            CHECK(piece.holes.size() == e.at("holes").get<std::size_t>());
        }
        if (e.contains("internals")) {
            CHECK(piece.internals.size() == e.at("internals").get<std::size_t>());
        }
        if (e.contains("notches")) {
            CHECK(piece.notches.size() == e.at("notches").get<std::size_t>());
        }
    }
    return worst;
}

} // namespace fuail::test
