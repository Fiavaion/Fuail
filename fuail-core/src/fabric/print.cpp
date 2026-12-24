// Print placement (FR-VIS-02): see fuail/core/print.hpp.
#include <fuail/core/fabric.hpp>
#include <fuail/core/geometry.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/print.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace fuail::fabric {

using pattern::Vec2;

const Fabric& fabric_of(const pattern::Project& project, const Uuid& piece) {
    if (const auto it = project.assignments.find(piece); it != project.assignments.end()) {
        const auto f = std::ranges::find(project.fabrics, it->second, &pattern::ProjectFabric::id);
        if (f != project.fabrics.end()) {
            return f->fabric;
        }
    }
    return default_fabric();
}

PrintFrame print_frame(const pattern::Project& project, const pattern::Piece& piece) {
    PrintFrame frame;
    Vec2 along{0.0, 1.0};
    if (piece.grainline) {
        frame.origin = piece.grainline->start;
        const Vec2 d = piece.grainline->end - piece.grainline->start;
        const double len = std::hypot(d.x, d.y);
        if (len > 0.0) {
            along = (1.0 / len) * d;
        }
    } else {
        frame.origin = pattern::outline_centre(piece);
    }
    const Vec2 across{along.y, -along.x};
    frame.width_mm = fabric_of(project, piece.id).appearance.print_width_mm;
    double turn = 0.0;
    const auto print = std::ranges::find(project.prints, piece.id, &pattern::Print::piece);
    if (print != project.prints.end()) {
        frame.origin = frame.origin + print->offset_mm.x * across + print->offset_mm.y * along;
        frame.width_mm *= print->scale;
        turn = print->rotation_degrees * std::numbers::pi / 180.0;
    }
    const double c = std::cos(turn);
    const double s = std::sin(turn);
    frame.across = c * across + s * along;
    frame.along = c * along - s * across;
    return frame;
}

Vec2 print_point(const PrintFrame& frame, Vec2 point_mm) {
    const Vec2 d = point_mm - frame.origin;
    return {pattern::dot(d, frame.across) / frame.width_mm,
            pattern::dot(d, frame.along) / frame.width_mm};
}

} // namespace fuail::fabric
