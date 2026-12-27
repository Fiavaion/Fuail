// Presenting the garment (FR-VIS-04, 05, 06): what the mouse does in the 3D window under each
// navigation convention, the sizes and steps of pictures and turntables, and the command that makes
// a video of them, and exporting the garment to a file. No ImGui, Dawn or processes here.
#pragma once

#include "drape.hpp"

#include <fuail/core/message.hpp>
#include <fuail/core/obj.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace fuail::app::editor {

// Which program's mouse the 3D window follows (FR-VIS-06).
enum class Navigation : std::uint8_t { blender, maya };

enum class MouseButton : std::uint8_t { left, middle, right };
enum class ViewMove : std::uint8_t { none, orbit, pan, zoom };

struct HeldKeys {
    bool shift = false;
    bool ctrl = false;
    bool alt = false;
};

// What dragging does to the view. Blender: the middle button turns it, with Shift moves it, with
// Ctrl zooms. Maya: with Alt held, left turns, middle moves, right zooms. In both, a plain drag of
// the right button turns it too, for a mouse without a middle button. `none` leaves the drag to
// the tool in hand.
[[nodiscard]] ViewMove view_move(Navigation navigation, MouseButton button, HeldKeys keys);

// The factor for OrbitCamera::zoom of a drag to the right and up by these font heights.
[[nodiscard]] double zoom_factor(double right, double up);

// Picture sizes on offer, width by height; the largest is 4K (FR-VIS-05).
inline constexpr std::array<std::pair<std::uint32_t, std::uint32_t>, 5> picture_sizes{
    {{1280, 720}, {1920, 1080}, {3840, 2160}, {1080, 1920}, {2160, 3840}}};

// One turn of the garment as a run of pictures.
struct Turntable {
    double seconds = 8.0; // 1 to 60
    int frames_per_second = 30;

    [[nodiscard]] int frames() const;
    // How far the view has gone round in frame `i`, radians: frame frames() would be frame 0.
    [[nodiscard]] double angle(int i) const;
};

// "0001.png" and so on: the name of picture `i`, from 0, in a sequence.
[[nodiscard]] std::string picture_name(int i);

// FFmpeg's arguments for a video of the pictures in `folder`, written to `video` (D18). FFmpeg
// takes the format, and the codec it prefers for it, from the file's extension.
[[nodiscard]] std::vector<std::string>
ffmpeg_arguments(const std::string& folder, int frames_per_second, const std::string& video);

// Exports the garment as it hangs now (FR-EXP-01, FR-EXP-02): a .glb with its materials, or an
// OBJ in the units and axes of `frame`. Returns the reason when it was not written.
[[nodiscard]] std::optional<Message> save_glb(const Drape& drape, const Files& files, bool thick,
                                              const std::string& path);
[[nodiscard]] std::optional<Message> save_obj(const Drape& drape, bool thick, io::ExportFrame frame,
                                              const std::string& path);

} // namespace fuail::app::editor
