// The parts of the PNG format its two users share: 16-bit grey property maps
// (fabric/map_image.cpp) and 8-bit colour pictures (io/image.cpp). Internal to fuail-core.
// Written by hand because miniz writes 8-bit PNG only, and the usual small readers are not meant
// for files from strangers.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace fuail::io::png {

struct Header {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint8_t depth = 8;  // bits a channel
    std::uint8_t colour = 6; // PNG's colour type: 0 grey, 2 RGB, 6 RGBA

    [[nodiscard]] std::size_t pixel_bytes() const {
        const std::size_t channels = colour == 0 ? 1 : (colour == 2 ? 3 : 4);
        return channels * depth / 8;
    }
    [[nodiscard]] std::size_t stride() const { return width * pixel_bytes(); }
};

// `rows` holds height rows of stride() bytes, the top row first.
[[nodiscard]] std::vector<std::uint8_t> encode(const Header& header,
                                               std::span<const std::uint8_t> rows);

struct Decoded {
    Header header;
    std::vector<std::uint8_t> rows; // as for encode()
};
// nullopt unless the file is whole, no more than `max_side` pixels a side, not interlaced, and of
// this depth and one of these colour types.
[[nodiscard]] std::optional<Decoded> decode(std::span<const std::uint8_t> bytes,
                                            std::uint32_t max_side, std::uint8_t depth,
                                            std::span<const std::uint8_t> colours);

} // namespace fuail::io::png
