// The garment as cloth to look at (ADR 0011), as .glb (FR-EXP-02) and as .usda (FR-EXP-03). cgltf,
// which knows nothing of the writer, checks and reads back the .glb it wrote.
#include <fuail/core/cloth.hpp>
#include <fuail/core/fabric.hpp>
#include <fuail/core/mesh.hpp>
#include <fuail/core/print.hpp>
#include <fuail/core/usd.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cgltf.h>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

using fuail::Message;
using fuail::UuidSource;
using namespace fuail::pattern;

namespace {

constexpr float seam_y = 0.1F;

Piece rectangle(UuidSource& ids, std::string name, Vec2 low, Vec2 high) {
    Piece p;
    p.id = ids.next();
    p.name = std::move(name);
    for (const Vec2 at : {low, Vec2{high.x, low.y}, high, Vec2{low.x, high.y}}) {
        Node n;
        n.id = ids.next();
        n.position = at;
        p.outline.push_back(n);
    }
    return p;
}

// Two 200 x 100 mm pieces, the lower one's top sewn to the upper one's bottom: the lower in a
// printed denim with a sheen, the upper in the default fabric.
struct Garment {
    Project project{};
    fuail::sim::Model model{};
    std::vector<fuail::sim::Vec3f> positions{}; // as arranged, closed along the seam, m
    fuail::cloth::Files files{};
};

Garment garment() {
    Garment g;
    UuidSource ids(3);
    g.project.pieces.push_back(rectangle(ids, "Lower", {0, 0}, {200, 100}));
    g.project.pieces.push_back(rectangle(ids, "Upper", {0, 100}, {200, 200}));
    Seam seam;
    seam.id = ids.next();
    const auto& a = g.project.pieces[0].outline;
    const auto& b = g.project.pieces[1].outline;
    seam.a = {SeamRun{g.project.pieces[0].id, {a[2].id, 0.0}, {a[2].id, 1.0}, false}};
    seam.b = {SeamRun{g.project.pieces[1].id, {b[0].id, 0.0}, {b[0].id, 1.0}, true}};
    g.project.seams.push_back(seam);
    ProjectFabric denim;
    denim.id = ids.next();
    denim.fabric = fuail::fabric::default_fabric();
    denim.fabric.name = "Printed";
    denim.fabric.parameters.thickness_mm = 0.8;
    denim.fabric.appearance.sheen = {0.5, 0.5, 0.5};
    denim.fabric.appearance.texture = "images/print.png";
    denim.fabric.appearance.print_width_mm = 50.0;
    g.project.fabrics.push_back(denim);
    g.project.assignments[g.project.pieces[0].id] = denim.id;
    const fuail::Image print{2, 1, {255, 0, 0, 255, 0, 0, 255, 255}};
    g.files["images/print.png"] = fuail::io::encode_png(print.width, print.height, print.rgba);

    Message error;
    fuail::mesh::MeshSettings settings;
    settings.particle_distance_mm = 20.0;
    const auto mesh = fuail::mesh::mesh_project(g.project, settings, error);
    REQUIRE_MESSAGE(mesh.has_value(), error.key);
    auto model = fuail::sim::build_simulation(g.project, *mesh, error);
    REQUIRE_MESSAGE(model.has_value(), error.key);
    g.model = std::move(*model);
    for (const Vec2 p : g.model.mesh.pattern_mm) {
        g.positions.push_back({static_cast<float>(p.x * 1e-3), static_cast<float>(p.y * 1e-3), 0});
    }
    return g;
}

struct Free {
    void operator()(cgltf_data* data) const { cgltf_free(data); }
};
using Gltf = std::unique_ptr<cgltf_data, Free>;

Gltf parse(const std::vector<std::uint8_t>& bytes) {
    const cgltf_options options{};
    cgltf_data* data = nullptr;
    REQUIRE(cgltf_parse(&options, bytes.data(), bytes.size(), &data) == cgltf_result_success);
    Gltf out(data);
    REQUIRE(cgltf_load_buffers(&options, data, nullptr) == cgltf_result_success);
    CHECK(cgltf_validate(data) == cgltf_result_success);
    return out;
}

std::array<float, 3> read(const cgltf_primitive& p, cgltf_attribute_type type, std::size_t at) {
    std::array<float, 3> out{};
    const cgltf_accessor* a = cgltf_find_accessor(&p, type, 0);
    REQUIRE(a != nullptr);
    REQUIRE(cgltf_accessor_read_float(a, at, out.data(), cgltf_num_components(a->type)) != 0);
    return out;
}

} // namespace

TEST_CASE("FR-VIS-01: the cloth surface knows its seams, free edges, print and thickness") {
    const Garment g = garment();
    const fuail::cloth::Surface s = fuail::cloth::surface(g.project, g.model);
    const fuail::sim::SimMesh& mesh = g.model.mesh;
    REQUIRE(s.joined.size() == mesh.positions.size());
    for (std::uint32_t v = 0; v < s.joined.size(); ++v) {
        const bool sewn = std::abs(g.positions[v].y - seam_y) < 1e-6F;
        CHECK((s.joined[v] != v) == (sewn && v >= mesh.piece_vertex_offset[1]));
    }
    // The free edges run once round the garment, 200 by 200 mm, and never along the seam.
    double length = 0.0;
    for (const fuail::cloth::FreeEdge& e : s.free_edges) {
        const Vec2 d = mesh.pattern_mm[e.b] - mesh.pattern_mm[e.a];
        length += std::hypot(d.x, d.y);
        CHECK(e.a >= mesh.piece_vertex_offset[e.piece]);
        CHECK(e.a < mesh.piece_vertex_offset[e.piece + 1]);
    }
    CHECK(length == doctest::Approx(800.0));
    CHECK(s.thickness.front() == doctest::Approx(0.8e-3));
    const auto frame = fuail::fabric::print_frame(g.project, g.project.pieces[0]);
    const Vec2 expected = fuail::fabric::print_point(frame, mesh.pattern_mm[3]);
    CHECK(s.print[3][0] == doctest::Approx(expected.x));
    CHECK(s.print[3][1] == doctest::Approx(expected.y));
}

TEST_CASE("FR-EXP-02: a thick .glb is valid, in metres, closed, with its materials and print") {
    const Garment g = garment();
    Message error;
    const auto bytes =
        fuail::cloth::export_glb(g.project, g.model, g.positions, g.files, true, error);
    REQUIRE_MESSAGE(bytes.has_value(), error.key);
    CHECK(fuail::cloth::export_glb(g.project, g.model, g.positions, g.files, true, error) == bytes);
    const Gltf gltf = parse(*bytes);
    REQUIRE(gltf->nodes_count == 2);
    CHECK(std::string(gltf->nodes[0].name) == "Lower");
    CHECK(std::string(gltf->nodes[1].name) == "Upper");
    REQUIRE(gltf->materials_count == 4);

    const cgltf_material& printed = gltf->materials[0];
    CHECK(printed.has_sheen != 0);
    CHECK(printed.sheen.sheen_color_factor[0] == doctest::Approx(0.2140).epsilon(0.001));
    CHECK(printed.pbr_metallic_roughness.metallic_factor == 0.0F);
    CHECK(printed.pbr_metallic_roughness.base_color_texture.texture != nullptr);
    CHECK(printed.alpha_mode == cgltf_alpha_mode_opaque);
    CHECK(printed.double_sided == 0);
    CHECK(gltf->materials[2].has_sheen == 0);
    REQUIRE(gltf->images_count == 1);
    const cgltf_buffer_view* view = gltf->images[0].buffer_view;
    const auto* png = static_cast<const std::uint8_t*>(view->buffer->data) + view->offset;
    CHECK(std::vector<std::uint8_t>(png, png + view->size) == g.files.at("images/print.png"));

    // Right side 0.4 mm in front, wrong side 0.4 mm behind; the seam between 0.8 mm and calico
    // meets at their mean, the same for both pieces.
    const auto& lower = gltf->meshes[0];
    REQUIRE(lower.primitives_count == 3);
    const float back_half =
        static_cast<float>(fuail::fabric::default_fabric().parameters.thickness_mm * 0.5e-3);
    for (std::size_t m = 0; m < 2; ++m) {
        const cgltf_primitive& front = gltf->meshes[m].primitives[0];
        const cgltf_primitive& back = gltf->meshes[m].primitives[1];
        const std::size_t count = front.attributes[0].data->count;
        const float own = m == 0 ? 0.4e-3F : back_half;
        for (std::size_t v = 0; v < count; ++v) {
            const auto f = read(front, cgltf_attribute_type_position, v);
            const auto b = read(back, cgltf_attribute_type_position, v);
            const bool sewn = std::abs(f[1] - seam_y) < 1e-6F;
            const float half = sewn ? 0.5F * (0.4e-3F + back_half) : own;
            CHECK(f[2] == doctest::Approx(half));
            CHECK(b[2] == doctest::Approx(-half));
            CHECK(read(front, cgltf_attribute_type_normal, v)[2] == doctest::Approx(1.0));
            CHECK(read(back, cgltf_attribute_type_normal, v)[2] == doctest::Approx(-1.0));
        }
        // The rim faces away from the garment's middle, in its winding too.
        const cgltf_primitive& rim = gltf->meshes[m].primitives[2];
        for (std::size_t i = 0; i < rim.indices->count; i += 3) {
            std::array<std::array<float, 3>, 3> p{};
            for (std::size_t k = 0; k < 3; ++k) {
                p[k] = read(rim, cgltf_attribute_type_position,
                            cgltf_accessor_read_index(rim.indices, i + k));
            }
            const auto n =
                read(rim, cgltf_attribute_type_normal, cgltf_accessor_read_index(rim.indices, i));
            const float outward = n[0] * (p[0][0] - 0.1F) + n[1] * (p[0][1] - 0.1F);
            CHECK(outward > 0.05F);
            const std::array<float, 3> u{p[1][0] - p[0][0], p[1][1] - p[0][1], p[1][2] - p[0][2]};
            const std::array<float, 3> w{p[2][0] - p[0][0], p[2][1] - p[0][1], p[2][2] - p[0][2]};
            const float facing =
                (u[1] * w[2] - u[2] * w[1]) * n[0] + (u[2] * w[0] - u[0] * w[2]) * n[1];
            CHECK(facing > 0.0F);
        }
    }

    // The print repeats every 50 mm, its image half as high, and v runs down it.
    const cgltf_primitive& front = lower.primitives[0];
    const auto p0 = read(front, cgltf_attribute_type_position, 0);
    const auto t0 = read(front, cgltf_attribute_type_texcoord, 0);
    const auto p1 = read(front, cgltf_attribute_type_position, 20);
    const auto t1 = read(front, cgltf_attribute_type_texcoord, 20);
    CHECK(t1[0] - t0[0] == doctest::Approx((p1[0] - p0[0]) / 0.050).epsilon(0.001));
    CHECK(t1[1] - t0[1] == doctest::Approx((p0[1] - p1[1]) / 0.025).epsilon(0.001));
}

TEST_CASE("FR-EXP-02: a thin .glb is one surface seen from both sides") {
    const Garment g = garment();
    Message error;
    const auto bytes =
        fuail::cloth::export_glb(g.project, g.model, g.positions, g.files, false, error);
    REQUIRE(bytes.has_value());
    const Gltf gltf = parse(*bytes);
    REQUIRE(gltf->meshes_count == 2);
    CHECK(gltf->meshes[0].primitives_count == 1);
    CHECK(gltf->materials[0].double_sided != 0);
    CHECK(read(gltf->meshes[0].primitives[0], cgltf_attribute_type_position, 0)[2] == 0.0F);
}

TEST_CASE("FR-EXP-02: a .glb that cannot be made says why") {
    Garment g = garment();
    Message error;
    SUBCASE("an image is missing") {
        g.files.clear();
        CHECK_FALSE(
            fuail::cloth::export_glb(g.project, g.model, g.positions, g.files, true, error));
        CHECK(error.key == "gltf.export.image");
    }
    SUBCASE("nothing to export") {
        CHECK_FALSE(fuail::cloth::export_glb({}, {}, {}, {}, true, error));
        CHECK(error.key == "gltf.export.empty");
    }
    SUBCASE("a point is not a number") {
        g.positions[2].y = std::nanf("");
        CHECK_FALSE(
            fuail::cloth::export_glb(g.project, g.model, g.positions, g.files, true, error));
        CHECK(error.key == "gltf.export.not_finite");
    }
}

namespace {

// The numbers of the list that follows `key` in the part of a .usda that begins with `prim`.
std::vector<double> numbers(const std::string& usda, const std::string& prim,
                            const std::string& key) {
    const std::size_t at = usda.find(key, usda.find(prim));
    REQUIRE_MESSAGE(at != std::string::npos, prim << " " << key);
    const std::size_t begin = usda.find('[', at + key.size());
    std::string list = usda.substr(begin, usda.find(']', begin) - begin);
    std::ranges::replace_if(
        list, [](char c) { return c == '[' || c == '(' || c == ')' || c == ','; }, ' ');
    std::istringstream in(list);
    std::vector<double> out;
    for (double v = 0.0; in >> v;) {
        out.push_back(v);
    }
    return out;
}

// The garment moving 1 m to its left in each frame, over a body of one triangle that stays.
fuail::cloth::UsdMotion moving(const Garment& g, std::size_t frames) {
    return {.frames = frames,
            .frames_per_second = 24.0,
            .garment =
                [&g](std::size_t f, std::vector<fuail::sim::Vec3f>& x) {
                    x = g.positions;
                    for (fuail::sim::Vec3f& p : x) {
                        p.x += static_cast<float>(f);
                    }
                    return true;
                },
            .body =
                [](std::size_t, fuail::sim::BodyMesh& body) {
                    body.positions = {{0, 1, 2}, {1, 1, 2}, {0, 2, 2}};
                    body.triangles = {{0, 1, 2}};
                    return true;
                }};
}

std::string usda(const Garment& g, const fuail::cloth::UsdMotion& motion,
                 const fuail::cloth::UsdOptions& options) {
    std::string out;
    Message error;
    REQUIRE_MESSAGE(fuail::cloth::export_usda(
                        g.project, g.model, motion, options, g.files,
                        [&out](std::string_view text) {
                            out += text;
                            return true;
                        },
                        {}, error),
                    error.key);
    return out;
}

} // namespace

TEST_CASE("FR-EXP-03, FR-EXP-07: a .usda holds the pieces, the body and their movement (M6 C12, "
          "C14)") {
    const Garment g = garment();
    // For Maya: centimetres, +Y up.
    const std::string text =
        usda(g, moving(g, 3),
             {.frame = fuail::io::usd_frame(fuail::io::ExportTarget::maya), .image_path = "pics/"});
    CHECK(text.starts_with("#usda 1.0\n"));
    for (const char* const line :
         {"metersPerUnit = 0.01\n", "upAxis = \"Y\"\n", "startTimeCode = 1\n", "endTimeCode = 3\n",
          "timeCodesPerSecond = 24\n", "asset inputs:file = @pics/print.png@",
          "custom string fuail:name = \"Lower\"", "def Material \"Printed\""}) {
        CHECK_MESSAGE(text.find(line) != std::string::npos, line);
    }
    CHECK(std::ranges::count(text, '{') == std::ranges::count(text, '}'));
    const fuail::sim::SimMesh& mesh = g.model.mesh;
    const std::uint32_t lower = mesh.piece_vertex_offset[1];
    for (const int frame : {1, 2, 3}) {
        const std::string samples = "\n                " + std::to_string(frame) + ": ";
        const std::size_t points = text.find("points.timeSamples", text.find("Mesh \"Lower\""));
        const std::vector<double> x = numbers(text.substr(points), "", samples);
        REQUIRE(x.size() == 3 * lower);
        for (std::uint32_t v = 0; v < lower; ++v) {
            // To 0.01 mm.
            CHECK(std::abs(x[3 * v] - 0.1 * mesh.pattern_mm[v].x - 100.0 * (frame - 1)) < 1e-3);
            CHECK(std::abs(x[3 * v + 1] - 0.1 * mesh.pattern_mm[v].y) < 1e-3);
        }
    }
    CHECK(numbers(text, "Mesh \"Lower\"", "faceVertexIndices").size() ==
          3 * mesh.piece_triangle_offset[1]);
    // The pattern's own millimetres, and which points the seam joins.
    const std::vector<double> flat = numbers(text, "Mesh \"Lower\"", "primvars:pattern =");
    CHECK(flat[4] == doctest::Approx(mesh.pattern_mm[2].x));
    CHECK(
        text.find("custom rel fuail:meshes = [</Garment/Pieces/Lower>, </Garment/Pieces/Upper>]") !=
        std::string::npos);
    const std::vector<double> a = numbers(text, "Seam_1", "pointA");
    const std::vector<double> b = numbers(text, "Seam_1", "pointB");
    REQUIRE(a.size() == g.model.constraints.sewing.size());
    for (std::size_t k = 0; k < a.size(); ++k) {
        const Vec2 p = mesh.pattern_mm[static_cast<std::size_t>(a[k])];
        const Vec2 q = mesh.pattern_mm[lower + static_cast<std::size_t>(b[k])];
        CHECK(p.x == doctest::Approx(q.x));
        CHECK(p.y == doctest::Approx(q.y));
    }
    CHECK(fuail::cloth::usd_images(g.project, g.model).front().file == "images/print.png");
}

TEST_CASE("FR-EXP-07: a known corner lands where each program expects it (M6 C14)") {
    using fuail::io::ExportTarget;
    const Garment g = garment();
    // The body's third corner, 2 m up and 2 m in front.
    const std::vector<std::pair<ExportTarget, std::vector<double>>> expected{
        {ExportTarget::blender, {0, -2, 2}},
        {ExportTarget::maya, {0, 200, 200}},
        {ExportTarget::unreal, {0, -200, 200}},
        {ExportTarget::unity, {0, 2, 2}}};
    for (const auto& [target, corner] : expected) {
        const auto frame = fuail::io::usd_frame(target);
        const std::string text = usda(g, moving(g, 1), {.frame = frame, .thick = true});
        const std::vector<double> x = numbers(text, "Mesh \"Body\"", "points");
        CHECK(std::vector<double>(x.begin() + 6, x.end()) == corner);
        // The box round it, its lowest corner first.
        const std::vector<double> box = numbers(text, "Mesh \"Body\"", "extent");
        for (std::size_t k = 0; k < 3; ++k) {
            CHECK(box[k] <= box[k + 3]);
        }
        CHECK((text.find("upAxis = \"Z\"") != std::string::npos) ==
              (frame.up == fuail::io::UpAxis::z));
        CHECK(text.find("def GeomSubset \"WrongSide\"") != std::string::npos);
    }
}

TEST_CASE("FR-EXP-03: a .usda that cannot be made says why") {
    const Garment g = garment();
    Message error;
    const auto keep = [](std::string_view) { return true; };
    fuail::cloth::UsdMotion motion = moving(g, 2);
    CHECK_FALSE(fuail::cloth::export_usda(g.project, g.model, motion, {}, {}, keep, {}, error));
    CHECK(error.key == "usd.error.image");
    CHECK_FALSE(fuail::cloth::export_usda(
        g.project, g.model, motion, {}, g.files, keep, [](double) { return false; }, error));
    CHECK(error.key == "usd.error.stopped");
    motion.garment = [](std::size_t, std::vector<fuail::sim::Vec3f>&) { return false; };
    CHECK_FALSE(
        fuail::cloth::export_usda(g.project, g.model, motion, {}, g.files, keep, {}, error));
    CHECK(error.key == "usd.error.frame");
    motion.frames = 0;
    CHECK_FALSE(
        fuail::cloth::export_usda(g.project, g.model, motion, {}, g.files, keep, {}, error));
    CHECK(error.key == "usd.error.empty");
}
