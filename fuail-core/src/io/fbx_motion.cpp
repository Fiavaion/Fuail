// The skeleton and animation of an FBX file (FR-MOT-01), through ufbx. Taken: every bone and what
// it hangs from, moved as the file's first animation says, one pose for each of its frames. The
// rest pose is the one the skin was bound in, if the file has it.
#include "../motion/rotation.hpp"
#include "motion_import.hpp"

#include <cmath>
#include <memory>
#include <ufbx.h>

namespace fuail::io {

namespace {

using motion::Clip;
using motion::Quat;
using motion::V3;

constexpr std::size_t max_memory = std::size_t{4} << 30U;

Quat turn_of(const ufbx_quat& q) {
    return motion::normalised({q.w, q.x, q.y, q.z});
}
V3 point_of(const ufbx_vec3& v) {
    return {v.x, v.y, v.z};
}
bool is_usable(V3 v) {
    return std::abs(v.x) <= 1e6 && std::abs(v.y) <= 1e6 && std::abs(v.z) <= 1e6;
}

} // namespace

std::optional<Clip> read_fbx_motion(std::string_view bytes, Message& error) {
    ufbx_load_opts options{};
    options.ignore_geometry = true;
    options.ignore_embedded = true;
    options.temp_allocator.memory_limit = max_memory;
    options.result_allocator.memory_limit = max_memory;
    ufbx_error load_error{};
    const std::unique_ptr<ufbx_scene, decltype(&ufbx_free_scene)> scene(
        ufbx_load_memory(bytes.data(), bytes.size(), &options, &load_error), ufbx_free_scene);
    if (!scene) {
        error = {"fbx.error.unreadable", {}};
        return std::nullopt;
    }
    std::vector<bool> wanted(scene->nodes.count, false);
    for (std::size_t n = 0; n < scene->nodes.count; ++n) {
        const ufbx_node* node = scene->nodes.data[n];
        if (node->attrib_type != UFBX_ELEMENT_BONE) {
            continue;
        }
        for (; node != nullptr && !node->is_root && !wanted[node->typed_id]; node = node->parent) {
            wanted[node->typed_id] = true;
        }
    }
    // Parents before children, which the file's order need not be.
    Clip clip;
    std::vector<const ufbx_node*> nodes;
    std::vector<std::int32_t> number(scene->nodes.count, -1);
    std::vector<const ufbx_node*> open{scene->root_node};
    while (!open.empty()) {
        const ufbx_node* node = open.back();
        open.pop_back();
        if (!node->is_root) {
            number[node->typed_id] = static_cast<std::int32_t>(nodes.size());
            nodes.push_back(node);
        }
        for (std::size_t c = node->children.count; c-- > 0;) {
            const ufbx_node* child = node->children.data[c];
            if (wanted[child->typed_id]) {
                open.push_back(child);
            }
        }
    }
    const ufbx_anim_stack* stack =
        scene->anim_stacks.count > 0 ? scene->anim_stacks.data[0] : nullptr;
    const double rate = scene->settings.frames_per_second;
    if (nodes.empty() || stack == nullptr || !(stack->time_end > stack->time_begin)) {
        error = {"motion.error.still", {}};
        return std::nullopt;
    }
    if (!(rate >= 1.0) || !(rate <= 1000.0) || nodes.size() > max_motion_bones ||
        (stack->time_end - stack->time_begin) * rate * static_cast<double>(nodes.size()) >
            static_cast<double>(max_motion_poses)) {
        error = {"motion.error.too_large", {}};
        return std::nullopt;
    }
    clip.frame_time = 1.0 / rate;
    const auto frames =
        static_cast<std::size_t>(std::lround((stack->time_end - stack->time_begin) * rate)) + 1;

    // Scaled bones move what hangs from them further out; the scale itself has no use here.
    std::vector<double> scale(nodes.size());
    const auto place = [&](std::size_t b, const ufbx_transform& t, V3& at, Quat& turn) {
        const std::int32_t parent = clip.bones[b].parent;
        const double above = parent < 0 ? 1.0 : scale[static_cast<std::size_t>(parent)];
        at = above * point_of(t.translation);
        turn = turn_of(t.rotation);
        scale[b] = above * std::cbrt(std::abs(t.scale.x * t.scale.y * t.scale.z));
        return is_usable(at) && std::isfinite(turn.w + turn.x + turn.y + turn.z) && scale[b] <= 1e6;
    };
    const auto bad = [&error]() -> std::optional<Clip> {
        error = {"fbx.error.bad_position", {}};
        return std::nullopt;
    };
    for (std::size_t b = 0; b < nodes.size(); ++b) {
        const ufbx_node& node = *nodes[b];
        motion::Bone bone;
        bone.name.assign(node.name.data, node.name.length);
        bone.parent = node.parent->is_root ? -1 : number[node.parent->typed_id];
        clip.bones.push_back(std::move(bone));
        ufbx_transform rest = node.local_transform;
        if (node.bind_pose != nullptr) {
            if (const ufbx_bone_pose* bound = ufbx_get_bone_pose(node.bind_pose, &node)) {
                rest = ufbx_matrix_to_transform(&bound->bone_to_parent);
            }
        }
        V3 at;
        if (!place(b, rest, at, clip.bones[b].rest)) {
            return bad();
        }
        clip.bones[b].offset = motion::narrow(at);
    }
    clip.offsets.reserve(frames * nodes.size());
    clip.turns.reserve(frames * nodes.size());
    for (std::size_t f = 0; f < frames; ++f) {
        const double time = stack->time_begin + static_cast<double>(f) * clip.frame_time;
        for (std::size_t b = 0; b < nodes.size(); ++b) {
            V3 at;
            Quat turn;
            if (!place(b, ufbx_evaluate_transform(stack->anim, nodes[b], time), at, turn)) {
                return bad();
            }
            clip.offsets.push_back(motion::narrow(at));
            clip.turns.push_back(turn);
        }
    }
    return clip;
}

} // namespace fuail::io
