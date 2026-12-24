// Parametric body model: shape, bone frames, poses and landmarks (D11, FR-AVA-01, FR-AVA-05,
// ADR 0006).
//
// Loads the runtime file baked by tools/bake_avatar from CC0 MakeHuman assets (format:
// docs/formats/avatar-runtime.md, version 2). The file stores millimetres; everything this API
// returns is in metres (D10: SI inside the core, converted here at the file boundary). Model
// axes: +Y up, +Z the body's front, +X the body's left. A shape stands on the floor: its lowest
// rest-pose vertex is at Y = 0.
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

// A shape control, such as height or measure-waist-circ. Values run over
// [anchors.front(), anchors.back()] and are clamped to that range.
struct Parameter {
    std::string name;
    float default_value = 0.0F;
    std::vector<float> anchors;
};

struct Joint {
    std::string name;
    std::int32_t parent = -1; // index of the parent joint, always lower than this joint's; -1 root
};

// A named body point (FR-AVA-03, 06): a vertex of the mesh, the same vertex for every shape.
struct Landmark {
    std::string name;
    std::uint32_t vertex = 0;
};

// A body in its rest pose (MakeHuman's A pose) for one set of parameter values, on the floor.
struct Shape {
    std::vector<Vec3> vertices; // metres
    std::vector<Vec3> heads;    // joint centres (bone heads), metres
    std::vector<Vec3> tails;    // bone tails, metres
    float lift = 0.0F; // metres the body was raised to stand on Y = 0 (minus its lowest Y before)
};

// Where one joint's skinning moves a rest point v: to rotation * v + translation.
struct SkinTransform {
    Mat3 rotation;
    Vec3 translation; // metres
};

// A posed body: skinned vertices and the posed joint centres.
struct Posed {
    std::vector<Vec3> vertices; // metres
    std::vector<Vec3> heads;    // metres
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
    [[nodiscard]] std::span<const Landmark> landmarks() const { return landmarks_; }
    // Skinning influences: influences() (joint, weight) pairs per vertex, weights summing to 1,
    // strongest first.
    [[nodiscard]] std::size_t influences() const { return influences_; }
    [[nodiscard]] std::span<const std::uint16_t> skin_joints() const { return skin_joints_; }
    [[nodiscard]] std::span<const float> skin_weights() const { return skin_weights_; }
    [[nodiscard]] std::optional<std::size_t> find_parameter(std::string_view name) const;
    [[nodiscard]] std::optional<std::size_t> find_joint(std::string_view name) const;
    // The vertex index of a named landmark, such as "waist_front".
    [[nodiscard]] std::optional<std::uint32_t> find_landmark(std::string_view name) const;
    // Each parameter's default value, in parameters() order.
    [[nodiscard]] std::vector<float> default_values() const;

    // Names of the poses in the file ("a", "relaxed", "t"), in file order.
    [[nodiscard]] std::vector<std::string_view> pose_names() const;
    // The rotations of a named pose, one per joint in its bone's rest frame (identity where the
    // pose leaves a joint alone); nullopt for an unknown name.
    [[nodiscard]] std::optional<std::vector<Mat3>> pose_rotations(std::string_view name) const;

    // The rest-pose body for one value per parameter (parameters() order), standing on Y = 0;
    // nullopt if the count is wrong.
    [[nodiscard]] std::optional<Shape> shape(std::span<const float> values) const;

    // Each bone's rest frame for `shape`, in model axes: the columns are the bone's X, Y and Z
    // axes, with Y pointing from head to tail (Blender's bone convention, roll about Y).
    // Nullopt if the shape does not belong to this model.
    [[nodiscard]] std::optional<std::vector<Mat3>> rest_frames(const Shape& shape) const;

    // Linear blend skinning of `shape`. One rotation per joint, in its bone's rest frame and
    // relative to the rest pose. All identities give back the shape. Posing does not re-floor.
    // Nullopt if a count is wrong.
    [[nodiscard]] std::optional<Posed> pose(const Shape& shape,
                                            std::span<const Mat3> rotations) const;

    // Each joint's skinning transform for `shape` posed by `rotations` (as pose()); a vertex
    // moves to the weighted sum of its influences' transforms. Nullopt if a count is wrong.
    [[nodiscard]] std::optional<std::vector<SkinTransform>>
    skin_transforms(const Shape& shape, std::span<const Mat3> rotations) const;

private:
    using Factors = std::vector<std::pair<std::uint32_t, std::uint32_t>>; // (parameter, anchor)

    // One vector of the shared basis of the dense macro targets.
    struct BasisVector {
        float scale = 0.0F;               // metres per unit of `deltas`
        std::vector<std::int16_t> deltas; // 3 per vertex
        std::vector<Vec3> heads;          // metres, per joint
        std::vector<Vec3> tails;          // metres, per joint
    };
    struct MacroTarget {
        Factors factors;
        std::vector<float> coefficients; // one per basis vector
    };
    struct SparseTarget {
        Factors factors;
        std::vector<std::uint16_t> vertices; // strictly increasing
        float scale = 0.0F;                  // metres per unit of `deltas`
        std::vector<std::int16_t> deltas;    // 3 per listed vertex
        std::vector<std::uint16_t> joints;   // strictly increasing
        std::vector<Vec3> heads;             // metres, per listed joint
        std::vector<Vec3> tails;             // metres, per listed joint
    };
    struct NamedPose {
        std::string name;
        std::vector<std::pair<std::uint16_t, Mat3>> rotations; // (joint, rotation)
    };

    // Each joint's skinning rotation (posed frame times the inverse rest frame) and posed head.
    struct Skinning {
        std::vector<Mat3> rotations;
        std::vector<Vec3> heads; // metres
    };
    [[nodiscard]] std::optional<Skinning> skinning(const Shape& shape,
                                                   std::span<const Mat3> rotations) const;

    [[nodiscard]] float coefficient(const Factors& factors, std::span<const float> values) const;

    std::vector<Parameter> parameters_;
    std::vector<Vec3> base_vertices_;
    std::vector<std::array<std::uint32_t, 3>> triangles_;
    std::vector<Joint> joints_;
    std::vector<Vec3> rest_heads_;
    std::vector<Vec3> rest_tails_;
    std::vector<float> rolls_; // radians, Blender's bone roll
    std::uint32_t influences_ = 0;
    std::vector<std::uint16_t> skin_joints_; // influences_ per vertex
    std::vector<float> skin_weights_;        // influences_ per vertex
    std::vector<BasisVector> basis_;
    std::vector<MacroTarget> macro_targets_;
    std::vector<SparseTarget> sparse_targets_;
    std::vector<Landmark> landmarks_;
    std::vector<NamedPose> poses_;
};

} // namespace fuail::avatar
