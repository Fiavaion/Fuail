#include "vbd_cpu.hpp"

#include <algorithm>

namespace spike {

template <typename T>
CpuVbdT<T>::CpuVbdT(const Model& model) : model_(model) {
    const State initial = initial_state(model);
    for (const Vec3& p : initial.x) {
        state_.x.push_back(convert<T>(p));
    }
    state_.v.assign(initial.v.size(), V3<T>{});
    for (const Vec3& a : initial.a_prev) {
        state_.a_prev.push_back(convert<T>(a));
    }
}

template <typename T> void CpuVbdT<T>::step(const StepSettings& settings) {
    const std::size_t n = model_.vertex_count();
    const T h = static_cast<T>(settings.frame_dt) / static_cast<T>(settings.substeps);
    const V3<T> g{0, 0, -static_cast<T>(model_.gravity)};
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
                const T along = std::clamp(-a_prev[i].z, T(0), static_cast<T>(model_.gravity));
                x[i] = x[i] + h * v[i] + (h * h) * V3<T>{0, 0, -along};
                break;
            }
            }
        }
        const float rho = settings.chebyshev_rho;
        if (rho > 0) {
            km1_ = x;
            km2_.resize(n);
        }
        float omega = 1;
        for (int it = 0; it < settings.iterations; ++it) {
            for (std::size_t c = 0; c + 1 < model_.color_offset.size(); ++c) {
                for (std::uint32_t k = model_.color_offset[c]; k < model_.color_offset[c + 1]; ++k) {
                    const std::uint32_t i = model_.color_vertices[k];
                    const T m = model_.mass[i];
                    if (m == 0) {
                        continue;
                    }
                    const T inertia = m / (h * h);
                    V3<T> gradient = inertia * (x[i] - target_[i]);
                    S3<T> hessian;
                    add_diagonal(hessian, inertia);
                    accumulate_vertex(model_, x, i, gradient, hessian);
                    V3<T> d;
                    if (!solve(hessian, T(-1) * gradient, d)) {
                        continue;
                    }
                    if (!settings.line_search) {
                        x[i] = x[i] + d;
                        continue;
                    }
                    auto local = [&](V3<T> p) {
                        x[i] = p;
                        const V3<T> r = p - target_[i];
                        return vertex_energy(model_, x, i) + 0.5 * inertia * dot(r, r);
                    };
                    const V3<T> start = x[i];
                    const double e0 = local(start);
                    bool moved = false;
                    for (int halving = 0; halving <= 8 && !moved; ++halving) {
                        moved = local(start + d) < e0;
                        d = T(0.5) * d;
                    }
                    if (!moved) {
                        x[i] = start;
                    }
                }
            }
            if (rho > 0) {
                omega = chebyshev_omega(it + 1, rho, omega);
                for (std::size_t i = 0; i < n; ++i) {
                    if (model_.mass[i] == 0) {
                        continue;
                    }
                    const V3<T> accelerated = it == 0 ? x[i] : omega * (x[i] - km2_[i]) + km2_[i];
                    km2_[i] = km1_[i];
                    km1_[i] = accelerated;
                    x[i] = accelerated;
                }
            }
        }
        const T keep = T(1) / (T(1) + static_cast<T>(model_.damping) * h);
        for (std::size_t i = 0; i < n; ++i) {
            const V3<T> v_new = (T(1) / h) * (x[i] - prev_[i]);
            a_prev[i] = (T(1) / h) * (v_new - v[i]);
            v[i] = keep * v_new;
        }
    }
}

template class CpuVbdT<float>;
template class CpuVbdT<double>;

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
