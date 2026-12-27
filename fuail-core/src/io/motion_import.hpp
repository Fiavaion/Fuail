// The readers behind motion::read_motion().
#pragma once

#include <fuail/core/motion.hpp>

#include <cstddef>

namespace fuail::io {

// Beyond these a recording is refused: 30 minutes at 120 frames a second, and far more bones than
// any body has.
inline constexpr std::size_t max_motion_bones = 1000;
inline constexpr std::size_t max_motion_poses = 50'000'000; // frames times bones

[[nodiscard]] std::optional<motion::Clip> read_bvh(std::string_view text, Message& error);
[[nodiscard]] std::optional<motion::Clip> read_fbx_motion(std::string_view bytes, Message& error);

} // namespace fuail::io
