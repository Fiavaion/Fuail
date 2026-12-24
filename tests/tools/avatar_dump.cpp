// Dev tool: writes OBJs of the baked body for visual checks, a landmark file, and times
// evaluation.
// Usage: fuail-avatar-dump <body.fuavatar> <output directory>
#include <fuail/core/avatar.hpp>

#include <chrono>
#include <cstddef>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace {

using fuail::avatar::BodyModel;
using fuail::avatar::Mat3;
using fuail::avatar::Shape;
using fuail::avatar::Vec3;

bool write_obj(const std::filesystem::path& path, const BodyModel& body,
               const std::vector<Vec3>& vertices) {
    std::ofstream out(path);
    out << "# Fuail avatar, metres, +Y up, +Z front\n";
    for (const Vec3& v : vertices) {
        out << "v " << v.x << ' ' << v.y << ' ' << v.z << '\n';
    }
    for (const auto& t : body.triangles()) {
        out << "f " << t[0] + 1 << ' ' << t[1] + 1 << ' ' << t[2] + 1 << '\n';
    }
    return static_cast<bool>(out);
}

// One "name x y z" line per landmark, metres.
bool write_landmarks(const std::filesystem::path& path, const BodyModel& body, const Shape& shape) {
    std::ofstream out(path);
    for (const auto& landmark : body.landmarks()) {
        const Vec3 v = shape.vertices[landmark.vertex];
        out << landmark.name << ' ' << v.x << ' ' << v.y << ' ' << v.z << '\n';
    }
    return static_cast<bool>(out);
}

Shape shape_with(const BodyModel& body, std::initializer_list<std::pair<const char*, float>> set) {
    std::vector<float> values = body.default_values();
    for (const auto& [parameter, value] : set) {
        values[body.find_parameter(parameter).value()] = value;
    }
    return body.shape(values).value();
}

std::vector<Vec3> posed(const BodyModel& body, const Shape& shape, const char* pose) {
    return body.pose(shape, body.pose_rotations(pose).value()).value().vertices;
}

// Mean wall-clock milliseconds of `runs` calls to `f`.
template <typename F>
double time_ms(int runs, F f) {
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < runs; ++i) {
        f();
    }
    const std::chrono::duration<double, std::milli> total =
        std::chrono::steady_clock::now() - start;
    return total.count() / runs;
}

} // namespace

int main(int argc, char** argv) {
    if (argc != 3) {
        std::fputs("usage: fuail-avatar-dump <body.fuavatar> <output directory>\n", stderr);
        return 2;
    }
    std::string error;
    const std::optional<BodyModel> loaded = BodyModel::load(argv[1], error);
    if (!loaded) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return 1;
    }
    const BodyModel& body = *loaded;
    const std::filesystem::path dir = argv[2];
    std::filesystem::create_directories(dir);

    const Shape rest = body.shape(body.default_values()).value();
    const std::vector<std::pair<const char*, std::vector<Vec3>>> meshes{
        {"default", rest.vertices},
        {"short", shape_with(body, {{"height", 0.0F}}).vertices},
        {"tall", shape_with(body, {{"height", 1.0F}}).vertices},
        {"heavy", shape_with(body, {{"weight", 1.0F}}).vertices},
        {"male", shape_with(body, {{"gender", 1.0F}}).vertices},
        {"old", shape_with(body, {{"age", 1.0F}}).vertices},
        {"muscular", shape_with(body, {{"muscle", 1.0F}}).vertices},
        {"waist", shape_with(body, {{"measure-waist-circ", 1.0F}}).vertices},
        {"t", posed(body, rest, "t")},
        {"relaxed", posed(body, rest, "relaxed")},
    };
    bool ok = write_landmarks(dir / "landmarks.txt", body, rest);
    for (const auto& [name, vertices] : meshes) {
        ok = ok && write_obj(dir / (std::string(name) + ".obj"), body, vertices);
    }
    if (!ok) {
        std::fprintf(stderr, "cannot write to %s\n", dir.string().c_str());
        return 1;
    }

    const std::vector<float> values = body.default_values();
    const std::vector<Mat3> t_pose = body.pose_rotations("t").value();
    const double shape_ms = time_ms(100, [&] { (void)body.shape(values); });
    const double pose_ms = time_ms(100, [&] { (void)body.pose(rest, t_pose); });
    std::printf("vertices %zu, triangles %zu, joints %zu, parameters %zu, landmarks %zu\n",
                body.vertex_count(), body.triangles().size(), body.joints().size(),
                body.parameters().size(), body.landmarks().size());
    std::printf("default body raised %.3f mm onto the floor\n", 1000.0 * rest.lift);
    std::printf("shape %.3f ms, pose %.3f ms (mean of 100, one thread)\n", shape_ms, pose_ms);
    return 0;
}
