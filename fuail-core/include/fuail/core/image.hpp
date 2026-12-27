// Pictures: a fabric's print and normal map in the project container (FR-FAB-07, D13), and what
// the app saves (FR-VIS-05). 8-bit PNG, read by code written to refuse a damaged or hostile file.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace fuail {

inline constexpr std::uint32_t max_image_side = 8192;

struct Image {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> rgba; // the top row first, not premultiplied

    friend bool operator==(const Image&, const Image&) = default;
};

struct ImageSize {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};

// An image half as wide and high, at least 1 by 1, each pixel the mean of four; `colour` averages
// the colours as light (sRGB) and not as numbers.
[[nodiscard]] Image halved(const Image& image, bool colour);

namespace io {

// RGB when every pixel is opaque, otherwise RGBA. `rgba` holds width x height pixels.
[[nodiscard]] std::vector<std::uint8_t> encode_png(std::uint32_t width, std::uint32_t height,
                                                   std::span<const std::uint8_t> rgba);
// Reads 8-bit RGB or RGBA, not interlaced, up to max_image_side a side; nullopt for anything else.
[[nodiscard]] std::optional<Image> decode_png(std::span<const std::uint8_t> bytes);
// The size a PNG's header gives, read without its pixels; nullopt for anything else.
[[nodiscard]] std::optional<ImageSize> png_size(std::span<const std::uint8_t> bytes);

} // namespace io

} // namespace fuail
