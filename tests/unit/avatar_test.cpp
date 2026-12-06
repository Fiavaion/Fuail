#include <fuail/core/avatar.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <fstream>
#include <iterator>
#include <optional>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <set>
#include <span>
#include <string>
#include <vector>

using fuail::avatar::BodyModel;
using fuail::avatar::Mat3;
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

Shape shape_with(const char* parameter, float value) {
    std::vector<float> values = model().default_values();
    const std::optional<std::size_t> index = model().find_parameter(parameter);
    REQUIRE(index.has_value());
    values[*index] = value;
    std::optional<Shape> shape = model().shape(values);
    REQUIRE(shape.has_value());
    return std::move(*shape);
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

std::vector<std::byte> file_bytes() {
    std::ifstream file(FUAIL_AVATAR_FILE, std::ios::binary);
    const std::vector<char> chars{std::istreambuf_iterator<char>(file),
                                  std::istreambuf_iterator<char>()};
    const auto bytes = std::as_bytes(std::span(chars));
    return {bytes.begin(), bytes.end()};
}

} // namespace

TEST_CASE("FR-AVA-01: the baked body loads with mesh, skeleton and shape parameters") {
    const BodyModel& body = model();
    CHECK(body.vertex_count() == 13380);
    CHECK(body.triangles().size() == 26756);
    CHECK(body.joints().size() == 163);
    CHECK(body.find_parameter("gender").has_value());
    CHECK(body.find_parameter("weight").has_value());
    CHECK(body.find_parameter("height").has_value());
    CHECK(body.find_joint("upperarm01.L").has_value());
    for (std::size_t j = 0; j < body.joints().size(); ++j) {
        CHECK(body.joints()[j].parent < static_cast<int>(j));
    }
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

TEST_CASE("FR-AVA-01: the weight parameter changes girth but not the mesh size") {
    const Shape thin = shape_with("weight", 0.0F);
    const Shape heavy = shape_with("weight", 1.0F);
    REQUIRE(thin.vertices.size() == heavy.vertices.size());
    double moved = 0.0;
    for (std::size_t v = 0; v < thin.vertices.size(); ++v) {
        moved = std::max(moved, distance(thin.vertices[v], heavy.vertices[v]));
    }
    CHECK(moved > 0.02); // metres
}

TEST_CASE("FR-AVA-05: the rest pose round-trips through skinning") {
    const Shape shape = shape_with("height", 0.5F);
    const std::vector<Mat3> identity(model().joints().size());
    const std::optional<std::vector<Vec3>> posed = model().pose(shape, identity);
    REQUIRE(posed.has_value());
    REQUIRE(posed->size() == shape.vertices.size());
    double worst = 0.0;
    for (std::size_t v = 0; v < posed->size(); ++v) {
        worst = std::max(worst, distance((*posed)[v], shape.vertices[v]));
    }
    CHECK(worst < 1e-6); // metres
}

TEST_CASE("FR-AVA-05: posing keeps the vertex count and moves only the weighted vertices") {
    const BodyModel& body = model();
    const Shape shape = shape_with("height", 0.5F);
    const std::optional<std::size_t> elbow = body.find_joint("lowerarm01.L");
    REQUIRE(elbow.has_value());

    // The bent joint and everything below it.
    std::set<std::size_t> moving{*elbow};
    for (std::size_t j = *elbow + 1; j < body.joints().size(); ++j) {
        if (moving.contains(static_cast<std::size_t>(body.joints()[j].parent))) {
            moving.insert(j);
        }
    }
    std::vector<Mat3> rotations(body.joints().size());
    rotations[*elbow] = fuail::avatar::axis_angle({1.0F, 0.0F, 0.0F}, -1.2F);
    const std::optional<std::vector<Vec3>> posed = body.pose(shape, rotations);
    REQUIRE(posed.has_value());
    CHECK(posed->size() == shape.vertices.size());

    // A vertex moves exactly when one of its influences is in the moving subtree.
    const std::size_t k = body.influences();
    std::size_t weighted = 0;
    std::size_t mismatched = 0;
    for (std::size_t v = 0; v < posed->size(); ++v) {
        bool influenced = false;
        for (std::size_t i = 0; i < k; ++i) {
            influenced = influenced || (body.skin_weights()[v * k + i] > 0.0F &&
                                        moving.contains(body.skin_joints()[v * k + i]));
        }
        const bool moved = distance((*posed)[v], shape.vertices[v]) > 1e-6;
        weighted += influenced ? 1 : 0;
        mismatched += influenced != moved ? 1 : 0;
    }
    INFO("weighted to the left forearm and hand: " << weighted << " of " << posed->size());
    CHECK(mismatched == 0);
    CHECK(weighted > 200);
}

TEST_CASE("FR-AVA-05: wrong rotation or parameter counts are rejected") {
    const Shape shape = shape_with("height", 0.5F);
    CHECK_FALSE(model().pose(shape, std::vector<Mat3>(3)).has_value());
    CHECK_FALSE(model().shape(std::vector<float>(1)).has_value());
}

TEST_CASE("D11: corrupt or truncated runtime files are refused, not trusted") {
    const std::vector<std::byte> bytes = file_bytes();
    REQUIRE(bytes.size() > 100);
    std::string error;
    CHECK(BodyModel::parse(bytes, error).has_value());

    const std::span<const std::byte> all(bytes);
    for (const std::size_t size :
         {std::size_t{0}, std::size_t{7}, std::size_t{40}, bytes.size() / 2, bytes.size() - 1}) {
        error.clear();
        CHECK_FALSE(BodyModel::parse(all.first(size), error).has_value());
        CHECK_FALSE(error.empty());
    }

    std::vector<std::byte> wrong_version = bytes;
    wrong_version[8] = std::byte{99};
    error.clear();
    CHECK_FALSE(BodyModel::parse(wrong_version, error).has_value());
    CHECK(error.find("version") != std::string::npos);
}
