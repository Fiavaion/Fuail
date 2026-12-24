// Fit maps (FR-VIS-03): see fuail/core/fit.hpp.
#include "../sim/elements.hpp"

#include <fuail/core/fit.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <thread>
#include <vector>

namespace fuail::fit {

namespace {

using V = sim::detail::V3<double>;

V to_v(sim::Vec3f p) {
    return {p.x, p.y, p.z};
}

} // namespace

std::vector<float> triangle_stretch_percent(const sim::SimMesh& mesh,
                                            const sim::ElementParams& params,
                                            std::span<const sim::Vec3f> positions) {
    std::vector<float> out(mesh.triangles.size(), 0.0F);
    for (std::size_t t = 0; t < mesh.triangles.size(); ++t) {
        const auto& tri = mesh.triangles[t];
        const std::array<V, 3> x{to_v(positions[tri[0]]), to_v(positions[tri[1]]),
                                 to_v(positions[tri[2]])};
        const auto frame = sim::detail::triangle_frame(params.triangles[t], x);
        out[t] = static_cast<float>(100.0 * (sim::detail::principal_stretch(frame).sigma - 1.0));
    }
    return out;
}

std::vector<float> vertex_pressure_kpa(const sim::Model& model,
                                       std::span<const sim::Vec3f> positions,
                                       const sim::ColliderSet& colliders,
                                       const sim::BodyDistance* body,
                                       const sim::StepSettings& step) {
    const sim::SimMesh& mesh = model.mesh;
    std::vector<double> area(positions.size(), 0.0);
    for (std::size_t t = 0; t < mesh.triangles.size(); ++t) {
        for (const std::uint32_t v : mesh.triangles[t]) {
            area[v] += model.params.triangles[t].area / 3.0;
        }
    }
    const std::vector<sim::Vec3d> support = sim::static_support(model, positions, step);
    std::vector<float> out(positions.size(), 0.0F);
    const auto press = [&](std::size_t v) {
        const V x = to_v(positions[v]);
        const double t = model.params.vertices[v].thickness;
        // The nearest collider in touch, by its gap beyond the contact distance, and its normal.
        double nearest = std::numeric_limits<double>::infinity();
        V normal{};
        const auto touch = [&](double distance, double reach, V n) {
            const double gap = distance - reach;
            if (distance < 2.0 * reach && gap < nearest) {
                nearest = gap;
                normal = n;
            }
        };
        for (const sim::Plane& p : colliders.planes) {
            const V n{p.normal.x, p.normal.y, p.normal.z};
            touch(sim::detail::dot(n, x) - p.offset, t, n);
        }
        for (const sim::Sphere& s : colliders.spheres) {
            const V r{x.x - s.centre.x, x.y - s.centre.y, x.z - s.centre.z};
            const double len = sim::detail::length(r);
            if (len > 0.0) {
                touch(len - s.radius, t, (1.0 / len) * r);
            }
        }
        if (body != nullptr) {
            const sim::Vec3d w{x.x, x.y, x.z};
            const double d = body->signed_distance(w);
            const sim::Vec3d c = body->closest_point(w);
            const V away{w.x - c.x, w.y - c.y, w.z - c.z};
            const double len = sim::detail::length(away);
            if (len > 0.0) {
                touch(d, std::max(t, static_cast<double>(step.min_contact_distance)),
                      ((d < 0.0 ? -1.0 : 1.0) / len) * away);
            }
        }
        const V f{support[v].x, support[v].y, support[v].z};
        const double push = sim::detail::dot(f, normal);
        if (area[v] > 0.0 && push > 0.0) {
            out[v] = static_cast<float>(1e-3 * push / area[v]); // Pa to kPa
        }
    };
    // Each vertex stands alone, and the exact distance to the body is slow: share them out.
    const std::size_t threads = std::max(1U, std::thread::hardware_concurrency());
    std::vector<std::thread> workers;
    workers.reserve(threads);
    for (std::size_t w = 0; w < threads; ++w) {
        workers.emplace_back([&, w] {
            for (std::size_t v = w; v < positions.size(); v += threads) {
                press(v);
            }
        });
    }
    for (std::thread& w : workers) {
        w.join();
    }
    return out;
}

} // namespace fuail::fit
