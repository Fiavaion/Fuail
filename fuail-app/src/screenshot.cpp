#include "screenshot.hpp"

#include <cstddef>
#include <limits>

// stb_image_write opens files with fopen; this makes it treat the path as UTF-8 on Windows.
#define STBIW_WINDOWS_UTF8
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

namespace fuail::app {

bool write_png(const std::string& path, std::uint32_t width, std::uint32_t height,
               std::vector<std::uint8_t> rgba) {
    constexpr std::size_t channels = 4;
    constexpr auto max_side = static_cast<std::uint32_t>(std::numeric_limits<int>::max() / 4);
    if (width == 0 || height == 0 || width > max_side || height > max_side ||
        rgba.size() != std::size_t{width} * height * channels) {
        return false;
    }
    // The window is opaque; whatever alpha the frame left behind is not shown.
    for (std::size_t i = channels - 1; i < rgba.size(); i += channels) {
        rgba[i] = std::numeric_limits<std::uint8_t>::max();
    }
    const auto stride = static_cast<int>(std::size_t{width} * channels);
    return stbi_write_png(path.c_str(), static_cast<int>(width), static_cast<int>(height), channels,
                          rgba.data(), stride) != 0;
}

} // namespace fuail::app
