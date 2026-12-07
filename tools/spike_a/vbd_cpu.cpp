#include "vbd_cpu.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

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
        if (settings.jacobi && settings.patch > 0) {
            std::fprintf(stderr, "FAIL: choose Jacobi or patch iterations, not both\n");
            std::abort();
        }
        if (settings.patch > 0) {
            patch_iterations(settings, h);
        } else if (settings.jacobi) {
            jacobi_iterations(settings, h);
        } else {
            gauss_seidel_iterations(settings, h);
        }
        const T keep = T(1) / (T(1) + static_cast<T>(model_.damping) * h);
        for (std::size_t i = 0; i < n; ++i) {
            const V3<T> v_new = (T(1) / h) * (x[i] - prev_[i]);
            a_prev[i] = (T(1) / h) * (v_new - v[i]);
            v[i] = keep * v_new;
        }
    }
}

template <typename T> void CpuVbdT<T>::gauss_seidel_iterations(const StepSettings& settings, T h) {
    auto& x = state_.x;
    const std::size_t n = x.size();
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
}

// Same arithmetic, in the same order, as jacobi.wgsl.
template <typename T> void CpuVbdT<T>::jacobi_iterations(const StepSettings& settings, T h) {
    if (settings.line_search) {
        std::fprintf(stderr, "FAIL: line search is not implemented for Jacobi iterations\n");
        std::abort();
    }
    auto& x = state_.x;
    const std::size_t n = x.size();
    const float rho = settings.chebyshev_rho;
    const T gamma = static_cast<T>(settings.gamma);
    next_.resize(n);
    km2_.resize(n);
    float omega = 1;
    for (int it = 0; it < settings.iterations; ++it) {
        if (rho > 0) {
            omega = chebyshev_omega(it + 1, rho, omega);
        }
        for (std::size_t i = 0; i < n; ++i) {
            const T m = model_.mass[i];
            if (m == 0) {
                next_[i] = x[i];
                continue;
            }
            const T inertia = m / (h * h);
            V3<T> gradient = inertia * (x[i] - target_[i]);
            S3<T> hessian;
            add_diagonal(hessian, inertia);
            accumulate_vertex(model_, x, static_cast<std::uint32_t>(i), gradient, hessian);
            V3<T> d;
            if (!solve(hessian, T(-1) * gradient, d)) {
                d = V3<T>{};
            }
            V3<T> moved = x[i] + gamma * d;
            if (rho > 0) {
                if (it > 0) {
                    moved = static_cast<T>(omega) * (moved - km2_[i]) + km2_[i];
                }
                km2_[i] = x[i];
            }
            next_[i] = moved;
        }
        std::swap(x, next_);
    }
}

// Same arithmetic, in the same order, as patch.wgsl. Patches only read each other's previous
// iterate, so the order in which they are solved does not matter.
template <typename T> void CpuVbdT<T>::patch_iterations(const StepSettings& settings, T h) {
    if (settings.line_search) {
        std::fprintf(stderr, "FAIL: line search is not implemented for patch iterations\n");
        std::abort();
    }
    if (patch_target_ != settings.patch) {
        patches_ = make_patches(model_, settings.patch);
        patch_target_ = settings.patch;
    }
    auto& x = state_.x;
    const std::size_t n = x.size();
    const float rho = settings.chebyshev_rho;
    const T gamma = static_cast<T>(settings.gamma);
    const std::uint32_t colors = patches_.colors;
    next_.resize(n);
    km2_.resize(n);
    work_ = x;
    float omega = 1;
    for (int it = 0; it < settings.iterations; ++it) {
        if (rho > 0) {
            omega = chebyshev_omega(it + 1, rho, omega);
        }
        for (std::uint32_t p = 0; p < patches_.count; ++p) {
            for (std::uint32_t c = 0; c < colors; ++c) {
                const std::uint32_t s = p * colors + c;
                for (std::uint32_t k = patches_.offset[s]; k < patches_.offset[s + 1]; ++k) {
                    const std::uint32_t i = patches_.vertices[k];
                    const T m = model_.mass[i];
                    if (m == 0) {
                        continue;
                    }
                    const T inertia = m / (h * h);
                    V3<T> gradient = inertia * (work_[i] - target_[i]);
                    S3<T> hessian;
                    add_diagonal(hessian, inertia);
                    accumulate_vertex(model_, work_, i, gradient, hessian);
                    V3<T> d;
                    if (solve(hessian, T(-1) * gradient, d)) {
                        work_[i] = work_[i] + gamma * d;
                    }
                }
            }
            // The patch is done: accelerate it, then restore its previous iterate in work_.
            for (std::uint32_t k = patches_.offset[p * colors];
                 k < patches_.offset[(p + 1) * colors]; ++k) {
                const std::uint32_t i = patches_.vertices[k];
                V3<T> moved = work_[i];
                if (model_.mass[i] != 0 && rho > 0) {
                    if (it > 0) {
                        moved = static_cast<T>(omega) * (moved - km2_[i]) + km2_[i];
                    }
                    km2_[i] = x[i];
                }
                next_[i] = moved;
                work_[i] = x[i];
            }
        }
        std::swap(x, next_);
        work_ = x;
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
