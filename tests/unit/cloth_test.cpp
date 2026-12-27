// The garment as cloth to look at (ADR 0011) and as .glb (FR-EXP-02). cgltf, which knows nothing of
// the writer, checks and reads back what it wrote.
#include <fuail/core/cloth.hpp>
#include <fuail/core/fabric.hpp>
#include <fuail/core/mesh.hpp>
#include <fuail/core/print.hpp>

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
