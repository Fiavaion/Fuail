// Writing captured frames to PNG files.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace fuail::app {

// Writes tightly packed RGBA8 rows (top row first) to `path` (UTF-8) as an opaque PNG.
// False if the file could not be written.
bool write_png(const std::string& path, std::uint32_t width, std::uint32_t height,
               std::vector<std::uint8_t> rgba);

} // namespace fuail::app
