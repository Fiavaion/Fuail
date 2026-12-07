// The pattern window's view (pan and zoom) and display units (FR-PAT-12, NFR-UX-05). Pattern
// space is millimetres with y up (D10); the screen is pixels with y down. No UI library here.
#pragma once

#include <fuail/core/pattern.hpp>

#include <cstdint>
#include <string>

namespace fuail::app::editor {

using pattern::Vec2;

class View {
public:
    static constexpr double min_scale = 0.05;  // pixels per mm
    static constexpr double max_scale = 200.0; // pixels per mm

    // The canvas rectangle on screen, in pixels.
    void set_canvas(Vec2 min, Vec2 size) {
        canvas_min_ = min;
        canvas_size_ = size;
    }
    [[nodiscard]] Vec2 canvas_min() const { return canvas_min_; }
    [[nodiscard]] Vec2 canvas_size() const { return canvas_size_; }
    [[nodiscard]] double scale() const { return scale_; }
    [[nodiscard]] Vec2 centre() const { return centre_; }

    [[nodiscard]] Vec2 to_screen(Vec2 p) const;
    [[nodiscard]] Vec2 to_pattern(Vec2 s) const;

    // Moves the drawing by `d` screen pixels.
    void pan_pixels(Vec2 d);
    // Zooms by `factor`, keeping the pattern point under screen point `s` where it is.
    void zoom_at(Vec2 s, double factor);
    // Shows the pattern rectangle lo–hi whole, with `margin` pixels to spare on every side.
    void fit(Vec2 lo, Vec2 hi, double margin);
    void reset(Vec2 centre, double scale);

private:
    Vec2 canvas_min_;
    Vec2 canvas_size_{800.0, 600.0};
    Vec2 centre_{300.0, 250.0};
    double scale_ = 1.5;
};

// Units for showing and typing lengths. Files and commands always hold millimetres.
enum class Unit : std::uint8_t { mm, cm, inch };

[[nodiscard]] double to_unit(double mm, Unit unit);
[[nodiscard]] double from_unit(double value, Unit unit);
// Decimal places worth showing for a length in this unit.
[[nodiscard]] int unit_decimals(Unit unit);
// The string-table key of the unit's short symbol, such as "mm".
[[nodiscard]] const char* unit_symbol_key(Unit unit);
// A length in mm as text in `unit`, without the symbol.
[[nodiscard]] std::string format_length(double mm, Unit unit);

} // namespace fuail::app::editor
