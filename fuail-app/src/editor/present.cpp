#include "present.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numbers>

namespace fuail::app::editor {

ViewMove view_move(Navigation navigation, MouseButton button, HeldKeys keys) {
    if (button == MouseButton::right && !keys.shift && !keys.ctrl && !keys.alt) {
        return ViewMove::orbit;
    }
    if (navigation == Navigation::maya) {
        if (!keys.alt || keys.shift || keys.ctrl) {
            return ViewMove::none;
        }
        switch (button) {
        case MouseButton::left:
            return ViewMove::orbit;
        case MouseButton::middle:
            return ViewMove::pan;
        case MouseButton::right:
            return ViewMove::zoom;
        }
        return ViewMove::none;
    }
    if (button != MouseButton::middle || keys.alt || (keys.shift && keys.ctrl)) {
        return ViewMove::none;
    }
    return keys.shift ? ViewMove::pan : (keys.ctrl ? ViewMove::zoom : ViewMove::orbit);
}

double zoom_factor(double right, double up) {
    constexpr double per_line = 0.12;
    return std::exp(-per_line * (right + up));
}

int Turntable::frames() const {
    return std::max(1, static_cast<int>(std::lround(seconds * frames_per_second)));
}

double Turntable::angle(int i) const {
    return 2.0 * std::numbers::pi * i / frames();
}

std::string picture_name(int i) {
    std::array<char, 24> buffer{};
    std::snprintf(buffer.data(), buffer.size(), "%04d.png", i + 1);
    return buffer.data();
}

std::vector<std::string> ffmpeg_arguments(const std::string& folder, int frames_per_second,
                                          const std::string& video) {
    // FFmpeg reads % in the folder's own name as a pattern too, unless it is doubled.
    std::string pictures;
    for (const char c : folder) {
        pictures += c;
        if (c == '%') {
            pictures += c;
        }
    }
    // yuv420p: what every player can show.
    return {"-hide_banner",
            "-loglevel",
            "error",
            "-nostdin",
            "-y",
            "-framerate",
            std::to_string(frames_per_second),
            "-i",
            pictures + "/%04d.png",
            "-pix_fmt",
            "yuv420p",
            video};
}

} // namespace fuail::app::editor
