#include "view.hpp"

#include <algorithm>
#include <format>
#include <string>

namespace fuail::app::editor {

namespace {
constexpr double mm_per_inch = 25.4;
constexpr double mm_per_cm = 10.0;
} // namespace

Vec2 View::to_screen(Vec2 p) const {
    return {canvas_min_.x + 0.5 * canvas_size_.x + (p.x - centre_.x) * scale_,
            canvas_min_.y + 0.5 * canvas_size_.y - (p.y - centre_.y) * scale_};
}

Vec2 View::to_pattern(Vec2 s) const {
    return {centre_.x + (s.x - canvas_min_.x - 0.5 * canvas_size_.x) / scale_,
            centre_.y - (s.y - canvas_min_.y - 0.5 * canvas_size_.y) / scale_};
}

void View::pan_pixels(Vec2 d) {
    centre_ = {centre_.x - d.x / scale_, centre_.y + d.y / scale_};
}

void View::zoom_at(Vec2 s, double factor) {
    const Vec2 before = to_pattern(s);
    scale_ = std::clamp(scale_ * factor, min_scale, max_scale);
    const Vec2 after = to_pattern(s);
    centre_ = centre_ + (before - after);
}

void View::fit(Vec2 lo, Vec2 hi, double margin) {
    const double w = std::max(hi.x - lo.x, 1.0);
    const double h = std::max(hi.y - lo.y, 1.0);
    const double avail_w = std::max(canvas_size_.x - 2.0 * margin, 1.0);
    const double avail_h = std::max(canvas_size_.y - 2.0 * margin, 1.0);
    scale_ = std::clamp(std::min(avail_w / w, avail_h / h), min_scale, max_scale);
    centre_ = 0.5 * (lo + hi);
}

void View::reset(Vec2 centre, double scale) {
    centre_ = centre;
    scale_ = std::clamp(scale, min_scale, max_scale);
}

double to_unit(double mm, Unit unit) {
    switch (unit) {
    case Unit::mm:
        return mm;
    case Unit::cm:
        return mm / mm_per_cm;
    case Unit::inch:
        return mm / mm_per_inch;
    }
    return mm;
}

double from_unit(double value, Unit unit) {
    switch (unit) {
    case Unit::mm:
        return value;
    case Unit::cm:
        return value * mm_per_cm;
    case Unit::inch:
        return value * mm_per_inch;
    }
    return value;
}

int unit_decimals(Unit unit) {
    return unit == Unit::mm ? 1 : 2;
}

const char* unit_symbol_key(Unit unit) {
    switch (unit) {
    case Unit::mm:
        return "app.unit.mm";
    case Unit::cm:
        return "app.unit.cm";
    case Unit::inch:
        return "app.unit.inch";
    }
    return "app.unit.mm";
}

std::string format_length(double mm, Unit unit) {
    return std::format("{:.{}f}", to_unit(mm, unit), unit_decimals(unit));
}

} // namespace fuail::app::editor
