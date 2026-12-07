#include "cloth.hpp"

#include <algorithm>
#include <limits>
#include <map>
#include <utility>

namespace spike {

template <typename T> bool solve(const S3<T>& h, V3<T> f, V3<T>& d) {
    // Cofactors of the symmetric matrix.
    const T c00 = h.yy * h.zz - h.yz * h.yz;
    const T c01 = h.xz * h.yz - h.xy * h.zz;
    const T c02 = h.xy * h.yz - h.xz * h.yy;
    const T c11 = h.xx * h.zz - h.xz * h.xz;
    const T c12 = h.xy * h.xz - h.xx * h.yz;
    const T c22 = h.xx * h.yy - h.xy * h.xy;
    const T det = h.xx * c00 + h.xy * c01 + h.xz * c02;
    const T scale = std::max({std::abs(h.xx), std::abs(h.yy), std::abs(h.zz)});
    if (!(std::abs(det) > static_cast<T>(1e-12F) * scale * scale * scale)) {
        return false;
    }
    const T inv = T(1) / det;
    d = {inv * (c00 * f.x + c01 * f.y + c02 * f.z), inv * (c01 * f.x + c11 * f.y + c12 * f.z),
         inv * (c02 * f.x + c12 * f.y + c22 * f.z)};
    return true;
}

Grid make_grid(int nu, int nv, float cell) {
    Grid grid;
    grid.nu = nu;
    grid.nv = nv;
    grid.cell = cell;
    for (int j = 0; j < nv; ++j) {
        for (int i = 0; i < nu; ++i) {
            grid.uv.push_back({static_cast<float>(i) * cell, static_cast<float>(j) * cell});
            grid.positions.push_back({static_cast<float>(i) * cell, static_cast<float>(j) * cell, 0});
        }
    }
    return grid;
}

namespace {

void add_triangle(Model& model, const Grid& grid, const Fabric& fabric, std::uint32_t a,
                  std::uint32_t b, std::uint32_t c) {
    const auto& p0 = grid.uv[a];
    const auto& p1 = grid.uv[b];
    const auto& p2 = grid.uv[c];
    // Dm = [p1 - p0, p2 - p0] as columns; F = Ds * Dm^-1.
    const float d00 = p1[0] - p0[0];
    const float d10 = p1[1] - p0[1];
    const float d01 = p2[0] - p0[0];
    const float d11 = p2[1] - p0[1];
    const float det = d00 * d11 - d01 * d10;
    const float area = 0.5F * std::abs(det);
    Triangle t;
    t.v = {a, b, c};
    // Rows of the inverse: row 0 multiplies (x1 - x0), row 1 multiplies (x2 - x0).
    t.b = {d11 / det, -d01 / det, -d10 / det, d00 / det};
    t.k = {area * fabric.stretch_warp, area * fabric.stretch_weft, area * fabric.shear,
           fabric.compression};
    model.triangles.push_back(t);
}

} // namespace

Model build_model(const Grid& grid, const Fabric& fabric, const std::vector<bool>& pinned) {
    Model model;
    model.rest_positions = grid.positions;
    const std::size_t n = grid.uv.size();
    for (int j = 0; j + 1 < grid.nv; ++j) {
        for (int i = 0; i + 1 < grid.nu; ++i) {
            const auto v0 = static_cast<std::uint32_t>(j * grid.nu + i);
            const std::uint32_t v1 = v0 + 1;
            const auto v3 = static_cast<std::uint32_t>(v0 + grid.nu);
            const std::uint32_t v2 = v3 + 1;
            // Diagonals alternate in a checkerboard. With every diagonal one way, grain hinges
            // couple bending to twist (Spike A2; unit test "do not couple bending to twist").
            if ((i + j) % 2 == 0) {
                add_triangle(model, grid, fabric, v0, v1, v3);
                add_triangle(model, grid, fabric, v1, v2, v3);
            } else {
                add_triangle(model, grid, fabric, v0, v1, v2);
                add_triangle(model, grid, fabric, v0, v2, v3);
            }
        }
    }

    model.mass.assign(n, 0.0F);
    for (const Triangle& t : model.triangles) {
        const float area = t.k[0] / fabric.stretch_warp;
        for (const std::uint32_t v : t.v) {
            model.mass[v] += fabric.density * area / 3.0F;
        }
    }
    for (std::size_t i = 0; i < n; ++i) {
        if (pinned[i]) {
            model.mass[i] = 0;
        }
    }

    // Hinges on interior edges. The stiffness rule holds for this square grid only: a grain
    // hinge carries the rigidity for curvature across it, which makes the energy density
    // 0.5 * B * kappa^2 for any spacing; diagonals bend only under twist and get the bias value
    // (Spike B's mapping). M2 needs a general per-hinge rule for mesher output.
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::uint32_t> first_opposite;
    for (const Triangle& t : model.triangles) {
        for (int e = 0; e < 3; ++e) {
            const std::uint32_t a = t.v[e];
            const std::uint32_t b = t.v[(e + 1) % 3];
            const std::uint32_t opposite = t.v[(e + 2) % 3];
            const auto key = std::minmax(a, b);
            const auto found = first_opposite.find(key);
            if (found == first_opposite.end()) {
                first_opposite.emplace(key, opposite);
                continue;
            }
            const auto& ua = grid.uv[key.first];
            const auto& ub = grid.uv[key.second];
            const float du = ub[0] - ua[0];
            const float dv = ub[1] - ua[1];
            const float len2 = du * du + dv * dv;
            // Curvature direction is perpendicular to the edge: (-dv, du) / |e|.
            const float nu2 = dv * dv / len2;
            const float nv2 = du * du / len2;
            Hinge h;
            h.v = {found->second, opposite, key.first, key.second};
            h.k = fabric.bending_warp * nu2 + fabric.bending_weft * nv2;
            model.hinges.push_back(h);
        }
    }

    // Incidence lists.
    std::vector<std::vector<Incidence>> lists(n);
    for (std::uint32_t t = 0; t < model.triangles.size(); ++t) {
        for (std::uint32_t l = 0; l < 3; ++l) {
            lists[model.triangles[t].v[l]].push_back({t, l, false});
        }
    }
    for (std::uint32_t h = 0; h < model.hinges.size(); ++h) {
        for (std::uint32_t l = 0; l < 4; ++l) {
            lists[model.hinges[h].v[l]].push_back({h, l, true});
        }
    }
    model.incidence_offset.push_back(0);
    for (const auto& list : lists) {
        model.incidence.insert(model.incidence.end(), list.begin(), list.end());
        model.incidence_offset.push_back(static_cast<std::uint32_t>(model.incidence.size()));
    }

    // Greedy colouring: vertices sharing any element get different colours, so a colour can be
    // solved in parallel with exactly the result of a sequential sweep.
    std::vector<int> color(n, -1);
    int colors = 0;
    std::vector<int> used_by;
    for (std::size_t vtx = 0; vtx < n; ++vtx) {
        used_by.assign(static_cast<std::size_t>(colors) + 1, -1);
        for (const Incidence& inc : lists[vtx]) {
            const std::uint32_t* begin = inc.hinge ? model.hinges[inc.element].v.data()
                                                   : model.triangles[inc.element].v.data();
            const int count = inc.hinge ? 4 : 3;
            for (int k = 0; k < count; ++k) {
                const int c = color[begin[k]];
                if (c >= 0) {
                    used_by[static_cast<std::size_t>(c)] = static_cast<int>(vtx);
                }
            }
        }
        int c = 0;
        while (used_by[static_cast<std::size_t>(c)] == static_cast<int>(vtx)) {
            ++c;
        }
        color[vtx] = c;
        colors = std::max(colors, c + 1);
    }
    model.color_offset.assign(static_cast<std::size_t>(colors) + 1, 0);
    for (std::size_t vtx = 0; vtx < n; ++vtx) {
        ++model.color_offset[static_cast<std::size_t>(color[vtx]) + 1];
    }
    for (std::size_t c = 1; c < model.color_offset.size(); ++c) {
        model.color_offset[c] += model.color_offset[c - 1];
    }
    model.color_vertices.resize(n);
    std::vector<std::uint32_t> fill(model.color_offset.begin(), model.color_offset.end() - 1);
    for (std::size_t vtx = 0; vtx < n; ++vtx) {
        model.color_vertices[fill[static_cast<std::size_t>(color[vtx])]++] =
            static_cast<std::uint32_t>(vtx);
    }
    return model;
}

State initial_state(const Model& model) {
    State s;
    s.x = model.rest_positions;
    s.v.assign(s.x.size(), Vec3{});
    s.a_prev.assign(s.x.size(), Vec3{0, 0, -model.gravity});
    return s;
}

Patches make_patches(const Model& model, int target) {
    const std::size_t n = model.vertex_count();
    float cell = std::numeric_limits<float>::max(); // the grid spacing: the shortest edge
    for (const Triangle& t : model.triangles) {
        for (std::size_t e = 0; e < 3; ++e) {
            cell = std::min(cell, length(model.rest_positions[t.v[e]] -
                                         model.rest_positions[t.v[(e + 1) % 3]]));
        }
    }
    const long side = std::max(1L, std::lround(std::sqrt(static_cast<double>(target))));
    const double width = static_cast<double>(side) * cell;
    const auto tile = [width](float coord) { // a vertex on a tile edge joins the tile above it
        return static_cast<long>(std::floor(coord / width + 1e-4));
    };
    std::vector<std::pair<long, long>> key(n);
    std::map<std::pair<long, long>, std::uint32_t> ids;
    for (std::size_t i = 0; i < n; ++i) {
        key[i] = {tile(model.rest_positions[i].y), tile(model.rest_positions[i].x)};
        ids.emplace(key[i], 0);
    }
    Patches p;
    for (auto& [tile_key, id] : ids) {
        id = p.count++;
    }
    p.colors = static_cast<std::uint32_t>(model.color_offset.size() - 1);
    std::vector<std::uint32_t> color(n);
    for (std::uint32_t c = 0; c < p.colors; ++c) {
        for (std::uint32_t k = model.color_offset[c]; k < model.color_offset[c + 1]; ++k) {
            color[model.color_vertices[k]] = c;
        }
    }
    p.patch_of.resize(n);
    p.offset.assign(static_cast<std::size_t>(p.count) * p.colors + 1, 0);
    for (std::size_t i = 0; i < n; ++i) {
        p.patch_of[i] = ids.at(key[i]);
        ++p.offset[static_cast<std::size_t>(p.patch_of[i]) * p.colors + color[i] + 1];
    }
    for (std::size_t s = 1; s < p.offset.size(); ++s) {
        p.largest_color = std::max(p.largest_color, p.offset[s]);
        p.offset[s] += p.offset[s - 1];
    }
    p.vertices.resize(n);
    std::vector<std::uint32_t> fill(p.offset.begin(), p.offset.end() - 1);
    for (std::size_t i = 0; i < n; ++i) {
        p.vertices[fill[static_cast<std::size_t>(p.patch_of[i]) * p.colors + color[i]]++] =
            static_cast<std::uint32_t>(i);
    }
    return p;
}

template <typename T>
T hinge_angle(const std::array<V3<T>, 4>& p, std::array<V3<T>, 4>* gradient) {
    const V3<T> e = p[3] - p[2];
    const V3<T> n1 = cross(p[0] - p[2], p[0] - p[3]);
    const V3<T> n2 = cross(p[1] - p[3], p[1] - p[2]);
    const T n1sq = dot(n1, n1);
    const T n2sq = dot(n2, n2);
    const T elen = length(e);
    if (n1sq <= 0 || n2sq <= 0 || elen <= 0) {
        if (gradient != nullptr) {
            gradient->fill(V3<T>{});
        }
        return 0;
    }
    const V3<T> m1 = (T(1) / std::sqrt(n1sq)) * n1;
    const V3<T> m2 = (T(1) / std::sqrt(n2sq)) * n2;
    const T sin_theta = dot(cross(m1, m2), (T(1) / elen) * e);
    const T cos_theta = dot(m1, m2);
    const T theta = std::atan2(sin_theta, cos_theta);
    if (gradient != nullptr) {
        // Bridson, Marino and Fedkiw (2003), with the sign of this angle convention.
        const V3<T> g1 = (T(1) / n1sq) * n1;
        const V3<T> g2 = (T(1) / n2sq) * n2;
        (*gradient)[0] = -elen * g1;
        (*gradient)[1] = -elen * g2;
        (*gradient)[2] = -((dot(p[0] - p[3], e) / elen) * g1 + (dot(p[1] - p[3], e) / elen) * g2);
        (*gradient)[3] = (dot(p[0] - p[2], e) / elen) * g1 + (dot(p[1] - p[2], e) / elen) * g2;
    }
    return theta;
}

namespace {

template <typename T> double triangle_energy(const Triangle& t, const std::vector<V3<T>>& x) {
    const float b0u = -t.b[0] - t.b[2];
    const float b0v = -t.b[1] - t.b[3];
    const V3<T> fu = b0u * x[t.v[0]] + t.b[0] * x[t.v[1]] + t.b[2] * x[t.v[2]];
    const V3<T> fv = b0v * x[t.v[0]] + t.b[1] * x[t.v[1]] + t.b[3] * x[t.v[2]];
    const double euu = 0.5 * (static_cast<double>(dot(fu, fu)) - 1.0);
    const double evv = 0.5 * (static_cast<double>(dot(fv, fv)) - 1.0);
    const double euv = 0.5 * static_cast<double>(dot(fu, fv));
    const double kw = t.k[0] * (euu < 0 ? t.k[3] : 1.0F);
    const double kf = t.k[1] * (evv < 0 ? t.k[3] : 1.0F);
    return 0.5 * kw * euu * euu + 0.5 * kf * evv * evv + 2.0 * t.k[2] * euv * euv;
}

template <typename T> double hinge_energy(const Hinge& h, const std::vector<V3<T>>& x) {
    const double theta = hinge_angle<T>({x[h.v[0]], x[h.v[1]], x[h.v[2]], x[h.v[3]]}, nullptr);
    return 0.5 * h.k * theta * theta;
}

template <typename T> double contact_energy(float radius, T dist, float stiffness) {
    const double depth = radius - dist;
    return depth > 0 ? 0.5 * stiffness * depth * depth : 0.0;
}

} // namespace

template <typename T> double elastic_energy(const Model& model, const std::vector<V3<T>>& x) {
    double energy = 0;
    for (const Triangle& t : model.triangles) {
        energy += triangle_energy(t, x);
    }
    for (const Hinge& h : model.hinges) {
        energy += hinge_energy(h, x);
    }
    return energy;
}

template <typename T>
double vertex_energy(const Model& model, const std::vector<V3<T>>& x, std::uint32_t vertex) {
    double energy = 0;
    for (std::uint32_t i = model.incidence_offset[vertex]; i < model.incidence_offset[vertex + 1];
         ++i) {
        const Incidence& inc = model.incidence[i];
        energy += inc.hinge ? hinge_energy(model.hinges[inc.element], x)
                            : triangle_energy(model.triangles[inc.element], x);
    }
    const V3<T> p = x[vertex];
    for (const Sphere& s : model.spheres) {
        energy += contact_energy(s.radius + model.thickness, length(p - convert<T>(s.centre)),
                                 model.contact_stiffness);
    }
    for (const Capsule& c : model.capsules) {
        const V3<T> a = convert<T>(c.a);
        const V3<T> ab = convert<T>(c.b) - a;
        const T t = std::clamp(dot(p - a, ab) / dot(ab, ab), T(0), T(1));
        energy += contact_energy(c.radius + model.thickness, length(p - (a + t * ab)),
                                 model.contact_stiffness);
    }
    return energy;
}

namespace {

template <typename T>
void add_contact(V3<T> x, V3<T> closest, T radius, T stiffness, V3<T>& gradient,
                 S3<T>& hessian) {
    const V3<T> d = x - closest;
    const T dist = length(d);
    const T depth = radius - dist;
    if (depth <= 0 || dist <= 0) {
        return;
    }
    const V3<T> n = (T(1) / dist) * d;
    gradient = gradient - (stiffness * depth) * n;
    add_outer(hessian, stiffness, n);
}

} // namespace

template <typename T>
void accumulate_vertex(const Model& model, const std::vector<V3<T>>& x, std::uint32_t vertex,
                       V3<T>& gradient, S3<T>& hessian) {
    for (std::uint32_t i = model.incidence_offset[vertex]; i < model.incidence_offset[vertex + 1];
         ++i) {
        const Incidence& inc = model.incidence[i];
        if (inc.hinge) {
            const Hinge& h = model.hinges[inc.element];
            const std::array<V3<T>, 4> p = {x[h.v[0]], x[h.v[1]], x[h.v[2]], x[h.v[3]]};
            std::array<V3<T>, 4> g;
            const T theta = hinge_angle(p, &g);
            const V3<T> gi = g[inc.local];
            const T k = h.k;
            gradient = gradient + (k * theta) * gi;
            add_outer(hessian, k, gi);
            continue;
        }
        const Triangle& t = model.triangles[inc.element];
        const T b1u = t.b[0];
        const T b1v = t.b[1];
        const T b2u = t.b[2];
        const T b2v = t.b[3];
        const T b0u = -b1u - b2u;
        const T b0v = -b1v - b2v;
        const V3<T> x0 = x[t.v[0]];
        const V3<T> x1 = x[t.v[1]];
        const V3<T> x2 = x[t.v[2]];
        const V3<T> fu = b0u * x0 + b1u * x1 + b2u * x2;
        const V3<T> fv = b0v * x0 + b1v * x1 + b2v * x2;
        const T euu = T(0.5) * (dot(fu, fu) - T(1));
        const T evv = T(0.5) * (dot(fv, fv) - T(1));
        const T euv = T(0.5) * dot(fu, fv);
        const T kw = t.k[0] * (euu < 0 ? t.k[3] : 1.0F);
        const T kf = t.k[1] * (evv < 0 ? t.k[3] : 1.0F);
        const T ks = t.k[2];
        const T bu = inc.local == 0 ? b0u : (inc.local == 1 ? b1u : b2u);
        const T bv = inc.local == 0 ? b0v : (inc.local == 1 ? b1v : b2v);
        const V3<T> g_shear = bu * fv + bv * fu;
        gradient = gradient + (kw * euu * bu) * fu + (kf * evv * bv) * fv + (T(2) * ks * euv) * g_shear;
        add_outer(hessian, kw * bu * bu, fu);
        add_outer(hessian, kf * bv * bv, fv);
        add_outer(hessian, ks, g_shear);
        // Geometric stiffness from tension only; it is isotropic, so compressive stress would make
        // the block indefinite.
        const T geometric = kw * euu * bu * bu + kf * evv * bv * bv + T(4) * ks * euv * bu * bv;
        if (geometric > 0) {
            add_diagonal(hessian, geometric);
        }
    }

    const V3<T> xi = x[vertex];
    const T radius_pad = model.thickness;
    const T stiffness = model.contact_stiffness;
    for (const Sphere& s : model.spheres) {
        add_contact(xi, convert<T>(s.centre), T(s.radius) + radius_pad, stiffness, gradient,
                    hessian);
    }
    for (const Capsule& c : model.capsules) {
        const V3<T> a = convert<T>(c.a);
        const V3<T> ab = convert<T>(c.b) - a;
        const T t = std::clamp(dot(xi - a, ab) / dot(ab, ab), T(0), T(1));
        add_contact(xi, a + t * ab, T(c.radius) + radius_pad, stiffness, gradient, hessian);
    }
}

template bool solve<float>(const S3<float>&, V3<float>, V3<float>&);
template bool solve<double>(const S3<double>&, V3<double>, V3<double>&);
template float hinge_angle<float>(const std::array<V3<float>, 4>&, std::array<V3<float>, 4>*);
template double hinge_angle<double>(const std::array<V3<double>, 4>&, std::array<V3<double>, 4>*);
template double elastic_energy<float>(const Model&, const std::vector<V3<float>>&);
template double elastic_energy<double>(const Model&, const std::vector<V3<double>>&);
template double vertex_energy<float>(const Model&, const std::vector<V3<float>>&, std::uint32_t);
template double vertex_energy<double>(const Model&, const std::vector<V3<double>>&, std::uint32_t);
template void accumulate_vertex<float>(const Model&, const std::vector<V3<float>>&, std::uint32_t,
                                       V3<float>&, S3<float>&);
template void accumulate_vertex<double>(const Model&, const std::vector<V3<double>>&,
                                        std::uint32_t, V3<double>&, S3<double>&);

} // namespace spike
