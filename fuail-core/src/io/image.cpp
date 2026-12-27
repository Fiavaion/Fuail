#include "png.hpp"

#include <fuail/core/image.hpp>

#include <algorithm>
#include <array>
#include <cmath>

namespace fuail {

Image halved(const Image& image, bool colour) {
    static const std::array<float, 256> light = [] {
        std::array<float, 256> out{};
        for (std::size_t i = 0; i < out.size(); ++i) {
            const float c = static_cast<float>(i) / 255.0F;
            out[i] = c <= 0.04045F ? c / 12.92F : std::pow((c + 0.055F) / 1.055F, 2.4F);
        }
        return out;
    }();
    Image out{std::max(image.width / 2, 1U), std::max(image.height / 2, 1U), {}};
    out.rgba.resize(std::size_t{out.width} * out.height * 4);
    for (std::uint32_t y = 0; y < out.height; ++y) {
        for (std::uint32_t x = 0; x < out.width; ++x) {
            for (std::size_t c = 0; c < 4; ++c) {
                const bool as_light = colour && c < 3;
                float sum = 0.0F;
                for (std::uint32_t k = 0; k < 4; ++k) {
                    const std::uint32_t px = std::min(2 * x + k % 2, image.width - 1);
                    const std::uint32_t py = std::min(2 * y + k / 2, image.height - 1);
                    const std::uint8_t value =
                        image.rgba[(std::size_t{py} * image.width + px) * 4 + c];
                    sum += as_light ? light.at(value) : static_cast<float>(value) / 255.0F;
                }
                float mean = 0.25F * sum;
                if (as_light) {
                    mean = mean <= 0.0031308F ? 12.92F * mean
                                              : 1.055F * std::pow(mean, 1.0F / 2.4F) - 0.055F;
                }
                out.rgba[(std::size_t{y} * out.width + x) * 4 + c] =
                    static_cast<std::uint8_t>(std::lround(255.0F * mean));
            }
        }
    }
    return out;
}

namespace io {

std::vector<std::uint8_t> encode_png(std::uint32_t width, std::uint32_t height,
                                     std::span<const std::uint8_t> rgba) {
    bool opaque = true;
    for (std::size_t i = 3; i < rgba.size(); i += 4) {
        opaque = opaque && rgba[i] == 255;
    }
    if (!opaque) {
        return png::encode({width, height, 8, 6}, rgba);
    }
    std::vector<std::uint8_t> rgb;
    rgb.reserve(rgba.size() / 4 * 3);
    for (std::size_t i = 0; i < rgba.size(); i += 4) {
        rgb.insert(rgb.end(), {rgba[i], rgba[i + 1], rgba[i + 2]});
    }
    return png::encode({width, height, 8, 2}, rgb);
}

std::optional<Image> decode_png(std::span<const std::uint8_t> bytes) {
    std::optional<png::Decoded> read =
        png::decode(bytes, max_image_side, 8, std::array<std::uint8_t, 2>{2, 6});
    if (!read) {
        return std::nullopt;
    }
    Image out{read->header.width, read->header.height, {}};
    if (read->header.colour == 6) {
        out.rgba = std::move(read->rows);
        return out;
    }
    out.rgba.reserve(read->rows.size() / 3 * 4);
    for (std::size_t i = 0; i < read->rows.size(); i += 3) {
        out.rgba.insert(out.rgba.end(), {read->rows[i], read->rows[i + 1], read->rows[i + 2], 255});
    }
    return out;
}

} // namespace io

} // namespace fuail
