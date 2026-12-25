// Cloth folded flat along its pressed lines (ADR 0014).
#pragma once

#include <fuail/core/pattern.hpp>

#include <vector>

namespace fuail::pattern {

// A fold line pressed flat (180 degrees either way) that runs straight across a piece from edge to
// edge folds it before the simulation starts, as an iron would. This is where the cloth then lies.
class PressedFolds {
public:
    // `gap_mm` is the distance between one layer and the next; 0 when only the place in the
    // pattern's plane is wanted, and then centre() is not worked out.
    // Folds of `least_deg` and more count as pressed.
    PressedFolds(const Piece& piece, double gap_mm, double least_deg = 179.9);

    // Whether the piece has such lines, and they can all be folded: no two cross.
    [[nodiscard]] bool any() const { return !folds_.empty(); }

    struct Folded {
        Vec2 at;           // in the pattern's plane
        double lift = 0.0; // towards the side the cloth's right side faces where it is not folded
    };
    [[nodiscard]] Folded operator()(Vec2 p) const;
    // The centre of the folded piece's bounding box.
    [[nodiscard]] Vec2 centre() const { return centre_; }

private:
    struct Fold {
        Vec2 at;
        Vec2 along;
        double length = 0.0;
        double step = 0.0; // from one layer to the next, seen from the right side of the first
        int depth = 0;     // how many folds lie between it and the cloth that stays
    };
    static double side(const Fold& f, Vec2 p);
    [[nodiscard]] Folded fold(Vec2 p) const;

    std::vector<Fold> folds_; // the deepest first
    Vec2 base_;
    Vec2 centre_;
    double level_ = 0.0;
    Vec2 slope_;
};

} // namespace fuail::pattern
