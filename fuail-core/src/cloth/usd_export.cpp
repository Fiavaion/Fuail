// The garment as .usda (FR-EXP-03): see fuail/core/usd.hpp and docs/formats/usd-export.md.
#include "shell.hpp"

#include <fuail/core/fabric.hpp>
#include <fuail/core/image.hpp>
#include <fuail/core/paths.hpp>
#include <fuail/core/print.hpp>
#include <fuail/core/product.hpp>
#include <fuail/core/usd.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <ios>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <system_error>
#include <utility>

namespace fuail::cloth {

namespace {

using sim::Vec3f;
using Triangle = std::array<std::uint32_t, 3>;

// With so many decimals and no more, trailing zeros left out.
void number(std::string& out, double v, int decimals) {
    std::array<char, 64> buffer{};
    const auto end = std::to_chars(buffer.data(), buffer.data() + buffer.size(), v,
                                   std::chars_format::fixed, decimals)
                         .ptr;
    std::string_view text(buffer.data(), static_cast<std::size_t>(end - buffer.data()));
    if (text.find('.') != std::string_view::npos) {
        text = text.substr(0, text.find_last_not_of('0') + 1);
        text = text.ends_with('.') ? text.substr(0, text.size() - 1) : text;
    }
    out += text == "-0" ? "0" : text;
}

std::string number(double v, int decimals) {
    std::string out;
    number(out, v, decimals);
    return out;
}

void tuple(std::string& out, std::initializer_list<double> values, int decimals) {
    char before = '(';
    for (const double v : values) {
        out += before;
        number(out, v, decimals);
        before = ',';
    }
    out += ')';
}

std::string in_quotes(std::string_view text) {
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else {
            out += static_cast<unsigned char>(c) < 0x20 ? ' ' : c;
        }
    }
    return out + '"';
}

// `text` with every byte that is not an ASCII letter, a digit or in `also` made '_', and a number
// after it when it was used before, ignoring case: file systems may.
std::string plain_name(std::string_view text, std::string_view also, std::string_view fallback,
                       std::set<std::string>& used) {
    std::string base;
    bool telling = false;
    for (const char c : text) {
        const bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        const bool digit = c >= '0' && c <= '9';
        base += letter || digit || also.find(c) != std::string_view::npos ? c : '_';
        telling = telling || letter || digit;
    }
    if (!telling) {
        base = fallback;
    }
    const std::size_t dot = base.rfind('.');
    const std::string ending = dot == std::string::npos ? "" : base.substr(dot);
    const std::string stem = base.substr(0, dot);
    const auto lower = [](std::string s) {
        std::ranges::transform(s, s.begin(), [](char c) {
            return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
        });
        return s;
    };
    for (int n = 2; !used.insert(lower(base)).second; ++n) {
        base = stem;
        base.append(1, '_').append(std::to_string(n)).append(ending);
    }
    return base;
}

// The name of a prim: it may not begin with a digit either.
std::string prim_name(std::string_view text, std::string_view fallback,
                      std::set<std::string>& used) {
    const bool digit = !text.empty() && text[0] >= '0' && text[0] <= '9';
    return plain_name(digit ? "_" + std::string(text) : std::string(text), "_", fallback, used);
}

double linear(double srgb) {
    return srgb <= 0.04045 ? srgb / 12.92 : std::pow((srgb + 0.055) / 1.055, 2.4);
}

std::string colour(const fabric::Rgb& c) {
    std::string out;
    tuple(out, {linear(c[0]), linear(c[1]), linear(c[2])}, 6);
    return out;
}

bool finite(const std::vector<Vec3f>& points) {
    return std::ranges::all_of(points, [](const Vec3f& p) {
        return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
    });
}

template <typename T, typename Write>
void list(std::string& out, const T& values, Write write) {
    out += '[';
    bool first = true;
    for (const auto& v : values) {
        if (!first) {
            out += ", ";
        }
        first = false;
        write(v);
    }
    out += ']';
}

std::string indices(const std::vector<std::uint32_t>& values) {
    std::string out;
    list(out, values, [&out](std::uint32_t v) { out += std::to_string(v); });
    return out;
}

const fabric::Fabric& cloth_of(const pattern::Project& project, const Uuid& piece) {
    return fabric::fabric_of(project, piece);
}

class Exporter {
public:
    Exporter(const pattern::Project& project, const sim::Model& model, const UsdMotion& motion,
             const UsdOptions& options, const Files& files, const TextSink& sink,
             const ExportProgress& progress)
        : project_(project), model_(model), motion_(motion), options_(options), files_(files),
          sink_(sink), progress_(progress), surface_(surface(project, model)),
          per_metre_(1000.0 / io::mm_per_unit(options.frame.units)),
          decimals_(options.frame.units == io::ObjUnits::m
                        ? 5
                        : (options.frame.units == io::ObjUnits::cm ? 3 : 2)) {
        for (const UsdImage& image : usd_images(project, model)) {
            images_.emplace(image.file, options.image_path + image.name);
        }
    }

    bool run(Message& error) {
        // Points, then normals, of every piece and of the body.
        passes_ = static_cast<double>(2 * (model_.mesh.pieces.size() + (motion_.body ? 1 : 0)) *
                                      motion_.frames);
        if (header() && garment() && (!motion_.body || body()) && seams() && materials() &&
            put("}\n")) {
            return true;
        }
        error = error_.key.empty() ? Message{"usd.error.stopped", {}} : error_;
        return false;
    }

private:
    bool fail(Message why) {
        error_ = std::move(why);
        return false;
    }
    bool put(std::string_view text) { return sink_(text); }

    bool header() {
        std::string out =
            "#usda 1.0\n(\n    defaultPrim = \"Garment\"\n    doc = " +
            in_quotes(product::display_name) +
            "\n    metersPerUnit = " + number(io::mm_per_unit(options_.frame.units) / 1000.0, 3) +
            "\n    upAxis = \"" + (options_.frame.up == io::UpAxis::z ? "Z" : "Y") + "\"\n";
        if (moving()) {
            const std::string rate = number(motion_.frames_per_second, 3);
            out += "    startTimeCode = 1\n    endTimeCode = " + std::to_string(motion_.frames) +
                   "\n    timeCodesPerSecond = " + rate + "\n    framesPerSecond = " + rate + '\n';
        }
        return put(out + ")\n\ndef Xform \"Garment\" (\n    kind = \"component\"\n)\n{\n");
    }

    [[nodiscard]] bool moving() const { return motion_.frames > 1; }

    [[nodiscard]] Vec3f turned(Vec3f p) const {
        return options_.frame.up == io::UpAxis::z ? Vec3f{p.x, -p.z, p.y} : p;
    }
    void vector(std::string& out, Vec3f p, double scale, int decimals) const {
        const Vec3f t = turned(p);
        tuple(out,
              {scale * static_cast<double>(t.x), scale * static_cast<double>(t.y),
               scale * static_cast<double>(t.z)},
              decimals);
    }

    // An attribute whose value `write` adds for each frame.
    template <typename Write>
    bool attribute(const std::string& name, Write write) {
        if (!moving()) {
            std::string out = "            " + name + " = ";
            return write(0, out) && put(out += '\n') && advance();
        }
        if (!put("            " + name + ".timeSamples = {\n")) {
            return false;
        }
        for (std::size_t f = 0; f < motion_.frames; ++f) {
            std::string out = "                " + std::to_string(f + 1) + ": ";
            if (!write(f, out)) {
                return false;
            }
            out += ",\n";
            if (!put(out) || !advance()) {
                return false;
            }
        }
        return put("            }\n");
    }
    bool advance() {
        done_ += 1.0;
        return !progress_ || progress_(std::min(1.0, done_ / passes_));
    }

    // Points, extent and normals of one mesh; `at` adds a frame's points and normals to its two
    // lists, in metres.
    template <typename At>
    bool shape(At at) {
        std::vector<std::array<Vec3f, 2>> boxes;
        std::vector<Vec3f> points;
        std::vector<Vec3f> normals;
        const bool written = attribute("point3f[] points", [&](std::size_t f, std::string& out) {
            if (!at(f, points, normals)) {
                return false;
            }
            constexpr float big = std::numeric_limits<float>::max();
            std::array<Vec3f, 2> box{Vec3f{big, big, big}, Vec3f{-big, -big, -big}};
            for (const Vec3f& p : points) {
                box[0] = {std::min(box[0].x, p.x), std::min(box[0].y, p.y),
                          std::min(box[0].z, p.z)};
                box[1] = {std::max(box[1].x, p.x), std::max(box[1].y, p.y),
                          std::max(box[1].z, p.z)};
            }
            if (options_.frame.up == io::UpAxis::z) { // turned, its front comes first
                std::swap(box[0].z, box[1].z);
            }
            boxes.push_back(box);
            list(out, points, [&](const Vec3f& p) { vector(out, p, per_metre_, decimals_); });
            return true;
        });
        if (!written) {
            return false;
        }
        std::string extent = "            float3[] extent";
        const auto box = [&](std::size_t f) {
            list(extent, boxes[f],
                 [&](const Vec3f& p) { vector(extent, p, per_metre_, decimals_); });
        };
        if (moving()) {
            extent += ".timeSamples = {\n";
            for (std::size_t f = 0; f < boxes.size(); ++f) {
                extent += "                " + std::to_string(f + 1) + ": ";
                box(f);
                extent += ",\n";
            }
            extent += "            }\n";
        } else {
            extent += " = ";
            box(0);
            extent += '\n';
        }
        return put(extent) &&
               put("            normal3f[] normals (\n                interpolation = \"vertex\"\n"
                   "            )\n") &&
               attribute("normal3f[] normals", [&](std::size_t f, std::string& out) {
                   if (!at(f, points, normals)) {
                       return false;
                   }
                   list(out, normals, [&](const Vec3f& n) { vector(out, n, 1.0, 3); });
                   return true;
               });
    }

    bool look_at(std::size_t frame) {
        if (shown_ == frame) {
            return true;
        }
        std::vector<Vec3f> x;
        if (!motion_.garment(frame, x) || x.size() != model_.mesh.positions.size()) {
            return fail({"usd.error.frame", {{"frame", std::to_string(frame + 1)}}});
        }
        if (!finite(x)) {
            return fail({"usd.error.not_finite", {}});
        }
        shell_ = detail::shell(surface_, model_.mesh, x, options_.thick);
        shown_ = frame;
        return true;
    }

    bool garment() {
        const sim::SimMesh& mesh = model_.mesh;
        std::set<std::string> used;
        std::set<std::string> used_materials;
        std::size_t next_edge = 0; // the free edges come piece by piece
        if (!put("    def Xform \"Pieces\"\n    {\n")) {
            return false;
        }
        for (std::size_t i = 0; i < mesh.pieces.size(); ++i) {
            const pattern::Piece* const piece = pattern::find_piece(project_, mesh.pieces[i]);
            if (piece == nullptr) {
                return fail({"usd.error.empty", {}});
            }
            const fabric::Fabric& fabric = cloth_of(project_, piece->id);
            std::size_t cloth = 0;
            while (cloth < fabrics_.size() && !(*fabrics_[cloth].fabric == fabric)) {
                ++cloth;
            }
            if (cloth == fabrics_.size()) {
                fabrics_.push_back(
                    {&fabric, prim_name(fabric.name, "Fabric", used_materials),
                     prim_name(fabric.name + "_back", "Fabric_back", used_materials)});
            }
            names_.push_back(prim_name(piece->name, "Piece", used));

            const std::uint32_t begin = mesh.piece_vertex_offset[i];
            const std::uint32_t end = mesh.piece_vertex_offset[i + 1];
            const std::uint32_t count = end - begin;
            // The right side; thick, then the wrong side and the rim that closes the free edges.
            std::vector<Triangle> faces;
            for (std::uint32_t t = mesh.piece_triangle_offset[i];
                 t < mesh.piece_triangle_offset[i + 1]; ++t) {
                const Triangle& c = mesh.triangles[t];
                faces.push_back({c[0] - begin, c[1] - begin, c[2] - begin});
            }
            const std::size_t right = faces.size();
            std::size_t wrong = right;
            if (options_.thick) {
                for (std::size_t t = 0; t < right; ++t) {
                    const Triangle c = faces[t];
                    faces.push_back({c[0] + count, c[2] + count, c[1] + count});
                }
                wrong = faces.size();
            }
            for (; next_edge < surface_.free_edges.size() &&
                   surface_.free_edges[next_edge].piece == i;
                 ++next_edge) {
                const std::uint32_t a = surface_.free_edges[next_edge].a - begin;
                const std::uint32_t b = surface_.free_edges[next_edge].b - begin;
                if (options_.thick) {
                    faces.push_back({b, a, a + count});
                    faces.push_back({b, a + count, b + count});
                }
            }
            if (!put(piece_text(i, *piece, fabrics_[cloth], faces, right, wrong)) ||
                !shape([&](std::size_t f, std::vector<Vec3f>& points, std::vector<Vec3f>& normals) {
                    if (!look_at(f)) {
                        return false;
                    }
                    points.clear();
                    normals.clear();
                    for (const float side : {1.0F, -1.0F}) {
                        for (std::uint32_t v = begin; v < end && (side > 0.0F || options_.thick);
                             ++v) {
                            points.push_back(shell_.point(v, side));
                            normals.push_back(detail::times(side, shell_.normals[v]));
                        }
                    }
                    return true;
                }) ||
                !put(subsets(fabrics_[cloth], faces.size(), right, wrong) + "        }\n")) {
                return false;
            }
        }
        return put("    }\n");
    }

    struct Used {
        const fabric::Fabric* fabric;
        std::string front;
        std::string back;
    };

    static std::string material_path(const std::string& name) {
        return "</Garment/Materials/" + name + '>';
    }

    static std::string topology(const std::vector<Triangle>& faces) {
        std::string out = "            int[] faceVertexCounts = ";
        list(out, faces, [&out](const Triangle&) { out += '3'; });
        out += "\n            int[] faceVertexIndices = ";
        list(out, faces, [&out](const Triangle& t) {
            out += std::to_string(t[0]) + ", " + std::to_string(t[1]) + ", " + std::to_string(t[2]);
        });
        return out + "\n            uniform token subdivisionScheme = \"none\"\n";
    }

    // Everything of a piece that does not move.
    std::string piece_text(std::size_t i, const pattern::Piece& piece, const Used& cloth,
                           const std::vector<Triangle>& faces, std::size_t right,
                           std::size_t wrong) const {
        const sim::SimMesh& mesh = model_.mesh;
        const double tall = height(cloth.fabric->appearance);
        std::string out = "        def Mesh \"" + names_[i] +
                          "\" (\n            prepend apiSchemas = [\"MaterialBindingAPI\"]\n"
                          "        )\n        {\n";
        out += "            custom string fuail:name = " + in_quotes(piece.name) +
               "\n            custom string fuail:piece = " + in_quotes(piece.id.to_string()) +
               "\n            custom string fuail:fabric = " + in_quotes(cloth.fabric->name) + '\n';
        if (!options_.thick) {
            out += "            uniform bool doubleSided = 1\n";
        }
        out += topology(faces);
        const auto per_vertex = [&](const std::string& name, auto write) {
            out += "            texCoord2f[] primvars:" + name + " = [";
            const std::uint32_t begin = mesh.piece_vertex_offset[i];
            const std::uint32_t end = mesh.piece_vertex_offset[i + 1];
            for (int side = 0; side < (options_.thick ? 2 : 1); ++side) {
                for (std::uint32_t v = begin; v < end; ++v) {
                    out += side == 0 && v == begin ? "" : ", ";
                    write(v);
                }
            }
            out += "] (\n                interpolation = \"vertex\"\n            )\n";
        };
        per_vertex("st", [&](std::uint32_t v) {
            tuple(out, {surface_.print[v][0], double{surface_.print[v][1]} / tall}, 6);
        });
        per_vertex("pattern", [&](std::uint32_t v) {
            tuple(out, {mesh.pattern_mm[v].x, mesh.pattern_mm[v].y}, 3);
        });
        out += "            rel material:binding = " + material_path(cloth.front) + '\n';
        if (wrong > right) {
            out += "            uniform token subsetFamily:materialBind:familyType = "
                   "\"nonOverlapping\"\n";
        }
        return out;
    }

    // The faces of each side, in its own material.
    static std::string subsets(const Used& cloth, std::size_t faces, std::size_t right,
                               std::size_t wrong) {
        if (wrong == right) {
            return "";
        }
        std::vector<std::uint32_t> outer;
        std::vector<std::uint32_t> inner;
        for (std::uint32_t t = 0; t < faces; ++t) {
            (t >= right && t < wrong ? inner : outer).push_back(t);
        }
        std::string out;
        for (const auto& [name, of, material] : {std::tuple("RightSide", &outer, &cloth.front),
                                                 std::tuple("WrongSide", &inner, &cloth.back)}) {
            out += std::string("\n            def GeomSubset \"") + name +
                   "\" (\n                prepend apiSchemas = [\"MaterialBindingAPI\"]\n"
                   "            )\n            {\n"
                   "                uniform token elementType = \"face\"\n"
                   "                uniform token familyName = \"materialBind\"\n"
                   "                int[] indices = " +
                   indices(*of) +
                   "\n                rel material:binding = " + material_path(*material) +
                   "\n            }\n";
        }
        return out;
    }

    bool body() {
        sim::BodyMesh now;
        if (!motion_.body(0, now)) {
            return fail({"usd.error.frame", {{"frame", "1"}}});
        }
        const std::vector<Triangle> faces(now.triangles.begin(), now.triangles.end());
        return put("    def Mesh \"Body\" (\n        prepend apiSchemas = "
                   "[\"MaterialBindingAPI\"]\n    )\n    {\n") &&
               put(topology(faces)) &&
               put("            rel material:binding = " + material_path("Body") + '\n') &&
               shape([&](std::size_t f, std::vector<Vec3f>& points, std::vector<Vec3f>& normals) {
                   if (!motion_.body(f, now) || !finite(now.positions)) {
                       return fail({"usd.error.frame", {{"frame", std::to_string(f + 1)}}});
                   }
                   points = now.positions;
                   normals.assign(points.size(), {});
                   for (const Triangle& t : faces) {
                       const Vec3f n = detail::cross(detail::minus(points[t[1]], points[t[0]]),
                                                     detail::minus(points[t[2]], points[t[0]]));
                       for (const std::uint32_t v : t) {
                           normals[v] = detail::plus(normals[v], n);
                       }
                   }
                   for (Vec3f& n : normals) {
                       n = detail::unit(n);
                   }
                   return true;
               }) &&
               put("    }\n");
    }

    // Which vertices each seam holds together: points of the right side of the meshes it names.
    bool seams() {
        const sim::SimMesh& mesh = model_.mesh;
        const std::vector<sim::SewingPair>& sewing = model_.constraints.sewing;
        std::map<std::uint32_t, std::vector<const sim::SewingPair*>> by_seam;
        for (const sim::SewingPair& pair : sewing) {
            by_seam[pair.seam].push_back(&pair);
        }
        std::string out = "    def Scope \"Seams\"\n    {\n";
        int n = 0;
        for (const auto& [seam, pairs] : by_seam) {
            std::vector<std::uint32_t> pieces; // in the order they come
            std::array<std::vector<std::uint32_t>, 4> lists;
            const auto add = [&](std::uint32_t v, std::size_t side) {
                const auto after = std::ranges::upper_bound(mesh.piece_vertex_offset, v);
                const auto piece =
                    static_cast<std::uint32_t>(after - mesh.piece_vertex_offset.begin() - 1);
                const auto known = std::ranges::find(pieces, piece);
                lists[2 * side].push_back(static_cast<std::uint32_t>(known - pieces.begin()));
                if (known == pieces.end()) {
                    pieces.push_back(piece);
                }
                lists[2 * side + 1].push_back(v - mesh.piece_vertex_offset[piece]);
            };
            for (const sim::SewingPair* const pair : pairs) {
                add(pair->a, 0);
                add(pair->b, 1);
            }
            out += "        def Scope \"Seam_" + std::to_string(++n) +
                   "\"\n        {\n            custom rel fuail:meshes = ";
            list(out, pieces,
                 [&](std::uint32_t p) { out += "</Garment/Pieces/" + names_[p] + '>'; });
            out += '\n';
            constexpr std::array<const char*, 4> names{"meshA", "pointA", "meshB", "pointB"};
            for (std::size_t k = 0; k < names.size(); ++k) {
                out += std::string("            custom int[] fuail:") + names[k] + " = " +
                       indices(lists[k]) + '\n';
            }
            out += "        }\n";
        }
        return put(out + "    }\n");
    }

    [[nodiscard]] std::optional<Image> image(const std::string& name) const {
        const auto file = files_.find(name);
        return name.empty() || file == files_.end() ? std::nullopt : io::decode_png(file->second);
    }
    // Of a fabric's print, in its widths: its texture's, or else its normal map's.
    [[nodiscard]] double height(const fabric::Appearance& look) const {
        for (const std::string& name : {look.texture, look.normal_map}) {
            if (const std::optional<Image> picture = image(name)) {
                return static_cast<double>(picture->height) / static_cast<double>(picture->width);
            }
        }
        return 1.0;
    }

    bool materials() {
        std::string out = "    def Scope \"Materials\"\n    {\n";
        for (const Used& used : fabrics_) {
            const fabric::Appearance& look = used.fabric->appearance;
            bool see_through = false;
            for (const std::string& name : {look.texture, look.normal_map}) {
                if (name.empty()) {
                    continue;
                }
                const std::optional<Image> picture = image(name);
                if (!picture) {
                    return fail({"usd.error.image", {{"file", name}}});
                }
                for (std::size_t i = 3; name == look.texture && i < picture->rgba.size(); i += 4) {
                    see_through = see_through || picture->rgba[i] != 255;
                }
            }
            out += material(used.front, look, look.front, see_through);
            if (options_.thick) {
                out += material(used.back, look, look.back, see_through);
            }
        }
        if (motion_.body) {
            fabric::Appearance skin;
            skin.roughness = 0.7;
            out += material("Body", skin, {0.8, 0.78, 0.75}, false);
        }
        return put(out + "    }\n");
    }

    [[nodiscard]] std::string material(const std::string& name, const fabric::Appearance& look,
                                       const fabric::Rgb& tint, bool see_through) const {
        const std::string path = "</Garment/Materials/" + name;
        const std::string in = "                ";
        std::string out = "        def Material \"" + name + "\"\n        {\n";
        if (look.sheen != fabric::Rgb{0.0, 0.0, 0.0}) {
            out += "            custom color3f fuail:sheenColor = " + colour(look.sheen) +
                   "\n            custom float fuail:sheenRoughness = " +
                   number(look.sheen_roughness, 4) + '\n';
        }
        out += "            token outputs:surface.connect = " + path +
               "/Surface.outputs:surface>\n\n            def Shader \"Surface\"\n            {\n" +
               in + "uniform token info:id = \"UsdPreviewSurface\"\n" + in +
               "color3f inputs:diffuseColor" +
               (look.texture.empty() ? " = " + colour(tint)
                                     : ".connect = " + path + "/Print.outputs:rgb>") +
               '\n' + in + "float inputs:metallic = 0\n" + in +
               "float inputs:roughness = " + number(look.roughness, 4) + '\n' + in +
               "float inputs:opacity" +
               (see_through ? ".connect = " + path + "/Print.outputs:a>"
                            : " = " + number(look.opacity, 4)) +
               '\n';
        if (!look.normal_map.empty()) {
            out += in + "normal3f inputs:normal.connect = " + path + "/Weave.outputs:rgb>\n";
        }
        out += in + "token outputs:surface\n            }\n";
        const auto texture = [&](const std::string& shader, const std::string& file,
                                 const std::string& settings) {
            out += "\n            def Shader \"" + shader + "\"\n            {\n" + in +
                   "uniform token info:id = \"UsdUVTexture\"\n" + in + "asset inputs:file = @" +
                   images_.at(file) + "@\n" + in + "float2 inputs:st.connect = " + path +
                   "/Place.outputs:result>\n" + in + "token inputs:wrapS = \"repeat\"\n" + in +
                   "token inputs:wrapT = \"repeat\"\n" + settings + in + "float3 outputs:rgb\n" +
                   in + "float outputs:a\n            }\n";
        };
        if (!look.texture.empty()) {
            std::string scale;
            tuple(scale, {linear(tint[0]), linear(tint[1]), linear(tint[2]), look.opacity}, 6);
            texture("Print", look.texture,
                    in + "token inputs:sourceColorSpace = \"sRGB\"\n" + in +
                        "float4 inputs:scale = " + scale + '\n');
        }
        if (!look.normal_map.empty()) {
            texture("Weave", look.normal_map,
                    in + "token inputs:sourceColorSpace = \"raw\"\n" + in +
                        "float4 inputs:scale = (2, 2, 2, 1)\n" + in +
                        "float4 inputs:bias = (-1, -1, -1, 0)\n");
        }
        if (!look.texture.empty() || !look.normal_map.empty()) {
            out += "\n            def Shader \"Place\"\n            {\n" + in +
                   "uniform token info:id = \"UsdPrimvarReader_float2\"\n" + in +
                   "string inputs:varname = \"st\"\n" + in +
                   "float2 outputs:result\n"
                   "            }\n";
        }
        return out + "        }\n";
    }

    const pattern::Project& project_;
    const sim::Model& model_;
    const UsdMotion& motion_;
    const UsdOptions& options_;
    const Files& files_;
    const TextSink& sink_;
    const ExportProgress& progress_;
    Surface surface_;
    double per_metre_;
    int decimals_; // of a point: to 0.01 mm
    std::map<std::string, std::string> images_{};
    std::vector<Used> fabrics_{};
    std::vector<std::string> names_{}; // of the pieces' meshes
    detail::Shell shell_{};
    std::optional<std::size_t> shown_{}; // the frame shell_ is of
    double done_ = 0.0;
    double passes_ = 1.0;
    Message error_{};
};

} // namespace

std::vector<UsdImage> usd_images(const pattern::Project& project, const sim::Model& model) {
    std::vector<UsdImage> out;
    std::set<std::string> used;
    for (const Uuid& piece : model.mesh.pieces) {
        const fabric::Appearance& look = cloth_of(project, piece).appearance;
        for (const std::string& file : {look.texture, look.normal_map}) {
            if (!file.empty() && std::ranges::find(out, file, &UsdImage::file) == out.end()) {
                out.push_back(
                    {file, plain_name(file.substr(file.rfind('/') + 1), "_-.", "image.png", used)});
            }
        }
    }
    return out;
}

bool export_usda(const pattern::Project& project, const sim::Model& model, const UsdMotion& motion,
                 const UsdOptions& options, const Files& files, const TextSink& sink,
                 const ExportProgress& progress, Message& error) {
    if (model.mesh.triangles.empty() || motion.frames == 0 || !motion.garment) {
        error = {"usd.error.empty", {}};
        return false;
    }
    return Exporter(project, model, motion, options, files, sink, progress).run(error);
}

UsdMotion walk_motion(const std::shared_ptr<const motion::Stage>& stage,
                      const std::shared_ptr<const motion::FrameCache>& cache, bool with_body) {
    const auto put_down = [stage](std::size_t frame, std::vector<Vec3f>& points) {
        const motion::Vec3 floor = stage->origin(frame);
        for (Vec3f& p : points) {
            p = {p.x + floor.x, p.y, p.z + floor.z};
        }
        return true;
    };
    UsdMotion out;
    out.frames = cache->recorded();
    out.frames_per_second = 1.0 / stage->frame_time();
    out.garment = [cache, put_down](std::size_t frame, std::vector<Vec3f>& points) {
        return cache->read(frame, points) && put_down(frame, points);
    };
    if (with_body) {
        out.body = [stage, put_down](std::size_t frame, sim::BodyMesh& body) {
            body = stage->body(frame);
            return put_down(frame, body.positions);
        };
    }
    return out;
}

bool save_usda(const std::string& path, const pattern::Project& project, const sim::Model& model,
               const UsdMotion& motion, UsdOptions options, const Files& files,
               const ExportProgress& progress, Message& error) {
    const std::filesystem::path target = to_path(path);
    std::filesystem::path folder = target.stem();
    folder += "_images";
    // Between @ signs in the file, so none may be in the name.
    options.image_path = path_text(folder) + '/';
    if (options.image_path.find('@') != std::string::npos) {
        std::ranges::replace(options.image_path, '@', '_');
        folder = to_path(options.image_path.substr(0, options.image_path.size() - 1));
    }
    const auto unwritten = [&error](const std::filesystem::path& what) {
        error = {"usd.error.write", {{"path", path_text(what)}}};
        return false;
    };
    // A file already there is replaced only by a whole one.
    std::filesystem::path partial = target;
    partial += ".partial";
    std::error_code failed;
    {
        std::ofstream out(partial, std::ios::binary | std::ios::trunc);
        if (!out) {
            return unwritten(target);
        }
        const bool whole = export_usda(
            project, model, motion, options, files,
            [&out](std::string_view text) {
                return static_cast<bool>(
                    out.write(text.data(), static_cast<std::streamsize>(text.size())));
            },
            progress, error);
        const bool kept = static_cast<bool>(out.flush());
        if (!whole || !kept) {
            out.close();
            std::filesystem::remove(partial, failed);
            return kept ? false : unwritten(target);
        }
    }
    for (const UsdImage& image : usd_images(project, model)) { // all there, or export_usda failed
        const std::filesystem::path at = target.parent_path() / folder / to_path(image.name);
        std::filesystem::create_directories(at.parent_path(), failed);
        const std::vector<std::uint8_t>& bytes = files.at(image.file);
        std::ofstream out(at, std::ios::binary | std::ios::trunc);
        if (!out.write(reinterpret_cast<const char*>(bytes.data()),
                       static_cast<std::streamsize>(bytes.size())) ||
            !out.flush()) {
            out.close();
            std::filesystem::remove(partial, failed);
            return unwritten(at);
        }
    }
    std::filesystem::rename(partial, target, failed);
    if (failed) {
        std::filesystem::remove(partial, failed);
        return unwritten(target);
    }
    return true;
}

} // namespace fuail::cloth
