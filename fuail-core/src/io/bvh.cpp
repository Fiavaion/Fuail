// The BVH reader (FR-MOT-01, NFR-QUAL-05): a tree of joints, then one line of numbers a frame.
// Lines need not be kept to: the frames are read as a run of numbers.
#include "../motion/rotation.hpp"
#include "motion_import.hpp"

#include <charconv>
#include <cmath>
#include <numbers>
#include <system_error>

namespace fuail::io {

namespace {

using motion::Clip;
using motion::Quat;
using motion::V3;

enum class Channel : std::uint8_t { x, y, z, turn_x, turn_y, turn_z };

class Reader {
public:
    explicit Reader(std::string_view text) : text_(text) {}

    std::optional<Clip> read(Message& error) {
        if (word() != "HIERARCHY") {
            error = {"motion.error.not_bvh", {}};
            return std::nullopt;
        }
        // One tree. A file of several people has more; the first is taken.
        if (!tree() || !frames()) {
            error = {too_large_ ? "motion.error.too_large" : "motion.error.damaged",
                     {{"line", std::to_string(line())}}};
            return std::nullopt;
        }
        return std::move(clip_);
    }

private:
    static bool is_space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }
    void skip() {
        while (at_ < text_.size() && is_space(text_[at_])) {
            ++at_;
        }
    }
    std::string_view word() {
        skip();
        const std::size_t from = at_;
        while (at_ < text_.size() && !is_space(text_[at_])) {
            ++at_;
        }
        return text_.substr(from, at_ - from);
    }
    // A joint's name, which may have spaces in it: the rest of the line.
    std::string name() {
        const std::size_t end = std::min(text_.find('\n', at_), text_.size());
        std::string_view line = text_.substr(at_, end - at_);
        at_ = end;
        while (!line.empty() && is_space(line.front())) {
            line.remove_prefix(1);
        }
        while (!line.empty() && (is_space(line.back()) || line.back() == '{')) {
            if (line.back() == '{') { // on the same line: give it back
                at_ = static_cast<std::size_t>(line.data() + line.size() - 1 - text_.data());
            }
            line.remove_suffix(1);
        }
        return std::string(line);
    }
    bool number(double& out) {
        std::string_view w = word();
        if (w.starts_with('+')) {
            w.remove_prefix(1);
        }
        const auto [end, code] = std::from_chars(w.data(), w.data() + w.size(), out);
        // Beyond this a float cannot hold a millimetre, and nothing real is so far away.
        return code == std::errc{} && end == w.data() + w.size() && std::abs(out) <= 1e6;
    }
    bool point(motion::Vec3& out) {
        V3 v;
        if (!number(v.x) || !number(v.y) || !number(v.z)) {
            return false;
        }
        out = motion::narrow(v);
        return true;
    }

    bool tree() {
        std::vector<std::int32_t> open; // the bones whose braces are not closed yet
        while (true) {
            const std::string_view w = word();
            if (w == "ROOT" || w == "JOINT") {
                if ((w == "ROOT") != open.empty() || !clip_.bones.empty() == open.empty()) {
                    return false;
                }
                if (clip_.bones.size() >= max_motion_bones) {
                    too_large_ = true;
                    return false;
                }
                motion::Bone bone;
                bone.name = name();
                bone.parent = open.empty() ? -1 : open.back();
                if (word() != "{") {
                    return false;
                }
                open.push_back(static_cast<std::int32_t>(clip_.bones.size()));
                clip_.bones.push_back(std::move(bone));
                channels_.emplace_back();
            } else if (w == "OFFSET" && !open.empty()) {
                if (!point(clip_.bones[static_cast<std::size_t>(open.back())].offset)) {
                    return false;
                }
            } else if (w == "CHANNELS" && !open.empty()) {
                if (!channels(channels_[static_cast<std::size_t>(open.back())])) {
                    return false;
                }
            } else if (w == "End" && !open.empty()) {
                name(); // "Site"
                motion::Vec3 tip;
                if (word() != "{" || word() != "OFFSET" || !point(tip) || word() != "}") {
                    return false;
                }
                clip_.bones[static_cast<std::size_t>(open.back())].tip = tip;
            } else if (w == "}" && !open.empty()) {
                open.pop_back();
                if (open.empty()) {
                    return true;
                }
            } else {
                return false;
            }
        }
    }

    bool channels(std::vector<Channel>& out) {
        double count = 0.0;
        if (!out.empty() || !number(count) || count < 0.0 || count > 6.0) {
            return false;
        }
        for (int i = 0; i < static_cast<int>(count); ++i) {
            const std::string_view w = word();
            constexpr std::array<std::string_view, 6> names{"Xposition", "Yposition", "Zposition",
                                                            "Xrotation", "Yrotation", "Zrotation"};
            const auto it = std::ranges::find(names, w);
            if (it == names.end()) {
                return false;
            }
            out.push_back(static_cast<Channel>(it - names.begin()));
        }
        return true;
    }

    bool frames() {
        std::string_view w = word();
        while (w != "MOTION") { // further trees
            if (w.empty()) {
                return false;
            }
            if (w == "ROOT") {
                return false; // whose numbers are on the same lines as the first's
            }
            w = word();
        }
        double count = 0.0;
        if (word() != "Frames:") {
            return false;
        }
        const bool counted = number(count);
        if (count > static_cast<double>(max_motion_poses)) {
            too_large_ = true;
        }
        if (!counted || count < 1.0 || word() != "Frame" || word() != "Time:" ||
            !number(clip_.frame_time) || clip_.frame_time < 1e-4 || clip_.frame_time > 10.0) {
            return false;
        }
        if (count * static_cast<double>(clip_.bones.size()) >
            static_cast<double>(max_motion_poses)) {
            too_large_ = true;
            return false;
        }
        const auto frames = static_cast<std::size_t>(count);
        // At least a character and a space for each number, so a short file asks for little memory.
        std::size_t each = 0;
        for (const std::vector<Channel>& c : channels_) {
            each += c.size();
        }
        if (each == 0 || frames > (text_.size() - at_) / (2 * each) + 1) {
            return false;
        }
        clip_.offsets.reserve(frames * clip_.bones.size());
        clip_.turns.reserve(frames * clip_.bones.size());
        for (std::size_t f = 0; f < frames; ++f) {
            for (std::size_t b = 0; b < clip_.bones.size(); ++b) {
                V3 at = motion::wide(clip_.bones[b].offset);
                Quat turn;
                for (const Channel c : channels_[b]) {
                    double value = 0.0;
                    if (!number(value)) {
                        return false;
                    }
                    const double angle = value * std::numbers::pi / 180.0;
                    switch (c) {
                    case Channel::x:
                        at.x = value;
                        break;
                    case Channel::y:
                        at.y = value;
                        break;
                    case Channel::z:
                        at.z = value;
                        break;
                    case Channel::turn_x:
                        turn = turn * motion::about({1, 0, 0}, angle);
                        break;
                    case Channel::turn_y:
                        turn = turn * motion::about({0, 1, 0}, angle);
                        break;
                    case Channel::turn_z:
                        turn = turn * motion::about({0, 0, 1}, angle);
                        break;
                    }
                }
                clip_.offsets.push_back(motion::narrow(at));
                clip_.turns.push_back(motion::normalised(turn));
            }
        }
        return true;
    }

    [[nodiscard]] std::ptrdiff_t line() const {
        return 1 + std::ranges::count(text_.substr(0, at_), '\n');
    }

    std::string_view text_;
    std::size_t at_ = 0;
    Clip clip_;
    std::vector<std::vector<Channel>> channels_; // of each bone
    bool too_large_ = false;
};

} // namespace

std::optional<Clip> read_bvh(std::string_view text, Message& error) {
    if (text.starts_with("\xEF\xBB\xBF")) {
        text.remove_prefix(3);
    }
    return Reader(text).read(error);
}

} // namespace fuail::io
