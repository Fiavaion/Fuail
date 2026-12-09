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
#include <type_traits>
#include <utility>

namespace fuail::avatar {

namespace {

static_assert(std::endian::native == std::endian::little,
              "the avatar runtime file is little-endian and read with memcpy");

constexpr std::string_view magic = "FUAVATAR";
constexpr std::uint32_t supported_version = 1;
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
        if (count > (data_.size() - pos_) / sizeof(T)) {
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

    std::vector<Vec3> vec3s_mm(std::size_t count) {
        const std::vector<float> raw = array<float>(count * 3);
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
    const auto target_count = in.value<std::uint32_t>();
    if (in.failed()) {
        return fail("truncated header");
    }
    if (vertex_count == 0 || joint_count == 0 || joint_count > 65535 || influences == 0 ||
        influences > 8) {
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

    model.base_vertices_ = in.vec3s_mm(vertex_count);
    const std::vector<std::uint32_t> indices =
        in.array<std::uint32_t>(std::size_t{3} * triangle_count);
    if (std::any_of(indices.begin(), indices.end(),
                    [vertex_count](std::uint32_t i) { return i >= vertex_count; })) {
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
        const std::vector<Vec3> rest = in.vec3s_mm(1);
        model.rest_joints_.push_back(rest.empty() ? Vec3{} : rest.front());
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

    for (std::uint32_t t = 0; t < target_count && !in.failed(); ++t) {
        Target target;
        const auto factor_count = in.value<std::uint32_t>();
        if (factor_count > parameter_count) {
            return fail("target has too many factors");
        }
        for (std::uint32_t f = 0; f < factor_count && !in.failed(); ++f) {
            const auto parameter = in.value<std::uint32_t>();
            const auto anchor = in.value<std::uint32_t>();
            if (!in.failed() && (parameter >= parameter_count ||
                                 anchor >= model.parameters_[parameter].anchors.size())) {
                return fail("target factor out of range");
            }
            target.factors.emplace_back(parameter, anchor);
        }
        target.scale = in.value<float>() * mm_to_m;
        target.deltas = in.array<std::int16_t>(std::size_t{3} * vertex_count);
        target.joint_deltas = in.vec3s_mm(joint_count);
        model.targets_.push_back(std::move(target));
    }

    if (in.failed()) {
        return fail("truncated");
    }
    if (!in.at_end()) {
        return fail("unexpected data after the last target");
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

std::vector<float> BodyModel::default_values() const {
    std::vector<float> values;
    values.reserve(parameters_.size());
    for (const Parameter& p : parameters_) {
        values.push_back(p.default_value);
    }
    return values;
}

std::optional<Shape> BodyModel::shape(std::span<const float> values) const {
    if (values.size() != parameters_.size()) {
        return std::nullopt;
    }
    Shape out{base_vertices_, rest_joints_};
    for (const Target& target : targets_) {
        float coefficient = 1.0F;
        for (const auto& [parameter, anchor] : target.factors) {
            coefficient *= anchor_weight(parameters_[parameter].anchors, values[parameter], anchor);
        }
        if (coefficient == 0.0F) {
            continue;
        }
        const float s = coefficient * target.scale;
        for (std::size_t v = 0; v < out.vertices.size(); ++v) {
            out.vertices[v].x += s * static_cast<float>(target.deltas[3 * v]);
            out.vertices[v].y += s * static_cast<float>(target.deltas[3 * v + 1]);
            out.vertices[v].z += s * static_cast<float>(target.deltas[3 * v + 2]);
        }
        for (std::size_t j = 0; j < out.joints.size(); ++j) {
            out.joints[j] = out.joints[j] + coefficient * target.joint_deltas[j];
        }
    }
    return out;
}

std::optional<std::vector<Vec3>> BodyModel::pose(const Shape& shape,
                                                 std::span<const Mat3> rotations) const {
    if (rotations.size() != joints_.size() || shape.vertices.size() != base_vertices_.size() ||
        shape.joints.size() != joints_.size()) {
        return std::nullopt;
    }
    // Global rotation and posed centre of each joint; parents come before children.
    std::vector<Mat3> global(joints_.size());
    std::vector<Vec3> centre(joints_.size());
    for (std::size_t j = 0; j < joints_.size(); ++j) {
        const std::int32_t parent = joints_[j].parent;
        if (parent < 0) {
            global[j] = rotations[j];
            centre[j] = shape.joints[j];
        } else {
            const auto p = static_cast<std::size_t>(parent);
            global[j] = global[p] * rotations[j];
            centre[j] = centre[p] + global[p] * (shape.joints[j] - shape.joints[p]);
        }
    }
    std::vector<Vec3> out(shape.vertices.size());
    for (std::size_t v = 0; v < out.size(); ++v) {
        Vec3 sum;
        for (std::size_t k = 0; k < influences_; ++k) {
            const float w = skin_weights_[v * influences_ + k];
            if (w == 0.0F) {
                continue;
            }
            const std::size_t j = skin_joints_[v * influences_ + k];
            sum = sum + w * (centre[j] + global[j] * (shape.vertices[v] - shape.joints[j]));
        }
        out[v] = sum;
    }
    return out;
}

} // namespace fuail::avatar
