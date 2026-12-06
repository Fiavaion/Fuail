// Dev tool (M0 Spike C): writes OBJs of the baked body for visual checks and times evaluation.
// Usage: fuail-avatar-dump <body.fuavatar> <output directory>
#include <fuail/core/avatar.hpp>

#include <chrono>
#include <cstddef>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace {

using fuail::avatar::BodyModel;
using fuail::avatar::Mat3;
using fuail::avatar::Shape;
using fuail::avatar::Vec3;

bool write_obj(const std::filesystem::path& path, const BodyModel& body,
               const std::vector<Vec3>& vertices) {
    std::ofstream out(path);
    out << "# Fuail avatar spike output, metres, +Y up\n";
    for (const Vec3& v : vertices) {
        out << "v " << v.x << ' ' << v.y << ' ' << v.z << '\n';
    }
    for (const auto& t : body.triangles()) {
        out << "f " << t[0] + 1 << ' ' << t[1] + 1 << ' ' << t[2] + 1 << '\n';
    }
    return static_cast<bool>(out);
}

Shape shape_with(const BodyModel& body, const char* parameter, float value) {
    std::vector<float> values = body.default_values();
    values[body.find_parameter(parameter).value()] = value;
    return body.shape(values).value();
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
    const Shape tall = shape_with(body, "height", 1.0F);
    const Shape short_body = shape_with(body, "height", 0.0F);
    const Shape heavy = shape_with(body, "weight", 1.0F);

    // Arms lowered 35 degrees from the rest A-pose, right elbow bent 80 degrees forward, left
    // knee bent 30 degrees.
    std::vector<Mat3> rotations(body.joints().size());
    rotations[body.find_joint("upperarm01.L").value()] =
        fuail::avatar::axis_angle({0.0F, 0.0F, 1.0F}, -0.61F);
    rotations[body.find_joint("upperarm01.R").value()] =
        fuail::avatar::axis_angle({0.0F, 0.0F, 1.0F}, 0.61F);
    rotations[body.find_joint("lowerarm01.R").value()] =
        fuail::avatar::axis_angle({1.0F, 0.0F, 0.0F}, -1.40F);
    rotations[body.find_joint("lowerleg01.L").value()] =
        fuail::avatar::axis_angle({1.0F, 0.0F, 0.0F}, 0.52F);
    const std::vector<Vec3> posed = body.pose(rest, rotations).value();

    // Left forearm twisted 90 degrees about its own axis (elbow to wrist), all on one joint:
    // the worst case for linear blend skinning's candy-wrapper collapse.
    std::vector<Mat3> twist(body.joints().size());
    const std::size_t elbow = body.find_joint("lowerarm01.L").value();
    const Vec3 a = rest.joints[elbow];
    const Vec3 b = rest.joints[body.find_joint("wrist.L").value()];
    twist[elbow] = fuail::avatar::axis_angle({b.x - a.x, b.y - a.y, b.z - a.z}, 1.57F);
    const std::vector<Vec3> twisted = body.pose(rest, twist).value();

    const bool ok = write_obj(dir / "rest.obj", body, rest.vertices) &&
                    write_obj(dir / "tall.obj", body, tall.vertices) &&
                    write_obj(dir / "short.obj", body, short_body.vertices) &&
                    write_obj(dir / "heavy.obj", body, heavy.vertices) &&
                    write_obj(dir / "posed.obj", body, posed) &&
                    write_obj(dir / "twisted.obj", body, twisted);
    if (!ok) {
        std::fprintf(stderr, "cannot write OBJs to %s\n", dir.string().c_str());
        return 1;
    }

    const std::vector<float> values = body.default_values();
    const double shape_ms = time_ms(200, [&] { (void)body.shape(values); });
    const double pose_ms = time_ms(200, [&] { (void)body.pose(rest, rotations); });
    std::printf("vertices %zu, triangles %zu, joints %zu, parameters %zu\n", body.vertex_count(),
                body.triangles().size(), body.joints().size(), body.parameters().size());
    std::printf("shape %.3f ms, pose %.3f ms (mean of 200, one thread)\n", shape_ms, pose_ms);
    return 0;
}
