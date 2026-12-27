// Which of a recording's bones is which part of the body (FR-MOT-02): the presets, how one is
// recognised, and the mapping file (docs/formats/motion.md).
#include <fuail/core/motion.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <iterator>

namespace fuail::motion {

namespace {

using nlohmann::json;

constexpr int mapping_schema = 1;

constexpr std::array<std::string_view, part_count> names{
    "hips",          "chest",          "neck",           "head",
    "shoulder_left", "shoulder_right", "upper_arm_left", "upper_arm_right",
    "forearm_left",  "forearm_right",  "hand_left",      "hand_right",
    "thigh_left",    "thigh_right",    "shin_left",      "shin_right",
    "foot_left",     "foot_right",     "toes_left",      "toes_right"};

Mapping preset(const std::array<std::string_view, part_count>& bones) {
    Mapping out;
    for (std::size_t p = 0; p < part_count; ++p) {
        out.emplace(static_cast<Part>(p), bones[p]);
    }
    return out;
}

bool has_bone(const Clip& clip, std::string_view name) {
    return std::ranges::find(clip.bones, name, &Bone::name) != clip.bones.end();
}

} // namespace

std::string_view part_name(Part part) {
    return names[static_cast<std::size_t>(part)];
}

std::optional<Part> find_part(std::string_view name) {
    const auto at = std::ranges::find(names, name);
    if (at == names.end()) {
        return std::nullopt;
    }
    return static_cast<Part>(std::distance(names.begin(), at));
}

bool is_needed(Part part) {
    switch (part) {
    case Part::hips:
    case Part::upper_arm_left:
    case Part::upper_arm_right:
    case Part::forearm_left:
    case Part::forearm_right:
    case Part::thigh_left:
    case Part::thigh_right:
    case Part::shin_left:
    case Part::shin_right:
    case Part::foot_left:
    case Part::foot_right:
        return true;
    default:
        return false;
    }
}

std::span<const NamedMapping> mapping_presets() {
    static const std::array<NamedMapping, 3> presets{
        NamedMapping{"xsens", preset({"Hips",       "Chest4",      "Neck",         "Head",
                                      "LeftCollar", "RightCollar", "LeftShoulder", "RightShoulder",
                                      "LeftElbow",  "RightElbow",  "LeftWrist",    "RightWrist",
                                      "LeftHip",    "RightHip",    "LeftKnee",     "RightKnee",
                                      "LeftAnkle",  "RightAnkle",  "LeftToe",      "RightToe"})},
        NamedMapping{
            "mixamo",
            preset({"Hips",          "Spine2",    "Neck",      "Head",        "LeftShoulder",
                    "RightShoulder", "LeftArm",   "RightArm",  "LeftForeArm", "RightForeArm",
                    "LeftHand",      "RightHand", "LeftUpLeg", "RightUpLeg",  "LeftLeg",
                    "RightLeg",      "LeftFoot",  "RightFoot", "LeftToeBase", "RightToeBase"})},
        NamedMapping{
            "cmu",
            preset({"Hips",          "Spine1",    "Neck",      "Head",        "LeftShoulder",
                    "RightShoulder", "LeftArm",   "RightArm",  "LeftForeArm", "RightForeArm",
                    "LeftHand",      "RightHand", "LeftUpLeg", "RightUpLeg",  "LeftLeg",
                    "RightLeg",      "LeftFoot",  "RightFoot", "LeftToeBase", "RightToeBase"})}};
    return presets;
}

std::optional<Mapping> recognise(const Clip& clip) {
    std::optional<Mapping> best;
    for (const NamedMapping& preset : mapping_presets()) {
        const std::string& hips = preset.bones.at(Part::hips);
        const auto root =
            std::ranges::find_if(clip.bones, [&](const Bone& b) { return b.name.ends_with(hips); });
        if (root == clip.bones.end()) {
            continue;
        }
        const std::string prefix = root->name.substr(0, root->name.size() - hips.size());
        Mapping found;
        for (const auto& [part, name] : preset.bones) {
            if (has_bone(clip, prefix + name)) {
                found.emplace(part, prefix + name);
            }
        }
        if (missing(clip, found).empty() && (!best || found.size() > best->size())) {
            best = std::move(found);
        }
    }
    return best;
}

std::vector<Part> missing(const Clip& clip, const Mapping& mapping) {
    std::vector<Part> out;
    for (std::size_t p = 0; p < part_count; ++p) {
        const auto part = static_cast<Part>(p);
        const auto at = mapping.find(part);
        if (is_needed(part) && (at == mapping.end() || !has_bone(clip, at->second))) {
            out.push_back(part);
        }
    }
    return out;
}

std::string to_fubones(const Mapping& mapping) {
    json bones = json::object();
    for (const auto& [part, name] : mapping) {
        bones[std::string(part_name(part))] = name;
    }
    const json root{{"schema", mapping_schema}, {"bones", std::move(bones)}};
    return root.dump(2, ' ', false, json::error_handler_t::replace) + "\n";
}

std::optional<Mapping> from_fubones(std::string_view text, Message& error) {
    const json root = json::parse(text.begin(), text.end(), nullptr, false);
    if (!root.is_object() || !root.contains("bones") || !root["bones"].is_object() ||
        !root.contains("schema") || !root["schema"].is_number_integer()) {
        error = {"motion.error.not_mapping", {}};
        return std::nullopt;
    }
    if (root["schema"] != mapping_schema) {
        error = {"motion.error.mapping_schema", {{"version", root["schema"].dump()}}};
        return std::nullopt;
    }
    Mapping out;
    for (const auto& [name, bone] : root["bones"].items()) {
        const std::optional<Part> part = find_part(name);
        if (!part || !bone.is_string()) {
            error = {"motion.error.mapping_part", {{"part", name}}};
            return std::nullopt;
        }
        out.emplace(*part, bone.get<std::string>());
    }
    return out;
}

} // namespace fuail::motion
