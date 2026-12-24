// The energies of the cloth model (D6, ADR 0004), with each vertex's gradient and Hessian block,
// for the per-vertex solve of Vertex Block Descent. One function per element, written so the GPU
// solver (WGSL, float32) can repeat the same arithmetic. The scalar is a template parameter so the
// unit tests can check every gradient by finite differences in double precision; the CPU solver
// uses double.
#pragma once

#include <fuail/core/sim.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace fuail::sim::detail {

template <typename T>
struct V3 {
    T x = 0;
    T y = 0;
    T z = 0;
};

template <typename T>
V3<T> operator+(V3<T> a, V3<T> b) {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}
template <typename T>
V3<T> operator-(V3<T> a, V3<T> b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}
template <typename T>
V3<T> operator*(T s, V3<T> a) {
    return {s * a.x, s * a.y, s * a.z};
}
template <typename T>
T dot(V3<T> a, V3<T> b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
template <typename T>
V3<T> cross(V3<T> a, V3<T> b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
template <typename T>
T length(V3<T> a) {
    return std::sqrt(dot(a, a));
}

// Symmetric 3x3.
template <typename T>
struct S3 {
    T xx = 0;
    T yy = 0;
    T zz = 0;
    T xy = 0;
    T xz = 0;
    T yz = 0;
};

template <typename T>
void add_outer(S3<T>& h, T s, V3<T> a) {
    h.xx += s * a.x * a.x;
    h.yy += s * a.y * a.y;
    h.zz += s * a.z * a.z;
    h.xy += s * a.x * a.y;
    h.xz += s * a.x * a.z;
    h.yz += s * a.y * a.z;
}
template <typename T>
void add_diagonal(S3<T>& h, T s) {
    h.xx += s;
    h.yy += s;
    h.zz += s;
}
template <typename T>
void add_scaled(S3<T>& h, T s, const S3<T>& o) {
    h.xx += s * o.xx;
    h.yy += s * o.yy;
    h.zz += s * o.zz;
    h.xy += s * o.xy;
    h.xz += s * o.xz;
    h.yz += s * o.yz;
}
template <typename T>
V3<T> mul(const S3<T>& h, V3<T> a) {
    return {h.xx * a.x + h.xy * a.y + h.xz * a.z, h.xy * a.x + h.yy * a.y + h.yz * a.z,
            h.xz * a.x + h.yz * a.y + h.zz * a.z};
}

// Solves h d = f by cofactors. False when h is singular or nearly so.
template <typename T>
bool solve(const S3<T>& h, V3<T> f, V3<T>& d) {
    const T c00 = h.yy * h.zz - h.yz * h.yz;
    const T c01 = h.xz * h.yz - h.xy * h.zz;
    const T c02 = h.xy * h.yz - h.xz * h.yy;
    const T c11 = h.xx * h.zz - h.xz * h.xz;
    const T c12 = h.xy * h.xz - h.xx * h.yz;
    const T c22 = h.xx * h.yy - h.xy * h.xy;
    const T det = h.xx * c00 + h.xy * c01 + h.xz * c02;
    const T scale = std::max({std::abs(h.xx), std::abs(h.yy), std::abs(h.zz)});
    if (!(std::abs(det) > T(1e-12) * scale * scale * scale)) {
        return false;
    }
    const T inv = T(1) / det;
    d = {inv * (c00 * f.x + c01 * f.y + c02 * f.z), inv * (c01 * f.x + c11 * f.y + c12 * f.z),
         inv * (c02 * f.x + c12 * f.y + c22 * f.z)};
    return true;
}

// The gradient and Hessian block of one vertex.
template <typename T>
struct Block {
    V3<T> gradient{};
    S3<T> hessian{};
};

// ---- Membrane (orthotropic, per triangle) ------------------------------------------------------
//
// With f_u and f_v the columns of F (the warp and weft yarns as deformed), the energy is
// area * (0.5 kw (|f_u| - 1)² + 0.5 kf (|f_v| - 1)² + 0.5 ks (f_u . f_v)²): engineering strain
// along each yarn, so a hang test is linear in the load, and the yarn angle for shear. A yarn
// shorter than at rest keeps `compression` of its stiffness.

template <typename T>
struct TriangleFrame {
    V3<T> fu{};
    V3<T> fv{};
    std::array<T, 3> bu{}; // dF/dx_i, warp column
    std::array<T, 3> bv{};
};

template <typename T>
TriangleFrame<T> triangle_frame(const TriangleParams& t, const std::array<V3<T>, 3>& x) {
    TriangleFrame<T> f;
    const T b1u = t.rest[0];
    const T b1v = t.rest[1];
    const T b2u = t.rest[2];
    const T b2v = t.rest[3];
    f.bu = {-b1u - b2u, b1u, b2u};
    f.bv = {-b1v - b2v, b1v, b2v};
    const V3<T> e1 = x[1] - x[0];
    const V3<T> e2 = x[2] - x[0];
    f.fu = b1u * e1 + b2u * e2;
    f.fv = b1v * e1 + b2v * e2;
    return f;
}

template <typename T>
T yarn_stiffness(T stretch, T compression, T lambda) {
    return lambda < T(1) ? stretch * compression : stretch;
}

template <typename T>
double membrane_energy(const TriangleParams& t, const std::array<V3<T>, 3>& x) {
    const TriangleFrame<T> f = triangle_frame(t, x);
    const double lu = length(f.fu);
    const double lv = length(f.fv);
    const double s = dot(f.fu, f.fv);
    const double ku = yarn_stiffness<double>(t.stretch_warp, t.compression, lu);
    const double kv = yarn_stiffness<double>(t.stretch_weft, t.compression, lv);
    return t.area * (0.5 * ku * (lu - 1) * (lu - 1) + 0.5 * kv * (lv - 1) * (lv - 1) +
                     0.5 * static_cast<double>(t.shear) * s * s);
}

// One yarn's share: energy 0.5 k (|f| - 1)² with dF/dx_i = b.
template <typename T>
void add_yarn(T k, T b, V3<T> f, Block<T>& out) {
    const T lambda = length(f);
    if (!(lambda > T(0))) {
        return;
    }
    const V3<T> u = (T(1) / lambda) * f;
    out.gradient = out.gradient + (k * (lambda - T(1)) * b) * u;
    add_outer(out.hessian, k * b * b, u);
    if (lambda > T(1)) { // the tangent stiffness of a yarn in tension; dropped in compression
        const T geometric = k * (lambda - T(1)) / lambda * b * b;
        add_diagonal(out.hessian, geometric);
        add_outer(out.hessian, -geometric, u);
    }
}

// Rayleigh damping (ADR 0004), when dx is given: the force -(beta / h) J^T k J dx of the element's
// Gauss-Newton Hessian J^T k J, with dx the displacement of each of its vertices in this step. J dx
// is the rate at which the element's strains change, so rigid motion is not damped, and nothing is
// at rest. Only the vertex's own block goes into the Hessian, as in the vertex solve. It goes into
// `damping` when given (the solver's line search models it apart from the elastic energy), else
// into `out`.
template <typename T>
void membrane_block(const TriangleParams& t, const std::array<V3<T>, 3>& x, std::uint32_t local,
                    Block<T>& out, const std::array<V3<T>, 3>* dx = nullptr, T beta_over_h = T(0),
                    Block<T>* damping = nullptr) {
    const TriangleFrame<T> f = triangle_frame(t, x);
    const T area = t.area;
    const T bu = f.bu[local];
    const T bv = f.bv[local];
    const T lu = length(f.fu);
    const T lv = length(f.fv);
    const T ku = area * yarn_stiffness<T>(t.stretch_warp, t.compression, lu);
    const T kv = area * yarn_stiffness<T>(t.stretch_weft, t.compression, lv);
    add_yarn(ku, bu, f.fu, out);
    add_yarn(kv, bv, f.fv, out);
    const T ks = area * T(t.shear);
    const T s = dot(f.fu, f.fv);
    const V3<T> ds = bu * f.fv + bv * f.fu;
    out.gradient = out.gradient + (ks * s) * ds;
    add_outer(out.hessian, ks, ds);
    const T geometric = T(2) * ks * s * bu * bv;
    if (geometric > T(0)) {
        add_diagonal(out.hessian, geometric);
    }
    if (dx == nullptr || !(beta_over_h > T(0))) {
        return;
    }
    const std::array<V3<T>, 3>& d = *dx;
    Block<T>& into = damping != nullptr ? *damping : out;
    const V3<T> dfu = f.bu[0] * d[0] + f.bu[1] * d[1] + f.bu[2] * d[2];
    const V3<T> dfv = f.bv[0] * d[0] + f.bv[1] * d[1] + f.bv[2] * d[2];
    if (lu > T(0)) {
        const V3<T> u = (T(1) / lu) * f.fu;
        into.gradient = into.gradient + (beta_over_h * ku * bu * dot(u, dfu)) * u;
        add_outer(into.hessian, beta_over_h * ku * bu * bu, u);
    }
    if (lv > T(0)) {
        const V3<T> v = (T(1) / lv) * f.fv;
        into.gradient = into.gradient + (beta_over_h * kv * bv * dot(v, dfv)) * v;
        add_outer(into.hessian, beta_over_h * kv * bv * bv, v);
    }
    into.gradient = into.gradient + (beta_over_h * ks * (dot(f.fv, dfu) + dot(f.fu, dfv))) * ds;
    add_outer(into.hessian, beta_over_h * ks, ds);
}

// ---- Strain limit (FR-SIM-09) -----------------------------------------------------------------
//
// area * 0.5 k (sigma - limit)² while the largest principal stretch sigma of F exceeds the limit.

template <typename T>
struct PrincipalStretch {
    T sigma = 0;
    V3<T> u{};            // the stretched direction, deformed
    std::array<T, 2> v{}; // the stretched direction, rest (warp, weft)
};

template <typename T>
PrincipalStretch<T> principal_stretch(const TriangleFrame<T>& f) {
    const T a = dot(f.fu, f.fu);
    const T b = dot(f.fu, f.fv);
    const T c = dot(f.fv, f.fv);
    const T half = T(0.5) * (a - c);
    const T lambda = T(0.5) * (a + c) + std::sqrt(half * half + b * b);
    PrincipalStretch<T> p;
    p.sigma = std::sqrt(lambda);
    std::array<T, 2> v = a >= c ? std::array<T, 2>{lambda - c, b} : std::array<T, 2>{b, lambda - a};
    const T norm = std::sqrt(v[0] * v[0] + v[1] * v[1]);
    v = norm > T(0) ? std::array<T, 2>{v[0] / norm, v[1] / norm} : std::array<T, 2>{T(1), T(0)};
    p.v = v;
    p.u = p.sigma > T(0) ? (T(1) / p.sigma) * (v[0] * f.fu + v[1] * f.fv) : V3<T>{};
    return p;
}

template <typename T>
double strain_limit_energy(const TriangleParams& t, const std::array<V3<T>, 3>& x) {
    const PrincipalStretch<T> p = principal_stretch(triangle_frame(t, x));
    const double over = static_cast<double>(p.sigma) - t.strain_limit;
    return over > 0 ? 0.5 * t.area * t.limit_stiffness * over * over : 0.0;
}

template <typename T>
void strain_limit_block(const TriangleParams& t, const std::array<V3<T>, 3>& x, std::uint32_t local,
                        Block<T>& out) {
    const TriangleFrame<T> f = triangle_frame(t, x);
    const PrincipalStretch<T> p = principal_stretch(f);
    const T over = p.sigma - T(t.strain_limit);
    if (!(over > T(0))) {
        return;
    }
    const T k = T(t.area) * T(t.limit_stiffness);
    const T beta = f.bu[local] * p.v[0] + f.bv[local] * p.v[1];
    out.gradient = out.gradient + (k * over * beta) * p.u;
    add_outer(out.hessian, k * beta * beta, p.u);
    // The curvature of sigma, which is positive past the limit: with v2 the rest direction across
    // v, u2 = F v2 / sigma2, beta2 the vertex's share of v2 and n the triangle's normal, the
    // Hessian of sigma in this vertex's position is
    //   (beta2 u + beta u2)(..)^T / (2 (sigma - sigma2)) + (beta2 u - beta u2)(..)^T
    //   / (2 (sigma + sigma2)) + beta^2 n n^T / sigma.
    // sigma - sigma2 is kept above 1% of sigma: where the two stretches meet, the largest of them
    // has a kink and the first term no bound. Without these terms a strip held at its limit by a
    // load fluttered at 4 to 7 mm/s once the yarns gave in compression (FR-SIM-09 scene).
    const std::array<T, 2> v2{-p.v[1], p.v[0]};
    const V3<T> fv2 = v2[0] * f.fu + v2[1] * f.fv;
    const T sigma2 = length(fv2);
    const V3<T> normal = cross(f.fu, f.fv);
    const T normal_length = length(normal);
    if (!(normal_length > T(0))) {
        return;
    }
    const V3<T> n = (T(1) / normal_length) * normal;
    const V3<T> u2 = sigma2 > T(0) ? (T(1) / sigma2) * fv2 : cross(n, p.u);
    const T beta2 = f.bu[local] * v2[0] + f.bv[local] * v2[1];
    const T gap = std::max(p.sigma - sigma2, T(0.01) * p.sigma);
    const T c = k * over;
    add_outer(out.hessian, c / (T(2) * gap), beta2 * p.u + beta * u2);
    add_outer(out.hessian, c / (T(2) * (p.sigma + sigma2)), beta2 * p.u - beta * u2);
    add_outer(out.hessian, c * beta * beta / p.sigma, n);
}

// ---- Bending (per hinge) ----------------------------------------------------------------------

// The dihedral angle of the hinge and, when wanted, its gradient for the four vertices
// (Bridson, Marino and Fedkiw 2003). Zero for a degenerate hinge.
template <typename T>
T hinge_angle(const std::array<V3<T>, 4>& p, std::array<V3<T>, 4>* gradient) {
    const V3<T> e = p[3] - p[2];
    const V3<T> n1 = cross(p[0] - p[2], p[0] - p[3]);
    const V3<T> n2 = cross(p[1] - p[3], p[1] - p[2]);
    const T n1sq = dot(n1, n1);
    const T n2sq = dot(n2, n2);
    const T elen = length(e);
    if (!(n1sq > T(0)) || !(n2sq > T(0)) || !(elen > T(0))) {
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
        const V3<T> g1 = (T(1) / n1sq) * n1;
        const V3<T> g2 = (T(1) / n2sq) * n2;
        (*gradient)[0] = (-elen) * g1;
        (*gradient)[1] = (-elen) * g2;
        (*gradient)[2] =
            T(-1) * ((dot(p[0] - p[3], e) / elen) * g1 + (dot(p[1] - p[3], e) / elen) * g2);
        (*gradient)[3] = (dot(p[0] - p[2], e) / elen) * g1 + (dot(p[1] - p[2], e) / elen) * g2;
    }
    return theta;
}

// The hinge's turn from its rest angle, in [-pi, pi]: the angle wraps at +-pi, so a fold pressed
// near 180 degrees that turns past it is a small turn, not nearly a full one.
template <typename T>
T hinge_turn(T theta, double rest_angle) {
    constexpr T two_pi = T(6.283185307179586);
    const T d = theta - T(rest_angle);
    return d - two_pi * std::round(d / two_pi);
}

template <typename T>
double hinge_energy(const HingeParams& h, const std::array<V3<T>, 4>& x) {
    const double d = static_cast<double>(hinge_turn<T>(hinge_angle<T>(x, nullptr), h.rest_angle));
    return 0.5 * h.stiffness * (d * d + 0.5 * h.stiffening * d * d * d * d);
}

// `scale` multiplies the stiffness: 0 for a welded hinge whose seam has not closed yet. With dx,
// Rayleigh damping as for the membrane, into `damping` when given.
template <typename T>
void hinge_block(const HingeParams& h, const std::array<V3<T>, 4>& x, std::uint32_t local, T scale,
                 Block<T>& out, const std::array<V3<T>, 4>* dx = nullptr, T beta_over_h = T(0),
                 Block<T>* damping = nullptr) {
    std::array<V3<T>, 4> g;
    const T d = hinge_turn(hinge_angle(x, &g), h.rest_angle);
    const T k = scale * T(h.stiffness);
    const T s = h.stiffening;
    const T tangent = k * (T(1) + T(3) * s * d * d);
    const V3<T> gi = g[local];
    out.gradient = out.gradient + (k * (d + s * d * d * d)) * gi;
    add_outer(out.hessian, tangent, gi);
    if (dx == nullptr || !(beta_over_h > T(0))) {
        return;
    }
    const std::array<V3<T>, 4>& m = *dx;
    Block<T>& into = damping != nullptr ? *damping : out;
    const T rate = dot(g[0], m[0]) + dot(g[1], m[1]) + dot(g[2], m[2]) + dot(g[3], m[3]);
    into.gradient = into.gradient + (beta_over_h * tangent * rate) * gi;
    add_outer(into.hessian, beta_over_h * tangent, gi);
}

// ---- Springs -----------------------------------------------------------------------------------
//
// 0.5 k (|R| - L)² with R = sum_j c_j x_j - target: a sewing pair (c = 1, -1), a pin (barycentric
// weights, a world target) or a tack (the weights of one point, minus those of the other), all
// with rest length L = 0; or an elastic link (c = 1, -1) with its rest length (FR-SEW-08).

template <typename T>
double spring_energy(T k, V3<T> residual, T rest = T(0)) {
    if (rest == T(0)) {
        return 0.5 * static_cast<double>(k) * static_cast<double>(dot(residual, residual));
    }
    const double stretch = static_cast<double>(length(residual)) - static_cast<double>(rest);
    return 0.5 * static_cast<double>(k) * stretch * stretch;
}

// The Hessian in R of 0.5 k (|R| - L)² is k (1 - L/|R|) I + k (L/|R|) n n^T, n = R/|R|; the
// first part goes negative while the link is slack (|R| < L), so it is clamped at 0 to keep the
// block positive semi-definite.
template <typename T>
void spring_block(T k, T coefficient, V3<T> residual, Block<T>& out, T rest = T(0)) {
    if (rest == T(0)) {
        out.gradient = out.gradient + (k * coefficient) * residual;
        add_diagonal(out.hessian, k * coefficient * coefficient);
        return;
    }
    const T len = length(residual);
    if (!(len > T(0))) {
        return;
    }
    const V3<T> n = (T(1) / len) * residual;
    const T c2 = coefficient * coefficient;
    out.gradient = out.gradient + (k * coefficient * (len - rest)) * n;
    const T iso = k * std::max(T(1) - rest / len, T(0));
    add_diagonal(out.hessian, c2 * iso);
    add_outer(out.hessian, c2 * (k - iso), n);
}

// An open sewing pair: 0.5 k |R|² up to the reach g = f / k, then k g (|R| - g/2), pulling with at
// most the force f. Past the reach the Hessian is k (g/|R|) (I - n n^T), n = R/|R|: positive
// semi-definite, nothing along n. A closed pair passes f = infinity.
template <typename T>
double sewing_energy(T k, T f, V3<T> residual) {
    const double len2 = static_cast<double>(dot(residual, residual));
    const double reach = static_cast<double>(f) / static_cast<double>(k);
    if (len2 <= reach * reach) {
        return 0.5 * static_cast<double>(k) * len2;
    }
    return static_cast<double>(f) * (std::sqrt(len2) - 0.5 * reach);
}

template <typename T>
void sewing_block(T k, T f, T coefficient, V3<T> residual, Block<T>& out) {
    const T len = length(residual);
    const T reach = f / k;
    if (len <= reach) {
        spring_block(k, coefficient, residual, out);
        return;
    }
    const V3<T> n = (T(1) / len) * residual;
    const T c2 = coefficient * coefficient;
    out.gradient = out.gradient + (f * coefficient) * n;
    const T iso = f / len;
    add_diagonal(out.hessian, c2 * iso);
    add_outer(out.hessian, -c2 * iso, n);
}

// ---- Contact with a collider -------------------------------------------------------------------
//
// 0.5 k (thickness - phi)² while the vertex is closer to the collider than its thickness, phi the
// collider's signed distance at the vertex and g its gradient. The Hessian block is the
// Gauss-Newton k g g^T: the curvature term -k (thickness - phi) grad² phi is left out, so the
// block stays positive semi-definite.

template <typename T>
double contact_energy(T phi, T thickness, T k) {
    const double depth = static_cast<double>(thickness) - static_cast<double>(phi);
    return depth > 0 ? 0.5 * static_cast<double>(k) * depth * depth : 0.0;
}

template <typename T>
void contact_block(T phi, V3<T> g, T thickness, T k, Block<T>& out) {
    const T depth = thickness - phi;
    if (!(depth > T(0))) {
        return;
    }
    out.gradient = out.gradient - (k * depth) * g;
    add_outer(out.hessian, k, g);
}

// ---- Friction against a collider ---------------------------------------------------------------
//
// Lagged, linearised Coulomb friction (IPC, Li et al. 2020, as in VBD): with the normal force
// lambda and the unit normal n held from the start of the iteration, u = (I - n n^T) dx the
// vertex's sliding over the step and eps = eps_v h, the potential is mu lambda f0(|u|), where
// f0(y) = y² / eps - y³ / (3 eps²) + eps / 3 below eps and y above. Its force has magnitude
// mu lambda f1(|u|), f1(y) = 2 y / eps - y² / eps² below eps and 1 above: static friction up to
// mu lambda while the vertex slides slower than eps_v, kinetic friction mu lambda beyond. The
// Hessian block is mu lambda f1(y) / y (I - n n^T), positive semi-definite.

template <typename T>
V3<T> tangential(V3<T> n, V3<T> dx) {
    return dx - dot(n, dx) * n;
}

template <typename T>
double friction_energy(T mu_lambda, V3<T> n, V3<T> dx, T eps) {
    if (!(mu_lambda > T(0))) {
        return 0.0;
    }
    const double y = static_cast<double>(length(tangential(n, dx)));
    const double e = static_cast<double>(eps);
    const double f0 = y < e ? y * y / e - y * y * y / (3.0 * e * e) + e / 3.0 : y;
    return static_cast<double>(mu_lambda) * f0;
}

// mu lambda f1(y) / y, the factor of the force -c u and of the Hessian c (I - n n^T).
template <typename T>
T friction_factor(T mu_lambda, V3<T> n, V3<T> dx, T eps) {
    const T y = length(tangential(n, dx));
    return y < eps ? mu_lambda * (T(2) / eps - y / (eps * eps)) : mu_lambda / y;
}

template <typename T>
void friction_block(T mu_lambda, V3<T> n, V3<T> dx, T eps, Block<T>& out) {
    if (!(mu_lambda > T(0))) {
        return;
    }
    const T c = friction_factor(mu_lambda, n, dx, eps);
    out.gradient = out.gradient + c * tangential(n, dx);
    add_diagonal(out.hessian, c);
    add_outer(out.hessian, -c, n);
}

// ---- Damping -----------------------------------------------------------------------------------

inline constexpr float air_density_kg_m3 = 1.2F;

// Quadratic air drag on a triangle's normal velocity, 0.5 rho C A |v_n| v_n, shared equally by its
// vertices, with |v_n| and the normal taken at the start of the step so it is linear in the new
// position: the force on a vertex is -(c / h) n n^T dx.
template <typename T>
T drag_coefficient(const TriangleParams& t, T air_damping, const std::array<V3<T>, 3>& x_start,
                   const std::array<V3<T>, 3>& v_start, V3<T>& normal) {
    const V3<T> n = cross(x_start[1] - x_start[0], x_start[2] - x_start[0]);
    const T len = length(n);
    if (!(len > T(0))) {
        return 0;
    }
    normal = (T(1) / len) * n;
    const V3<T> v = (T(1) / T(3)) * (v_start[0] + v_start[1] + v_start[2]);
    const T vn = std::abs(dot(v, normal));
    return T(0.5) * T(air_density_kg_m3) * air_damping * T(t.drag) * T(t.area) * vn / T(3);
}

} // namespace fuail::sim::detail
