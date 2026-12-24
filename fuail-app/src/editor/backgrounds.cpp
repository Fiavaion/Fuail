// Pictures laid behind the pattern for tracing (FR-IMP-05, FR-IMP-07).
#include "editor.hpp"

#include <fuail/core/svg.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <utility>

namespace fuail::app::editor {

using nlohmann::json;
using pattern::Background;

namespace {

// Pictures start this strong, so that the lines drawn over them can be read.
constexpr double start_opacity = 0.6;

} // namespace

std::optional<std::array<Vec2, 4>> Editor::background_corners(const Background& b) const {
    const auto file = files_.find(b.image);
    const std::optional<ImageSize> pixels =
        file == files_.end() ? std::nullopt : io::png_size(file->second);
    if (!pixels) {
        return std::nullopt;
    }
    const double a = b.rotation_degrees * std::numbers::pi / 180.0;
    const Vec2 across = pixels->width * b.mm_per_pixel * Vec2{std::cos(a), std::sin(a)};
    const Vec2 up = pixels->height * b.mm_per_pixel * Vec2{-std::sin(a), std::cos(a)};
    return std::array{b.origin, b.origin + across, b.origin + across + up, b.origin + up};
}

bool Editor::add_background(const std::string& name, const Image& image, double width_mm) {
    const auto [entry, added] = keep_image(name, image);
    if (!run("background.add", json{{"image", entry},
                                    {"origin", json::array({0.0, 0.0})},
                                    {"mm_per_pixel", width_mm / image.width},
                                    {"opacity", start_opacity}}
                                   .dump())) {
        if (added) {
            files_.erase(entry);
        }
        return false;
    }
    fit_all();
    return true;
}

bool Editor::add_traced(std::vector<pattern::Piece> pieces, const std::string& name,
                        const Image& picture, double mm_per_pixel) {
    // The picture only shows where to draw, so it is kept no finer than the eye needs.
    constexpr std::uint32_t most_side = 2048;
    Image kept = picture;
    Background b;
    while (std::max(kept.width, kept.height) > most_side) {
        // An odd last row, the lowest, is left out.
        b.origin.y += kept.height % 2 * mm_per_pixel;
        kept = halved(kept, true);
        mm_per_pixel *= 2.0;
    }
    const auto [entry, added] = keep_image(name, kept);
    b.id = UuidSource().next();
    b.image = entry;
    b.mm_per_pixel = mm_per_pixel;
    b.opacity = start_opacity;
    if (!add_pattern(std::move(pieces), {b})) {
        if (added) {
            files_.erase(entry);
        }
        return false;
    }
    return true;
}

bool Editor::set_background(const Background& b) {
    return run("background.set", json{{"background", b.id.to_string()},
                                      {"origin", json::array({b.origin.x, b.origin.y})},
                                      {"mm_per_pixel", b.mm_per_pixel},
                                      {"rotation_degrees", b.rotation_degrees},
                                      {"opacity", b.opacity},
                                      {"locked", b.locked},
                                      {"visible", b.visible}}
                                     .dump());
}

bool Editor::delete_background(const Uuid& id) {
    return run("background.delete", json{{"background", id.to_string()}}.dump());
}

bool Editor::scale_background_by_tape(const Background& b, double real_mm) {
    if (!tape_) {
        return false;
    }
    const std::optional<double> factor = io::scale_factor(tape_->start, tape_->end, real_mm);
    if (!factor) {
        status_ = Message{"app.background.error.distance", {}};
        return false;
    }
    // About the tape's start, so that the place measured from stays where it is.
    const auto scaled = [&](Vec2 p) { return tape_->start + *factor * (p - tape_->start); };
    Background next = b;
    next.mm_per_pixel *= *factor;
    next.origin = scaled(b.origin);
    if (!set_background(next)) {
        return false;
    }
    tape_ = TapeReading{tape_->start, scaled(tape_->end), real_mm, std::nullopt};
    return true;
}

} // namespace fuail::app::editor
