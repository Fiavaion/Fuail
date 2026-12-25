// Which reader a motion file needs (FR-MOT-01).
#include "../io/motion_import.hpp"

#include <algorithm>

namespace fuail::motion {

std::optional<Clip> read_motion(std::string_view name, std::string_view bytes, Message& error) {
    const std::size_t dot = name.rfind('.');
    std::string type(dot == std::string_view::npos ? "" : name.substr(dot));
    std::ranges::transform(type, type.begin(),
                           [](char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; });
    if (type == ".bvh") {
        return io::read_bvh(bytes, error);
    }
    if (type == ".fbx") {
        return io::read_fbx_motion(bytes, error);
    }
    error = {"motion.error.type", {}};
    return std::nullopt;
}

} // namespace fuail::motion
