// The garment as .glb (FR-EXP-02): see fuail/core/cloth.hpp and docs/formats/gltf-export.md.
#include <fuail/core/cloth.hpp>
#include <fuail/core/fabric.hpp>
#include <fuail/core/print.hpp>
#include <fuail/core/product.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace fuail::cloth {

namespace {

using nlohmann::ordered_json;
using sim::Vec3f;
using Triangle = std::array<std::uint32_t, 3>;

constexpr int array_buffer = 34962;
constexpr int element_array_buffer = 34963;
constexpr int type_float = 5126;
constexpr int type_uint = 5125;

Vec3f operator+(Vec3f a, Vec3f b) {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}
Vec3f operator-(Vec3f a, Vec3f b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}
Vec3f operator*(float s, Vec3f a) {
    return {s * a.x, s * a.y, s * a.z};
}
Vec3f cross(Vec3f a, Vec3f b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
// glTF asks for unit normals, so one without a direction points up.
Vec3f unit(Vec3f a) {
    const float n = std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z);
    return n > 0.0F ? (1.0F / n) * a : Vec3f{0.0F, 1.0F, 0.0F};
}

double linear(double srgb) {
    return srgb <= 0.04045 ? srgb / 12.92 : std::pow((srgb + 0.055) / 1.055, 2.4);
}

ordered_json linear(const fabric::Rgb& c) {
    return {linear(c[0]), linear(c[1]), linear(c[2])};
}

// A mesh of one material, its vertices its own.
struct Primitive {
    std::vector<Vec3f> positions{};
    std::vector<Vec3f> normals{};
    std::vector<std::array<float, 2>> uv{};
    std::vector<Triangle> triangles{};
};

class Writer {
public:
    // `two_sided`: each surface shows both its sides, in its front material.
    explicit Writer(bool two_sided) : two_sided_(two_sided) {
        json_["asset"] = {{"version", "2.0"}, {"generator", std::string(product::display_name)}};
        json_["scene"] = 0;
        json_["scenes"][0]["nodes"] = ordered_json::array();
    }

    // The two materials of a fabric, for its right side and its wrong side; nullopt with `error`
    // set when one of its images is missing or cannot be read.
    std::optional<std::array<int, 2>> materials(const fabric::Fabric& fabric, const Files& files,
                                                Message& error) {
        for (const auto& [known, index] : materials_) {
            if (known == fabric) {
                return index;
            }
        }
        const fabric::Appearance& look = fabric.appearance;
        const std::optional<Texture> print = texture(look.texture, files, error);
        const std::optional<Texture> normals = texture(look.normal_map, files, error);
        if (!print || !normals) {
            return std::nullopt;
        }
        std::array<int, 2> out{};
        for (std::size_t side = 0; side < 2; ++side) {
            ordered_json colour = linear(side == 0 ? look.front : look.back);
            colour.push_back(look.opacity);
            ordered_json m;
            m["name"] = fabric.name + (side == 0 ? "" : " (back)");
            m["pbrMetallicRoughness"] = {{"baseColorFactor", colour},
                                         {"metallicFactor", 0.0},
                                         {"roughnessFactor", look.roughness}};
            if (print->index >= 0) {
                m["pbrMetallicRoughness"]["baseColorTexture"]["index"] = print->index;
            }
            if (normals->index >= 0) {
                m["normalTexture"]["index"] = normals->index;
            }
            // A print with see-through pixels blends as well.
            if (look.opacity < 1.0 || print->see_through) {
                m["alphaMode"] = "BLEND";
            }
            if (two_sided_) {
                m["doubleSided"] = true;
            }
            if (look.sheen != fabric::Rgb{0.0, 0.0, 0.0}) {
                m["extensions"]["KHR_materials_sheen"] = {
                    {"sheenColorFactor", linear(look.sheen)},
                    {"sheenRoughnessFactor", look.sheen_roughness}};
                json_["extensionsUsed"][0] = "KHR_materials_sheen";
            }
            out[side] = push("materials", std::move(m));
        }
        materials_.emplace_back(fabric, out);
        return out;
    }

    // The height of a fabric's print, in its widths: its texture's, or else its normal map's. 1
    // without either. Its materials come first.
    [[nodiscard]] double height(const fabric::Appearance& look) const {
        for (const std::string& name : {look.texture, look.normal_map}) {
            if (const auto it = textures_.find(name); it != textures_.end()) {
                return it->second.height;
            }
        }
        return 1.0;
    }

    // The primitive as JSON, its arrays in the buffer.
    ordered_json primitive(const Primitive& p, int material) {
        ordered_json out;
        out["attributes"]["POSITION"] = vectors(p.positions, true);
        out["attributes"]["NORMAL"] = vectors(p.normals, false);
        const std::size_t uv = bin_.size();
        for (const std::array<float, 2>& t : p.uv) {
            word(std::bit_cast<std::uint32_t>(t[0]));
            word(std::bit_cast<std::uint32_t>(t[1]));
        }
        out["attributes"]["TEXCOORD_0"] =
            accessor(view(uv, array_buffer), type_float, p.uv.size(), "VEC2");
        const std::size_t indices = bin_.size();
        for (const Triangle& t : p.triangles) {
            for (const std::uint32_t v : t) {
                word(v);
            }
        }
        out["indices"] = accessor(view(indices, element_array_buffer), type_uint,
                                  3 * p.triangles.size(), "SCALAR");
        out["material"] = material;
        return out;
    }

    void node(const std::string& name, ordered_json primitives) {
        ordered_json mesh;
        mesh["name"] = name;
        mesh["primitives"] = std::move(primitives);
        const int index = push("meshes", std::move(mesh));
        json_["scenes"][0]["nodes"].push_back(push("nodes", {{"name", name}, {"mesh", index}}));
    }

    // Header, JSON and buffer, each chunk padded to four bytes. nullopt past the format's 4 GB.
    std::optional<std::vector<std::uint8_t>> finish() {
        json_["buffers"][0]["byteLength"] = bin_.size();
        std::string text = json_.dump();
        text.resize((text.size() + 3) / 4 * 4, ' ');
        const std::uint64_t length = 12 + 8 + text.size() + 8 + std::uint64_t{bin_.size()};
        if (length > std::numeric_limits<std::uint32_t>::max()) {
            return std::nullopt;
        }
        std::vector<std::uint8_t> buffer;
        buffer.swap(bin_);
        bin_.reserve(length);
        word(0x46546C67); // "glTF"
        word(2);
        word(static_cast<std::uint32_t>(length));
        word(static_cast<std::uint32_t>(text.size()));
        word(0x4E4F534A); // "JSON"
        bin_.insert(bin_.end(), text.begin(), text.end());
        word(static_cast<std::uint32_t>(buffer.size()));
        word(0x004E4942); // "BIN"
        bin_.insert(bin_.end(), buffer.begin(), buffer.end());
        return std::move(bin_);
    }

private:
    struct Texture {
        int index = -1; // none
        bool see_through = false;
        double height = 1.0; // in its widths
    };

    int push(const char* list, ordered_json item) {
        json_[list].push_back(std::move(item));
        return static_cast<int>(json_[list].size()) - 1;
    }

    void word(std::uint32_t value) {
        for (int shift = 0; shift < 32; shift += 8) {
            bin_.push_back(static_cast<std::uint8_t>(value >> static_cast<unsigned>(shift)));
        }
    }

    // The bytes from `begin` to the end of the buffer, which is then padded.
    int view(std::size_t begin, std::optional<int> target) {
        ordered_json v{{"buffer", 0}, {"byteOffset", begin}, {"byteLength", bin_.size() - begin}};
        if (target) {
            v["target"] = *target;
        }
        bin_.resize((bin_.size() + 3) / 4 * 4, 0);
        return push("bufferViews", std::move(v));
    }

    int accessor(int buffer_view, int component, std::size_t count, const char* type) {
        return push("accessors", {{"bufferView", buffer_view},
                                  {"componentType", component},
                                  {"count", count},
                                  {"type", type}});
    }

    int vectors(const std::vector<Vec3f>& values, bool with_range) {
        const std::size_t begin = bin_.size();
        constexpr float big = std::numeric_limits<float>::max();
        std::array<float, 3> low{big, big, big};
        std::array<float, 3> high{-big, -big, -big};
        for (const Vec3f& v : values) {
            const std::array<float, 3> c{v.x, v.y, v.z};
            for (std::size_t i = 0; i < 3; ++i) {
                word(std::bit_cast<std::uint32_t>(c[i]));
                low[i] = std::min(low[i], c[i]);
                high[i] = std::max(high[i], c[i]);
            }
        }
        const int index = accessor(view(begin, array_buffer), type_float, values.size(), "VEC3");
        if (with_range) {
            json_["accessors"][static_cast<std::size_t>(index)]["min"] = low;
            json_["accessors"][static_cast<std::size_t>(index)]["max"] = high;
        }
        return index;
    }

    // The texture showing a project's image: nullopt when it cannot be read.
    std::optional<Texture> texture(const std::string& name, const Files& files, Message& error) {
        if (name.empty()) {
            return Texture{};
        }
        if (const auto known = textures_.find(name); known != textures_.end()) {
            return known->second;
        }
        const auto file = files.find(name);
        const std::optional<Image> image =
            file == files.end() ? std::nullopt : io::decode_png(file->second);
        if (!image) {
            error = {"gltf.export.image", {{"file", name}}};
            return std::nullopt;
        }
        Texture out;
        out.height = static_cast<double>(image->height) / static_cast<double>(image->width);
        for (std::size_t i = 3; i < image->rgba.size(); i += 4) {
            out.see_through = out.see_through || image->rgba[i] != 255;
        }
        const std::size_t begin = bin_.size();
        bin_.insert(bin_.end(), file->second.begin(), file->second.end());
        const int source =
            push("images", {{"bufferView", view(begin, std::nullopt)}, {"mimeType", "image/png"}});
        if (!json_.contains("samplers")) {
            // Trilinear, repeating both ways.
            push("samplers",
                 {{"magFilter", 9729}, {"minFilter", 9987}, {"wrapS", 10497}, {"wrapT", 10497}});
        }
        out.index = push("textures", {{"sampler", 0}, {"source", source}});
        textures_.emplace(name, out);
        return out;
    }

    bool two_sided_;
    ordered_json json_{};
    std::vector<std::uint8_t> bin_{};
    std::vector<std::pair<fabric::Fabric, std::array<int, 2>>> materials_{};
    std::map<std::string, Texture> textures_{};
};

} // namespace

std::optional<std::vector<std::uint8_t>>
export_glb(const pattern::Project& project, const sim::Model& model,
           std::span<const Vec3f> positions, const Files& files, bool thick, Message& error) {
    const sim::SimMesh& mesh = model.mesh;
    if (mesh.triangles.empty() || positions.size() != mesh.positions.size()) {
        error = {"gltf.export.empty", {}};
        return std::nullopt;
    }
    if (std::ranges::any_of(positions, [](const Vec3f& p) {
            return !std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z);
        })) {
        error = {"gltf.export.not_finite", {}};
        return std::nullopt;
    }
    const Surface cloth = surface(project, model);

    // Vertices sewn together meet at their mean and share a normal and half the mean thickness, so
    // a seam leaves no crack.
    const std::size_t count = positions.size();
    std::vector<Vec3f> x(count);
    std::vector<Vec3f> normal(count);
    std::vector<float> half(count, 0.0F);
    std::vector<float> members(count, 0.0F);
    for (std::size_t v = 0; v < count; ++v) {
        const std::uint32_t j = cloth.joined[v];
        x[j] = x[j] + positions[v];
        half[j] += 0.5F * cloth.thickness[v];
        members[j] += 1.0F;
    }
    for (std::size_t v = 0; v < count; ++v) {
        const std::uint32_t j = cloth.joined[v]; // the first of its group, so already divided
        if (j == v) {
            x[v] = (1.0F / members[v]) * x[v];
            half[v] /= members[v];
        } else {
            x[v] = x[j];
            half[v] = half[j];
        }
    }
    for (const Triangle& t : mesh.triangles) {
        const Vec3f n = cross(x[t[1]] - x[t[0]], x[t[2]] - x[t[0]]);
        for (const std::uint32_t v : t) {
            normal[cloth.joined[v]] = normal[cloth.joined[v]] + n;
        }
    }
    for (std::size_t v = 0; v < count; ++v) {
        const std::uint32_t j = cloth.joined[v];
        normal[v] = j == v ? unit(normal[v]) : normal[j];
        half[v] = thick ? half[v] : 0.0F;
    }

    Writer writer(!thick);
    std::size_t next_edge = 0; // the free edges come piece by piece
    for (std::size_t i = 0; i < mesh.pieces.size(); ++i) {
        const pattern::Piece* piece = pattern::find_piece(project, mesh.pieces[i]);
        if (piece == nullptr) {
            error = {"gltf.export.empty", {}};
            return std::nullopt;
        }
        const fabric::Fabric& fabric = fabric::fabric_of(project, piece->id);
        const std::optional<std::array<int, 2>> material = writer.materials(fabric, files, error);
        if (!material) {
            return std::nullopt;
        }
        const double tall = writer.height(fabric.appearance);
        const std::uint32_t begin = mesh.piece_vertex_offset[i];
        const std::uint32_t end = mesh.piece_vertex_offset[i + 1];
        // glTF counts down from the image's top.
        const auto uv = [&](std::uint32_t v) {
            return std::array<float, 2>{cloth.print[v][0],
                                        static_cast<float>(1.0 - double{cloth.print[v][1]} / tall)};
        };
        ordered_json primitives = ordered_json::array();
        for (const float side : {1.0F, -1.0F}) {
            if (side < 0.0F && !thick) {
                break;
            }
            Primitive p;
            for (std::uint32_t v = begin; v < end; ++v) {
                p.positions.push_back(x[v] + (side * half[v]) * normal[v]);
                p.normals.push_back(side * normal[v]);
                p.uv.push_back(uv(v));
            }
            for (std::uint32_t t = mesh.piece_triangle_offset[i];
                 t < mesh.piece_triangle_offset[i + 1]; ++t) {
                const Triangle& c = mesh.triangles[t];
                p.triangles.push_back(side > 0.0F
                                          ? Triangle{c[0] - begin, c[1] - begin, c[2] - begin}
                                          : Triangle{c[0] - begin, c[2] - begin, c[1] - begin});
            }
            primitives.push_back(writer.primitive(p, (*material)[side > 0.0F ? 0 : 1]));
        }
        Primitive rim;
        for (; next_edge < cloth.free_edges.size() && cloth.free_edges[next_edge].piece == i;
             ++next_edge) {
            const FreeEdge& e = cloth.free_edges[next_edge];
            if (!thick) {
                continue;
            }
            const auto first = static_cast<std::uint32_t>(rim.positions.size());
            const Vec3f out = unit(cross(x[e.b] - x[e.a], normal[e.a] + normal[e.b]));
            for (const std::uint32_t v : {e.a, e.b}) {
                for (const float side : {1.0F, -1.0F}) {
                    rim.positions.push_back(x[v] + (side * half[v]) * normal[v]);
                    rim.normals.push_back(out);
                    rim.uv.push_back(uv(v));
                }
            }
            rim.triangles.push_back({first + 2, first, first + 1});
            rim.triangles.push_back({first + 2, first + 1, first + 3});
        }
        if (!rim.triangles.empty()) {
            primitives.push_back(writer.primitive(rim, (*material)[0]));
        }
        writer.node(piece->name, std::move(primitives));
    }
    std::optional<std::vector<std::uint8_t>> out = writer.finish();
    if (!out) {
        error = {"gltf.export.too_large", {}};
    }
    return out;
}

} // namespace fuail::cloth
