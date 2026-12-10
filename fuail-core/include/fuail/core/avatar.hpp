// Parametric body model: shape and pose evaluation (D11, FR-AVA-01, FR-AVA-05).
//
// Loads the runtime file baked by tools/bake_avatar from CC0 MakeHuman assets (format:
// docs/formats/avatar-runtime.md). The file stores millimetres; everything this API returns is in
// metres (D10: SI inside the core, converted here at the file boundary). Model axes: +Y up, +Z
// the body's front, +X the body's left.
//
// Nothing here throws on bad input: loading reports failures through `error`, and evaluation
// returns nullopt when given the wrong number of values.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace fuail::avatar {

struct Vec3 {
    float x = 0.0F;
    float y = 0.0F;
    float z = 0.0F;
};

// Row-major 3x3 matrix; the default is the identity.
struct Mat3 {
    std::array<float, 9> m{1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F};
};

// Rotation by `radians` about `axis` (normalised here; a zero axis gives the identity).
[[nodiscard]] Mat3 axis_angle(Vec3 axis, float radians);

// A shape control, such as height. Values run over [anchors.front(), anchors.back()] and are
// clamped to that range.
struct Parameter {
    std::string name;
    float default_value = 0.0F;
    std::vector<float> anchors;
};

struct Joint {
    std::string name;
    std::int32_t parent = -1; // index of the parent joint, always lower than this joint's; -1 root
};

// A body in its rest pose for one set of parameter values.
struct Shape {
    std::vector<Vec3> vertices; // metres
    std::vector<Vec3> joints;   // joint centres, metres
};

class BodyModel {
public:
    // Parses a runtime file held in memory. On failure returns nullopt and describes the
    // problem in `error`.
    static std::optional<BodyModel> parse(std::span<const std::byte> data, std::string& error);
    static std::optional<BodyModel> load(const std::filesystem::path& path, std::string& error);
    // The built-in body, assets/avatar/body.fuavatar, compiled into the library so that it loads
    // from a read-only install and needs no path (NFR-PLAT-05).
    static std::optional<BodyModel> builtin(std::string& error);

    [[nodiscard]] std::size_t vertex_count() const { return base_vertices_.size(); }
    [[nodiscard]] std::span<const std::array<std::uint32_t, 3>> triangles() const {
        return triangles_;
    }
    [[nodiscard]] std::span<const Parameter> parameters() const { return parameters_; }
    [[nodiscard]] std::span<const Joint> joints() const { return joints_; }
    // Skinning influences: influences() (joint, weight) pairs per vertex, weights summing to 1.
    [[nodiscard]] std::size_t influences() const { return influences_; }
    [[nodiscard]] std::span<const std::uint16_t> skin_joints() const { return skin_joints_; }
    [[nodiscard]] std::span<const float> skin_weights() const { return skin_weights_; }
    [[nodiscard]] std::optional<std::size_t> find_parameter(std::string_view name) const;
    [[nodiscard]] std::optional<std::size_t> find_joint(std::string_view name) const;
    // Each parameter's default value, in parameters() order.
    [[nodiscard]] std::vector<float> default_values() const;

    // The rest-pose body for one value per parameter (parameters() order); nullopt if the count
    // is wrong.
    [[nodiscard]] std::optional<Shape> shape(std::span<const float> values) const;

    // Linear blend skinning of `shape`. One rotation per joint, relative to the rest pose and
    // applied about the joint centre in its parent's posed frame (rest frames are aligned with
    // the model axes). All identities give back shape.vertices. Nullopt if a count is wrong.
    [[nodiscard]] std::optional<std::vector<Vec3>> pose(const Shape& shape,
                                                        std::span<const Mat3> rotations) const;

private:
    struct Target {
        std::vector<std::pair<std::uint32_t, std::uint32_t>> factors; // (parameter, anchor)
        float scale = 0.0F;                                           // metres per unit
        std::vector<std::int16_t> deltas;                             // 3 per vertex
        std::vector<Vec3> joint_deltas;                               // metres
    };

    std::vector<Parameter> parameters_;
    std::vector<Vec3> base_vertices_;
    std::vector<std::array<std::uint32_t, 3>> triangles_;
    std::vector<Joint> joints_;
    std::vector<Vec3> rest_joints_;
    std::uint32_t influences_ = 0;
    std::vector<std::uint16_t> skin_joints_; // influences_ per vertex
    std::vector<float> skin_weights_;        // influences_ per vertex
    std::vector<Target> targets_;
};

} // namespace fuail::avatar
