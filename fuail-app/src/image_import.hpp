// Reading a picture the user chooses for a fabric (FR-FAB-07): PNG everywhere, and on Windows any
// format the system reads (JPEG, TIFF, BMP and more).
#pragma once

#include <fuail/core/image.hpp>
#include <fuail/core/message.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace fuail::app {

// Pictures are made no larger than this a side as they are read: 0.1 mm a pixel for a print 400 mm
// wide, and a size every graphics card takes.
inline constexpr std::uint32_t max_picture_side = 4096;

// The endings read_picture() can read, without the dot; the first is the usual one.
[[nodiscard]] std::vector<std::string> picture_extensions();

struct Picture {
    Image image; // turned as its camera noted
    // The pixels across in the file, which may be more than the image keeps.
    std::uint32_t width_in_file = 0;
    // What the file says of its size, as scanners do; nullopt when it says nothing useful. Cameras
    // and screens write 72 or 96, which mean nothing, so only more than that counts.
    std::optional<double> dots_per_inch;
};

// The picture in the file at `path` (UTF-8). nullopt, with `error` set, when the file cannot be
// opened or holds no picture this system reads.
[[nodiscard]] std::optional<Picture> read_picture(const std::string& path, Message& error);

} // namespace fuail::app
