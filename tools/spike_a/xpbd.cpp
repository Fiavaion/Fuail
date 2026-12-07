#include "xpbd.hpp"

#include <algorithm>
#include <cstdint>
#include <map>
#include <stdexcept>
#include <utility>

namespace spike {

XpbdModel build_xpbd(const Model& model, const Fabric& fabric) {
    std::vector<XpbdConstraint> list;
    std::map<std::pair<std::uint32_t, std::uint32_t>, bool> seen;
    for (const Triangle& t : model.triangles) {
        for (int e = 0; e < 3; ++e) {
            const auto key = std::minmax(t.v[e], t.v[(e + 1) % 3]);
            if (!seen.emplace(key, true).second) {
                continue;
            }
            const Vec3 d = model.rest_positions[key.second] - model.rest_positions[key.first];
            const bool along_u = std::abs(d.y) < 1e-6F * std::abs(d.x);
            const bool along_v = std::abs(d.x) < 1e-6F * std::abs(d.y);
            const float k = along_u ? fabric.stretch_warp
                            : along_v ? fabric.stretch_weft
                                      : fabric.shear;
            XpbdConstraint c;
            c.v = {key.first, key.second, 0, 0};
            c.rest = length(d);
            c.compliance = 1.0F / k;
            list.push_back(c);
        }
    }
    for (const Hinge& h : model.hinges) {
        XpbdConstraint c;
        c.v = h.v;
        c.compliance = 1.0F / h.k;
        c.hinge = true;
        list.push_back(c);
    }

    // Greedy colouring: constraints sharing a vertex get different colours.
    std::vector<std::uint64_t> used(model.vertex_count(), 0);
    std::vector<int> color(list.size());
    int colors = 0;
    for (std::size_t i = 0; i < list.size(); ++i) {
        const int count = list[i].hinge ? 4 : 2;
        std::uint64_t taken = 0;
        for (int k = 0; k < count; ++k) {
            taken |= used[list[i].v[k]];
        }
        int c = 0;
        while (((taken >> c) & 1U) != 0) {
            ++c;
        }
        if (c >= 64) {
            throw std::runtime_error("XPBD colouring needs more than 64 colours");
        }
        for (int k = 0; k < count; ++k) {
            used[list[i].v[k]] |= std::uint64_t{1} << c;
        }
        color[i] = c;
        colors = std::max(colors, c + 1);
    }
    XpbdModel out;
    out.color_offset.assign(static_cast<std::size_t>(colors) + 1, 0);
    for (int c = 0; c < colors; ++c) {
        for (std::size_t i = 0; i < list.size(); ++i) {
            if (color[i] == c) {
                out.constraints.push_back(list[i]);
            }
        }
        out.color_offset[static_cast<std::size_t>(c) + 1] =
            static_cast<std::uint32_t>(out.constraints.size());
    }
    return out;
}

Vec3 project_colliders(const Model& model, Vec3 x) {
    auto push = [&](Vec3 closest, float radius) {
        const Vec3 d = x - closest;
        const float dist = length(d);
        if (dist < radius && dist > 0) {
            x = closest + (radius / dist) * d;
        }
    };
    for (const Sphere& s : model.spheres) {
        push(s.centre, s.radius + model.thickness);
    }
    for (const Capsule& c : model.capsules) {
        const Vec3 ab = c.b - c.a;
        const float t = std::clamp(dot(x - c.a, ab) / dot(ab, ab), 0.0F, 1.0F);
        push(c.a + t * ab, c.radius + model.thickness);
    }
    return x;
}

void CpuXpbd::step(const StepSettings& settings) {
    const std::size_t n = model_.vertex_count();
    const float h = settings.frame_dt / static_cast<float>(settings.substeps);
    const float keep = 1.0F / (1.0F + model_.damping * h);
    prev_.resize(n);
    lambda_.resize(xpbd_.constraints.size());
    auto& [x, v, a_prev] = state_;
    auto w = [&](std::uint32_t i) { return model_.mass[i] > 0 ? 1.0F / model_.mass[i] : 0.0F; };
    for (int sub = 0; sub < settings.substeps; ++sub) {
        for (std::size_t i = 0; i < n; ++i) {
            prev_[i] = x[i];
            if (model_.mass[i] > 0) {
                v[i] = v[i] + h * Vec3{0, 0, -model_.gravity};
                x[i] = x[i] + h * v[i];
            }
        }
        std::fill(lambda_.begin(), lambda_.end(), 0.0F);
        for (int it = 0; it < settings.iterations; ++it) {
            for (std::size_t k = 0; k < xpbd_.constraints.size(); ++k) {
                const XpbdConstraint& c = xpbd_.constraints[k];
                const float alpha = c.compliance / (h * h);
                if (!c.hinge) {
                    const Vec3 d = x[c.v[0]] - x[c.v[1]];
                    const float len = length(d);
                    const float w0 = w(c.v[0]);
                    const float w1 = w(c.v[1]);
                    if (len <= 0 || w0 + w1 <= 0) {
                        continue;
                    }
                    const Vec3 nrm = (1.0F / len) * d;
                    const float dl = (-(len - c.rest) - alpha * lambda_[k]) / (w0 + w1 + alpha);
                    lambda_[k] += dl;
                    x[c.v[0]] = x[c.v[0]] + (w0 * dl) * nrm;
                    x[c.v[1]] = x[c.v[1]] - (w1 * dl) * nrm;
                    continue;
                }
                std::array<Vec3, 4> g;
                const float theta =
                    hinge_angle({x[c.v[0]], x[c.v[1]], x[c.v[2]], x[c.v[3]]}, &g);
                float denom = alpha;
                for (int j = 0; j < 4; ++j) {
                    denom += w(c.v[j]) * dot(g[j], g[j]);
                }
                if (denom <= 0) {
                    continue;
                }
                const float dl = (-theta - alpha * lambda_[k]) / denom;
                lambda_[k] += dl;
                for (int j = 0; j < 4; ++j) {
                    x[c.v[j]] = x[c.v[j]] + (w(c.v[j]) * dl) * g[j];
                }
            }
            for (std::size_t i = 0; i < n; ++i) {
                if (model_.mass[i] > 0) {
                    x[i] = project_colliders(model_, x[i]);
                }
            }
        }
        for (std::size_t i = 0; i < n; ++i) {
            v[i] = keep * ((1.0F / h) * (x[i] - prev_[i]));
            a_prev[i] = Vec3{};
        }
    }
}

} // namespace spike
