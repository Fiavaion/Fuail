// Proximity detection for cloth contact (ADR 0008). See collision.hpp.
#include "collision.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <map>
#include <numeric>
#include <utility>

namespace fuail::sim::detail {
namespace {

constexpr double infinity = std::numeric_limits<double>::infinity();

Box box_of(std::initializer_list<Vd> points, double inflate) {
    Box b{{infinity, infinity, infinity}, {-infinity, -infinity, -infinity}};
    for (const Vd& p : points) {
        b.lo = {std::min(b.lo.x, p.x), std::min(b.lo.y, p.y), std::min(b.lo.z, p.z)};
        b.hi = {std::max(b.hi.x, p.x), std::max(b.hi.y, p.y), std::max(b.hi.z, p.z)};
    }
    b.lo = {b.lo.x - inflate, b.lo.y - inflate, b.lo.z - inflate};
    b.hi = {b.hi.x + inflate, b.hi.y + inflate, b.hi.z + inflate};
    return b;
}

// The closest point of segment ab to p, as a parameter in [0, 1].
double segment_parameter(Vd p, Vd a, Vd b) {
    const Vd ab = b - a;
    const double len2 = dot(ab, ab);
    return len2 > 0.0 ? std::clamp(dot(p - a, ab) / len2, 0.0, 1.0) : 0.0;
}

// The closest point of a degenerate triangle: the nearest of its three edges.
TrianglePoint closest_on_edges(Vd p, Vd a, Vd b, Vd c) {
    const std::array<Vd, 3> corner{a, b, c};
    TrianglePoint best;
    double best_d2 = infinity;
    for (std::size_t k = 0; k < 3; ++k) {
        const Vd u = corner[k];
        const Vd w = corner[(k + 1) % 3];
        const double s = segment_parameter(p, u, w);
        const Vd q = u + s * (w - u);
        const double d2 = dot(p - q, p - q);
        if (d2 < best_d2) {
            best_d2 = d2;
            best.w = {0.0, 0.0, 0.0};
            best.w[k] = 1.0 - s;
            best.w[(k + 1) % 3] = s;
            best.feature = s <= 0.0   ? static_cast<Feature>(4 + k)
                           : s >= 1.0 ? static_cast<Feature>(4 + (k + 1) % 3)
                                      : static_cast<Feature>(1 + k);
        }
    }
    return best;
}

} // namespace

TrianglePoint closest_on_triangle(Vd p, Vd a, Vd b, Vd c) {
    const Vd ab = b - a;
    const Vd ac = c - a;
    const Vd ap = p - a;
    const double d1 = dot(ab, ap);
    const double d2 = dot(ac, ap);
    if (d1 <= 0.0 && d2 <= 0.0) {
        return {{1.0, 0.0, 0.0}, Feature::vertex0};
    }
    const Vd bp = p - b;
    const double d3 = dot(ab, bp);
    const double d4 = dot(ac, bp);
    if (d3 >= 0.0 && d4 <= d3) {
        return {{0.0, 1.0, 0.0}, Feature::vertex1};
    }
    const double vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0 && d1 >= 0.0 && d3 <= 0.0) {
        const double den = d1 - d3;
        if (!(den > 0.0)) {
            return closest_on_edges(p, a, b, c);
        }
        const double v = d1 / den;
        return {{1.0 - v, v, 0.0}, Feature::edge0};
    }
    const Vd cp = p - c;
    const double d5 = dot(ab, cp);
    const double d6 = dot(ac, cp);
    if (d6 >= 0.0 && d5 <= d6) {
        return {{0.0, 0.0, 1.0}, Feature::vertex2};
    }
    const double vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0 && d2 >= 0.0 && d6 <= 0.0) {
        const double den = d2 - d6;
        if (!(den > 0.0)) {
            return closest_on_edges(p, a, b, c);
        }
        const double w = d2 / den;
        return {{1.0 - w, 0.0, w}, Feature::edge2};
    }
    const double va = d3 * d6 - d5 * d4;
    if (va <= 0.0 && (d4 - d3) >= 0.0 && (d5 - d6) >= 0.0) {
        const double den = (d4 - d3) + (d5 - d6);
        if (!(den > 0.0)) {
            return closest_on_edges(p, a, b, c);
        }
        const double w = (d4 - d3) / den;
        return {{0.0, 1.0 - w, w}, Feature::edge1};
    }
    const double sum = va + vb + vc;
    if (!(sum > 0.0) || !std::isfinite(sum)) {
        return closest_on_edges(p, a, b, c);
    }
    const double v = vb / sum;
    const double w = vc / sum;
    return {{1.0 - v - w, v, w}, Feature::face};
}

SegmentPoints closest_on_segments(Vd p0, Vd p1, Vd q0, Vd q1) {
    const Vd d1 = p1 - p0;
    const Vd d2 = q1 - q0;
    const Vd r = p0 - q0;
    const double a = dot(d1, d1);
    const double e = dot(d2, d2);
    const double f = dot(d2, r);
    constexpr double tiny = 1e-30;
    if (a <= tiny && e <= tiny) {
        return {0.0, 0.0};
    }
    if (a <= tiny) {
        return {0.0, std::clamp(f / e, 0.0, 1.0)};
    }
    const double c = dot(d1, r);
    if (e <= tiny) {
        return {std::clamp(-c / a, 0.0, 1.0), 0.0};
    }
    const double b = dot(d1, d2);
    const double denom = a * e - b * b;
    double s = 0.0;
    if (denom > 1e-12 * a * e) {
        s = std::clamp((b * f - c * e) / denom, 0.0, 1.0);
    } else {
        // Parallel: the middle of the overlap of p's segment with q's projected onto it.
        const double t0 = std::clamp(-c / a, 0.0, 1.0);
        const double t1 = std::clamp((b - c) / a, 0.0, 1.0);
        s = 0.5 * (t0 + t1);
    }
    double t = (b * s + f) / e;
    if (t < 0.0) {
        t = 0.0;
        s = std::clamp(-c / a, 0.0, 1.0);
    } else if (t > 1.0) {
        t = 1.0;
        s = std::clamp((b - c) / a, 0.0, 1.0);
    }
    return {s, t};
}

namespace {

constexpr int pack_bits = 10; // per axis, of a cell relative to the grid's origin
constexpr std::int64_t pack_span = std::int64_t{1} << pack_bits;

} // namespace

HashGrid::Cell HashGrid::cell_of(Vd p) const {
    return {static_cast<std::int64_t>(std::floor(p.x * inverse_cell_)),
            static_cast<std::int64_t>(std::floor(p.y * inverse_cell_)),
            static_cast<std::int64_t>(std::floor(p.z * inverse_cell_))};
}

std::uint32_t HashGrid::nested_bucket(int level, const Cell& c) const {
    return (hash(c[0], c[1], c[2]) + static_cast<std::uint32_t>(level) * 0x9E3779B9U) &
           nested_mask_;
}

bool HashGrid::packs(const Cell& c) const {
    for (std::size_t a = 0; a < 3; ++a) {
        if (c[a] < origin_[a] || c[a] - origin_[a] >= pack_span) {
            return false;
        }
    }
    return true;
}

std::uint32_t HashGrid::pack(const Cell& c) const {
    std::uint32_t key = 0;
    for (std::size_t a = 0; a < 3; ++a) {
        key |= static_cast<std::uint32_t>(c[a] - origin_[a]) << (pack_bits * a);
    }
    return key + 2;
}

HashGrid::Cell HashGrid::unpack(std::uint32_t key) const {
    key -= 2;
    Cell c{};
    for (std::size_t a = 0; a < 3; ++a) {
        c[a] = origin_[a] + static_cast<std::int64_t>((key >> (pack_bits * a)) & (pack_span - 1));
    }
    return c;
}

// Records that cell c is occupied and hashes to `bucket`. A bucket holding one cell keeps it
// packed; one holding more has each listed in `shared` (with repeats, removed once all are in).
// Workers may call it at once: the bucket ends the same whatever the order.
void HashGrid::occupy(std::uint32_t bucket, const Cell& c, Part& part) {
    std::atomic_ref<std::uint32_t> o(occupancy_[bucket]);
    std::uint32_t seen = o.load(std::memory_order_relaxed);
    if (packed_) {
        const std::uint32_t key = pack(c);
        while (seen == no_cell) {
            if (o.compare_exchange_weak(seen, key, std::memory_order_relaxed)) {
                return;
            }
        }
        if (seen == key) {
            return;
        }
        while (seen != shared_cell) {
            if (o.compare_exchange_weak(seen, shared_cell, std::memory_order_relaxed)) {
                part.shared.push_back({bucket, unpack(seen)});
                break;
            }
        }
    } else {
        o.store(shared_cell, std::memory_order_relaxed);
    }
    // Neighbouring items cover the same cells: a cell just listed is not listed again.
    Shared& recent = part.recent[hash(c[0], c[1], c[2]) & (part.recent.size() - 1)];
    if (recent.bucket != bucket || recent.cell != c) {
        recent = {bucket, c};
        part.shared.push_back(recent);
    }
}

void HashGrid::build(std::span<const Box> boxes, double cell, unsigned w, unsigned count,
                     const std::function<void()>& sync) {
    const std::size_t n = boxes.size();
    if (w == 0) {
        built_ = true;
        inverse_cell_ = 1.0 / cell;
        ranges_.resize(n);
        level_.resize(n);
        parts_.resize(count);
    }
    sync();
    // Each worker's items: their cells, extents and levels (each item in the level whose cells
    // are at least its extent, so it covers at most 2 a side).
    const std::size_t i0 = n * w / count;
    const std::size_t i1 = n * (w + 1) / count;
    Part& part = parts_[w];
    part = Part{std::move(part.shared), std::move(part.recent)};
    part.shared.clear();
    // Empty slots hold cell 0 in the last bucket, never a real entry: cell 0 hashes to bucket 0.
    part.recent.assign(4096, Shared{std::numeric_limits<std::uint32_t>::max(), {}});
    for (std::size_t i = i0; i < i1; ++i) {
        Range& r = ranges_[i];
        r = {cell_of(boxes[i].lo), cell_of(boxes[i].hi)};
        part.total += static_cast<std::size_t>((r.hi[0] - r.lo[0] + 1) * (r.hi[1] - r.lo[1] + 1) *
                                               (r.hi[2] - r.lo[2] + 1));
        for (std::size_t a = 0; a < 3; ++a) {
            part.origin[a] = std::min(part.origin[a], r.lo[a]);
            part.top[a] = std::max(part.top[a], r.hi[a]);
        }
        const std::int64_t extent =
            std::max({r.hi[0] - r.lo[0], r.hi[1] - r.lo[1], r.hi[2] - r.lo[2]}) + 1;
        part.extent = std::max(part.extent, extent - 1);
        int l = 0;
        while ((std::int64_t{1} << l) < extent) {
            ++l;
        }
        level_[i] = static_cast<std::uint8_t>(l);
        part.levels |= std::uint64_t{1} << l;
        part.entries += static_cast<std::size_t>(((r.hi[0] >> l) - (r.lo[0] >> l) + 1) *
                                                 ((r.hi[1] >> l) - (r.lo[1] >> l) + 1) *
                                                 ((r.hi[2] >> l) - (r.lo[2] >> l) + 1));
    }
    sync();
    if (w == 0) {
        std::size_t total = 0;
        std::size_t entries = 0;
        Cell top = parts_[0].top;
        origin_ = parts_[0].origin;
        levels_ = 0;
        extent_ = 0;
        for (const Part& p : parts_) {
            total += p.total;
            entries += p.entries;
            levels_ |= p.levels;
            extent_ = std::max(extent_, p.extent);
            for (std::size_t a = 0; a < 3; ++a) {
                origin_[a] = std::min(origin_[a], p.origin[a]);
                top[a] = std::max(top[a], p.top[a]);
            }
        }
        // The per-cell table's size, which the order follows: twice its entries, a power of 2.
        std::size_t size = 16;
        while (size < 2 * total) {
            size *= 2;
        }
        mask_ = static_cast<std::uint32_t>(size - 1);
        packed_ = n > 0 && top[0] - origin_[0] < pack_span && top[1] - origin_[1] < pack_span &&
                  top[2] - origin_[2] < pack_span;
        occupancy_.resize(size);
        occupied_.resize((size + 63) / 64);
        std::size_t nested = 16;
        while (nested < 2 * entries) {
            nested *= 2;
        }
        nested_mask_ = static_cast<std::uint32_t>(nested - 1);
        nested_items_.resize(entries);
    }
    sync();
    const std::size_t size = std::size_t{mask_} + 1;
    std::fill(occupancy_.begin() + static_cast<std::ptrdiff_t>(size * w / count),
              occupancy_.begin() + static_cast<std::ptrdiff_t>(size * (w + 1) / count), no_cell);
    sync();
    for (std::size_t i = i0; i < i1; ++i) {
        const Range& r = ranges_[i];
        for (std::int64_t z = r.lo[2]; z <= r.hi[2]; ++z) {
            for (std::int64_t y = r.lo[1]; y <= r.hi[1]; ++y) {
                for (std::int64_t x = r.lo[0]; x <= r.hi[0]; ++x) {
                    occupy(hash(x, y, z) & mask_, {x, y, z}, part);
                }
            }
        }
    }
    std::sort(part.shared.begin(), part.shared.end());
    part.shared.erase(std::unique(part.shared.begin(), part.shared.end()), part.shared.end());
    sync();
    const std::size_t words = occupied_.size();
    for (std::size_t k = words * w / count; k < words * (w + 1) / count; ++k) {
        std::uint64_t bits = 0;
        for (std::size_t j = 0; j < 64 && 64 * k + j < size; ++j) {
            bits |= std::uint64_t{occupancy_[64 * k + j] != no_cell} << j;
        }
        occupied_[k] = bits;
    }
    sync();
    if (w == 0) {
        shared_.clear();
        for (const Part& p : parts_) {
            shared_.insert(shared_.end(), p.shared.begin(), p.shared.end());
        }
        std::sort(shared_.begin(), shared_.end());
        shared_.erase(std::unique(shared_.begin(), shared_.end()), shared_.end());
        for (std::size_t k = 0; k < shared_.size(); ++k) {
            if (k == 0 || shared_[k].bucket != shared_[k - 1].bucket) {
                occupancy_[shared_[k].bucket] = shared_run | static_cast<std::uint32_t>(k);
            }
        }
        // The nested grids, item by item.
        const auto each = [&](const auto& f) {
            for (std::uint32_t i = 0; i < n; ++i) {
                const int l = level_[i];
                const Range& r = ranges_[i];
                for (std::int64_t z = r.lo[2] >> l; z <= r.hi[2] >> l; ++z) {
                    for (std::int64_t y = r.lo[1] >> l; y <= r.hi[1] >> l; ++y) {
                        for (std::int64_t x = r.lo[0] >> l; x <= r.hi[0] >> l; ++x) {
                            f(nested_bucket(l, {x, y, z}), i);
                        }
                    }
                }
            }
        };
        nested_offset_.assign(std::size_t{nested_mask_} + 2, 0);
        each([&](std::uint32_t b, std::uint32_t) { ++nested_offset_[b + 1]; });
        for (std::size_t k = 0; k + 1 < nested_offset_.size(); ++k) {
            nested_offset_[k + 1] += nested_offset_[k];
        }
        fill_.assign(nested_offset_.begin(), nested_offset_.end() - 1);
        each([&](std::uint32_t b, std::uint32_t item) { nested_items_[fill_[b]++] = item; });
    }
    sync();
}

void HashGrid::region(const Box& box, Scratch& s) const {
    s.lo = cell_of(box.lo);
    s.hi = cell_of(box.hi);
    s.empty = !built_ || s.hi[0] < s.lo[0] || s.hi[1] < s.lo[1] || s.hi[2] < s.lo[2];
}

std::span<const std::uint64_t> HashGrid::query(const Box& box, Scratch& s,
                                               std::uint32_t first) const {
    s.found.clear();
    s.empty = true;
    if (!built_) {
        return {};
    }
    if (s.seen.size() != ranges_.size()) {
        s.seen.assign(ranges_.size(), 0);
        s.stamp = 0;
    }
    if (++s.stamp == 0) {
        std::fill(s.seen.begin(), s.seen.end(), 0);
        s.stamp = 1;
    }
    region(box, s);
    if (s.empty) {
        return {};
    }
    const Cell lo = s.lo;
    const Cell hi = s.hi;
    const std::int64_t nx = hi[0] - lo[0] + 1;
    const std::int64_t ny = hi[1] - lo[1] + 1;
    // Items with a cell in the query: first sighted at the corner of the overlap nearest the
    // scan's start.
    for (int l = 0; l < 64; ++l) {
        if ((levels_ >> l & 1U) == 0) {
            continue;
        }
        for (std::int64_t z = lo[2] >> l; z <= hi[2] >> l; ++z) {
            for (std::int64_t y = lo[1] >> l; y <= hi[1] >> l; ++y) {
                for (std::int64_t x = lo[0] >> l; x <= hi[0] >> l; ++x) {
                    const std::uint32_t b = nested_bucket(l, {x, y, z});
                    for (std::uint32_t k = nested_offset_[b]; k < nested_offset_[b + 1]; ++k) {
                        const std::uint32_t item = nested_items_[k];
                        if (item < first || s.seen[item] == s.stamp) {
                            continue;
                        }
                        const Range& r = ranges_[item];
                        if (r.lo[0] > hi[0] || r.hi[0] < lo[0] || r.lo[1] > hi[1] ||
                            r.hi[1] < lo[1] || r.lo[2] > hi[2] || r.hi[2] < lo[2]) {
                            continue;
                        }
                        s.seen[item] = s.stamp;
                        const std::int64_t cx = std::max(r.lo[0], lo[0]) - lo[0];
                        const std::int64_t cy = std::max(r.lo[1], lo[1]) - lo[1];
                        const std::int64_t cz = std::max(r.lo[2], lo[2]) - lo[2];
                        s.found.push_back(
                            static_cast<std::uint64_t>((cz * ny + cy) * nx + cx) << 32 | item);
                    }
                }
            }
        }
    }
    return s.found;
}

void Obstacle::set_triangles(std::vector<std::array<std::uint32_t, 3>> tris, std::size_t vertices) {
    triangles = std::move(tris);
    neighbour.assign(triangles.size(), {no_index, no_index, no_index});
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::pair<std::uint32_t, std::uint32_t>> open;
    for (std::uint32_t t = 0; t < triangles.size(); ++t) {
        for (std::uint32_t k = 0; k < 3; ++k) {
            const std::uint32_t a = triangles[t][k];
            const std::uint32_t b = triangles[t][(k + 1) % 3];
            const auto key = std::minmax(a, b);
            const auto it = open.find(key);
            if (it == open.end()) {
                open.emplace(key, std::pair{t, k});
            } else {
                neighbour[t][k] = it->second.first;
                neighbour[it->second.first][it->second.second] = t;
                open.erase(it);
            }
        }
    }
    face_normal.assign(triangles.size(), Vd{});
    edge_normal.assign(triangles.size(), {});
    vertex_normal.assign(vertices, Vd{});
}

void Obstacle::update_normals() {
    const auto unit = [](Vd v) {
        const double len = length(v);
        return len > 0.0 ? (1.0 / len) * v : Vd{0.0, 1.0, 0.0};
    };
    std::fill(vertex_normal.begin(), vertex_normal.end(), Vd{});
    for (std::size_t t = 0; t < triangles.size(); ++t) {
        const auto& tri = triangles[t];
        const std::array<Vd, 3> p{end[tri[0]], end[tri[1]], end[tri[2]]};
        const Vd n = unit(cross(p[1] - p[0], p[2] - p[0]));
        face_normal[t] = n;
        for (std::size_t k = 0; k < 3; ++k) {
            const Vd u = p[(k + 1) % 3] - p[k];
            const Vd w = p[(k + 2) % 3] - p[k];
            const double lu = length(u);
            const double lw = length(w);
            const double angle = lu > 0.0 && lw > 0.0
                                     ? std::acos(std::clamp(dot(u, w) / (lu * lw), -1.0, 1.0))
                                     : 0.0;
            vertex_normal[tri[k]] = vertex_normal[tri[k]] + angle * n;
        }
    }
    for (Vd& n : vertex_normal) {
        n = unit(n);
    }
    for (std::size_t t = 0; t < triangles.size(); ++t) {
        for (std::size_t k = 0; k < 3; ++k) {
            const std::uint32_t other = neighbour[t][k];
            edge_normal[t][k] =
                other == no_index ? face_normal[t] : unit(face_normal[t] + face_normal[other]);
        }
    }
}

ClothTopology build_cloth_topology(const SimMesh& mesh) {
    ClothTopology topo;
    topo.vertex_owner.assign(mesh.positions.size(), no_index);
    topo.triangle_edges.assign(mesh.triangles.size(), {});
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::uint32_t> index;
    for (std::uint32_t t = 0; t < mesh.triangles.size(); ++t) {
        for (std::uint32_t k = 0; k < 3; ++k) {
            const std::uint32_t a = mesh.triangles[t][k];
            const std::uint32_t b = mesh.triangles[t][(k + 1) % 3];
            if (topo.vertex_owner[a] == no_index) {
                topo.vertex_owner[a] = t;
            }
            const auto key = std::minmax(a, b);
            const auto [it, added] =
                index.emplace(key, static_cast<std::uint32_t>(topo.edges.size()));
            if (added) {
                topo.edges.push_back({key.first, key.second});
                topo.edge_owner.push_back(t);
            }
            topo.triangle_edges[t][k] = it->second;
        }
    }
    return topo;
}

std::vector<std::uint32_t> seam_ids(std::size_t vertices, std::span<const SewingPair> sewing,
                                    const ClothTopology& topo) {
    std::vector<std::uint32_t> parent(vertices);
    std::iota(parent.begin(), parent.end(), 0U);
    const auto root = [&](std::uint32_t v) {
        while (parent[v] != v) {
            parent[v] = parent[parent[v]];
            v = parent[v];
        }
        return v;
    };
    const auto join = [&](std::uint32_t a, std::uint32_t b) {
        const std::uint32_t ra = root(a);
        const std::uint32_t rb = root(b);
        parent[std::max(ra, rb)] = std::min(ra, rb);
    };
    std::vector<std::uint8_t> sewn(vertices, 0);
    for (const SewingPair& p : sewing) {
        sewn[p.a] = 1;
        sewn[p.b] = 1;
        join(p.a, p.b);
    }
    for (const auto& e : topo.edges) {
        if (sewn[e[0]] != 0 && sewn[e[1]] != 0) {
            join(e[0], e[1]);
        }
    }
    std::vector<std::uint32_t> seam(vertices, no_index);
    for (std::uint32_t v = 0; v < vertices; ++v) {
        if (sewn[v] != 0) {
            seam[v] = root(v);
        }
    }
    return seam;
}

void Detector::prepare(std::span<const Vd> x, const std::vector<std::array<std::uint32_t, 3>>& tris,
                       const ClothTopology& topo, const ClothVertexData& data,
                       const Obstacle& obstacle, bool obstacle_moved,
                       const ProximitySettings& settings, unsigned w, unsigned count,
                       const std::function<void()>& sync) {
    if (w == 0) {
        scratch_.resize(count);
        wrong_.resize(x.size());
        triangle_query_.resize(tris.size());
        triangle_boxes_.resize(tris.size());
        edge_query_.resize(topo.edges.size());
        edge_boxes_.resize(topo.edges.size());
        build_obstacle_ = !obstacle.empty() && (obstacle_moved || !obstacle_built_);
        if (build_obstacle_) {
            obstacle_boxes_.resize(obstacle.triangles.size());
        }
    }
    sync();
    for (auto& r : scratch_[w].records) {
        r.clear();
    }
    for (std::size_t f = tris.size() * w / count; f < tris.size() * (w + 1) / count; ++f) {
        const auto& t = tris[f];
        triangle_query_[f] = std::max({data.query[t[0]], data.query[t[1]], data.query[t[2]]});
        triangle_boxes_[f] = box_of({x[t[0]], x[t[1]], x[t[2]]}, triangle_query_[f]);
    }
    const std::size_t m = topo.edges.size();
    for (std::size_t e = m * w / count; e < m * (w + 1) / count; ++e) {
        const auto& ed = topo.edges[e];
        edge_query_[e] = std::max(data.query[ed[0]], data.query[ed[1]]);
        edge_boxes_[e] = box_of({x[ed[0]], x[ed[1]]}, edge_query_[e]);
    }
    if (build_obstacle_) {
        const std::size_t k = obstacle.triangles.size();
        for (std::size_t f = k * w / count; f < k * (w + 1) / count; ++f) {
            const auto& t = obstacle.triangles[f];
            obstacle_boxes_[f] =
                box_of({obstacle.end[t[0]], obstacle.end[t[1]], obstacle.end[t[2]]}, 0.0);
        }
    }
    sync();
    if (w == 0) {
        // Cell size: the mean cloth edge or the mean triangle query radius, whichever is larger,
        // so a triangle and its query box span a few cells. Summed in order.
        double edge_sum = 0.0;
        for (const auto& e : topo.edges) {
            edge_sum += length(x[e[1]] - x[e[0]]);
        }
        double query_sum = 0.0;
        for (const double q : triangle_query_) {
            query_sum += q;
        }
        cell_ = std::max({m == 0 ? 0.01 : edge_sum / static_cast<double>(m),
                          tris.empty() ? 0.0 : query_sum / static_cast<double>(tris.size()), 1e-3});
        if (build_obstacle_) {
            double obstacle_edges = 0.0;
            for (const auto& t : obstacle.triangles) {
                obstacle_edges += length(obstacle.end[t[1]] - obstacle.end[t[0]]);
            }
            obstacle_cell_ = std::max(obstacle_edges / obstacle.triangles.size(), 1e-3);
        }
    }
    sync();
    triangles_.build(triangle_boxes_, cell_, w, count, sync);
    if (settings.self) {
        edges_.build(edge_boxes_, cell_, w, count, sync);
    }
    if (build_obstacle_) {
        obstacle_.build(obstacle_boxes_, obstacle_cell_, w, count, sync);
    }
    if (w == 0) {
        obstacle_built_ = !obstacle.empty() && (obstacle_built_ || build_obstacle_);
    }
}

// Calls consider(item) for the items found, nearest box first, until the next box is farther than
// within(): those beyond cannot be nearer than what was found.
template <typename W, typename F>
void nearest_first(const HashGrid& grid, std::span<const std::uint64_t> found, Vd p,
                   std::vector<std::pair<double, std::uint32_t>>& nearest, W&& within,
                   F&& consider) {
    nearest.clear();
    for (const std::uint64_t key : found) {
        const auto item = static_cast<std::uint32_t>(key);
        nearest.emplace_back(grid.gap(p, item), item);
    }
    std::sort(nearest.begin(), nearest.end());
    for (const auto& [gap, item] : nearest) {
        if (gap > within()) {
            break;
        }
        consider(item);
    }
}

void Detector::detect(std::span<const Vd> x, const std::vector<std::array<std::uint32_t, 3>>& tris,
                      const ClothTopology& topo, const ClothVertexData& data,
                      const Obstacle& obstacle, bool obstacle_moved,
                      const ProximitySettings& settings, unsigned w, unsigned count,
                      const std::function<void()>& sync, Proximity& out) {
    const std::size_t n = x.size();
    prepare(x, tris, topo, data, obstacle, obstacle_moved, settings, w, count, sync);
    sync();
    const auto mean = [&](std::span<const double> values, const std::array<std::uint32_t, 3>& t) {
        return (values[t[0]] + values[t[1]] + values[t[2]]) / 3.0;
    };
    // Vertices of one seam meet along it: no pair between them, whichever is sewn to which.
    const auto same_node = [&](std::uint32_t a, std::uint32_t b) {
        return data.node[a] == data.node[b] ||
               (data.seam[a] != no_index && data.seam[a] == data.seam[b]);
    };

    // Vertex-triangle and vertex-obstacle pairs, vertex by vertex.
    {
        Scratch& s = scratch_[w];
        const std::size_t v0 = n * w / count;
        const std::size_t v1 = n * (w + 1) / count;
        for (std::size_t vi = v0; vi < v1; ++vi) {
            const auto i = static_cast<std::uint32_t>(vi);
            const Vd p = x[i];
            const double q = data.query[i];
            wrong_[i] = 0;
            if (settings.self) {
                const std::size_t first = s.records[0].size();
                s.hits.clear();
                for (const std::uint64_t key : triangles_.query(box_of({p}, q), s.cloth)) {
                    const auto f = static_cast<std::uint32_t>(key);
                    const auto& t = tris[f];
                    if (same_node(i, t[0]) || same_node(i, t[1]) || same_node(i, t[2])) {
                        continue;
                    }
                    const TrianglePoint c = closest_on_triangle(p, x[t[0]], x[t[1]], x[t[2]]);
                    const Vd on = c.w[0] * x[t[0]] + c.w[1] * x[t[1]] + c.w[2] * x[t[2]];
                    const double d = length(p - on);
                    if (!(d < q + triangle_query_[f])) {
                        continue;
                    }
                    Hit& hit = s.hits.emplace_back();
                    hit.key = key;
                    Record& r = hit.record;
                    r.distance = d;
                    r.pair.kind = PairKind::vf;
                    r.pair.v = {i, t[0], t[1], t[2]};
                    const auto feature = static_cast<std::size_t>(c.feature);
                    r.keep = feature == 0 ||
                             (feature <= 3 &&
                              topo.edge_owner[topo.triangle_edges[f][feature - 1]] == f) ||
                             (feature >= 4 && topo.vertex_owner[t[feature - 4]] == f);
                    r.pair.radius = std::max(0.5 * (data.thickness[i] + mean(data.thickness, t)),
                                             settings.min_contact);
                    r.pair.mu = 0.5 * (data.friction_cloth[i] + mean(data.friction_cloth, t));
                    if (data.layer[i] != data.layer[t[0]]) {
                        // One-sided between layers (ADR 0008).
                        r.pair.side = data.layer[i] > data.layer[t[0]] ? 1 : -1;
                        r.pair.depth = settings.depth_layer;
                        hit.side =
                            r.pair.side * dot(p - on, cross(x[t[1]] - x[t[0]], x[t[2]] - x[t[0]]));
                    }
                }
                // In the per-cell table's order, so the first of equally near triangles wins.
                triangles_.order(s.cloth, std::span<Hit>(s.hits),
                                 [](Hit& h) -> std::uint64_t& { return h.key; });
                std::sort(s.hits.begin(), s.hits.end(),
                          [](const Hit& a, const Hit& b) { return a.key < b.key; });
                double nearest_other = infinity; // the nearest triangle of another layer
                double nearest_side = 1.0;
                for (const Hit& hit : s.hits) {
                    if (hit.record.pair.side != 0 && hit.record.distance < nearest_other) {
                        nearest_other = hit.record.distance;
                        nearest_side = hit.side;
                    }
                    s.records[0].push_back(hit.record);
                }
                // A vertex on the wrong side of the nearest other layer must be free to cross
                // back: its pairs with other layers do not limit its bound, and edges through it
                // make no pairs with other layers.
                if (nearest_side < 0.0) {
                    wrong_[i] = 1;
                    for (std::size_t k = first; k < s.records[0].size(); ++k) {
                        if (s.records[0][k].pair.side != 0) {
                            s.records[0][k].distance = infinity;
                        }
                    }
                }
            }
            if (!obstacle.empty()) {
                // The query radius covers a move relative to the rest of the cloth; the body
                // stands apart from that, so its reach adds the vertex's own predicted move.
                const double reach =
                    q + settings.depth_obstacle +
                    (data.predicted.empty() ? 0.0 : 3.0 * length(data.predicted[i]));
                double best = infinity;
                std::uint32_t best_f = no_index;
                // The nearest triangle sighted, the lowest-numbered of equally near ones, in any
                // order.
                const auto consider = [&](std::uint32_t f) {
                    const auto& t = obstacle.triangles[f];
                    const TrianglePoint c = closest_on_triangle(
                        p, obstacle.end[t[0]], obstacle.end[t[1]], obstacle.end[t[2]]);
                    const Vd on = c.w[0] * obstacle.end[t[0]] + c.w[1] * obstacle.end[t[1]] +
                                  c.w[2] * obstacle.end[t[2]];
                    const double d = length(p - on);
                    if (d < best || (d == best && f < best_f)) {
                        best = d;
                        best_f = f;
                    }
                };
                // Near triangles first: one with no cell within `near` of p is farther than that,
                // so the whole reach is searched only when none nearer turns up.
                const double near = std::min(reach, 2.0 * obstacle_cell_);
                nearest_first(
                    obstacle_, obstacle_.query(box_of({p}, near), s.obstacle), p, s.nearest,
                    [&] { return best; }, consider);
                const Box all = box_of({p}, reach);
                if (best < near - 1e-6 * obstacle_cell_) {
                    obstacle_.region(all, s.obstacle);
                } else {
                    nearest_first(
                        obstacle_, obstacle_.query(all, s.obstacle), p, s.nearest,
                        [&] { return best; }, consider);
                }
                // A triangle sighted only through a collision has no cell in the query, so it
                // cannot be nearer than one found nearer than that, and one beyond the reach
                // makes no pair: only where the query's cells end within the reach (by rounding)
                // are the collisions looked through.
                const auto within = [&] { return std::min(best, reach); };
                if (!(within() < obstacle_.outside(p, s.obstacle))) {
                    obstacle_.colliding(s.obstacle, p, within, consider);
                }
                if (best_f != no_index && best < reach) {
                    Record r;
                    r.pair.kind = PairKind::vb;
                    r.pair.v = {i, no_index, no_index, no_index};
                    r.pair.obstacle = best_f;
                    r.pair.radius = std::max(data.thickness[i], settings.min_contact);
                    r.pair.depth = settings.depth_obstacle;
                    r.pair.mu = data.friction_body[i];
                    r.distance = infinity;
                    r.keep = true;
                    s.records[0].push_back(r);
                }
            }
        }
    }
    // Edge-edge pairs, each once, from its lower-numbered edge, once every vertex's side is known.
    sync();
    if (settings.self) {
        const std::size_t m = topo.edges.size();
        {
            Scratch& s = scratch_[w];
            for (std::size_t e1 = m * w / count; e1 < m * (w + 1) / count; ++e1) {
                const auto& a = topo.edges[e1];
                s.hits.clear();
                for (const std::uint64_t key :
                     edges_.query(box_of({x[a[0]], x[a[1]]}, edge_query_[e1]), s.cloth,
                                  static_cast<std::uint32_t>(e1 + 1))) {
                    const auto e2 = static_cast<std::uint32_t>(key);
                    {
                        const auto& b = topo.edges[e2];
                        if (same_node(a[0], b[0]) || same_node(a[0], b[1]) ||
                            same_node(a[1], b[0]) || same_node(a[1], b[1])) {
                            continue;
                        }
                        if (data.layer[a[0]] != data.layer[b[0]] &&
                            (wrong_[a[0]] != 0 || wrong_[a[1]] != 0 || wrong_[b[0]] != 0 ||
                             wrong_[b[1]] != 0)) {
                            continue;
                        }
                        const SegmentPoints sp =
                            closest_on_segments(x[a[0]], x[a[1]], x[b[0]], x[b[1]]);
                        const Vd pa = x[a[0]] + sp.s * (x[a[1]] - x[a[0]]);
                        const Vd pb = x[b[0]] + sp.t * (x[b[1]] - x[b[0]]);
                        const double d = length(pa - pb);
                        if (!(d < edge_query_[e1] + edge_query_[e2])) {
                            continue;
                        }
                        Hit& hit = s.hits.emplace_back();
                        hit.key = key;
                        Record& r = hit.record;
                        r.distance = d;
                        r.pair.kind = PairKind::ee;
                        r.pair.v = {a[0], a[1], b[0], b[1]};
                        r.keep = sp.s > 0.0 && sp.s < 1.0 && sp.t > 0.0 && sp.t < 1.0;
                        const double ta = 0.5 * (data.thickness[a[0]] + data.thickness[a[1]]);
                        const double tb = 0.5 * (data.thickness[b[0]] + data.thickness[b[1]]);
                        r.pair.radius = std::max(0.5 * (ta + tb), settings.min_contact);
                        r.pair.mu = 0.25 * (data.friction_cloth[a[0]] + data.friction_cloth[a[1]] +
                                            data.friction_cloth[b[0]] + data.friction_cloth[b[1]]);
                    }
                }
                // In the per-cell table's order.
                edges_.order(s.cloth, std::span<Hit>(s.hits),
                             [](Hit& h) -> std::uint64_t& { return h.key; });
                std::sort(s.hits.begin(), s.hits.end(),
                          [](const Hit& x, const Hit& y) { return x.key < y.key; });
                for (const Hit& hit : s.hits) {
                    s.records[1].push_back(hit.record);
                }
            }
        }
    }
    // Obstacle vertices through cloth triangles, vertex by vertex.
    if (!obstacle.empty()) {
        const std::size_t m = obstacle.end.size();
        {
            Scratch& s = scratch_[w];
            for (std::size_t qi = m * w / count; qi < m * (w + 1) / count; ++qi) {
                const Vd q = obstacle.end[qi];
                const Vd normal = obstacle.vertex_normal[qi];
                double best = infinity;
                std::uint32_t best_f = no_index;
                double best_signed = 0.0;
                // The nearest triangle sighted, the lowest-numbered of equally near ones, in any
                // order.
                const auto consider = [&](std::uint32_t f) {
                    const auto& t = tris[f];
                    const TrianglePoint c = closest_on_triangle(q, x[t[0]], x[t[1]], x[t[2]]);
                    const Vd on = c.w[0] * x[t[0]] + c.w[1] * x[t[1]] + c.w[2] * x[t[2]];
                    const double d = length(on - q);
                    if (d < best || (d == best && f < best_f)) {
                        best = d;
                        best_f = f;
                        best_signed = dot(on - q, normal) >= 0.0 ? d : -d;
                    }
                };
                nearest_first(
                    triangles_,
                    triangles_.query(box_of({q}, settings.depth_obstacle_face), s.cloth), q,
                    s.nearest, [&] { return best; }, consider);
                // As for the body above: a triangle sighted only through a collision is farther
                // than the query's cells reach.
                if (!(best < triangles_.outside(q, s.cloth))) {
                    triangles_.colliding(s.cloth, q, [&] { return best; }, consider);
                }
                if (best_f == no_index || !(best_signed > -settings.depth_obstacle_face) ||
                    !(best_signed < triangle_query_[best_f])) {
                    continue;
                }
                const auto& t = tris[best_f];
                Record r;
                r.pair.kind = PairKind::bf;
                r.pair.v = {t[0], t[1], t[2], no_index};
                r.pair.obstacle = static_cast<std::uint32_t>(qi);
                r.pair.radius = std::max(mean(data.thickness, t), settings.min_contact);
                r.pair.depth = settings.depth_obstacle_face;
                r.pair.mu = mean(data.friction_body, t);
                r.distance = infinity;
                r.keep = true;
                s.records[2].push_back(r);
            }
        }
    }
    sync();
    finish(n, data, settings, w, count, sync, out);
}

// Bounds and pairs over the records in their order: phase by phase and worker by worker, which
// is the order of the vertices, edges and obstacle vertices whatever the worker count. Every
// worker calls it; the work splits into ranges of that order, and what depends on the order (the
// replaced predictions, the pairs) is done in it.
void Detector::finish(std::size_t n, const ClothVertexData& data, const ProximitySettings& settings,
                      unsigned w, unsigned count, const std::function<void()>& sync,
                      Proximity& out) {
    if (w == 0) {
        segments_.clear();
        segment_start_.assign(1, 0);
        for (std::size_t phase = 0; phase < 3; ++phase) {
            for (Scratch& s : scratch_) {
                segments_.push_back(&s.records[phase]);
                segment_start_.push_back(segment_start_.back() + s.records[phase].size());
            }
        }
        out.reference.resize(n);
        out.bound.resize(n);
        least_.resize(count * n);
        chosen_.resize(segment_start_.back());
        kept_.resize(count);
        kinds_.resize(count);
    }
    sync();
    const std::size_t total = segment_start_.back();
    const std::size_t r0 = total * w / count;
    const std::size_t r1 = total * (w + 1) / count;
    // Calls f(index, record) for the records [first, last) of the order.
    const auto each = [this](std::size_t first, std::size_t last, const auto& f) {
        auto seg = static_cast<std::size_t>(
            std::upper_bound(segment_start_.begin(), segment_start_.end(), first) -
            segment_start_.begin() - 1);
        for (std::size_t r = first; r < last; ++seg) {
            const std::vector<Record>& records = *segments_[seg];
            const std::size_t end = std::min(last, segment_start_[seg + 1]);
            for (; r < end; ++r) {
                f(r, records[r - segment_start_[seg]]);
            }
        }
    };
    const bool predicted = !data.predicted.empty();
    // The largest difference between the reference moves of the pair's two sides: how much the
    // references alone could close its gap. Without predictions every reference is zero.
    const auto spread = [&out, predicted](const ContactPair& p) {
        if (!predicted) {
            return 0.0;
        }
        const std::size_t split = p.kind == PairKind::vf ? 1 : 2;
        double most = 0.0;
        for (std::size_t a = 0; a < split; ++a) {
            for (std::size_t b = split; b < 4; ++b) {
                if (p.v[b] != no_index) {
                    most = std::max(most, length(out.reference[p.v[a]] - out.reference[p.v[b]]));
                }
            }
        }
        return most;
    };
    const auto [v0, v1] = std::pair{n * w / count, n * (w + 1) / count};
    for (std::size_t i = v0; i < v1; ++i) {
        out.reference[i] = predicted ? data.predicted[i] : Vd{};
    }
    sync();
    // Predictions that would close a gap by half or more are replaced by the common move for
    // every vertex of the pair, sweeping the records in order until a sweep replaces none. Only
    // predictions are replaced, so this ends.
    if (predicted) {
        const auto closes = [&](const Record& r) {
            return r.distance < infinity && spread(r.pair) > 0.5 * r.distance;
        };
        // Each record's verdict against the predictions alone.
        each(r0, r1, [&](std::size_t r, const Record& rec) { chosen_[r] = closes(rec) ? 1 : 0; });
        sync();
        if (w == 0) {
            // A record's verdict changes only when one of its vertices has been replaced since
            // it was last judged (at sweep p, record r: time p * total + r; before the sweeps,
            // the verdict above). A record that closed then has every vertex replaced, so judged
            // again it would not; one that did not and whose vertices are unchanged would not
            // either. Judging only the others replaces exactly what full sweeps would.
            constexpr std::uint64_t never = std::numeric_limits<std::uint64_t>::max();
            replaced_at_.assign(n, never);
            bool replaced = true;
            for (std::uint64_t sweep = 0; replaced; ++sweep) {
                replaced = false;
                each(0, total, [&](std::size_t r, const Record& rec) {
                    if (!(rec.distance < infinity)) {
                        return;
                    }
                    const std::uint64_t now = sweep * total + r;
                    bool changed = false;
                    for (const std::uint32_t v : rec.pair.v) {
                        if (v != no_index && replaced_at_[v] != never &&
                            (sweep == 0 || replaced_at_[v] > now - total)) {
                            changed = true;
                        }
                    }
                    const bool close = changed ? closes(rec) : (sweep == 0 && chosen_[r] != 0);
                    if (!close) {
                        return;
                    }
                    for (const std::uint32_t v : rec.pair.v) {
                        if (v != no_index && replaced_at_[v] == never) {
                            out.reference[v] = data.common;
                            replaced_at_[v] = now;
                            replaced = true;
                        }
                    }
                });
            }
        }
        sync();
    }
    // Each vertex of a pair moves at most gamma (distance - spread) from its reference, gamma
    // under one half, so the gap stays open. An undetected pair is at least the two query radii
    // apart, and each of its vertices departs at most 0.4 of its own radius from its reference,
    // which departs from the common move by at most a third of it. Each worker takes the least
    // over its records; the least of those does not depend on how they were split.
    double* least = least_.data() + w * n;
    std::fill(least, least + n, infinity);
    each(r0, r1, [&](std::size_t, const Record& r) {
        if (r.distance < infinity) {
            const double slack = r.distance - spread(r.pair);
            for (const std::uint32_t v : r.pair.v) {
                if (v != no_index) {
                    least[v] = std::min(least[v], slack);
                }
            }
        }
    });
    sync();
    for (std::size_t i = v0; i < v1; ++i) {
        double b = data.query[i];
        for (unsigned k = 0; k < count; ++k) {
            b = std::min(b, least_[k * n + i]);
        }
        out.bound[i] = b * settings.gamma;
    }
    sync();
    // A cloth pair whose gap cannot close to its contact radius within the bounds limits them
    // but is not a contact pair.
    const auto reachable = [&](const Record& r) {
        if (!(r.distance < infinity)) {
            return true;
        }
        const std::size_t split = r.pair.kind == PairKind::vf ? 1 : 2;
        double side_a = 0.0;
        double side_b = 0.0;
        for (std::size_t k = 0; k < 4; ++k) {
            if (r.pair.v[k] != no_index) {
                double& side = k < split ? side_a : side_b;
                side = std::max(side, out.bound[r.pair.v[k]]);
            }
        }
        return r.distance - spread(r.pair) - side_a - side_b < r.pair.radius;
    };
    std::size_t kept = 0;
    each(r0, r1, [&](std::size_t r, const Record& rec) {
        chosen_[r] = rec.keep && reachable(rec) ? 1 : 0;
        kept += chosen_[r];
    });
    kept_[w] = kept;
    sync();
    if (w == 0) {
        std::size_t all = 0;
        for (unsigned k = 0; k < count; ++k) {
            all += std::exchange(kept_[k], all);
        }
        out.pairs.resize(all);
    }
    sync();
    std::array<std::uint32_t, 4> kinds{};
    std::size_t at = kept_[w];
    each(r0, r1, [&](std::size_t r, const Record& rec) {
        if (chosen_[r] != 0) {
            out.pairs[at++] = rec.pair;
            ++kinds[static_cast<std::size_t>(rec.pair.kind)];
        }
    });
    kinds_[w] = kinds;
    sync();
    if (w == 0) {
        out.vf = out.ee = out.vb = out.bf = 0;
        for (unsigned k = 0; k < count; ++k) {
            out.vf += kinds_[k][static_cast<std::size_t>(PairKind::vf)];
            out.ee += kinds_[k][static_cast<std::size_t>(PairKind::ee)];
            out.vb += kinds_[k][static_cast<std::size_t>(PairKind::vb)];
            out.bf += kinds_[k][static_cast<std::size_t>(PairKind::bf)];
        }
        out.offset.assign(n + 1, 0);
        for (const ContactPair& p : out.pairs) {
            for (const std::uint32_t v : p.v) {
                if (v != no_index) {
                    ++out.offset[v + 1];
                }
            }
        }
        for (std::size_t i = 0; i < n; ++i) {
            out.offset[i + 1] += out.offset[i];
        }
        out.incidence.assign(out.offset[n], {});
        std::vector<std::uint32_t> fill(out.offset.begin(), out.offset.end() - 1);
        for (std::uint32_t k = 0; k < out.pairs.size(); ++k) {
            for (std::uint32_t j = 0; j < 4; ++j) {
                const std::uint32_t v = out.pairs[k].v[j];
                if (v != no_index) {
                    out.incidence[fill[v]++] = {k, j};
                }
            }
        }
    }
    sync();
}

} // namespace fuail::sim::detail
