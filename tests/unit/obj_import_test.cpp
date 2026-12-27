// OBJ import of a body mesh (FR-SIM-03, NFR-QUAL-05): the statements real files use, polygon
// fans, negative indices, scale, and damaged or hostile text refused with a message, never a
// crash.
#include <fuail/core/obj.hpp>

#include <doctest/doctest.h>

#include <array>
#include <cstdint>
#include <optional>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using fuail::Message;
using fuail::io::import_obj_mesh;
using fuail::sim::BodyMesh;
using namespace std::string_view_literals;

namespace {

std::optional<BodyMesh> read(std::string_view text, Message& error, double scale = 1.0) {
    return import_obj_mesh(text, scale, error);
}

} // namespace

TEST_CASE("FR-SIM-03: an OBJ body mesh reads positions and fans polygons into triangles") {
    // As modellers write it: a byte-order mark, CRLF, comments, an object and group, texture
    // coordinates and normals, smoothing, a material, a w coordinate, vertex colours, a quad in
    // v/vt/vn form, a triangle in v//vn form with negative indices, a continued line, a line
    // element and an unknown statement.
    const std::string text = "\xEF\xBB\xBF# exported\r\n"
                             "mtllib body.mtl\r\n"
                             "o Body\r\ng skin\r\n"
                             "v 0 0 0\r\n"
                             "v 1000 0 0 1.0\r\n"
                             "v 1000 1000 0 0.5 0.5 0.5\r\n"
                             "v +0 1e3 0\r\n"
                             "vt 0 0\r\nvn 0 0 1\r\n"
                             "usemtl skin\r\ns 1\r\n"
                             "f 1/1/1 2/1/1 3/1/1 4/1/1 # quad\r\n"
                             "v 500 500 \\\r\n 1000\r\n"
                             "f -1//1 -4//1 -3//1\r\n"
                             "l 1 2\r\ncurv2 1 2\r\n";
    Message error;
    const auto mesh = read(text, error, 0.001);
    REQUIRE_MESSAGE(mesh.has_value(), error.key);
    REQUIRE(mesh->positions.size() == 5);
    CHECK(mesh->positions[2].x == doctest::Approx(1.0));
    CHECK(mesh->positions[2].y == doctest::Approx(1.0));
    CHECK(mesh->positions[3].y == doctest::Approx(1.0));
    CHECK(mesh->positions[4].z == doctest::Approx(1.0));
    const std::vector<std::array<std::uint32_t, 3>> expected{{0, 1, 2}, {0, 2, 3}, {4, 1, 2}};
    CHECK(mesh->triangles == expected);
}

TEST_CASE("FR-SIM-03: faces of fewer than three corners are skipped") {
    Message error;
    const auto mesh = read("v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2\nf 1 2 3\n", error);
    REQUIRE_MESSAGE(mesh.has_value(), error.key);
    CHECK(mesh->triangles.size() == 1);
}

TEST_CASE("NFR-QUAL-05: damaged OBJ text is refused with a message") {
    const std::vector<std::pair<std::string, std::string>> cases{
        {"", "obj.error.no_faces"},
        {"v 0 0 0\nv 1 0 0\nv 0 1 0\n", "obj.error.no_faces"},
        {std::string("\x00\xFF\x7F garbage \x01\x02"sv), "obj.error.no_faces"},
        {"f 1 2 3\nv 0 0 0\nv 1 0 0\nv 0 1 0\n", "obj.error.bad_line"}, // face before vertices
        {"v 0 0 0\nv 1 0 0\nv 0 1 0\nf 0 1 2\n", "obj.error.bad_line"}, // index 0
        {"v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 4\n", "obj.error.bad_line"}, // past the end
        {"v 0 0 0\nv 1 0 0\nv 0 1 0\nf -4 1 2\n", "obj.error.bad_line"},
        {"v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 x\n", "obj.error.bad_line"},
        {"v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3.5\n", "obj.error.bad_line"},
        {"v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 /3\n", "obj.error.bad_line"},
        {"v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 99999999999999999999\n", "obj.error.bad_line"},
        {"v 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n", "obj.error.bad_line"}, // two coordinates
        {"v 0 0 nan\nv 1 0 0\nv 0 1 0\nf 1 2 3\n", "obj.error.bad_line"},
        {"v 0 0 inf\nv 1 0 0\nv 0 1 0\nf 1 2 3\n", "obj.error.bad_line"},
        {"v 0 0 1e400\nv 1 0 0\nv 0 1 0\nf 1 2 3\n", "obj.error.bad_line"},
        {"v 0 0 2e4\nv 1 0 0\nv 0 1 0\nf 1 2 3\n", "obj.error.bad_line"}, // 20 km away
        {"v 0 0 0,5\nv 1 0 0\nv 0 1 0\nf 1 2 3\n", "obj.error.bad_line"},
    };
    for (const auto& [text, key] : cases) {
        CAPTURE(text);
        Message error;
        CHECK_FALSE(read(text, error).has_value());
        CHECK(error.key == key);
    }
    Message error;
    CHECK_FALSE(read("v 0 0 0\nv 1 0 0\n# note\nv 0 1 0\nf 1 2 4\n", error).has_value());
    REQUIRE(error.args.size() == 1);
    CHECK(error.args[0] == std::pair<std::string, std::string>{"line", "5"});
    CHECK_FALSE(read("v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n", error, 0.0).has_value());
    CHECK(error.key == "obj.error.bad_scale");
}

TEST_CASE("NFR-QUAL-05: truncating a valid OBJ anywhere never crashes") {
    const std::string text = "v 0 0 0\nv 1 0 0\nv 1 1 0\nv 0 1 0\nf 1/1/1 2/2/2 3/3/3 4/4/4\n"
                             "f -1 -2 -3\n";
    for (std::size_t n = 0; n <= text.size(); ++n) {
        Message error;
        const auto mesh = read(std::string_view(text).substr(0, n), error);
        CHECK((mesh.has_value() || !error.key.empty()));
    }
}
