// The garment as cloth to look at: see fuail/core/cloth.hpp.
#include <fuail/core/cloth.hpp>
#include <fuail/core/print.hpp>

#include <algorithm>
#include <cstddef>
#include <map>
#include <numeric>
#include <utility>

namespace fuail::cloth {

std::vector<std::uint32_t> joined_vertices(const sim::Model& model) {
    std::vector<std::uint32_t> first(model.mesh.positions.size());
    std::iota(first.begin(), first.end(), 0U);
    const auto root = [&first](std::uint32_t v) {
        while (first[v] != v) {
            first[v] = first[first[v]];
            v = first[v];
        }
        return v;
    };
    for (const sim::SewingPair& pair : model.constraints.sewing) {
        const std::uint32_t a = root(pair.a);
        const std::uint32_t b = root(pair.b);
        first[std::max(a, b)] = std::min(a, b);
    }
    for (std::uint32_t v = 0; v < first.size(); ++v) {
        first[v] = root(v);
    }
    return first;
}

Surface surface(const pattern::Project& project, const sim::Model& model) {
    const sim::SimMesh& mesh = model.mesh;
    Surface out;
    out.joined = joined_vertices(model);
    out.print.resize(mesh.positions.size());
    out.thickness.reserve(mesh.positions.size());
    for (const sim::VertexParams& v : model.params.vertices) {
        out.thickness.push_back(v.thickness);
    }
    for (std::size_t i = 0; i < mesh.pieces.size(); ++i) {
        const pattern::Piece* piece = pattern::find_piece(project, mesh.pieces[i]);
        if (piece == nullptr) {
            continue;
        }
        const fabric::PrintFrame frame = fabric::print_frame(project, *piece);
        for (std::uint32_t v = mesh.piece_vertex_offset[i]; v < mesh.piece_vertex_offset[i + 1];
             ++v) {
            const pattern::Vec2 p = fabric::print_point(frame, mesh.pattern_mm[v]);
            out.print[v] = {static_cast<float>(p.x), static_cast<float>(p.y)};
        }
    }

    std::map<std::pair<std::uint32_t, std::uint32_t>, int> uses;
    const auto edge = [&out](std::uint32_t a, std::uint32_t b) {
        return std::pair(std::min(out.joined[a], out.joined[b]),
                         std::max(out.joined[a], out.joined[b]));
    };
    for (const auto& t : mesh.triangles) {
        for (std::size_t k = 0; k < 3; ++k) {
            ++uses[edge(t[k], t[(k + 1) % 3])];
        }
    }
    for (std::uint32_t i = 0; i < mesh.pieces.size(); ++i) {
        for (std::uint32_t t = mesh.piece_triangle_offset[i]; t < mesh.piece_triangle_offset[i + 1];
             ++t) {
            for (std::size_t k = 0; k < 3; ++k) {
                const std::uint32_t a = mesh.triangles[t][k];
                const std::uint32_t b = mesh.triangles[t][(k + 1) % 3];
                if (uses[edge(a, b)] == 1) {
                    out.free_edges.push_back({a, b, i});
                }
            }
        }
    }
    return out;
}

} // namespace fuail::cloth
