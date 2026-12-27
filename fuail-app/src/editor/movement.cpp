#include "movement.hpp"

#include "editor.hpp"
#include "project_file.hpp"

#include <fuail/core/paths.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <filesystem>
#include <format>
#include <fstream>
#include <ios>
#include <string_view>
#include <utility>

namespace fuail::app::editor {

using nlohmann::json;

namespace {

motion::Mapping mapping_of(const std::map<std::string, std::string>& bones) {
    motion::Mapping out;
    for (const auto& [part, bone] : bones) {
        if (const std::optional<motion::Part> known = motion::find_part(part)) {
            out[*known] = bone;
        }
    }
    return out;
}

std::map<std::string, std::string> bones_of(const motion::Mapping& mapping) {
    std::map<std::string, std::string> out;
    for (const auto& [part, bone] : mapping) {
        out.emplace(motion::part_name(part), bone);
    }
    return out;
}

std::string_view text_of(const std::vector<std::uint8_t>& bytes) {
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

} // namespace

std::optional<RecordingFacts>
recording_facts(const pattern::Recording& recording,
                const std::map<std::string, std::vector<std::uint8_t>>& files) {
    const auto found = files.find(recording.file);
    Message ignored;
    const std::optional<motion::Clip> clip =
        found == files.end() ? std::nullopt
                             : motion::read_motion(recording.file, text_of(found->second), ignored);
    if (!clip) {
        return std::nullopt;
    }
    RecordingFacts out{.bones = {}, .seconds = clip->length()};
    for (const motion::Bone& bone : clip->bones) {
        out.bones.push_back(bone.name);
    }
    return out;
}

std::vector<motion::Part> parts_missing(const pattern::Recording& recording,
                                        const RecordingFacts& facts) {
    std::vector<motion::Part> out;
    for (std::size_t k = 0; k < motion::part_count; ++k) {
        const auto part = static_cast<motion::Part>(k);
        const auto bone = recording.bones.find(std::string(motion::part_name(part)));
        if (motion::is_needed(part) &&
            (bone == recording.bones.end() ||
             std::ranges::find(facts.bones, bone->second) == facts.bones.end())) {
            out.push_back(part);
        }
    }
    return out;
}

std::optional<std::map<std::string, std::string>> read_bones(const std::string& path,
                                                             Message& error) {
    const std::optional<std::string> text = read_file(path);
    if (!text) {
        error = {"app.file.error.read", {{"path", path}}};
        return std::nullopt;
    }
    const std::optional<motion::Mapping> mapping = motion::from_fubones(*text, error);
    return mapping ? std::optional(bones_of(*mapping)) : std::nullopt;
}

std::optional<Message> write_bones(const std::string& path, const pattern::Recording& recording) {
    const std::string text = motion::to_fubones(mapping_of(recording.bones));
    std::ofstream out(to_path(path), std::ios::binary);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    out.close();
    return out ? std::nullopt : std::optional(Message{"app.file.error.write", {{"path", path}}});
}

// --- the editor's part ---------------------------------------------------------------------------

bool Editor::set_runway(std::string_view character) {
    return run("motion.set_runway", json{{"character", character}}.dump());
}

bool Editor::add_step(std::string_view clip) {
    return run("motion.add_step", json{{"clip", clip}}.dump());
}

bool Editor::add_step(const Uuid& recording, double seconds) {
    return run("motion.add_step",
               json{{"recording", recording.to_string()}, {"seconds", seconds}}.dump());
}

bool Editor::set_step(const pattern::MotionStep& step) {
    json args{{"step", step.id.to_string()}, {"seconds", step.seconds}};
    if (step.recording) {
        args["from_s"] = step.from_s;
        args["repeats"] = step.repeats;
    }
    return run("motion.set_step", args.dump());
}

bool Editor::move_step(const Uuid& step, std::size_t to) {
    return run("motion.set_step", json{{"step", step.to_string()}, {"position", to}}.dump());
}

bool Editor::delete_step(const Uuid& step) {
    return run("motion.delete_step", json{{"step", step.to_string()}}.dump());
}

bool Editor::set_movement(double fade_s, int fps) {
    return run("motion.set", json{{"fade_s", fade_s}, {"fps", fps}}.dump());
}

bool Editor::import_recording(const std::string& path) {
    const std::filesystem::path from = to_path(path);
    const std::string name = path_text(from.filename());
    const std::optional<std::string> bytes = name.empty() ? std::nullopt : read_file(path);
    if (!bytes) {
        status_ = Message{"app.file.error.read", {{"path", path}}};
        return false;
    }
    Message error;
    const std::optional<motion::Clip> clip = motion::read_motion(name, *bytes, error);
    if (!clip) {
        status_ = error;
        return false;
    }
    // Kept as "motion/<name>", or "motion/<n>/<name>" when another file already has the name.
    const std::vector<std::uint8_t> data(bytes->begin(), bytes->end());
    std::string entry = "motion/" + name;
    const auto taken = [&] {
        const auto there = files_.find(entry);
        return there != files_.end() && there->second != data;
    };
    for (int n = 2; taken(); ++n) {
        entry = std::format("motion/{}/{}", n, name);
    }
    const bool added = files_.emplace(entry, data).second;
    json args{{"name", path_text(from.stem())}, {"file", entry}};
    if (const std::optional<motion::Mapping> known = motion::recognise(*clip)) {
        args["bones"] = bones_of(*known);
    }
    if (!run("motion.import", args.dump())) {
        if (added) {
            files_.erase(entry);
        }
        return false;
    }
    return true;
}

bool Editor::set_recording_bones(const Uuid& recording,
                                 const std::map<std::string, std::string>& bones) {
    return run("motion.set_recording",
               json{{"recording", recording.to_string()}, {"bones", bones}}.dump());
}

bool Editor::delete_recording(const Uuid& recording) {
    return run("motion.delete_recording", json{{"recording", recording.to_string()}}.dump());
}

} // namespace fuail::app::editor
