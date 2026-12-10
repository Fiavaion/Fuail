#include "embedded_body.hpp"

#include <fuail/core/avatar.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <numeric>
#include <set>
#include <type_traits>
#include <utility>

namespace fuail::avatar {

namespace {

static_assert(std::endian::native == std::endian::little,
              "the avatar runtime file is little-endian and read with memcpy");

constexpr std::string_view magic = "FUAVATAR";
constexpr std::uint32_t supported_version = 2;
constexpr float mm_to_m = 0.001F;
constexpr std::uint32_t max_string = 256;

// Bounds-checked sequential reader over the file bytes.
class Reader {
public:
    explicit Reader(std::span<const std::byte> data) : data_(data) {}

    [[nodiscard]] bool failed() const { return failed_; }
    [[nodiscard]] bool at_end() const { return pos_ == data_.size(); }

    template <typename T>
    T value() {
        static_assert(std::is_trivially_copyable_v<T>);
        T out{};
        if (!take(sizeof(T))) {
            return out;
        }
        std::memcpy(&out, data_.data() + pos_ - sizeof(T), sizeof(T));
        return out;
    }

    // `count` values of T; empty (and failed) if the file is too short.
    template <typename T>
    std::vector<T> array(std::size_t count) {
        static_assert(std::is_trivially_copyable_v<T>);
        if (failed_ || count > (data_.size() - pos_) / sizeof(T)) {
            failed_ = true;
            return {};
        }
        std::vector<T> out(count);
        std::memcpy(out.data(), data_.data() + pos_, count * sizeof(T));
        pos_ += count * sizeof(T);
        return out;
    }

    std::string string() {
        const auto size = value<std::uint32_t>();
        if (size > max_string || !take(size)) {
            failed_ = true;
            return {};
        }
        const auto* const begin = data_.data() + pos_ - size;
        std::string out(size, '\0');
        std::memcpy(out.data(), begin, size);
        return out;
    }

    // `count` points stored as f32 millimetres, returned in metres; empty if any is not finite.
    std::vector<Vec3> vec3s_mm(std::size_t count) {
        const std::vector<float> raw = array<float>(count * 3);
        if (!std::all_of(raw.begin(), raw.end(), [](float f) { return std::isfinite(f); })) {
            failed_ = true;
            return {};
        }
        std::vector<Vec3> out(raw.size() / 3);
        for (std::size_t i = 0; i < out.size(); ++i) {
            out[i] = {raw[3 * i] * mm_to_m, raw[3 * i + 1] * mm_to_m, raw[3 * i + 2] * mm_to_m};
        }
        return out;
    }

private:
    bool take(std::size_t size) {
        if (failed_ || size > data_.size() - pos_) {
            failed_ = true;
            return false;
        }
        pos_ += size;
        return true;
    }

    std::span<const std::byte> data_;
    std::size_t pos_ = 0;
    bool failed_ = false;
};

bool valid_anchors(const std::vector<float>& anchors) {
    return !anchors.empty() &&
           std::all_of(anchors.begin(), anchors.end(), [](float a) { return std::isfinite(a); }) &&
           std::adjacent_find(anchors.begin(), anchors.end(), std::greater_equal<>()) ==
               anchors.end();
}

template <typename T>
bool strictly_increasing_below(const std::vector<T>& values, std::size_t limit) {
    return std::adjacent_find(values.begin(), values.end(), std::greater_equal<>()) ==
               values.end() &&
           (values.empty() || values.back() < limit);
}

// Linear interpolation coefficient of anchor `index` for `value` (clamped to the anchor range).
float anchor_weight(const std::vector<float>& anchors, float value, std::size_t index) {
    if (anchors.size() == 1) {
        return 1.0F;
    }
    value = std::clamp(value, anchors.front(), anchors.back());
    const auto upper = std::upper_bound(anchors.begin() + 1, anchors.end() - 1, value);
    const auto high = static_cast<std::size_t>(std::distance(anchors.begin(), upper));
    const std::size_t low = high - 1;
    const float alpha = (value - anchors[low]) / (anchors[high] - anchors[low]);
    if (index == low) {
        return 1.0F - alpha;
    }
    return index == high ? alpha : 0.0F;
}

Vec3 operator+(Vec3 a, Vec3 b) {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}
Vec3 operator-(Vec3 a, Vec3 b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}
Vec3 operator*(float s, Vec3 v) {
    return {s * v.x, s * v.y, s * v.z};
}

Vec3 operator*(const Mat3& r, Vec3 v) {
    const auto& m = r.m;
    return {m[0] * v.x + m[1] * v.y + m[2] * v.z, m[3] * v.x + m[4] * v.y + m[5] * v.z,
            m[6] * v.x + m[7] * v.y + m[8] * v.z};
}

Mat3 operator*(const Mat3& a, const Mat3& b) {
    Mat3 out;
    for (std::size_t row = 0; row < 3; ++row) {
        for (std::size_t col = 0; col < 3; ++col) {
            out.m[3 * row + col] = a.m[3 * row] * b.m[col] + a.m[3 * row + 1] * b.m[3 + col] +
                                   a.m[3 * row + 2] * b.m[6 + col];
        }
    }
    return out;
}

Mat3 transpose(const Mat3& a) {
    const auto& m = a.m;
    return {{m[0], m[3], m[6], m[1], m[4], m[7], m[2], m[5], m[8]}};
}

// Rotation matrix of a unit quaternion (w, x, y, z).
Mat3 from_quaternion(float w, float x, float y, float z) {
    return {{1 - 2 * (y * y + z * z), 2 * (x * y - w * z), 2 * (x * z + w * y), 2 * (x * y + w * z),
             1 - 2 * (x * x + z * z), 2 * (y * z - w * x), 2 * (x * z - w * y), 2 * (y * z + w * x),
             1 - 2 * (x * x + y * y)}};
}

// Model axes from Blender's (+Z up, -Y front): model = (x, z, -y).
const Mat3 blender_to_model{{1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, -1.0F, 0.0F}};

// Blender's bone convention: the rotation that takes +Y onto the bone's direction along the
// shortest arc, then the roll about +Y, all in Blender's axes; converted to model axes.
Mat3 bone_frame(Vec3 head, Vec3 tail, float roll) {
    const Vec3 d = transpose(blender_to_model) * (tail - head);
    const float length = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
    const Vec3 n = (1.0F / length) * d;
    Mat3 arc;
    if (n.y < -1.0F + 1e-6F) {
        arc = {{-1.0F, 0.0F, 0.0F, 0.0F, -1.0F, 0.0F, 0.0F, 0.0F, 1.0F}}; // half turn about Z
    } else {
        arc = axis_angle({n.z, 0.0F, -n.x}, std::acos(std::clamp(n.y, -1.0F, 1.0F)));
    }
    return blender_to_model * arc * axis_angle({0.0F, 1.0F, 0.0F}, roll);
}

bool valid_factors(const std::vector<std::pair<std::uint32_t, std::uint32_t>>& factors,
                   const std::vector<Parameter>& parameters) {
    return std::all_of(factors.begin(), factors.end(), [&parameters](const auto& f) {
        return f.first < parameters.size() && f.second < parameters[f.first].anchors.size();
    });
}

} // namespace

Mat3 axis_angle(Vec3 axis, float radians) {
    const float length = std::sqrt(axis.x * axis.x + axis.y * axis.y + axis.z * axis.z);
    if (length == 0.0F) {
        return {};
    }
    const Vec3 u = (1.0F / length) * axis;
    const float c = std::cos(radians);
    const float s = std::sin(radians);
    const float t = 1.0F - c;
    return {{t * u.x * u.x + c, t * u.x * u.y - s * u.z, t * u.x * u.z + s * u.y,
             t * u.x * u.y + s * u.z, t * u.y * u.y + c, t * u.y * u.z - s * u.x,
             t * u.x * u.z - s * u.y, t * u.y * u.z + s * u.x, t * u.z * u.z + c}};
}

std::optional<BodyModel> BodyModel::load(const std::filesystem::path& path, std::string& error) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        error = "cannot open " + path.string();
        return std::nullopt;
    }
    const std::vector<char> bytes{std::istreambuf_iterator<char>(file),
                                  std::istreambuf_iterator<char>()};
    if (file.bad()) {
        error = "cannot read " + path.string();
        return std::nullopt;
    }
    return parse(std::as_bytes(std::span(bytes)), error);
}

std::optional<BodyModel> BodyModel::builtin(std::string& error) {
    const std::string_view bytes = detail::builtin_body();
    return parse(std::as_bytes(std::span(bytes.data(), bytes.size())), error);
}

std::optional<BodyModel> BodyModel::parse(std::span<const std::byte> data, std::string& error) {
    Reader in(data);
    const auto fail = [&error](std::string message) {
        error = "avatar file: " + std::move(message);
        return std::nullopt;
    };

    const std::vector<char> header = in.array<char>(magic.size());
    if (in.failed() || std::string_view(header.data(), header.size()) != magic) {
        return fail("not an avatar runtime file");
    }
    const auto version = in.value<std::uint32_t>();
    if (version != supported_version) {
        return fail("unsupported format version " + std::to_string(version));
    }
    const auto vertex_count = in.value<std::uint32_t>();
    const auto triangle_count = in.value<std::uint32_t>();
    const auto joint_count = in.value<std::uint32_t>();
    const auto influences = in.value<std::uint32_t>();
    const auto parameter_count = in.value<std::uint32_t>();
    const auto basis_count = in.value<std::uint32_t>();
    const auto macro_count = in.value<std::uint32_t>();
    const auto sparse_count = in.value<std::uint32_t>();
    const auto landmark_count = in.value<std::uint32_t>();
    const auto pose_count = in.value<std::uint32_t>();
    if (in.failed()) {
        return fail("truncated header");
    }
    if (vertex_count == 0 || vertex_count > 65535 || joint_count == 0 || joint_count > 65535 ||
        influences == 0 || influences > 8) {
        return fail("header counts out of range");
    }

    BodyModel model;
    model.influences_ = influences;
    for (std::uint32_t p = 0; p < parameter_count && !in.failed(); ++p) {
        Parameter parameter;
        parameter.name = in.string();
        parameter.default_value = in.value<float>();
        parameter.anchors = in.array<float>(in.value<std::uint32_t>());
        if (!in.failed() && !valid_anchors(parameter.anchors)) {
            return fail("parameter '" + parameter.name + "' has invalid anchors");
        }
        model.parameters_.push_back(std::move(parameter));
    }
    // Reads a factor list; false (with the reader failed or the list invalid) on error.
    const auto read_factors = [&in, &model, parameter_count](Factors& factors) {
        const auto count = in.value<std::uint32_t>();
        if (in.failed() || count > parameter_count) {
            return false;
        }
        for (std::uint32_t f = 0; f < count && !in.failed(); ++f) {
            const auto parameter = in.value<std::uint32_t>();
            const auto anchor = in.value<std::uint32_t>();
            factors.emplace_back(parameter, anchor);
        }
        return !in.failed() && valid_factors(factors, model.parameters_);
    };

    model.base_vertices_ = in.vec3s_mm(vertex_count);
    const std::vector<std::uint16_t> indices =
        in.array<std::uint16_t>(std::size_t{3} * triangle_count);
    if (std::any_of(indices.begin(), indices.end(),
                    [vertex_count](std::uint16_t i) { return i >= vertex_count; })) {
        return fail("triangle index out of range");
    }
    model.triangles_.resize(indices.size() / 3);
    for (std::size_t t = 0; t < model.triangles_.size(); ++t) {
        model.triangles_[t] = {indices[3 * t], indices[3 * t + 1], indices[3 * t + 2]};
    }

    for (std::uint32_t j = 0; j < joint_count && !in.failed(); ++j) {
        Joint joint;
        joint.name = in.string();
        joint.parent = in.value<std::int32_t>();
        if (!in.failed() && (joint.parent < -1 || joint.parent >= static_cast<std::int32_t>(j))) {
            return fail("joint '" + joint.name + "' has an invalid parent");
        }
        const std::vector<Vec3> ends = in.vec3s_mm(2);
        const auto roll = in.value<float>();
        if (in.failed()) {
            break;
        }
        const Vec3 bone = ends[1] - ends[0];
        if (!std::isfinite(roll) || bone.x * bone.x + bone.y * bone.y + bone.z * bone.z == 0.0F) {
            return fail("joint '" + joint.name + "' has no bone direction or roll");
        }
        model.rest_heads_.push_back(ends[0]);
        model.rest_tails_.push_back(ends[1]);
        model.rolls_.push_back(roll);
        model.joints_.push_back(std::move(joint));
    }

    const std::size_t skin_size = std::size_t{vertex_count} * influences;
    model.skin_joints_ = in.array<std::uint16_t>(skin_size);
    model.skin_weights_ = in.array<float>(skin_size);
    if (std::any_of(model.skin_joints_.begin(), model.skin_joints_.end(),
                    [joint_count](std::uint16_t j) { return j >= joint_count; })) {
        return fail("skinning joint index out of range");
    }
    for (std::size_t v = 0; v + influences <= model.skin_weights_.size(); v += influences) {
        const auto first = model.skin_weights_.begin() + static_cast<std::ptrdiff_t>(v);
        const auto last = first + influences;
        if (std::any_of(first, last, [](float w) { return !(w >= 0.0F && w <= 1.0F); }) ||
            std::abs(std::accumulate(first, last, 0.0F) - 1.0F) > 1e-3F) {
            return fail("skinning weights of a vertex do not sum to 1");
        }
    }

    for (std::uint32_t b = 0; b < basis_count && !in.failed(); ++b) {
        BasisVector vector;
        vector.scale = in.value<float>() * mm_to_m;
        vector.deltas = in.array<std::int16_t>(std::size_t{3} * vertex_count);
        vector.heads = in.vec3s_mm(joint_count);
        vector.tails = in.vec3s_mm(joint_count);
        if (!in.failed() && !std::isfinite(vector.scale)) {
            return fail("basis vector has an invalid scale");
        }
        model.basis_.push_back(std::move(vector));
    }

    for (std::uint32_t t = 0; t < macro_count && !in.failed(); ++t) {
        MacroTarget target;
        if (!read_factors(target.factors)) {
            if (in.failed()) {
                break;
            }
            return fail("macro target factor out of range");
        }
        target.coefficients = in.array<float>(basis_count);
        if (!std::all_of(target.coefficients.begin(), target.coefficients.end(),
                         [](float c) { return std::isfinite(c); })) {
            return fail("macro target has an invalid coefficient");
        }
        model.macro_targets_.push_back(std::move(target));
    }

    for (std::uint32_t t = 0; t < sparse_count && !in.failed(); ++t) {
        SparseTarget target;
        if (!read_factors(target.factors)) {
            if (in.failed()) {
                break;
            }
            return fail("sparse target factor out of range");
        }
        target.vertices = in.array<std::uint16_t>(in.value<std::uint32_t>());
        target.scale = in.value<float>() * mm_to_m;
        target.deltas = in.array<std::int16_t>(std::size_t{3} * target.vertices.size());
        const auto joint_entries = in.value<std::uint32_t>();
        for (std::uint32_t e = 0; e < joint_entries && !in.failed(); ++e) {
            target.joints.push_back(in.value<std::uint16_t>());
            const std::vector<Vec3> ends = in.vec3s_mm(2);
            if (!in.failed()) {
                target.heads.push_back(ends[0]);
                target.tails.push_back(ends[1]);
            }
        }
        if (!in.failed() && (!strictly_increasing_below(target.vertices, vertex_count) ||
                             !strictly_increasing_below(target.joints, joint_count) ||
                             !std::isfinite(target.scale))) {
            return fail("sparse target has invalid vertices, joints or scale");
        }
        model.sparse_targets_.push_back(std::move(target));
    }

    std::set<std::string, std::less<>> names;
    for (std::uint32_t l = 0; l < landmark_count && !in.failed(); ++l) {
        Landmark landmark;
        landmark.name = in.string();
        landmark.vertex = in.value<std::uint16_t>();
        if (!in.failed() &&
            (landmark.vertex >= vertex_count || !names.insert(landmark.name).second)) {
            return fail("landmark '" + landmark.name + "' is out of range or repeated");
        }
        model.landmarks_.push_back(std::move(landmark));
    }

    names.clear();
    for (std::uint32_t q = 0; q < pose_count && !in.failed(); ++q) {
        NamedPose pose;
        pose.name = in.string();
        const auto entries = in.value<std::uint32_t>();
        std::vector<std::uint16_t> joints;
        for (std::uint32_t e = 0; e < entries && !in.failed(); ++e) {
            joints.push_back(in.value<std::uint16_t>());
            const std::vector<float> q4 = in.array<float>(4);
            if (in.failed()) {
                break;
            }
            const float norm =
                std::sqrt(q4[0] * q4[0] + q4[1] * q4[1] + q4[2] * q4[2] + q4[3] * q4[3]);
            if (!(std::abs(norm - 1.0F) < 1e-3F)) {
                return fail("pose '" + pose.name +
                            "' has a rotation that is not a unit quaternion");
            }
            pose.rotations.emplace_back(joints.back(), from_quaternion(q4[0] / norm, q4[1] / norm,
                                                                       q4[2] / norm, q4[3] / norm));
        }
        if (!in.failed() &&
            (!strictly_increasing_below(joints, joint_count) || !names.insert(pose.name).second)) {
            return fail("pose '" + pose.name + "' has invalid joints or a repeated name");
        }
        model.poses_.push_back(std::move(pose));
    }

    if (in.failed()) {
        return fail("truncated");
    }
    if (!in.at_end()) {
        return fail("unexpected data after the last pose");
    }
    return model;
}

std::optional<std::size_t> BodyModel::find_parameter(std::string_view name) const {
    const auto match = std::find_if(parameters_.begin(), parameters_.end(),
                                    [name](const Parameter& p) { return p.name == name; });
    if (match == parameters_.end()) {
        return std::nullopt;
    }
    return static_cast<std::size_t>(std::distance(parameters_.begin(), match));
}

std::optional<std::size_t> BodyModel::find_joint(std::string_view name) const {
    const auto match = std::find_if(joints_.begin(), joints_.end(),
                                    [name](const Joint& j) { return j.name == name; });
    if (match == joints_.end()) {
        return std::nullopt;
    }
    return static_cast<std::size_t>(std::distance(joints_.begin(), match));
}

std::optional<std::uint32_t> BodyModel::find_landmark(std::string_view name) const {
    const auto match = std::find_if(landmarks_.begin(), landmarks_.end(),
                                    [name](const Landmark& l) { return l.name == name; });
    if (match == landmarks_.end()) {
        return std::nullopt;
    }
    return match->vertex;
}

std::vector<float> BodyModel::default_values() const {
    std::vector<float> values;
    values.reserve(parameters_.size());
    for (const Parameter& p : parameters_) {
        values.push_back(p.default_value);
    }
    return values;
}

std::vector<std::string_view> BodyModel::pose_names() const {
    std::vector<std::string_view> names;
    names.reserve(poses_.size());
    for (const NamedPose& pose : poses_) {
        names.emplace_back(pose.name);
    }
    return names;
}

std::optional<std::vector<Mat3>> BodyModel::pose_rotations(std::string_view name) const {
    const auto match = std::find_if(poses_.begin(), poses_.end(),
                                    [name](const NamedPose& p) { return p.name == name; });
    if (match == poses_.end()) {
        return std::nullopt;
    }
    std::vector<Mat3> rotations(joints_.size());
    for (const auto& [joint, rotation] : match->rotations) {
        rotations[joint] = rotation;
    }
    return rotations;
}

float BodyModel::coefficient(const Factors& factors, std::span<const float> values) const {
    float c = 1.0F;
    for (const auto& [parameter, anchor] : factors) {
        c *= anchor_weight(parameters_[parameter].anchors, values[parameter], anchor);
    }
    return c;
}

std::optional<Shape> BodyModel::shape(std::span<const float> values) const {
    if (values.size() != parameters_.size()) {
        return std::nullopt;
    }
    Shape out{base_vertices_, rest_heads_, rest_tails_, 0.0F};

    // Dense macro targets: their weighted sum is a weighted sum of the basis vectors.
    std::vector<float> weights(basis_.size(), 0.0F);
    for (const MacroTarget& target : macro_targets_) {
        const float c = coefficient(target.factors, values);
        if (c == 0.0F) {
            continue;
        }
        for (std::size_t b = 0; b < basis_.size(); ++b) {
            weights[b] += c * target.coefficients[b];
        }
    }
    for (std::size_t b = 0; b < basis_.size(); ++b) {
        const BasisVector& vector = basis_[b];
        const float s = weights[b] * vector.scale;
        for (std::size_t v = 0; v < out.vertices.size(); ++v) {
            out.vertices[v].x += s * static_cast<float>(vector.deltas[3 * v]);
            out.vertices[v].y += s * static_cast<float>(vector.deltas[3 * v + 1]);
            out.vertices[v].z += s * static_cast<float>(vector.deltas[3 * v + 2]);
        }
        for (std::size_t j = 0; j < out.heads.size(); ++j) {
            out.heads[j] = out.heads[j] + weights[b] * vector.heads[j];
            out.tails[j] = out.tails[j] + weights[b] * vector.tails[j];
        }
    }

    // Sparse measurement targets, added after the macros.
    for (const SparseTarget& target : sparse_targets_) {
        const float c = coefficient(target.factors, values);
        if (c == 0.0F) {
            continue;
        }
        const float s = c * target.scale;
        for (std::size_t i = 0; i < target.vertices.size(); ++i) {
            Vec3& v = out.vertices[target.vertices[i]];
            v.x += s * static_cast<float>(target.deltas[3 * i]);
            v.y += s * static_cast<float>(target.deltas[3 * i + 1]);
            v.z += s * static_cast<float>(target.deltas[3 * i + 2]);
        }
        for (std::size_t i = 0; i < target.joints.size(); ++i) {
            out.heads[target.joints[i]] = out.heads[target.joints[i]] + c * target.heads[i];
            out.tails[target.joints[i]] = out.tails[target.joints[i]] + c * target.tails[i];
        }
    }

    // Stand the body on the floor: translate along Y only (ADR 0006 section 7).
    const float lowest =
        std::min_element(out.vertices.begin(), out.vertices.end(), [](Vec3 a, Vec3 b) {
            return a.y < b.y;
        })->y;
    out.lift = -lowest;
    for (Vec3& v : out.vertices) {
        v.y -= lowest;
    }
    for (std::size_t j = 0; j < out.heads.size(); ++j) {
        out.heads[j].y -= lowest;
        out.tails[j].y -= lowest;
    }
    return out;
}

std::optional<std::vector<Mat3>> BodyModel::rest_frames(const Shape& shape) const {
    if (shape.heads.size() != joints_.size() || shape.tails.size() != joints_.size()) {
        return std::nullopt;
    }
    std::vector<Mat3> frames(joints_.size());
    for (std::size_t j = 0; j < joints_.size(); ++j) {
        frames[j] = bone_frame(shape.heads[j], shape.tails[j], rolls_[j]);
    }
    return frames;
}

std::optional<BodyModel::Skinning> BodyModel::skinning(const Shape& shape,
                                                       std::span<const Mat3> rotations) const {
    const std::optional<std::vector<Mat3>> frames = rest_frames(shape);
    if (!frames || rotations.size() != joints_.size() ||
        shape.vertices.size() != base_vertices_.size()) {
        return std::nullopt;
    }
    // Posed rotation and head of each joint; parents come before children. A child's rest
    // transform relative to its parent is F_p^T (F_j, h_j - h_p); the pose rotation applies in
    // the child's own frame.
    std::vector<Mat3> world(joints_.size());
    Skinning out{std::vector<Mat3>(joints_.size()), std::vector<Vec3>(joints_.size())};
    for (std::size_t j = 0; j < joints_.size(); ++j) {
        const Mat3 local = (*frames)[j] * rotations[j];
        const std::int32_t parent = joints_[j].parent;
        if (parent < 0) {
            world[j] = local;
            out.heads[j] = shape.heads[j];
        } else {
            const auto p = static_cast<std::size_t>(parent);
            const Mat3 to_parent = world[p] * transpose((*frames)[p]);
            world[j] = to_parent * local;
            out.heads[j] = out.heads[p] + to_parent * (shape.heads[j] - shape.heads[p]);
        }
    }
    // Skinning rotation of each joint: posed frame times the inverse rest frame.
    for (std::size_t j = 0; j < joints_.size(); ++j) {
        out.rotations[j] = world[j] * transpose((*frames)[j]);
    }
    return out;
}

std::optional<std::vector<SkinTransform>>
BodyModel::skin_transforms(const Shape& shape, std::span<const Mat3> rotations) const {
    const std::optional<Skinning> skin = skinning(shape, rotations);
    if (!skin) {
        return std::nullopt;
    }
    std::vector<SkinTransform> out(joints_.size());
    for (std::size_t j = 0; j < joints_.size(); ++j) {
        out[j] = {skin->rotations[j], skin->heads[j] - skin->rotations[j] * shape.heads[j]};
    }
    return out;
}

std::optional<Posed> BodyModel::pose(const Shape& shape, std::span<const Mat3> rotations) const {
    std::optional<Skinning> skin = skinning(shape, rotations);
    if (!skin) {
        return std::nullopt;
    }
    Posed out{std::vector<Vec3>(shape.vertices.size()), std::move(skin->heads)};
    for (std::size_t v = 0; v < out.vertices.size(); ++v) {
        Vec3 sum;
        for (std::size_t k = 0; k < influences_; ++k) {
            const float w = skin_weights_[v * influences_ + k];
            if (w == 0.0F) {
                continue;
            }
            const std::size_t j = skin_joints_[v * influences_ + k];
            sum = sum +
                  w * (out.heads[j] + skin->rotations[j] * (shape.vertices[v] - shape.heads[j]));
        }
        out.vertices[v] = sum;
    }
    return out;
}

} // namespace fuail::avatar
