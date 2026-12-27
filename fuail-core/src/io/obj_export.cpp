// OBJ export (FR-EXP-01). Positions come in as mm and are written in the chosen unit; UVs are the
// pattern layout, scaled by one factor into 0 to 1, with the scale written in a header comment so
// a texture can be placed at real size. Welding merges seam and dart vertex pairs by union-find;
// UVs stay per piece, so a welded vertex keeps its own UV on each piece. Format notes:
// docs/formats/obj-export.md.
#include <fuail/core/fabric.hpp>
#include <fuail/core/obj.hpp>
#include <fuail/core/product.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace fuail::io {

namespace {

using mesh::Vec3;

Vec3 operator+(Vec3 a, Vec3 b) {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}
Vec3 operator-(Vec3 a, Vec3 b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}
Vec3 operator*(Vec3 a, double s) {
    return {a.x * s, a.y * s, a.z * s};
}
Vec3 cross(Vec3 a, Vec3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

// Shortest text that reads back as the same double.
std::string num(double v) {
    if (v == 0.0) {
        return "0"; // also turns -0 into 0
    }
    std::array<char, 32> buffer{};
    const auto result = std::to_chars(buffer.data(), buffer.data() + buffer.size(), v);
    return {buffer.data(), result.ptr};
}

std::string_view unit_name(ObjUnits units) {
    switch (units) {
    case ObjUnits::cm:
        return "cm";
    case ObjUnits::m:
        return "m";
    case ObjUnits::mm:
        break;
    }
    return "mm";
}

// A piece name as an OBJ object or group name: ASCII letters, digits, '_', '-' and '.' and any
// non-ASCII UTF-8 byte are kept, everything else (spaces, '#', controls) becomes '_'. An empty
// name becomes "piece"; a name already used gets "_2", "_3" and so on.
std::string obj_name(std::string_view name, std::set<std::string>& used) {
    std::string base;
    for (const char ch : name) {
        const auto c = static_cast<unsigned char>(ch);
        const bool keep = c >= 0x80 || (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') ||
                          (c >= 'a' && c <= 'z') || c == '_' || c == '-' || c == '.';
        base += keep ? ch : '_';
    }
    if (base.empty()) {
        base = "piece";
    }
    std::string unique = base;
    for (int n = 2; used.contains(unique); ++n) {
        unique = base + '_' + std::to_string(n);
    }
    used.insert(unique);
    return unique;
}

// Union-find whose root is always the smallest index of its set.
class Forest {
public:
    explicit Forest(std::size_t size) : parent_(size) {
        for (std::size_t i = 0; i < size; ++i) {
            parent_[i] = i;
        }
    }
    std::size_t find(std::size_t i) {
        while (parent_[i] != i) {
            parent_[i] = parent_[parent_[i]];
            i = parent_[i];
        }
        return i;
    }
    void unite(std::size_t a, std::size_t b) {
        const std::size_t ra = find(a);
        const std::size_t rb = find(b);
        parent_[std::max(ra, rb)] = std::min(ra, rb);
    }

private:
    std::vector<std::size_t> parent_;
};

double thickness_mm(const pattern::Project& project, const Uuid& piece) {
    if (const auto it = project.assignments.find(piece); it != project.assignments.end()) {
        for (const pattern::ProjectFabric& f : project.fabrics) {
            if (f.id == it->second) {
                return f.fabric.parameters.thickness_mm;
            }
        }
    }
    return fabric::default_fabric().parameters.thickness_mm;
}

Message mesh_mismatch() {
    return {"obj.error.mesh_mismatch", {}};
}

// Checks that the mesh and positions belong to the project. Returns the first problem.
std::optional<Message> check(const pattern::Project& project, const mesh::ProjectMesh& mesh,
                             std::span<const std::vector<Vec3>> positions) {
    if (std::optional<Message> problem = pattern::validate(project)) {
        return problem;
    }
    if (project.pieces.empty()) {
        return Message{"obj.error.empty", {}};
    }
    if (mesh.pieces.size() != project.pieces.size()) {
        return mesh_mismatch();
    }
    if (positions.size() != mesh.pieces.size()) {
        return Message{"obj.error.position_sets",
                       {{"expected", std::to_string(mesh.pieces.size())},
                        {"actual", std::to_string(positions.size())}}};
    }
    for (std::size_t i = 0; i < mesh.pieces.size(); ++i) {
        const mesh::PieceMesh& m = mesh.pieces[i];
        const pattern::Piece& piece = project.pieces[i];
        if (m.piece != piece.id) {
            return mesh_mismatch();
        }
        const std::string name = piece.name.empty() ? piece.id.to_string() : piece.name;
        if (positions[i].size() != m.positions.size()) {
            return Message{"obj.error.positions",
                           {{"piece", name},
                            {"expected", std::to_string(m.positions.size())},
                            {"actual", std::to_string(positions[i].size())}}};
        }
        for (const Vec3 p : positions[i]) {
            if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) {
                return Message{"obj.error.not_finite", {{"piece", name}}};
            }
        }
        for (const auto& t : m.triangles) {
            if (std::ranges::any_of(t, [&m](std::uint32_t v) { return v >= m.positions.size(); })) {
                return mesh_mismatch();
            }
        }
    }
    return std::nullopt;
}

} // namespace

std::vector<std::vector<Vec3>> flat_positions(const mesh::ProjectMesh& mesh) {
    std::vector<std::vector<Vec3>> out;
    out.reserve(mesh.pieces.size());
    for (const mesh::PieceMesh& m : mesh.pieces) {
        std::vector<Vec3>& piece = out.emplace_back();
        piece.reserve(m.positions.size());
        for (const pattern::Vec2 p : m.positions) {
            piece.push_back({p.x, p.y, 0.0});
        }
    }
    return out;
}

std::optional<std::string> export_obj(const pattern::Project& project,
                                      const mesh::ProjectMesh& mesh,
                                      std::span<const std::vector<Vec3>> positions,
                                      const ObjOptions& options, Message& error) {
    if (std::optional<Message> problem = check(project, mesh, positions)) {
        error = std::move(*problem);
        return std::nullopt;
    }
    const std::size_t pieces = mesh.pieces.size();

    // Every vertex of every piece gets a global index: first[i] + its index in piece i.
    std::vector<std::size_t> first(pieces + 1, 0);
    std::map<Uuid, std::size_t> piece_index;
    for (std::size_t i = 0; i < pieces; ++i) {
        first[i + 1] = first[i] + mesh.pieces[i].positions.size();
        piece_index.emplace(mesh.pieces[i].piece, i);
    }
    const std::size_t total = first[pieces];

    // Welding: each seam and dart pair joins two global vertices.
    Forest forest(total);
    if (options.welded) {
        const auto global = [&](const mesh::VertexRef& r) -> std::optional<std::size_t> {
            const auto it = piece_index.find(r.piece);
            if (it == piece_index.end() || r.vertex >= mesh.pieces[it->second].positions.size()) {
                return std::nullopt;
            }
            return first[it->second] + r.vertex;
        };
        for (const auto* list : {&mesh.seams, &mesh.darts}) {
            for (const mesh::SewnPairs& sewn : *list) {
                for (const mesh::VertexPair& pair : sewn.pairs) {
                    const std::optional<std::size_t> a = global(pair.a);
                    const std::optional<std::size_t> b = global(pair.b);
                    if (!a || !b) {
                        error = mesh_mismatch();
                        return std::nullopt;
                    }
                    forest.unite(*a, *b);
                }
            }
        }
    }

    // Output vertices in order of their smallest member; each at the mean of its members, with
    // half the mean thickness of their pieces.
    std::vector<std::size_t> merged(total);
    std::vector<Vec3> position;
    std::vector<double> half_thickness;
    std::vector<std::size_t> members;
    for (std::size_t i = 0; i < pieces; ++i) {
        const double half = 0.5 * thickness_mm(project, mesh.pieces[i].piece);
        for (std::size_t v = 0; v < positions[i].size(); ++v) {
            const std::size_t g = first[i] + v;
            const std::size_t root = forest.find(g);
            if (root == g) {
                merged[g] = position.size();
                position.push_back({});
                half_thickness.push_back(0.0);
                members.push_back(0);
            } else {
                merged[g] = merged[root]; // root < g, so it is already placed
            }
            const std::size_t o = merged[g];
            position[o] = position[o] + positions[i][v];
            half_thickness[o] += half;
            ++members[o];
        }
    }
    const std::size_t count = position.size();
    for (std::size_t o = 0; o < count; ++o) {
        const double n = static_cast<double>(members[o]);
        position[o] = position[o] * (1.0 / n);
        half_thickness[o] /= n;
    }

    // A triangle whose corners welding has merged has no area left and is not written.
    const auto corners = [&](std::size_t i, const std::array<std::uint32_t, 3>& t) {
        return std::array<std::size_t, 3>{merged[first[i] + t[0]], merged[first[i] + t[1]],
                                          merged[first[i] + t[2]]};
    };
    const auto degenerate = [](const std::array<std::size_t, 3>& c) {
        return c[0] == c[1] || c[1] == c[2] || c[2] == c[0];
    };

    // Thick: area-weighted vertex normals, and how many triangles use each edge.
    std::vector<Vec3> front;
    std::vector<Vec3> back;
    std::map<std::pair<std::size_t, std::size_t>, int> edge_uses;
    if (options.thick) {
        std::vector<Vec3> normal(count);
        for (std::size_t i = 0; i < pieces; ++i) {
            for (const auto& t : mesh.pieces[i].triangles) {
                const std::array<std::size_t, 3> c = corners(i, t);
                if (degenerate(c)) {
                    continue;
                }
                const Vec3 n =
                    cross(position[c[1]] - position[c[0]], position[c[2]] - position[c[0]]);
                for (const std::size_t o : c) {
                    normal[o] = normal[o] + n;
                }
                for (std::size_t k = 0; k < 3; ++k) {
                    ++edge_uses[std::minmax(c[k], c[(k + 1) % 3])];
                }
            }
        }
        front.resize(count);
        back.resize(count);
        for (std::size_t o = 0; o < count; ++o) {
            const Vec3 n = normal[o];
            const double length = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
            // A vertex whose triangles have no area has no normal and is not offset.
            const Vec3 offset = length > 0.0 ? n * (half_thickness[o] / length) : Vec3{};
            front[o] = position[o] + offset;
            back[o] = position[o] - offset;
        }
    } else {
        front = position;
    }

    // File indices (1-based) of each output vertex's front and back copies. Welded: all fronts,
    // then all backs, at the top. Unwelded: each piece's fronts then backs, in its own object.
    std::vector<std::size_t> front_index(count);
    std::vector<std::size_t> back_index(count);
    std::size_t next_index = 1;
    const auto number = [&](std::size_t begin, std::size_t end) {
        for (std::size_t o = begin; o < end; ++o) {
            front_index[o] = next_index++;
        }
        if (options.thick) {
            for (std::size_t o = begin; o < end; ++o) {
                back_index[o] = next_index++;
            }
        }
    };
    if (options.welded) {
        number(0, count);
    } else {
        for (std::size_t i = 0; i < pieces; ++i) {
            number(first[i], first[i + 1]); // unwelded, output vertex o is global vertex o
        }
    }

    // UVs: the layout's bounding box, scaled by its larger side into 0 to 1.
    double min_x = std::numeric_limits<double>::infinity();
    double min_y = min_x;
    double max_x = -min_x;
    double max_y = -min_x;
    for (const mesh::PieceMesh& m : mesh.pieces) {
        for (const pattern::Vec2 p : m.positions) {
            min_x = std::min(min_x, p.x);
            min_y = std::min(min_y, p.y);
            max_x = std::max(max_x, p.x);
            max_y = std::max(max_y, p.y);
        }
    }
    const double uv_mm = std::max(max_x - min_x, max_y - min_y);

    const double divisor = mm_per_unit(options.units);
    std::string out;
    const bool z_up = options.axes == ObjAxes::world && options.up == UpAxis::z;
    const auto vertex_line = [&out, divisor, z_up](Vec3 p) {
        if (z_up) {
            p = {p.x, -p.z, p.y};
        }
        out +=
            "v " + num(p.x / divisor) + ' ' + num(p.y / divisor) + ' ' + num(p.z / divisor) + '\n';
    };
    const auto write_vertices = [&](std::size_t begin, std::size_t end) {
        for (std::size_t o = begin; o < end; ++o) {
            vertex_line(front[o]);
        }
        if (options.thick) {
            for (std::size_t o = begin; o < end; ++o) {
                vertex_line(back[o]);
            }
        }
    };

    out += "# " + std::string(product::display_name) + " OBJ export (FR-EXP-01)\n";
    out += "# units: " + std::string(unit_name(options.units)) + " (1 unit = " + num(divisor) +
           " mm)\n";
    out += options.axes == ObjAxes::world
               ? (z_up ? "# axes: world; z up, -y the body's front, x the body's left\n"
                       : "# axes: world; y up, z the body's front, x the body's left\n")
               : "# axes: x and y are the pattern's x and y; z is along the pattern's normal\n";
    out += std::string("# seams: ") + (options.welded ? "welded" : "unwelded") + '\n';
    out += std::string("# shell: ") + (options.thick ? "thick" : "thin") + '\n';
    out += "# uv_scale_mm: " + num(uv_mm) + " (1 UV unit = this many mm of pattern)\n";
    out += "# uv_origin_mm: " + num(min_x) + ' ' + num(min_y) + " (the pattern point at UV 0 0)\n";

    if (options.welded) {
        write_vertices(0, count);
        out += "o garment\n";
    }
    std::set<std::string> names;
    std::size_t uv_base = 0; // file index of piece i's first vt, minus 1
    for (std::size_t i = 0; i < pieces; ++i) {
        const mesh::PieceMesh& m = mesh.pieces[i];
        const std::string name = obj_name(project.pieces[i].name, names);
        if (options.welded) {
            out += "g " + name + '\n';
        } else {
            out += "o " + name + '\n';
            write_vertices(first[i], first[i + 1]);
        }
        for (const pattern::Vec2 p : m.positions) {
            out += "vt " + num((p.x - min_x) / uv_mm) + ' ' + num((p.y - min_y) / uv_mm) + '\n';
        }
        const auto corner = [&](std::size_t index, std::uint32_t local) {
            return ' ' + std::to_string(index) + '/' + std::to_string(uv_base + local + 1);
        };
        for (const auto& t : m.triangles) {
            const std::array<std::size_t, 3> c = corners(i, t);
            if (degenerate(c)) {
                continue;
            }
            out += 'f' + corner(front_index[c[0]], t[0]) + corner(front_index[c[1]], t[1]) +
                   corner(front_index[c[2]], t[2]) + '\n';
            if (!options.thick) {
                continue;
            }
            out += 'f' + corner(back_index[c[0]], t[0]) + corner(back_index[c[2]], t[2]) +
                   corner(back_index[c[1]], t[1]) + '\n';
            // A wall along each edge only this triangle uses, facing outward: it runs the edge
            // backward on the front, down, forward on the back, up.
            for (std::size_t k = 0; k < 3; ++k) {
                const std::size_t u = c[k];
                const std::size_t v = c[(k + 1) % 3];
                if (edge_uses.at(std::minmax(u, v)) != 1) {
                    continue;
                }
                const std::uint32_t lu = t[k];
                const std::uint32_t lv = t[(k + 1) % 3];
                out += 'f' + corner(front_index[v], lv) + corner(front_index[u], lu) +
                       corner(back_index[u], lu) + '\n';
                out += 'f' + corner(front_index[v], lv) + corner(back_index[u], lu) +
                       corner(back_index[v], lv) + '\n';
            }
        }
        uv_base += m.positions.size();
    }
    return out;
}

} // namespace fuail::io
