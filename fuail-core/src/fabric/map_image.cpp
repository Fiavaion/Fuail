// The PNG images of property maps (D13, FR-PNT-03): 16-bit greyscale only.
#include "../io/png.hpp"

#include <fuail/core/property_maps.hpp>

#include <algorithm>
#include <array>
#include <cstddef>

namespace fuail::fabric {

using pattern::Texels;

std::vector<std::uint8_t> encode_png16(const Texels& texels) {
    std::vector<std::uint8_t> rows;
    rows.reserve(std::size_t{texels.width} * texels.height * 2);
    for (std::uint32_t r = 0; r < texels.height; ++r) {
        const std::size_t first = std::size_t{texels.height - 1 - r} * texels.width;
        for (std::uint32_t i = 0; i < texels.width; ++i) {
            const std::uint16_t v = texels.values[first + i];
            rows.push_back(static_cast<std::uint8_t>(v >> 8U));
            rows.push_back(static_cast<std::uint8_t>(v & 0xffU));
        }
    }
    return io::png::encode({texels.width, texels.height, 16, 0}, rows);
}

std::optional<Texels> decode_png16(std::span<const std::uint8_t> bytes) {
    const std::optional<io::png::Decoded> read =
        io::png::decode(bytes, pattern::max_map_side, 16, std::array<std::uint8_t, 1>{0});
    if (!read) {
        return std::nullopt;
    }
    Texels out;
    out.width = read->header.width;
    out.height = read->header.height;
    out.values.resize(std::size_t{out.width} * out.height);
    const std::size_t stride = read->header.stride();
    for (std::uint32_t r = 0; r < out.height; ++r) {
        const std::size_t first = std::size_t{out.height - 1 - r} * out.width;
        for (std::uint32_t i = 0; i < out.width; ++i) {
            const std::size_t at = r * stride + 2 * std::size_t{i};
            const unsigned v = (unsigned{read->rows[at]} << 8U) | read->rows[at + 1];
            out.values[first + i] = static_cast<std::uint16_t>(std::max(v, 1U));
        }
    }
    return out;
}

} // namespace fuail::fabric
