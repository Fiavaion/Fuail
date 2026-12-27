// Which reader a motion file needs (FR-MOT-01).
#include "../io/motion_import.hpp"

#include <fuail/core/pattern.hpp>

#include <algorithm>

namespace fuail::motion {

namespace {

// A bone's name as the project can keep it. Neither format says what its text is in; bytes that are
// not UTF-8 are read as Latin-1, so that names stay different from each other.
std::string readable(const std::string& name) {
    if (pattern::is_utf8(name)) {
        return name;
    }
    std::string out;
    for (const char c : name) {
        const unsigned byte = static_cast<unsigned char>(c);
        if (byte < 0x80U) {
            out += c;
        } else {
            out += static_cast<char>(0xC0U | (byte >> 6U));
            out += static_cast<char>(0x80U | (byte & 0x3FU));
        }
    }
    return out;
}

} // namespace

std::optional<Clip> read_motion(std::string_view name, std::string_view bytes, Message& error) {
    const std::size_t dot = name.rfind('.');
    std::string type(dot == std::string_view::npos ? "" : name.substr(dot));
    std::ranges::transform(type, type.begin(),
                           [](char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; });
    if (type != ".bvh" && type != ".fbx") {
        error = {"motion.error.type", {}};
        return std::nullopt;
    }
    std::optional<Clip> clip =
        type == ".bvh" ? io::read_bvh(bytes, error) : io::read_fbx_motion(bytes, error);
    if (clip) {
        for (Bone& bone : clip->bones) {
            bone.name = readable(bone.name);
        }
    }
    return clip;
}

} // namespace fuail::motion
