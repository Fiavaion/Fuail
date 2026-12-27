// Writing pictures to PNG files.
#pragma once

#include <cstdint>
#include <span>
#include <string>

namespace fuail::app {

// Writes tightly packed RGBA8 rows, the top row first and not premultiplied, to `path` (UTF-8).
// False if the file could not be written.
bool write_png(const std::string& path, std::uint32_t width, std::uint32_t height,
               std::span<const std::uint8_t> rgba);

} // namespace fuail::app
