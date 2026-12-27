// Pictures where no system reader is used yet (see image_import.hpp): PNG only.
#include "image_import.hpp"

#include <fuail/core/paths.hpp>

#include <algorithm>
#include <fstream>
#include <ios>
#include <iterator>
#include <utility>

namespace fuail::app {

std::vector<std::string> picture_extensions() {
    return {"png"};
}

std::optional<Picture> read_picture(const std::string& path, Message& error) {
    std::ifstream in(to_path(path), std::ios::binary);
    if (!in) {
        error = {"app.file.error.read", {{"path", path}}};
        return std::nullopt;
    }
    const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)),
                                          std::istreambuf_iterator<char>());
    std::optional<Image> image = io::decode_png(bytes);
    if (!image) {
        error = {"app.fabric.look.error.picture", {{"path", path}}};
        return std::nullopt;
    }
    const std::uint32_t width_in_file = image->width;
    while (std::max(image->width, image->height) > max_picture_side) {
        *image = halved(*image, true);
    }
    return Picture{std::move(*image), width_in_file, std::nullopt};
}

} // namespace fuail::app
