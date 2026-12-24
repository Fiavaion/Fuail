#include "screenshot.hpp"

#include <fuail/core/image.hpp>
#include <fuail/core/paths.hpp>

#include <fstream>
#include <ios>
#include <vector>

namespace fuail::app {

bool write_png(const std::string& path, std::uint32_t width, std::uint32_t height,
               std::span<const std::uint8_t> rgba) {
    const std::vector<std::uint8_t> bytes = io::encode_png(width, height, rgba);
    std::ofstream out(to_path(path), std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
    out.close();
    return !out.fail();
}

} // namespace fuail::app
