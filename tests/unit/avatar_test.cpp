#include <fuail/core/avatar.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <numbers>
#include <optional>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

using fuail::avatar::BodyModel;
using fuail::avatar::Mat3;
using fuail::avatar::Posed;
using fuail::avatar::Shape;
using fuail::avatar::Vec3;

namespace {

const BodyModel& model() {
    static const BodyModel loaded = [] {
        std::string error;
        std::optional<BodyModel> body = BodyModel::load(FUAIL_AVATAR_FILE, error);
        REQUIRE_MESSAGE(body.has_value(), error);
        return std::move(*body);
    }();
    return loaded;
}

std::vector<float> values_with(std::initializer_list<std::pair<const char*, float>> changes) {
    std::vector<float> values = model().default_values();
    for (const auto& [parameter, value] : changes) {
        const std::optional<std::size_t> index = model().find_parameter(parameter);
        REQUIRE_MESSAGE(index.has_value(), parameter);
        values[*index] = value;
    }
    return values;
}

Shape shape_of(const std::vector<float>& values) {
    std::optional<Shape> shape = model().shape(values);
    REQUIRE(shape.has_value());
    return std::move(*shape);
}

Shape shape_with(const char* parameter, float value) {
    return shape_of(values_with({{parameter, value}}));
}

Shape default_shape() {
    return shape_of(model().default_values());
}

Posed posed(const Shape& shape, const char* pose) {
    const std::optional<std::vector<Mat3>> rotations = model().pose_rotations(pose);
    REQUIRE_MESSAGE(rotations.has_value(), pose);
    std::optional<Posed> out = model().pose(shape, *rotations);
    REQUIRE(out.has_value());
    return std::move(*out);
}

std::size_t joint(const char* name) {
    const std::optional<std::size_t> index = model().find_joint(name);
    REQUIRE_MESSAGE(index.has_value(), name);
    return *index;
}

Vec3 landmark(const Shape& shape, const char* name) {
    const std::optional<std::uint32_t> vertex = model().find_landmark(name);
    REQUIRE_MESSAGE(vertex.has_value(), name);
    return shape.vertices[*vertex];
}

float lowest_y(const std::vector<Vec3>& vertices) {
    return std::min_element(vertices.begin(), vertices.end(),
                            [](const Vec3& a, const Vec3& b) { return a.y < b.y; })
        ->y;
}

// Crown-to-sole extent along +Y, in millimetres.
double stature_mm(const std::vector<Vec3>& vertices) {
    const auto [low, high] = std::minmax_element(
        vertices.begin(), vertices.end(), [](const Vec3& a, const Vec3& b) { return a.y < b.y; });
    return (static_cast<double>(high->y) - static_cast<double>(low->y)) * 1000.0;
}

double distance(Vec3 a, Vec3 b) {
    const double dx = a.x - b.x;
    const double dy = a.y - b.y;
    const double dz = a.z - b.z;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

double largest_move(const std::vector<Vec3>& a, const std::vector<Vec3>& b) {
    double moved = 0.0;
    for (std::size_t v = 0; v < a.size(); ++v) {
        moved = std::max(moved, distance(a[v], b[v]));
    }
    return moved;
}

// Joints in the subtree of `root` (inclusive); parents come before children.
std::set<std::size_t> subtree(const char* root) {
    std::set<std::size_t> members{joint(root)};
    for (std::size_t j = joint(root) + 1; j < model().joints().size(); ++j) {
        if (members.contains(static_cast<std::size_t>(model().joints()[j].parent))) {
            members.insert(j);
        }
    }
    return members;
}

// Vertices whose strongest influence is one of `joints`.
std::vector<std::size_t> dominated_by(const std::set<std::size_t>& joints) {
    std::vector<std::size_t> out;
    const std::size_t k = model().influences();
    for (std::size_t v = 0; v < model().vertex_count(); ++v) {
        if (joints.contains(model().skin_joints()[v * k])) {
            out.push_back(v);
        }
    }
    return out;
}

// Perimeter (mm) of the convex hull, in X-Z, of the points where mesh edges cross y = height,
// keeping points within `half_width` of X = 0 (the torso, not the hanging arms).
double girth_mm(const std::vector<Vec3>& vertices, float height, float half_width) {
    struct P {
        double x;
        double z;
    };
    std::vector<P> points;
    for (const auto& t : model().triangles()) {
        for (std::size_t e = 0; e < 3; ++e) {
            const Vec3 a = vertices[t[e]];
            const Vec3 b = vertices[t[(e + 1) % 3]];
            if ((a.y - height) * (b.y - height) < 0.0F) {
                const double s = (height - a.y) / (b.y - a.y);
                const P p{a.x + s * (b.x - a.x), a.z + s * (b.z - a.z)};
                if (std::abs(p.x) < half_width) {
                    points.push_back(p);
                }
            }
        }
    }
    std::sort(points.begin(), points.end(),
              [](const P& a, const P& b) { return a.x < b.x || (a.x == b.x && a.z < b.z); });
    const auto cross = [](const P& o, const P& a, const P& b) {
        return (a.x - o.x) * (b.z - o.z) - (a.z - o.z) * (b.x - o.x);
    };
    std::vector<P> hull(2 * points.size());
    std::size_t n = 0;
    for (std::size_t i = 0; i < points.size(); ++i) { // lower chain
        while (n >= 2 && cross(hull[n - 2], hull[n - 1], points[i]) <= 0.0) {
            --n;
        }
        hull[n++] = points[i];
    }
    for (std::size_t i = points.size() - 1, lower = n + 1; i-- > 0;) { // upper chain
        while (n >= lower && cross(hull[n - 2], hull[n - 1], points[i]) <= 0.0) {
            --n;
        }
        hull[n++] = points[i];
    }
    double perimeter = 0.0;
    for (std::size_t i = 0; i + 1 < n; ++i) {
        perimeter += std::hypot(hull[i + 1].x - hull[i].x, hull[i + 1].z - hull[i].z);
    }
    return perimeter * 1000.0;
}

// Angle in degrees between the upper arm (shoulder to elbow joint) and the horizontal plane.
double upper_arm_angle(const Posed& body, const char* side) {
    const std::string s(side);
    const Vec3 shoulder = body.heads[joint(("upperarm01." + s).c_str())];
    const Vec3 elbow = body.heads[joint(("lowerarm01." + s).c_str())];
    const double length = distance(shoulder, elbow);
    return std::asin(std::abs(elbow.y - shoulder.y) / length) * 180.0 / std::numbers::pi;
}

std::vector<std::byte> file_bytes() {
    std::ifstream file(FUAIL_AVATAR_FILE, std::ios::binary);
    const std::vector<char> chars{std::istreambuf_iterator<char>(file),
                                  std::istreambuf_iterator<char>()};
    const auto bytes = std::as_bytes(std::span(chars));
    return {bytes.begin(), bytes.end()};
}

const std::array<const char*, 20> measure_modifiers{
    "measure-ankle-circ",      "measure-bust-circ",       "measure-calf-circ",
    "measure-frontchest-dist", "measure-hips-circ",       "measure-knee-circ",
    "measure-lowerarm-length", "measure-lowerleg-height", "measure-napetowaist-dist",
    "measure-neck-circ",       "measure-neck-height",     "measure-shoulder-dist",
    "measure-thigh-circ",      "measure-underbust-circ",  "measure-upperarm-circ",
    "measure-upperarm-length", "measure-upperleg-height", "measure-waist-circ",
    "measure-waisttohip-dist", "measure-wrist-circ"};

} // namespace

TEST_CASE("FR-AVA-01: the baked body loads with mesh, skeleton, parameters, landmarks, poses") {
    const BodyModel& body = model();
    CHECK(body.vertex_count() == 13380);
    CHECK(body.triangles().size() == 26756);
    CHECK(body.joints().size() == 163);
    CHECK(body.find_joint("upperarm01.L").has_value());
    for (std::size_t j = 0; j < body.joints().size(); ++j) {
        CHECK(body.joints()[j].parent < static_cast<int>(j));
    }

    // The FR-AVA-01 macros with Spike C's defaults, then the 20 measurement modifiers.
    REQUIRE(body.parameters().size() == 25);
    const std::array<std::pair<const char*, float>, 5> macros{
        {{"gender", 0.5F}, {"age", 0.0F}, {"muscle", 0.5F}, {"weight", 0.5F}, {"height", 0.5F}}};
    for (std::size_t p = 0; p < macros.size(); ++p) {
        CHECK(body.parameters()[p].name == macros[p].first);
        CHECK(body.parameters()[p].default_value == macros[p].second);
        CHECK(body.parameters()[p].anchors.front() == 0.0F);
        CHECK(body.parameters()[p].anchors.back() == 1.0F);
    }
    for (std::size_t m = 0; m < measure_modifiers.size(); ++m) {
        const auto& parameter = body.parameters()[macros.size() + m];
        CHECK(parameter.name == measure_modifiers[m]);
        CHECK(parameter.default_value == 0.0F);
        CHECK(parameter.anchors == std::vector<float>{-1.0F, 0.0F, 1.0F});
    }

    CHECK(body.pose_names() == std::vector<std::string_view>{"a", "relaxed", "t"});
    CHECK(body.landmarks().size() == 28);
    for (const char* name :
         {"crown",           "nape",        "chin",       "bust_l",     "bust_r",
          "underbust_front", "waist_front", "waist_back", "navel",      "high_hip_front",
          "hip_back",        "crotch",      "acromion_l", "acromion_r", "neck_side_l",
          "neck_side_r",     "neck_front",  "elbow_l",    "wrist_l",    "armpit_l",
          "armpit_r",        "bicep_l",     "thigh_l",    "knee_l",     "calf_l",
          "ankle_l",         "heel_l",      "sole_l"}) {
        CHECK_MESSAGE(body.find_landmark(name).has_value(), name);
    }
    CHECK_FALSE(body.find_landmark("elbow").has_value());
}

TEST_CASE("FR-AVA-01, ADR 0006: every shape stands on the floor") {
    const std::vector<std::vector<float>> sets{
        model().default_values(),
        values_with({{"height", 0.0F}}),
        values_with({{"height", 1.0F}, {"weight", 1.0F}}),
        values_with({{"gender", 1.0F}, {"age", 1.0F}, {"muscle", 0.0F}}),
        values_with({{"measure-lowerleg-height", -1.0F}, {"measure-upperleg-height", 1.0F}}),
    };
    for (const std::vector<float>& values : sets) {
        const Shape shape = shape_of(values);
        CHECK(std::abs(lowest_y(shape.vertices)) < 1e-6F);
    }
    // The default body's lowest vertex was 818.36 mm below MakeHuman's origin (Spike C's frame).
    CHECK(default_shape().lift == doctest::Approx(0.81836).epsilon(1e-4));
}

TEST_CASE("FR-AVA-01: stature rises monotonically with the height parameter") {
    double previous = 0.0;
    for (int step = 0; step <= 10; ++step) {
        const float value = static_cast<float>(step) / 10.0F;
        const double stature = stature_mm(shape_with("height", value).vertices);
        INFO("height " << value << " -> " << stature << " mm");
        CHECK(stature > previous + 10.0);
        previous = stature;
    }
    // Plausible adult range at the ends (Anny/MakeHuman young adult, mixed sex).
    CHECK(stature_mm(shape_with("height", 0.0F).vertices) > 1000.0);
    CHECK(stature_mm(shape_with("height", 1.0F).vertices) < 2600.0);
}

TEST_CASE("FR-AVA-01: values outside the anchor range are clamped") {
    CHECK(stature_mm(shape_with("height", 2.0F).vertices) ==
          doctest::Approx(stature_mm(shape_with("height", 1.0F).vertices)));
}

TEST_CASE("FR-AVA-01: each macro changes the body") {
    for (const char* macro : {"gender", "age", "muscle", "weight", "height"}) {
        const double moved =
            largest_move(shape_with(macro, 0.0F).vertices, shape_with(macro, 1.0F).vertices);
        INFO(macro << " moves a vertex " << moved * 1000.0 << " mm");
        CHECK(moved > 0.02); // metres
    }
}

TEST_CASE("FR-AVA-02: each measurement modifier changes the body both ways") {
    const Shape rest = default_shape();
    for (const char* modifier : measure_modifiers) {
        for (const float value : {-1.0F, 1.0F}) {
            const double moved = largest_move(rest.vertices, shape_with(modifier, value).vertices);
            INFO(modifier << " at " << value << " moves a vertex " << moved * 1000.0 << " mm");
            CHECK(moved > 0.002); // metres
        }
    }
}

TEST_CASE("FR-AVA-02: measure-waist-circ enlarges the waist and leaves the head alone") {
    const Shape rest = default_shape();
    const Shape wide = shape_with("measure-waist-circ", 1.0F);
    const float waist = landmark(rest, "waist_front").y;
    const double before = girth_mm(rest.vertices, waist, 0.3F);
    const double after = girth_mm(wide.vertices, waist, 0.3F);
    INFO("waist girth " << before << " mm -> " << after << " mm");
    CHECK(before > 500.0);
    CHECK(after > before + 10.0);

    double head_moved = 0.0;
    for (const std::size_t v : dominated_by(subtree("head"))) {
        head_moved = std::max(head_moved, distance(rest.vertices[v], wide.vertices[v]));
    }
    CHECK(head_moved < 1e-6); // metres
}

TEST_CASE("FR-AVA-05: bone frames are orthonormal with +Y from head to tail") {
    for (const Shape& shape : {default_shape(), shape_with("height", 1.0F),
                               shape_with("measure-upperarm-length", 1.0F)}) {
        const std::optional<std::vector<Mat3>> frames = model().rest_frames(shape);
        REQUIRE(frames.has_value());
        REQUIRE(frames->size() == model().joints().size());
        for (std::size_t j = 0; j < frames->size(); ++j) {
            const auto& m = (*frames)[j].m;
            for (std::size_t a = 0; a < 3; ++a) {
                for (std::size_t b = 0; b < 3; ++b) {
                    const float dot = m[a] * m[b] + m[3 + a] * m[3 + b] + m[6 + a] * m[6 + b];
                    CHECK(std::abs(dot - (a == b ? 1.0F : 0.0F)) < 1e-5F);
                }
            }
            const float det = m[0] * (m[4] * m[8] - m[5] * m[7]) -
                              m[1] * (m[3] * m[8] - m[5] * m[6]) +
                              m[2] * (m[3] * m[7] - m[4] * m[6]);
            CHECK(det == doctest::Approx(1.0F).epsilon(1e-5));
            const Vec3 bone{shape.tails[j].x - shape.heads[j].x,
                            shape.tails[j].y - shape.heads[j].y,
                            shape.tails[j].z - shape.heads[j].z};
            const double along = (m[1] * bone.x + m[4] * bone.y + m[7] * bone.z) /
                                 distance(shape.tails[j], shape.heads[j]);
            INFO(model().joints()[j].name);
            CHECK(along > 1.0 - 1e-5);
        }
    }
}

TEST_CASE("FR-AVA-05: the rest pose round-trips through skinning") {
    const Shape shape = shape_with("height", 0.7F);
    const std::vector<Mat3> identity(model().joints().size());
    const std::optional<Posed> out = model().pose(shape, identity);
    REQUIRE(out.has_value());
    REQUIRE(out->vertices.size() == shape.vertices.size());
    CHECK(largest_move(out->vertices, shape.vertices) < 1e-6); // metres
    CHECK(largest_move(out->heads, shape.heads) < 1e-6);
    CHECK(largest_move(posed(shape, "a").vertices, shape.vertices) < 1e-6);
}

TEST_CASE("FR-AVA-05: posing keeps the vertex count and moves only the weighted vertices") {
    const BodyModel& body = model();
    const Shape shape = default_shape();
    const std::set<std::size_t> moving = subtree("lowerarm01.L");
    std::vector<Mat3> rotations(body.joints().size());
    rotations[joint("lowerarm01.L")] = fuail::avatar::axis_angle({1.0F, 0.0F, 0.0F}, -1.2F);
    const std::optional<Posed> out = body.pose(shape, rotations);
    REQUIRE(out.has_value());
    CHECK(out->vertices.size() == shape.vertices.size());

    // A vertex moves exactly when one of its influences is in the moving subtree.
    const std::size_t k = body.influences();
    std::size_t weighted = 0;
    std::size_t mismatched = 0;
    for (std::size_t v = 0; v < out->vertices.size(); ++v) {
        bool influenced = false;
        for (std::size_t i = 0; i < k; ++i) {
            influenced = influenced || (body.skin_weights()[v * k + i] > 0.0F &&
                                        moving.contains(body.skin_joints()[v * k + i]));
        }
        const bool moved = distance(out->vertices[v], shape.vertices[v]) > 1e-6;
        weighted += influenced ? 1 : 0;
        mismatched += influenced != moved ? 1 : 0;
    }
    INFO("weighted to the left forearm and hand: " << weighted << " of " << out->vertices.size());
    CHECK(mismatched == 0);
    CHECK(weighted > 200);
}

TEST_CASE("FR-AVA-05: the T pose holds both upper arms horizontal") {
    const Shape shape = default_shape();
    const Posed a = posed(shape, "a");
    const Posed t = posed(shape, "t");
    for (const char* side : {"L", "R"}) {
        INFO(side << ": A " << upper_arm_angle(a, side) << " deg, T " << upper_arm_angle(t, side)
                  << " deg");
        CHECK(upper_arm_angle(a, side) > 30.0);
        CHECK(upper_arm_angle(t, side) < 5.0);
        CHECK(t.heads[joint((std::string("lowerarm01.") + side).c_str())].y >
              a.heads[joint((std::string("lowerarm01.") + side).c_str())].y);
    }
    for (const Vec3& v : t.vertices) {
        REQUIRE((std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z)));
    }
}

TEST_CASE("FR-AVA-05: the relaxed pose lowers the arms without touching the body") {
    const Shape shape = default_shape();
    const Posed a = posed(shape, "a");
    const Posed relaxed = posed(shape, "relaxed");
    for (const char* side : {"L", "R"}) {
        for (const char* name : {"lowerarm01.", "wrist."}) {
            const std::size_t j = joint((std::string(name) + side).c_str());
            CHECK(relaxed.heads[j].y < a.heads[j].y - 0.05F);
        }
        CHECK(upper_arm_angle(relaxed, side) > upper_arm_angle(a, side) + 15.0);
    }

    // Arm vertices more than 30 mm from the trunk at rest (so not the armpit, where arm and
    // trunk are one surface) stay more than 5 mm from the trunk and legs.
    std::set<std::size_t> arms = subtree("upperarm02.L");
    arms.merge(subtree("upperarm02.R"));
    std::set<std::size_t> trunk;
    std::set<std::size_t> not_trunk = subtree("clavicle.L");
    not_trunk.merge(subtree("clavicle.R"));
    not_trunk.merge(subtree("neck01"));
    for (std::size_t j = 0; j < model().joints().size(); ++j) {
        if (!not_trunk.contains(j)) {
            trunk.insert(j);
        }
    }
    const std::vector<std::size_t> trunk_vertices = dominated_by(trunk);
    const auto nearest = [&trunk_vertices](const std::vector<Vec3>& at, std::size_t v) {
        double best = 1e9;
        for (const std::size_t t : trunk_vertices) {
            best = std::min(best, distance(at[v], at[t]));
        }
        return best;
    };
    double clearance = 1e9;
    for (const std::size_t v : dominated_by(arms)) {
        if (nearest(shape.vertices, v) > 0.030) {
            clearance = std::min(clearance, nearest(relaxed.vertices, v));
        }
    }
    INFO("relaxed arm clearance " << clearance * 1000.0 << " mm");
    CHECK(clearance > 0.005);
}

TEST_CASE("FR-AVA-03, FR-AVA-06: landmarks sit on the expected side and in height order") {
    const Shape shape = default_shape();
    for (const char* name :
         {"bust_l", "acromion_l", "neck_side_l", "armpit_l", "elbow_l", "wrist_l", "bicep_l",
          "thigh_l", "knee_l", "calf_l", "ankle_l", "heel_l", "sole_l"}) {
        CHECK_MESSAGE(landmark(shape, name).x > 0.02F, name);
    }
    for (const char* name :
         {"crown", "nape", "chin", "neck_front", "underbust_front", "waist_front", "waist_back",
          "navel", "high_hip_front", "hip_back", "crotch"}) {
        CHECK_MESSAGE(std::abs(landmark(shape, name).x) < 1e-3F, name);
    }
    for (const char* name : {"bust", "acromion", "neck_side", "armpit"}) {
        const Vec3 l = landmark(shape, (std::string(name) + "_l").c_str());
        const Vec3 r = landmark(shape, (std::string(name) + "_r").c_str());
        CHECK_MESSAGE(distance(l, {-r.x, r.y, r.z}) < 1e-4, name);
    }
    const char* top_down[] = {"crown",  "chin",        "nape",           "acromion_l",
                              "bust_l", "waist_front", "high_hip_front", "crotch",
                              "knee_l", "calf_l",      "ankle_l",        "sole_l"};
    for (std::size_t i = 0; i + 1 < std::size(top_down); ++i) {
        CHECK_MESSAGE(landmark(shape, top_down[i]).y > landmark(shape, top_down[i + 1]).y,
                      top_down[i]);
    }
    CHECK(landmark(shape, "crown").y == doctest::Approx(stature_mm(shape.vertices) / 1000.0));
    CHECK(landmark(shape, "sole_l").y < 1e-3F);
    CHECK(landmark(shape, "bust_l").z > landmark(shape, "underbust_front").z);
    CHECK(landmark(shape, "waist_front").z > landmark(shape, "waist_back").z);
}

TEST_CASE("FR-AVA-05: wrong rotation or parameter counts are rejected") {
    const Shape shape = default_shape();
    CHECK_FALSE(model().pose(shape, std::vector<Mat3>(3)).has_value());
    CHECK_FALSE(model().shape(std::vector<float>(1)).has_value());
    CHECK_FALSE(model().pose_rotations("walk").has_value());
    Shape headless = shape;
    headless.heads.clear();
    CHECK_FALSE(model().rest_frames(headless).has_value());
}

TEST_CASE("D11: corrupt, truncated or version 1 runtime files are refused, not trusted") {
    const std::vector<std::byte> bytes = file_bytes();
    REQUIRE(bytes.size() > 100);
    CHECK(bytes.size() < 6U * 1024U * 1024U); // ADR 0006: the embedded body stays under 6 MiB
    std::string error;
    CHECK(BodyModel::parse(bytes, error).has_value());

    const std::span<const std::byte> all(bytes);
    for (const std::size_t size :
         {std::size_t{0}, std::size_t{7}, std::size_t{40}, std::size_t{60}, bytes.size() / 4,
          bytes.size() / 2, bytes.size() * 9 / 10, bytes.size() - 100, bytes.size() - 1}) {
        error.clear();
        CHECK_FALSE(BodyModel::parse(all.first(size), error).has_value());
        CHECK_FALSE(error.empty());
    }

    std::vector<std::byte> longer = bytes;
    longer.push_back(std::byte{0});
    error.clear();
    CHECK_FALSE(BodyModel::parse(longer, error).has_value());

    for (const std::byte version : {std::byte{1}, std::byte{99}}) {
        std::vector<std::byte> other = bytes;
        other[8] = version;
        error.clear();
        CHECK_FALSE(BodyModel::parse(other, error).has_value());
        CHECK(error.find("unsupported format version") != std::string::npos);
    }

    std::vector<std::byte> no_vertices = bytes;
    std::fill(no_vertices.begin() + 12, no_vertices.begin() + 16, std::byte{0});
    error.clear();
    CHECK_FALSE(BodyModel::parse(no_vertices, error).has_value());
}
