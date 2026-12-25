// Cloth folded flat along its pressed lines (ADR 0014).
#include "pressed.hpp"

#include <fuail/core/construction.hpp>
#include <fuail/core/geometry.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace fuail::pattern {

namespace {

constexpr double on_line_mm = 0.01;

bool on_outline(const Piece& piece, Vec2 p) {
    for (std::size_t i = 0; i < piece.outline.size(); ++i) {
        if (nearest_point(loop_segment(piece.outline, i), piece.outline[i].segment, p).distance <=
            on_line_mm) {
            return true;
        }
    }
    return false;
}

} // namespace

PressedFolds::PressedFolds(const Piece& piece, double gap_mm, double least_deg) {
    for (const Path& path : piece.internals) {
        if (path.kind != PathKind::fold || path.closed || path.nodes.size() != 2 ||
            path.nodes[0].segment != SegmentKind::line ||
            !(std::abs(path.fold_angle_deg.value_or(0.0)) >= least_deg)) {
            continue;
        }
        const Vec2 a = path.nodes[0].position;
        const Vec2 b = path.nodes[1].position;
        const double length = std::sqrt(dot(b - a, b - a));
        if (length > on_line_mm && on_outline(piece, a) && on_outline(piece, b)) {
            folds_.push_back({a, (1.0 / length) * (b - a), length,
                              *path.fold_angle_deg > 0.0 ? -gap_mm : gap_mm, 0});
        }
    }
    if (folds_.empty()) {
        return;
    }
    // Lines that cross cannot all be folded flat; one that only touches another could not either.
    for (const Fold& f : folds_) {
        for (const Fold& g : folds_) {
            const double s0 = side(g, f.at);
            const double s1 = side(g, f.at + f.length * f.along);
            if (&f != &g && s0 * s1 <= 0.0) {
                folds_.clear();
                return;
            }
        }
    }
    // The cloth at the first node of the outline that is clear of every line stays; folds nearer
    // to it are folded later, taking with them what lies beyond.
    const auto clear = std::ranges::find_if(piece.outline, [&](const Node& n) {
        return std::ranges::all_of(
            folds_, [&](const Fold& f) { return std::abs(side(f, n.position)) > on_line_mm; });
    });
    if (clear == piece.outline.end()) {
        folds_.clear();
        return;
    }
    base_ = clear->position;
    for (Fold& f : folds_) {
        const Vec2 middle = f.at + 0.5 * f.length * f.along;
        f.depth = static_cast<int>(std::ranges::count_if(folds_, [&](const Fold& g) {
            return &g != &f && side(g, middle) * side(g, base_) < 0.0;
        }));
    }
    std::ranges::stable_sort(folds_, std::ranges::greater{}, &Fold::depth);

    if (gap_mm == 0.0) {
        return;
    }
    // Knife pleats step back one after another. The plane that fits the whole best is taken off, so
    // that the cloth as a whole stays where its placement puts it.
    std::array<std::array<double, 4>, 3> m{};
    const std::vector<Vec2> edge = flatten_loop(piece.outline, 1.0);
    Vec2 low{std::numeric_limits<double>::max(), std::numeric_limits<double>::max()};
    Vec2 high = -1.0 * low;
    for (std::size_t i = 0; i < edge.size(); ++i) {
        const Vec2 step = edge[(i + 1) % edge.size()] - edge[i];
        const int parts = 1 + static_cast<int>(std::sqrt(dot(step, step)) / 5.0);
        for (int k = 0; k < parts; ++k) {
            const Folded f = fold(edge[i] + (static_cast<double>(k) / parts) * step);
            low = {std::min(low.x, f.at.x), std::min(low.y, f.at.y)};
            high = {std::max(high.x, f.at.x), std::max(high.y, f.at.y)};
            const std::array<double, 4> row{1.0, f.at.x - base_.x, f.at.y - base_.y, f.lift};
            for (std::size_t r = 0; r < 3; ++r) {
                for (std::size_t c = 0; c < 4; ++c) {
                    m[r][c] += row[r] * row[c];
                }
            }
        }
    }
    centre_ = 0.5 * (low + high);
    for (std::size_t r = 0; r < 3; ++r) {
        for (std::size_t q = 0; q < 3; ++q) {
            if (q != r) {
                const double t = m[q][r] / m[r][r];
                for (std::size_t c = 0; c < 4; ++c) {
                    m[q][c] -= t * m[r][c];
                }
            }
        }
    }
    level_ = m[0][3] / m[0][0];
    slope_ = {m[1][3] / m[1][1], m[2][3] / m[2][2]};
}

double PressedFolds::side(const Fold& f, Vec2 p) {
    return cross(f.along, p - f.at);
}

PressedFolds::Folded PressedFolds::fold(Vec2 p) const {
    // From the far folds to the near ones, turning over what lies beyond each.
    Folded out{p, 0.0};
    for (const Fold& f : folds_) {
        const double s = side(f, p);
        if (std::abs(s) <= on_line_mm) {
            out.lift = 0.5 * f.step - out.lift; // half way between the layers it joins
        } else if (s * side(f, base_) < 0.0) {
            out.at = reflect(out.at, f.at, f.at + f.along);
            out.lift = f.step - out.lift;
        }
    }
    return out;
}

PressedFolds::Folded PressedFolds::operator()(Vec2 p) const {
    Folded out = fold(p);
    out.lift -= level_ + dot(slope_, out.at - base_);
    return out;
}

} // namespace fuail::pattern
