#include "vbd_cpu.hpp"

#include <algorithm>

namespace spike {

void CpuVbd::step(const StepSettings& settings) {
    const std::size_t n = model_.vertex_count();
    const float h = settings.frame_dt / static_cast<float>(settings.substeps);
    const Vec3 g{0, 0, -model_.gravity};
    prev_.resize(n);
    target_.resize(n);
    auto& [x, v, a_prev] = state_;
    for (int sub = 0; sub < settings.substeps; ++sub) {
        for (std::size_t i = 0; i < n; ++i) {
            prev_[i] = x[i];
            if (model_.mass[i] == 0) {
                target_[i] = x[i];
                continue;
            }
            target_[i] = x[i] + h * v[i] + (h * h) * g;
            switch (settings.init) {
            case Init::inertia:
                x[i] = target_[i];
                break;
            case Init::previous:
                break;
            case Init::adaptive: {
                // Chen et al. (2024): keep only the part of last step's acceleration that points
                // along gravity, clamped to [0, g].
                const float along = std::clamp(-a_prev[i].z, 0.0F, model_.gravity);
                x[i] = x[i] + h * v[i] + (h * h) * Vec3{0, 0, -along};
                break;
            }
            }
        }
        for (int it = 0; it < settings.iterations; ++it) {
            for (std::size_t c = 0; c + 1 < model_.color_offset.size(); ++c) {
                for (std::uint32_t k = model_.color_offset[c]; k < model_.color_offset[c + 1]; ++k) {
                    const std::uint32_t i = model_.color_vertices[k];
                    const float m = model_.mass[i];
                    if (m == 0) {
                        continue;
                    }
                    const float inertia = m / (h * h);
                    Vec3 gradient = inertia * (x[i] - target_[i]);
                    Sym3 hessian;
                    add_diagonal(hessian, inertia);
                    accumulate_vertex(model_, x, i, gradient, hessian);
                    Vec3 d;
                    if (!solve(hessian, -1.0F * gradient, d)) {
                        continue;
                    }
                    if (!settings.line_search) {
                        x[i] = x[i] + d;
                        continue;
                    }
                    auto local = [&](Vec3 p) {
                        x[i] = p;
                        const Vec3 r = p - target_[i];
                        return vertex_energy(model_, x, i) + 0.5 * inertia * dot(r, r);
                    };
                    const Vec3 start = x[i];
                    const double e0 = local(start);
                    bool moved = false;
                    for (int halving = 0; halving <= 8 && !moved; ++halving) {
                        moved = local(start + d) < e0;
                        d = 0.5F * d;
                    }
                    if (!moved) {
                        x[i] = start;
                    }
                }
            }
        }
        const float keep = 1.0F / (1.0F + model_.damping * h);
        for (std::size_t i = 0; i < n; ++i) {
            const Vec3 v_new = (1.0F / h) * (x[i] - prev_[i]);
            a_prev[i] = (1.0F / h) * (v_new - v[i]);
            v[i] = keep * v_new;
        }
    }
}

float max_speed(const Model& model, const std::vector<Vec3>& v) {
    float best = 0;
    for (std::size_t i = 0; i < v.size(); ++i) {
        if (model.mass[i] > 0) {
            best = std::max(best, length(v[i]));
        }
    }
    return best;
}

float max_edge_strain(const Model& model, const std::vector<Vec3>& x) {
    float best = 0;
    for (const Triangle& t : model.triangles) {
        for (int e = 0; e < 3; ++e) {
            const std::uint32_t a = t.v[e];
            const std::uint32_t b = t.v[(e + 1) % 3];
            const float rest = length(model.rest_positions[a] - model.rest_positions[b]);
            best = std::max(best, length(x[a] - x[b]) / rest - 1.0F);
        }
    }
    return best;
}

float max_penetration(const Model& model, const std::vector<Vec3>& x) {
    float best = 0;
    for (const Vec3& p : x) {
        for (const Sphere& s : model.spheres) {
            best = std::max(best, s.radius - length(p - s.centre));
        }
        for (const Capsule& c : model.capsules) {
            const Vec3 ab = c.b - c.a;
            const float t = std::clamp(dot(p - c.a, ab) / dot(ab, ab), 0.0F, 1.0F);
            best = std::max(best, c.radius - length(p - (c.a + t * ab)));
        }
    }
    return best;
}

bool all_finite(const std::vector<Vec3>& x) {
    return std::all_of(x.begin(), x.end(), [](const Vec3& p) {
        return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
    });
}

} // namespace spike
