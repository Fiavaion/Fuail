// The walks that ship (FR-MOT-03), as tools/bake_motion made them.
#include "embedded_motion.hpp"

#include <fuail/core/motion.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace fuail::motion {

namespace {

ClipKind kind_of(const std::string& name) {
    if (name == "walk") {
        return ClipKind::walk;
    }
    if (name == "turn") {
        return ClipKind::turn;
    }
    if (name == "stand") {
        return ClipKind::stand;
    }
    throw std::runtime_error("motion: the clip library has a kind of its own, " + name);
}

std::vector<LibraryClip> read_library() {
    const auto json = nlohmann::json::parse(detail::library_json());
    std::vector<LibraryClip> out;
    for (const auto& c : json.at("clips")) {
        const auto& source = json.at("sources").at(c.at("source").get<std::string>());
        out.push_back({.id = c.at("id"),
                       .kind = kind_of(c.at("kind")),
                       .character = c.at("character"),
                       .style = c.at("style"),
                       .title = source.at("title"),
                       .author = source.at("author"),
                       .url = source.at("url"),
                       .licence = source.at("licence"),
                       .changes = source.at("changes")});
    }
    return out;
}

} // namespace

std::span<const LibraryClip> library() {
    static const std::vector<LibraryClip> clips = read_library();
    return clips;
}

std::optional<Clip> library_clip(std::string_view id) {
    const auto at = std::ranges::find(detail::embedded_clips, id, &detail::EmbeddedClip::id);
    if (at == detail::embedded_clips.end()) {
        return std::nullopt;
    }
    Message error;
    return read_motion("clip.bvh", at->bytes(), error);
}

} // namespace fuail::motion
