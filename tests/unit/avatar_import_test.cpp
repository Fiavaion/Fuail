// Imported avatars (FR-AVA-07, M3 C7, NFR-QUAL-05): the corpus in tests/corpus/avatars read as
// OBJ, glTF, GLB and FBX through sim::scene_body_mesh gives one figure, a skinned figure in its
// bind pose, a body to collide with, and the body's scale and transform; damaged files give an
// error key and never a crash.
#include <fuail/core/mesh_import.hpp>
#include <fuail/core/sim.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <string>
#include <utility>
#include <vector>

using fuail::Message;
using fuail::pattern::Body;
using fuail::pattern::BodySource;
using fuail::pattern::BodyTransform;
using fuail::sim::BodyMesh;
using fuail::sim::Vec3f;

namespace {

using Files = std::map<std::string, std::vector<std::uint8_t>>;

// Every corpus file, as container entries named by their file names.
Files corpus() {
    Files files;
    for (const auto& entry : std::filesystem::directory_iterator(FUAIL_AVATAR_CORPUS_DIR)) {
        std::ifstream in(entry.path(), std::ios::binary);
        files[entry.path().filename().string()] = std::vector<std::uint8_t>(
            std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    return files;
}

std::optional<BodyMesh> load(const Files& files, const std::string& name, Message& error,
                             double scale = 1.0,
                             std::optional<BodyTransform> transform = std::nullopt) {
    Body body;
    body.source = BodySource::mesh;
    body.file = name;
    body.scale = scale;
    body.transform = transform;
    return fuail::sim::scene_body_mesh(body, files, error);
}

double distance(Vec3f a, Vec3f b) {
    const double dx = a.x - b.x;
    const double dy = a.y - b.y;
    const double dz = a.z - b.z;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

// The largest distance from a point of either mesh to the nearest point of the other, m: the
// formats may number the vertices differently.
double max_mismatch(const BodyMesh& a, const BodyMesh& b) {
    const auto one_way = [](const BodyMesh& from, const BodyMesh& to) {
        double worst = 0.0;
        for (const Vec3f& p : from.positions) {
            double nearest = 1e9;
            for (const Vec3f& q : to.positions) {
                nearest = std::min(nearest, distance(p, q));
            }
            worst = std::max(worst, nearest);
        }
        return worst;
    };
    return std::max(one_way(a, b), one_way(b, a));
}

constexpr double mm = 0.001;
const std::vector<std::string> formats{".gltf", ".glb", ".fbx"};

} // namespace

TEST_CASE("FR-AVA-07: every format of the static figure is the figure its OBJ holds") {
    const Files files = corpus();
    Message error;
    const auto obj = load(files, "static.obj", error);
    REQUIRE_MESSAGE(obj.has_value(), error.key);
    for (const std::string& ext : formats) {
        CAPTURE(ext);
        const auto mesh = load(files, "static" + ext, error);
        REQUIRE_MESSAGE(mesh.has_value(), error.key);
        CHECK(mesh->positions.size() == obj->positions.size());
        CHECK(mesh->triangles.size() == obj->triangles.size());
        const double mismatch = max_mismatch(*mesh, *obj);
        MESSAGE("static", ext, " vs static.obj: ", mesh->positions.size(), " vertices, ",
                mesh->triangles.size(), " triangles, max difference ", mismatch / mm, " mm");
        CHECK(mismatch <= 1.0 * mm);
    }
}

TEST_CASE("FR-AVA-07: a skinned avatar loads in its bind pose, not its posed skeleton's shape") {
    const Files files = corpus();
    Message error;
    const auto bind = load(files, "skinned.obj", error);
    REQUIRE_MESSAGE(bind.has_value(), error.key);
    const auto posed = load(files, "skinned_posed.obj", error);
    REQUIRE_MESSAGE(posed.has_value(), error.key);
    // The pose moves the figure well beyond the tolerance, so a reader applying it would fail.
    CHECK(max_mismatch(*posed, *bind) > 100.0 * mm);
    for (const std::string& ext : formats) {
        CAPTURE(ext);
        const auto mesh = load(files, "skinned" + ext, error);
        REQUIRE_MESSAGE(mesh.has_value(), error.key);
        CHECK(mesh->positions.size() == bind->positions.size());
        CHECK(mesh->triangles.size() == bind->triangles.size());
        const double mismatch = max_mismatch(*mesh, *bind);
        MESSAGE("skinned", ext, " vs bind pose: ", mesh->positions.size(), " vertices, ",
                mesh->triangles.size(), " triangles, max difference ", mismatch / mm, " mm");
        CHECK(mismatch <= 1.0 * mm);
    }
}

TEST_CASE("FR-AVA-07, FR-SIM-03: an imported avatar is a body to collide with in every format") {
    const Files files = corpus();
    for (const std::string& figure : {"static", "skinned"}) {
        for (const std::string& ext : {".obj", ".gltf", ".glb", ".fbx"}) {
            CAPTURE(figure + ext);
            Message error;
            const auto mesh = load(files, figure + ext, error);
            REQUIRE_MESSAGE(mesh.has_value(), error.key);
            const auto grid = fuail::sim::build_distance_grid(*mesh, error, 0.01);
            REQUIRE_MESSAGE(grid.has_value(), error.key);
            // The middle of the torso is inside; a point 0.3 m in front of the chest is outside.
            CHECK(fuail::sim::signed_distance(*grid, {0.0, 1.25, 0.0}) < -0.05);
            CHECK(fuail::sim::signed_distance(*grid, {0.0, 1.25, 0.41}) > 0.2);
        }
    }
}

TEST_CASE("FR-AVA-07, ADR 0007: an imported avatar's scale and transform apply in every format") {
    const Files files = corpus();
    Message error;
    const BodyTransform transform{{100, -50, 250}, {10, 90, -20}, 1.5};
    const auto obj = load(files, "static.obj", error, 2.0, transform);
    REQUIRE_MESSAGE(obj.has_value(), error.key);
    const auto plain = load(files, "static.obj", error);
    REQUIRE_MESSAGE(plain.has_value(), error.key);
    CHECK(max_mismatch(*obj, *plain) > 1.0); // it moved
    for (const std::string& ext : formats) {
        CAPTURE(ext);
        const auto mesh = load(files, "static" + ext, error, 2.0, transform);
        REQUIRE_MESSAGE(mesh.has_value(), error.key);
        // Within 1 mm of the file, scaled by 2 x 1.5.
        CHECK(max_mismatch(*mesh, *obj) <= 3.0 * mm);
    }
}

TEST_CASE("FR-AVA-07: glTF buffers come from data URIs and the container, and a mirroring node "
          "keeps triangles facing outwards") {
    // One triangle (0,0,0) (1,0,0) (0,1,0) with 16-bit indices 0 1 2, in a data URI, under a node
    // mirrored in x.
    const std::string gltf =
        R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],)"
        R"("nodes":[{"mesh":0,"scale":[-1,1,1]}],)"
        R"("meshes":[{"primitives":[{"attributes":{"POSITION":0},"indices":1}]}],)"
        R"("accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3",)"
        R"("min":[0,0,0],"max":[1,1,0]},{"bufferView":1,"componentType":5123,"count":3,)"
        R"("type":"SCALAR"}],)"
        R"("bufferViews":[{"buffer":0,"byteLength":36},)"
        R"({"buffer":0,"byteOffset":36,"byteLength":6}],)"
        R"("buffers":[{"byteLength":42,"uri":"data:application/octet-stream;base64,)"
        R"(AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAAAAABAAIA"}]})";
    const std::vector<std::uint8_t> bytes(gltf.begin(), gltf.end());
    Message error;
    const auto mesh = fuail::io::import_gltf_mesh(bytes, "a.gltf", {}, 1.0, error);
    REQUIRE_MESSAGE(mesh.has_value(), error.key);
    REQUIRE(mesh->positions.size() == 3);
    CHECK(mesh->positions[1].x == doctest::Approx(-1.0));
    REQUIRE(mesh->triangles.size() == 1);
    CHECK(mesh->triangles[0] == std::array<std::uint32_t, 3>{0, 2, 1});

    // The separate .bin is found beside the .gltf in the same container folder, and its absence
    // is reported with its name.
    const Files files = corpus();
    Files nested;
    nested["bodies/static.gltf"] = files.at("static.gltf");
    const auto missing = load(nested, "bodies/static.gltf", error);
    CHECK_FALSE(missing.has_value());
    CHECK(error.key == "gltf.error.missing_buffer");
    REQUIRE(error.args.size() == 1);
    CHECK(error.args[0].second == "bodies/static.bin");
    nested["bodies/static.bin"] = files.at("static.bin");
    CHECK(load(nested, "bodies/static.gltf", error).has_value());
    CHECK(fuail::io::gltf_buffer_entries(files.at("static.gltf"), "bodies/static.gltf") ==
          std::vector<std::string>{"bodies/static.bin"});
    CHECK(fuail::io::gltf_buffer_entries(bytes, "a.gltf").empty()); // its data is within it

    // A data file shorter than the glTF file declares is refused, not read past its end.
    nested["bodies/static.bin"].resize(nested["bodies/static.bin"].size() / 2);
    CHECK_FALSE(load(nested, "bodies/static.gltf", error).has_value());
    CHECK(error.key == "gltf.error.unreadable");
}

TEST_CASE("FR-AVA-07, NFR-QUAL-05: damaged glTF and FBX files give an error, never a crash") {
    const Files files = corpus();
    Message error;
    const auto key_of = [&](const std::string& name, const std::vector<std::uint8_t>& bytes) {
        Files one{{name, bytes}};
        if (name.ends_with(".gltf")) {
            one["static.bin"] = files.at("static.bin");
            one["skinned.bin"] = files.at("skinned.bin");
        }
        error = {};
        const auto mesh = load(one, name, error);
        return mesh ? std::string("ok") : error.key;
    };
    const std::string garbage = "This is not a 3D model at all.";
    const std::vector<std::uint8_t> text(garbage.begin(), garbage.end());
    CHECK(key_of("a.gltf", {}) == "gltf.error.unreadable");
    CHECK(key_of("a.glb", text) == "gltf.error.unreadable");
    CHECK(key_of("a.fbx", {}) == "fbx.error.unreadable");
    CHECK(key_of("a.fbx", text) == "fbx.error.unreadable");
    CHECK(key_of("a.fbx", files.at("static.glb")) == "fbx.error.unreadable");
    CHECK(key_of("a.glb", files.at("static.fbx")) == "gltf.error.unreadable");
    const std::vector<std::uint8_t>& glb = files.at("static.glb");
    CHECK(key_of("a.glb", {glb.begin(), glb.begin() + std::ssize(glb) / 2}) ==
          "gltf.error.unreadable");
    const std::vector<std::uint8_t>& fbx = files.at("static.fbx");
    CHECK(key_of("a.fbx", {fbx.begin(), fbx.begin() + std::ssize(fbx) / 2}) ==
          "fbx.error.unreadable");
    CHECK_FALSE(fuail::io::import_fbx_mesh(fbx, 0.0, error).has_value());
    CHECK(error.key == "obj.error.bad_scale");
    CHECK_FALSE(fuail::io::import_gltf_mesh(glb, "a.glb", {}, -1.0, error).has_value());
    CHECK(error.key == "obj.error.bad_scale");
    CHECK(key_of("a.glb", glb) == "ok");
    CHECK_FALSE(load(files, "static.glb", error, 1e6).has_value());
    CHECK(error.key == "gltf.error.bad_position");
    CHECK_FALSE(load(files, "static.fbx", error, 1e6).has_value());
    CHECK(error.key == "fbx.error.bad_position");

    // Every file cut short at many lengths, and with bytes overwritten, reads or fails cleanly.
    const auto expected = [](const std::string& name, const std::string& key) {
        const std::string prefix = name.ends_with(".fbx") ? "fbx.error." : "gltf.error.";
        return key == "ok" || key.starts_with(prefix);
    };
    std::uint32_t state = 12345;
    for (const std::string& name : {"static.gltf", "static.glb", "static.fbx", "skinned.gltf",
                                    "skinned.glb", "skinned.fbx"}) {
        CAPTURE(name);
        const std::vector<std::uint8_t>& whole = files.at(name);
        for (std::size_t n = 0; n < whole.size(); n += 1 + whole.size() / 97) {
            CHECK(expected(name, key_of(name, {whole.begin(), whole.begin() + std::ptrdiff_t(n)})));
        }
        for (int trial = 0; trial < 200; ++trial) {
            std::vector<std::uint8_t> damaged = whole;
            for (int k = 0; k < 4; ++k) {
                state = state * 1664525U + 1013904223U;
                damaged[(state >> 8U) % damaged.size()] = static_cast<std::uint8_t>(state >> 24U);
            }
            CHECK(expected(name, key_of(name, damaged)));
        }
    }
}
