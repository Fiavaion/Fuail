// The GPU cloth solver (D5, ADR 0004, NFR-QUAL-04): the CPU solver's algorithm (cpu_vbd.cpp) in
// float32, in the garment-local frame. Every energy, gradient and Hessian block repeats
// elements.hpp and body.hpp line for line. The host (gpu_solver.cpp) records one compute pass per
// frame; per substep:
//   start_energy, start_choose,
//   per iteration: rigid_gather, rigid_solve, rigid_energy, rigid_apply, rigid_move, one
//                  colour_solve per colour, chebyshev (but after the last iteration),
//   finish (the last Chebyshev step and the next substep's predict), latch;
// with one predict before the first substep.
// Line searches compare energy differences summed term by term, not two sums: in float32 the
// difference of two sums over a body or a vertex's elements is lost in their rounding.
//
// Positions are kept as two parts (Pos): h on a grid of 2^-20 m and the rest l. Contact needs
// it: under its own weight a vertex rests 10 to 50 nm into a collider at the default contact
// stiffness, less than a float32 step of a position 0.5 m from the origin, and friction is
// lagged from that depth. Plane and sphere distances are summed exactly from 12-bit halves
// (exact_add), the body grid's within-cell offset from whole grid steps, so the depth is resolved
// to about 1e-12 m (planes, spheres) and 5e-10 m (the body grid). Elastic energies use h + l
// rounded to float32, as before.

const NONE: u32 = 0xffffffffu;
const WG: u32 = 64u;
// A vertex step shorter than 10 µm is taken whole (cpu_vbd.cpp, whole_step_m), squared.
const WHOLE_STEP2: f32 = 1e-10;
const CLOSED_DISTANCE: f32 = 1e-4; // m (sim.hpp, closed_distance_m)
const AIR_DENSITY: f32 = 1.2;      // kg/m³ (elements.hpp)
const LINE_SEARCH: u32 = 8u;       // attempts, halving the step each time

struct Globals {
    g_h: vec4<f32>,       // gravity xyz (m/s²), substep h (s)
    misc: vec4<f32>,      // velocity keep factor, contact stiffness (N/m), friction eps (m), air damping
    sew: vec4<f32>,       // sewing stiffness, closed stiffness (N/m), -, -
    counts: vec4<u32>,    // vertices, sewing pairs, bodies, chunks
    colliders: vec4<u32>, // planes, spheres, grid (1 when there is one), iterations
    tb0: vec4<u32>,       // Topo bases: triangles, hinges, vertices, sewing pairs
    tb1: vec4<u32>,       // springs, terms, incidence offsets, incidence entries
    tb2: vec4<u32>,       // node offsets, node vertices, colour nodes, bodies
    tb3: vec4<u32>,       // body vertices, body items, chunks, body vertex count
    grid_o: vec4<f32>,    // grid origin (garment-local, m), spacing (m)
    grid_n: vec4<u32>,    // grid samples along x, y, z
    work: vec4<u32>,      // W: body states; F: changes, closed flags; -
}

@group(0) @binding(0) var<uniform> G: Globals;
@group(0) @binding(1) var<uniform> Colour: vec4<u32>; // first entry in the colour's node list, count
@group(0) @binding(2) var<uniform> Iter: vec4<u32>;   // iteration, omega (f32 bits), accelerate, record speed
// Per vertex, n each: x, x at the substep start, v, inertial target y, Chebyshev x(k-1) and
// x(k-2), and the lagged friction (unit normal, mu * normal force).
@group(0) @binding(3) var<storage, read_write> S: array<vec4<f32>>;
// The topology and the element parameters (f32 as bits); layouts in gpu_solver.cpp.
@group(0) @binding(4) var<storage, read> T: array<u32>;
// Planes (unit normal, offset) then spheres (centre, radius), garment-local.
@group(0) @binding(5) var<storage, read> C: array<vec4<f32>>;
@group(0) @binding(6) var<storage, read> D: array<f32>; // the body's distance grid, x fastest
// Per chunk, 27 partial sums (rigid step) at 0; per body, 12 floats of state from G.work.x:
// centre of mass xyz, mass, translation xyz, ok, rotation xyz, -.
@group(0) @binding(7) var<storage, read_write> W: array<f32>;
// [0] the fastest speed of the frame (f32 bits); from G.work.y the largest move of each iteration
// (f32 bits, for the Chebyshev guard); from G.work.z a flag per sewing pair, 1 once closed.
@group(0) @binding(8) var<storage, read_write> F: array<atomic<u32>>;

// ---- State and topology access ------------------------------------------------------------------

const Q: f32 = 1048576.0;            // 2^20, grid steps per metre of a position's h
const IQ: f32 = 9.5367431640625e-7;  // 2^-20 m
const V28: f32 = 3.7252902984619141e-9; // 2^-28, m² per unit of sphere_distance's sums

struct Pos {
    h: vec3<f32>, // on the 2^-20 m grid while |h| < 8 m
    l: vec3<f32>, // the rest
}

fn nv() -> u32 { return G.counts.x; }
// State arrays (n each, in S): 0, 1 x; 2, 3 x at the substep start; 4 v; 5 the inertial target y;
// 6, 7 and 8, 9 Chebyshev x(k-1) and x(k-2); 10 the lagged friction (unit normal, mu * force).
fn pos(k: u32, i: u32) -> Pos { return Pos(S[k * nv() + i].xyz, S[(k + 1u) * nv() + i].xyz); }
fn put(k: u32, i: u32, p: Pos) {
    S[k * nv() + i] = vec4<f32>(p.h, 0.0);
    S[(k + 1u) * nv() + i] = vec4<f32>(p.l, 0.0);
}
fn rounded(p: Pos) -> vec3<f32> { return p.h + p.l; }
// a - b, keeping the precision of both parts.
fn diff(a: Pos, b: Pos) -> vec3<f32> { return (a.h - b.h) + (a.l - b.l); }
// The same position with l in [0, 2^-20): every operation is exact while |h| < 8 m.
fn normal_form(p: Pos) -> Pos {
    let h = p.h + floor(p.l * Q) * IQ;
    return Pos(h, p.l - (h - p.h));
}
fn moved(p: Pos, d: vec3<f32>) -> Pos { return Pos(p.h, p.l + d); }

fn xp(i: u32) -> Pos { return pos(0u, i); }
fn xv(i: u32) -> vec3<f32> { return rounded(xp(i)); }
fn prevp(i: u32) -> Pos { return pos(2u, i); }
fn prev(i: u32) -> vec3<f32> { return rounded(prevp(i)); }
fn vel(i: u32) -> vec3<f32> { return S[4u * nv() + i].xyz; }
fn yv(i: u32) -> vec3<f32> { return S[5u * nv() + i].xyz; }
fn km1p(i: u32) -> Pos { return pos(6u, i); }
fn km2p(i: u32) -> Pos { return pos(8u, i); }
fn fric(i: u32) -> vec4<f32> { return S[10u * nv() + i]; }
fn set_x(i: u32, p: Pos) { put(0u, i, normal_form(p)); }

fn tf(k: u32) -> f32 { return bitcast<f32>(T[k]); }

// Vertex record: mass, thickness, friction, frozen, body, node.
fn vbase(i: u32) -> u32 { return G.tb0.z + 8u * i; }
fn mass(i: u32) -> f32 { return tf(vbase(i)); }
fn thickness(i: u32) -> f32 { return tf(vbase(i) + 1u); }
fn friction_mu(i: u32) -> f32 { return tf(vbase(i) + 2u); }
fn frozen(i: u32) -> bool { return T[vbase(i) + 3u] != 0u; }
fn body_of(i: u32) -> u32 { return T[vbase(i) + 4u]; }
fn node_of(i: u32) -> u32 { return T[vbase(i) + 5u]; }

// Triangle record (16 words): v0 v1 v2 drag | rest[4] | area warp weft shear |
// compression limit limit_stiffness damping.
fn tbase(t: u32) -> u32 { return G.tb0.x + 16u * t; }
// Hinge record (10 words): v0 v1 v2 v3 | seam pair 0, 1 | stiffness stiffening rest damping.
fn hbase(h: u32) -> u32 { return G.tb0.y + 10u * h; }
// Sewing pair (3 words): a b welded. Spring (6 words): first term, count, stiffness, target xyz.
// Term (2 words): vertex, coefficient.
fn sbase(p: u32) -> u32 { return G.tb0.w + 3u * p; }
fn spbase(s: u32) -> u32 { return G.tb1.x + 6u * s; }
fn term_vertex(k: u32) -> u32 { return T[G.tb1.y + 2u * k]; }
fn term_coef(k: u32) -> f32 { return tf(G.tb1.y + 2u * k + 1u); }

fn closed(p: u32) -> bool { return atomicLoad(&F[G.work.z + p]) != 0u; }

fn hinge_scale(hb: u32) -> f32 {
    for (var k = 0u; k < 2u; k++) {
        let p = T[hb + 4u + k];
        if (p != NONE && !closed(p)) {
            return 0.0;
        }
    }
    return 1.0;
}

fn sewing_stiffness(p: u32) -> f32 { return select(G.sew.x, G.sew.y, closed(p)); }

// ---- Small linear algebra -----------------------------------------------------------------------

fn outer(s: f32, a: vec3<f32>) -> mat3x3<f32> {
    return mat3x3<f32>(s * a.x * a, s * a.y * a, s * a.z * a);
}

fn diag(s: f32) -> mat3x3<f32> {
    return mat3x3<f32>(s, 0.0, 0.0, 0.0, s, 0.0, 0.0, 0.0, s);
}

// Solves h d = f by cofactors (elements.hpp, solve); w = 0 when h is singular or nearly so.
fn solve3(h: mat3x3<f32>, f: vec3<f32>) -> vec4<f32> {
    let hxx = h[0].x;
    let hyy = h[1].y;
    let hzz = h[2].z;
    let hxy = h[0].y;
    let hxz = h[0].z;
    let hyz = h[1].z;
    let c00 = hyy * hzz - hyz * hyz;
    let c01 = hxz * hyz - hxy * hzz;
    let c02 = hxy * hyz - hxz * hyy;
    let c11 = hxx * hzz - hxz * hxz;
    let c12 = hxy * hxz - hxx * hyz;
    let c22 = hxx * hyy - hxy * hxy;
    let det = hxx * c00 + hxy * c01 + hxz * c02;
    let scale = max(abs(hxx), max(abs(hyy), abs(hzz)));
    if (!(abs(det) > 1e-12 * scale * scale * scale)) {
        return vec4<f32>(0.0);
    }
    let inv = 1.0 / det;
    return vec4<f32>(inv * (c00 * f.x + c01 * f.y + c02 * f.z),
                     inv * (c01 * f.x + c11 * f.y + c12 * f.z),
                     inv * (c02 * f.x + c12 * f.y + c22 * f.z), 1.0);
}

// ---- Element energies (elements.hpp) --------------------------------------------------------------

struct Frame {
    fu: vec3<f32>,
    fv: vec3<f32>,
}

fn tri_frame(tb: u32, x0: vec3<f32>, x1: vec3<f32>, x2: vec3<f32>) -> Frame {
    let e1 = x1 - x0;
    let e2 = x2 - x0;
    return Frame(tf(tb + 4u) * e1 + tf(tb + 6u) * e2, tf(tb + 5u) * e1 + tf(tb + 7u) * e2);
}

fn yarn_stiffness(stretch: f32, compression: f32, lambda: f32) -> f32 {
    return select(stretch, stretch * compression, lambda < 1.0);
}

struct Principal {
    sigma: f32,
    u: vec3<f32>,
    v: vec2<f32>,
}

fn principal_stretch(f: Frame) -> Principal {
    let a = dot(f.fu, f.fu);
    let b = dot(f.fu, f.fv);
    let c = dot(f.fv, f.fv);
    let half = 0.5 * (a - c);
    let lambda = 0.5 * (a + c) + sqrt(half * half + b * b);
    var p: Principal;
    p.sigma = sqrt(lambda);
    var v = select(vec2<f32>(b, lambda - a), vec2<f32>(lambda - c, b), a >= c);
    let norm = sqrt(v.x * v.x + v.y * v.y);
    v = select(vec2<f32>(1.0, 0.0), v / norm, norm > 0.0);
    p.v = v;
    p.u = select(vec3<f32>(0.0), (1.0 / p.sigma) * (v.x * f.fu + v.y * f.fv), p.sigma > 0.0);
    return p;
}

// Membrane and strain limit of the triangle at tb.
fn triangle_energy(tb: u32, x0: vec3<f32>, x1: vec3<f32>, x2: vec3<f32>) -> f32 {
    let f = tri_frame(tb, x0, x1, x2);
    let lu = length(f.fu);
    let lv = length(f.fv);
    let s = dot(f.fu, f.fv);
    let ku = yarn_stiffness(tf(tb + 9u), tf(tb + 12u), lu);
    let kv = yarn_stiffness(tf(tb + 10u), tf(tb + 12u), lv);
    let area = tf(tb + 8u);
    var e = area * (0.5 * ku * (lu - 1.0) * (lu - 1.0) + 0.5 * kv * (lv - 1.0) * (lv - 1.0) +
                     0.5 * tf(tb + 11u) * s * s);
    let over = principal_stretch(f).sigma - tf(tb + 13u);
    if (over > 0.0) {
        e += 0.5 * area * tf(tb + 14u) * over * over;
    }
    return e;
}

struct Angle {
    theta: f32,
    ok: bool,
    g0: vec3<f32>,
    g1: vec3<f32>,
    g2: vec3<f32>,
    g3: vec3<f32>,
}

// The dihedral angle and its gradient (Bridson, Marino and Fedkiw 2003); ok = false (and zero)
// for a degenerate hinge.
fn hinge_angle(p0: vec3<f32>, p1: vec3<f32>, p2: vec3<f32>, p3: vec3<f32>) -> Angle {
    var a: Angle;
    a.theta = 0.0;
    a.ok = false;
    let e = p3 - p2;
    let n1 = cross(p0 - p2, p0 - p3);
    let n2 = cross(p1 - p3, p1 - p2);
    let n1sq = dot(n1, n1);
    let n2sq = dot(n2, n2);
    let elen = length(e);
    if (!(n1sq > 0.0) || !(n2sq > 0.0) || !(elen > 0.0)) {
        return a;
    }
    let m1 = (1.0 / sqrt(n1sq)) * n1;
    let m2 = (1.0 / sqrt(n2sq)) * n2;
    a.theta = atan2(dot(cross(m1, m2), (1.0 / elen) * e), dot(m1, m2));
    a.ok = true;
    let g1 = (1.0 / n1sq) * n1;
    let g2 = (1.0 / n2sq) * n2;
    a.g0 = (-elen) * g1;
    a.g1 = (-elen) * g2;
    a.g2 = -1.0 * ((dot(p0 - p3, e) / elen) * g1 + (dot(p1 - p3, e) / elen) * g2);
    a.g3 = (dot(p0 - p2, e) / elen) * g1 + (dot(p1 - p2, e) / elen) * g2;
    return a;
}

fn hinge_energy(hb: u32, p0: vec3<f32>, p1: vec3<f32>, p2: vec3<f32>, p3: vec3<f32>) -> f32 {
    let d = hinge_angle(p0, p1, p2, p3).theta - tf(hb + 8u);
    return 0.5 * tf(hb + 6u) * (d * d + 0.5 * tf(hb + 7u) * d * d * d * d);
}

fn tangential(n: vec3<f32>, dx: vec3<f32>) -> vec3<f32> { return dx - dot(n, dx) * n; }

fn friction_energy(mu_lambda: f32, n: vec3<f32>, dx: vec3<f32>, eps: f32) -> f32 {
    if (!(mu_lambda > 0.0)) {
        return 0.0;
    }
    let y = length(tangential(n, dx));
    let f0 = select(y, y * y / eps - y * y * y / (3.0 * eps * eps) + eps / 3.0, y < eps);
    return mu_lambda * f0;
}

fn friction_factor(mu_lambda: f32, n: vec3<f32>, dx: vec3<f32>, eps: f32) -> f32 {
    let y = length(tangential(n, dx));
    return select(mu_lambda / y, mu_lambda * (2.0 / eps - y / (eps * eps)), y < eps);
}

// ---- Colliders (sim.hpp, body.hpp) --------------------------------------------------------------

// Contact distances are refined to full precision within this distance of a collider (m).
const REFINE: f32 = 0.01;

// An exact sum of floats: whole parts in exact_i, fractions in exact_f.
var<private> exact_i: i32;
var<private> exact_f: f32;

fn exact_add(v: f32) {
    let w = floor(v);
    exact_i += i32(w);
    exact_f += v - w;
}

// a as hi + lo with at most 12 significant bits each, so that a product of two halves is exact.
fn halves(a: f32) -> vec2<f32> {
    let hi = bitcast<f32>(bitcast<u32>(a) & 0xfffff000u);
    return vec2<f32>(hi, a - hi);
}

// dot(n, p) - offset for a normal-form p with |p.h| < 8 m.
fn plane_distance(n: vec3<f32>, offset: f32, p: Pos) -> f32 {
    exact_i = 0;
    exact_f = 0.0;
    for (var k = 0u; k < 3u; k++) {
        let m = p.h[k] * Q; // whole grid steps, |m| < 2^23
        let m1 = floor(m / 4096.0);
        let m2 = m - m1 * 4096.0;
        let nh = halves(n[k]);
        exact_add(nh.x * m1 * 4096.0);
        exact_add(nh.y * m1 * 4096.0);
        exact_add(nh.x * m2);
        exact_add(nh.y * m2);
    }
    exact_add(-offset * Q);
    return (f32(exact_i) + (exact_f + dot(n, p.l) * Q)) * IQ;
}

// |p - c| - r for a normal-form p, from |p - c|² - r² summed exactly in units of 2^-28 m² and
// divided by |p - c| + r; for |p - c| < 1.9 m and r < 1.9 m.
fn sphere_distance(c: vec3<f32>, r: f32, p: Pos, len: f32) -> f32 {
    exact_i = 0;
    exact_f = 0.0;
    for (var k = 0u; k < 3u; k++) {
        let cm = c[k] * Q;
        let cw = floor(cm);
        let dm = p.h[k] * Q - cw;        // whole grid steps, exact
        let dl = p.l[k] * Q - (cm - cw); // the rest, in steps
        let a = floor(dm / 2048.0);
        let b = dm - a * 2048.0;
        exact_add(a * a * 1024.0);
        exact_add(a * b);
        exact_add(b * b / 4096.0);
        exact_f += (2.0 * dm * dl + dl * dl) / 4096.0;
    }
    let rh = halves(r * Q);
    exact_add(-(rh.x * rh.x) / 4096.0);
    exact_add(-(2.0 * rh.x * rh.y) / 4096.0);
    exact_add(-(rh.y * rh.y) / 4096.0);
    return (f32(exact_i) + exact_f) * V28 / (len + r);
}

// The body grid's signed distance and gradient at p (body.hpp, sample). Inside the grid the
// offset within the cell comes from whole grid steps, so it keeps p's precision.
fn grid_sample(p: Pos) -> vec4<f32> {
    let s = G.grid_o.w;
    let n = G.grid_n.xyz;
    let om = G.grid_o.xyz * Q;
    let ow = floor(om);
    let rm = p.h * Q - ow;        // whole steps from the origin
    let rl = p.l * Q - (om - ow); // the rest
    let sq = s * Q;
    let at = (rm + rl) / sq;
    let c = clamp(at, vec3<f32>(0.0), vec3<f32>(n - 1u));
    let cell = min(vec3<u32>(c), n - 2u);
    var t = c - vec3<f32>(cell);
    if (all(at == c) && all(abs(p.h) < vec3<f32>(8.0))) {
        let fc = vec3<f32>(cell);
        let sh = halves(sq);
        t = ((rm - fc * sh.x) + (rl - fc * sh.y)) / sq;
    }
    let sy = n.x;
    let sz = n.x * n.y;
    let base = cell.x + cell.y * sy + cell.z * sz;
    let c000 = D[base];
    let c100 = D[base + 1u];
    let c010 = D[base + sy];
    let c110 = D[base + 1u + sy];
    let c001 = D[base + sz];
    let c101 = D[base + 1u + sz];
    let c011 = D[base + sy + sz];
    let c111 = D[base + 1u + sy + sz];
    let x00 = c000 + t.x * (c100 - c000);
    let x10 = c010 + t.x * (c110 - c010);
    let x01 = c001 + t.x * (c101 - c001);
    let x11 = c011 + t.x * (c111 - c011);
    let y0 = x00 + t.y * (x10 - x00);
    let y1 = x01 + t.y * (x11 - x01);
    var phi = y0 + t.z * (y1 - y0);
    let dx0 = (c100 - c000) + t.y * ((c110 - c010) - (c100 - c000));
    let dx1 = (c101 - c001) + t.y * ((c111 - c011) - (c101 - c001));
    var g = vec3<f32>((dx0 + t.z * (dx1 - dx0)) / s,
                      ((x10 - x00) + t.z * ((x11 - x01) - (x10 - x00))) / s, (y1 - y0) / s);
    let beyond = (at - c) * s;
    let gap = length(beyond);
    if (gap > 0.0) {
        phi += gap;
        g = (1.0 / gap) * beyond;
    }
    return vec4<f32>(g, phi);
}

fn collider_count() -> u32 { return G.colliders.x + G.colliders.y + G.colliders.z; }

// Collider k's gradient (xyz) and signed distance (w) at q; a huge distance when it cannot touch.
fn collider(k: u32, q: Pos) -> vec4<f32> {
    let p = normal_form(q);
    let x = rounded(p);
    let near = all(abs(p.h) < vec3<f32>(8.0));
    if (k < G.colliders.x) {
        let pl = C[k];
        var d = dot(pl.xyz, x) - pl.w;
        if (near && d < REFINE) {
            d = plane_distance(pl.xyz, pl.w, p);
        }
        return vec4<f32>(pl.xyz, d);
    }
    if (k < G.colliders.x + G.colliders.y) {
        let sp = C[k];
        let r = x - sp.xyz;
        let len = length(r);
        if (!(len > 0.0)) {
            return vec4<f32>(0.0, 0.0, 0.0, 3.0e38);
        }
        var d = len - sp.w;
        if (near && d < REFINE && len < 1.9 && sp.w < 1.9) {
            d = sphere_distance(sp.xyz, sp.w, p, len);
        }
        return vec4<f32>((1.0 / len) * r, d);
    }
    return grid_sample(p);
}

// Contact and lagged friction energy of vertex i at p.
fn contact_energy(i: u32, p: Pos) -> f32 {
    let t = thickness(i);
    let k = G.misc.y;
    var e = 0.0;
    for (var c = 0u; c < collider_count(); c++) {
        let depth = t - collider(c, p).w;
        if (depth > 0.0) {
            e += 0.5 * k * depth * depth;
        }
    }
    let fr = fric(i);
    return e + friction_energy(fr.w, fr.xyz, diff(p, prevp(i)), G.misc.z);
}

// ---- Configurations for the body energies ---------------------------------------------------------
//
// start_energy and rigid_energy evaluate every item of body cfg_body at several positions of its
// vertices: cfg_mode 0 is the substep start, x_prev + a h v (x_prev for a frozen vertex); 1 is the
// rigid step, x + a (t + w x (x - c)). A vertex of another body (the far end of a tack) stays
// where it is: x_prev + h v at the start, x in the rigid step. The bodies are solved side by side,
// where the CPU solver takes them in turn and a later body sees an earlier one's choice.

var<private> cfg_mode: u32;
var<private> cfg_a: f32;
var<private> cfg_body: u32;
var<private> rig_t: vec3<f32>;
var<private> rig_w: vec3<f32>;
var<private> rig_c: vec3<f32>;

fn cpp(j: u32) -> Pos {
    if (cfg_mode == 0u) {
        if (frozen(j)) {
            return prevp(j);
        }
        let a = select(1.0, cfg_a, body_of(j) == cfg_body);
        return moved(prevp(j), (a * G.g_h.w) * vel(j));
    }
    let x = xp(j);
    if (body_of(j) != cfg_body) {
        return x;
    }
    return moved(x, cfg_a * (rig_t + cross(rig_w, rounded(x) - rig_c)));
}

fn cp(j: u32) -> vec3<f32> { return rounded(cpp(j)); }

fn spring_residual_cp(s: u32) -> vec3<f32> {
    let b = spbase(s);
    var r = -vec3<f32>(tf(b + 3u), tf(b + 4u), tf(b + 5u));
    for (var l = 0u; l < T[b + 1u]; l++) {
        r += term_coef(T[b] + l) * cp(term_vertex(T[b] + l));
    }
    return r;
}

// An element item's energy at the current configuration. Items: kind << 29 | index, kinds 1
// triangle, 2 hinge, 3 sewing pair, 4 spring (0, a vertex, is handled by item_diffs).
fn element_energy(item: u32) -> f32 {
    let kind = item >> 29u;
    let e = item & 0x1fffffffu;
    if (kind == 1u) {
        let tb = tbase(e);
        return triangle_energy(tb, cp(T[tb]), cp(T[tb + 1u]), cp(T[tb + 2u]));
    }
    if (kind == 2u) {
        let hb = hbase(e);
        return hinge_scale(hb) *
               hinge_energy(hb, cp(T[hb]), cp(T[hb + 1u]), cp(T[hb + 2u]), cp(T[hb + 3u]));
    }
    if (kind == 3u) {
        let sb = sbase(e);
        let r = cp(T[sb]) - cp(T[sb + 1u]);
        return 0.5 * sewing_stiffness(e) * dot(r, r);
    }
    let r = spring_residual_cp(e);
    return 0.5 * tf(spbase(e) + 2u) * dot(r, r);
}

// red[lid][k] = an item's energy at configuration a = 2^-k, less at configuration 0, for k <
// count; the energy at configuration 0 is evaluated once. A vertex item is its inertia, contact and
// friction, with the inertia difference in the form 0.5 m/h² s.(2 r + s), which keeps its precision.
fn item_diffs(item: u32, count: u32, lid: u32) {
    cfg_a = 0.0;
    if ((item >> 29u) == 0u) {
        let i = item & 0x1fffffffu;
        let p0 = cpp(i);
        let r = rounded(p0) - yv(i);
        let c0 = contact_energy(i, p0);
        let h = G.g_h.w;
        let m = mass(i) / (h * h);
        var a = 1.0;
        for (var k = 0u; k < count; k++) {
            cfg_a = a;
            let p1 = cpp(i);
            let s = diff(p1, p0);
            red[lid][k] = 0.5 * m * dot(s, 2.0 * r + s) + contact_energy(i, p1) - c0;
            a *= 0.5;
        }
        return;
    }
    let e0 = element_energy(item);
    var a = 1.0;
    for (var k = 0u; k < count; k++) {
        cfg_a = a;
        red[lid][k] = element_energy(item) - e0;
        a *= 0.5;
    }
}

// ---- Workgroup reductions -------------------------------------------------------------------------

var<workgroup> red: array<array<f32, 27>, 64>;
var<workgroup> shared_choice: vec4<f32>;

// Sums red[0..64][0..count) into red[0] in a fixed order. Call from uniform control flow.
fn reduce(lid: u32, count: u32) {
    for (var stride = WG / 2u; stride > 0u; stride = stride / 2u) {
        workgroupBarrier();
        if (lid < stride) {
            for (var k = 0u; k < count; k++) {
                red[lid][k] += red[lid + stride][k];
            }
        }
    }
    workgroupBarrier();
}

// Chunk c: body, first item, item count.
fn chunk_body(c: u32) -> u32 { return T[G.tb3.z + 4u * c]; }
fn chunk_item(c: u32, lid: u32) -> u32 { return T[G.tb3.y + T[G.tb3.z + 4u * c + 1u] + lid]; }
fn chunk_count(c: u32) -> u32 { return T[G.tb3.z + 4u * c + 2u]; }
// Body record: first item, last item, first chunk, last chunk, first vertex, last vertex, movable.
fn bbase(b: u32) -> u32 { return G.tb2.w + 8u * b; }
// Body state in W: centre of mass, mass, rigid t, ok, rigid w, chosen scale.
fn body_state(b: u32) -> u32 { return G.work.x + 12u * b; }

// Each thread sums its share of body b's chunk partials (count values each) into red[lid].
fn gather_partials(b: u32, lid: u32, count: u32) {
    for (var k = 0u; k < count; k++) {
        red[lid][k] = 0.0;
    }
    let bb = bbase(b);
    for (var c = T[bb + 2u] + lid; c < T[bb + 3u]; c += WG) {
        for (var k = 0u; k < count; k++) {
            red[lid][k] += W[27u * c + k];
        }
    }
}

fn write_partials(chunk: u32, lid: u32, count: u32) {
    if (lid < count) {
        W[27u * chunk + lid] = red[0][lid];
    }
}

// ---- Substep start (cpu_vbd.cpp, choose_start) -----------------------------------------------------

// Vertex i's substep start x_prev and inertial target y. The first substep of a frame runs it as
// predict; every other substep's runs in the finish of the one before.
fn predict_vertex(i: u32) {
    let x = xp(i);
    let h = G.g_h.w;
    put(2u, i, x);
    var y = rounded(x);
    if (!frozen(i)) {
        y = y + h * vel(i) + (h * h) * G.g_h.xyz;
    }
    S[5u * nv() + i] = vec4<f32>(y, 0.0);
}

@compute @workgroup_size(64)
fn predict(@builtin(global_invocation_id) id: vec3<u32>) {
    if (id.x < nv()) {
        predict_vertex(id.x);
    }
}

// Per chunk: the change of each item's energy from x_prev to x_prev + a h v, a = 1, 1/2, 1/4.
@compute @workgroup_size(64)
fn start_energy(@builtin(workgroup_id) wid: vec3<u32>, @builtin(local_invocation_index) lid: u32) {
    let chunk = wid.x;
    // Clears the substep's largest move per iteration (the Chebyshev guard).
    if (chunk == 0u && lid == 0u) {
        for (var k = 0u; k < G.colliders.w; k++) {
            atomicStore(&F[G.work.y + k], 0u);
        }
    }
    cfg_mode = 0u;
    cfg_body = chunk_body(chunk);
    for (var k = 0u; k < 3u; k++) {
        red[lid][k] = 0.0;
    }
    if (lid < chunk_count(chunk)) {
        item_diffs(chunk_item(chunk, lid), 3u, lid);
    }
    reduce(lid, 3u);
    write_partials(chunk, lid, 3u);
}

// Per body: starts it from x_prev + a h v for the first a of 1, 1/2 and 1/4 whose energy is no
// higher than at x_prev, else from x_prev; records its centre of mass, the rigid step's reference.
@compute @workgroup_size(64)
fn start_choose(@builtin(workgroup_id) wid: vec3<u32>, @builtin(local_invocation_index) lid: u32) {
    let b = wid.x;
    gather_partials(b, lid, 3u);
    reduce(lid, 3u);
    if (lid == 0u) {
        var a = 0.0;
        if (red[0][0] <= 0.0) {
            a = 1.0;
        } else if (red[0][1] <= 0.0) {
            a = 0.5;
        } else if (red[0][2] <= 0.0) {
            a = 0.25;
        }
        shared_choice = vec4<f32>(a, 0.0, 0.0, 0.0);
    }
    workgroupBarrier();
    let a = shared_choice.x;
    let h = G.g_h.w;
    let bb = bbase(b);
    var moment = vec4<f32>(0.0);
    for (var k = T[bb + 4u] + lid; k < T[bb + 5u]; k += WG) {
        let i = T[G.tb3.x + k];
        var p = prevp(i);
        if (!frozen(i)) {
            p = moved(p, (a * h) * vel(i));
        }
        p = normal_form(p);
        put(0u, i, p);
        put(6u, i, p);
        let m = mass(i);
        moment += vec4<f32>(m * rounded(p), m);
    }
    red[lid][0] = moment.x;
    red[lid][1] = moment.y;
    red[lid][2] = moment.z;
    red[lid][3] = moment.w;
    reduce(lid, 4u);
    if (lid == 0u) {
        let bs = body_state(b);
        let m = red[0][3];
        let c = select(vec3<f32>(0.0), vec3<f32>(red[0][0], red[0][1], red[0][2]) / m, m > 0.0);
        W[bs] = c.x;
        W[bs + 1u] = c.y;
        W[bs + 2u] = c.z;
        W[bs + 3u] = m;
    }
}

// ---- Rigid step per body (cpu_vbd.cpp, body_step) --------------------------------------------------

var<private> acc: array<f32, 27>; // gradient (6), then the upper triangle of the Hessian (21)

// A point term with weight s and arm q (dx = s t + w x q), gradient f and Hessian
// iso I + nk n n^T adds J^T f and J^T H J.
fn add_point(s: f32, q: vec3<f32>, f: vec3<f32>, iso: f32, nk: f32, n: vec3<f32>) {
    let qf = cross(q, f);
    acc[0] += s * f.x;
    acc[1] += s * f.y;
    acc[2] += s * f.z;
    acc[3] += qf.x;
    acc[4] += qf.y;
    acc[5] += qf.z;
    var col = array<vec3<f32>, 6>(vec3<f32>(s, 0.0, 0.0), vec3<f32>(0.0, s, 0.0),
                                  vec3<f32>(0.0, 0.0, s), cross(vec3<f32>(1.0, 0.0, 0.0), q),
                                  cross(vec3<f32>(0.0, 1.0, 0.0), q),
                                  cross(vec3<f32>(0.0, 0.0, 1.0), q));
    var idx = 6u;
    for (var r = 0u; r < 6u; r++) {
        let hr = iso * col[r] + (nk * dot(n, col[r])) * n;
        for (var k = r; k < 6u; k++) {
            acc[idx] += dot(hr, col[k]);
            idx++;
        }
    }
}

// Vertex i's lagged friction for this iteration (cpu_vbd.cpp, lag_contact).
fn lag_contact(i: u32) {
    var strongest = 0.0;
    var normal = vec3<f32>(0.0);
    let mu = friction_mu(i);
    if (!frozen(i) && mu > 0.0) {
        let t = thickness(i);
        let x = xp(i);
        for (var c = 0u; c < collider_count(); c++) {
            let col = collider(c, x);
            let len = length(col.xyz);
            let force = G.misc.y * (t - col.w) * len;
            if (col.w < t && len > 0.0 && force > strongest) {
                strongest = force;
                normal = (1.0 / len) * col.xyz;
            }
        }
    }
    S[10u * nv() + i] = vec4<f32>(normal, mu * strongest);
}

// Per chunk: every vertex lags its friction; then each vertex and spring of a movable body adds
// its share of the rigid step's gradient and Hessian about the body's reference centre.
@compute @workgroup_size(64)
fn rigid_gather(@builtin(workgroup_id) wid: vec3<u32>, @builtin(local_invocation_index) lid: u32) {
    let chunk = wid.x;
    let b = chunk_body(chunk);
    let bs = body_state(b);
    let c = vec3<f32>(W[bs], W[bs + 1u], W[bs + 2u]);
    let movable = T[bbase(b) + 6u] != 0u && W[bs + 3u] > 0.0;
    for (var k = 0u; k < 27u; k++) {
        acc[k] = 0.0;
    }
    if (lid < chunk_count(chunk)) {
        let item = chunk_item(chunk, lid);
        let kind = item >> 29u;
        let e = item & 0x1fffffffu;
        if (kind == 0u) {
            lag_contact(e);
        }
        if (movable && kind == 0u) {
            let h = G.g_h.w;
            let m = mass(e) / (h * h);
            let x = xv(e);
            let q = x - c;
            add_point(1.0, q, m * (x - yv(e)), m, 0.0, vec3<f32>(0.0));
            let t = thickness(e);
            let kc = G.misc.y;
            for (var k = 0u; k < collider_count(); k++) {
                let col = collider(k, xp(e));
                if (col.w < t) {
                    add_point(1.0, q, (-kc * (t - col.w)) * col.xyz, 0.0, kc, col.xyz);
                }
            }
            let fr = fric(e);
            if (fr.w > 0.0) {
                let dx = diff(xp(e), prevp(e));
                let cf = friction_factor(fr.w, fr.xyz, dx, G.misc.z);
                add_point(1.0, q, cf * tangential(fr.xyz, dx), cf, -cf, fr.xyz);
            }
        } else if (movable && kind == 4u) {
            let sb = spbase(e);
            var s = 0.0;
            var q = vec3<f32>(0.0);
            var r = -vec3<f32>(tf(sb + 3u), tf(sb + 4u), tf(sb + 5u));
            for (var l = 0u; l < T[sb + 1u]; l++) {
                let j = term_vertex(T[sb] + l);
                let coef = term_coef(T[sb] + l);
                r += coef * xv(j);
                if (body_of(j) == b) {
                    s += coef;
                    q += coef * (xv(j) - c);
                }
            }
            let ks = tf(sb + 2u);
            add_point(s, q, ks * r, ks, 0.0, vec3<f32>(0.0));
        }
    }
    for (var k = 0u; k < 27u; k++) {
        red[lid][k] = acc[k];
    }
    reduce(lid, 27u);
    write_partials(chunk, lid, 27u);
}

// Solves a d = g for the 6 x 6 system by Gaussian elimination with partial pivoting
// (cpu_vbd.cpp, solve6); false when it is singular.
var<private> m6: array<array<f32, 6>, 6>;
var<private> g6: array<f32, 6>;
var<private> d6: array<f32, 6>;

fn solve6() -> bool {
    var scale = 0.0;
    for (var r = 0u; r < 6u; r++) {
        scale = max(scale, abs(m6[r][r]));
    }
    for (var col = 0u; col < 6u; col++) {
        var pivot = col;
        for (var r = col + 1u; r < 6u; r++) {
            if (abs(m6[r][col]) > abs(m6[pivot][col])) {
                pivot = r;
            }
        }
        if (!(abs(m6[pivot][col]) > 1e-12 * scale)) {
            return false;
        }
        let row = m6[pivot];
        m6[pivot] = m6[col];
        m6[col] = row;
        let gp = g6[pivot];
        g6[pivot] = g6[col];
        g6[col] = gp;
        for (var r = col + 1u; r < 6u; r++) {
            let f = m6[r][col] / m6[col][col];
            for (var k = col; k < 6u; k++) {
                m6[r][k] -= f * m6[col][k];
            }
            g6[r] -= f * g6[col];
        }
    }
    for (var rr = 6u; rr > 0u; rr--) {
        let r = rr - 1u;
        var sum = g6[r];
        for (var k = r + 1u; k < 6u; k++) {
            sum -= m6[r][k] * d6[k];
        }
        d6[r] = sum / m6[r][r];
    }
    return true;
}

// Per body: sums the partials and solves for the rigid motion (t, w) that minimises the
// quadratic model; ok = 0 for a body that cannot move.
@compute @workgroup_size(64)
fn rigid_solve(@builtin(workgroup_id) wid: vec3<u32>, @builtin(local_invocation_index) lid: u32) {
    let b = wid.x;
    gather_partials(b, lid, 27u);
    reduce(lid, 27u);
    if (lid != 0u) {
        return;
    }
    let bs = body_state(b);
    var ok = T[bbase(b) + 6u] != 0u && W[bs + 3u] > 0.0;
    if (ok) {
        var idx = 6u;
        for (var r = 0u; r < 6u; r++) {
            g6[r] = red[0][r];
            for (var k = r; k < 6u; k++) {
                m6[r][k] = red[0][idx];
                m6[k][r] = red[0][idx];
                idx++;
            }
        }
        ok = solve6();
    }
    W[bs + 4u] = -d6[0];
    W[bs + 5u] = -d6[1];
    W[bs + 6u] = -d6[2];
    W[bs + 7u] = select(0.0, 1.0, ok);
    W[bs + 8u] = -d6[3];
    W[bs + 9u] = -d6[4];
    W[bs + 10u] = -d6[5];
}

fn load_rigid(b: u32) -> bool {
    let bs = body_state(b);
    rig_c = vec3<f32>(W[bs], W[bs + 1u], W[bs + 2u]);
    rig_t = vec3<f32>(W[bs + 4u], W[bs + 5u], W[bs + 6u]);
    rig_w = vec3<f32>(W[bs + 8u], W[bs + 9u], W[bs + 10u]);
    return W[bs + 7u] != 0.0;
}

// Per chunk: the change of each item's energy under the rigid motion scaled by 1, 1/2, ..., 1/128.
@compute @workgroup_size(64)
fn rigid_energy(@builtin(workgroup_id) wid: vec3<u32>, @builtin(local_invocation_index) lid: u32) {
    let chunk = wid.x;
    let b = chunk_body(chunk);
    let ok = load_rigid(b);
    cfg_mode = 1u;
    cfg_body = b;
    for (var k = 0u; k < LINE_SEARCH; k++) {
        red[lid][k] = 0.0;
    }
    if (ok && lid < chunk_count(chunk)) {
        item_diffs(chunk_item(chunk, lid), LINE_SEARCH, lid);
    }
    reduce(lid, LINE_SEARCH);
    write_partials(chunk, lid, LINE_SEARCH);
}

// Per body: records the largest scale of the rigid motion that does not raise its energy (0 for
// none) in W.
@compute @workgroup_size(64)
fn rigid_apply(@builtin(workgroup_id) wid: vec3<u32>, @builtin(local_invocation_index) lid: u32) {
    let b = wid.x;
    gather_partials(b, lid, LINE_SEARCH);
    reduce(lid, LINE_SEARCH);
    if (lid != 0u) {
        return;
    }
    let ok = load_rigid(b);
    var chosen = 0.0;
    var a = 1.0;
    for (var k = 0u; k < LINE_SEARCH; k++) {
        if (red[0][k] <= 0.0) {
            chosen = a;
            break;
        }
        a *= 0.5;
    }
    W[body_state(b) + 11u] = select(0.0, chosen, ok);
}

// Per body vertex: moves it by its body's chosen scale of the rigid motion.
@compute @workgroup_size(64)
fn rigid_move(@builtin(global_invocation_id) id: vec3<u32>) {
    if (id.x >= G.tb3.w) {
        return;
    }
    let i = T[G.tb3.x + id.x];
    let b = body_of(i);
    let a = W[body_state(b) + 11u];
    if (!(a > 0.0)) {
        return;
    }
    load_rigid(b);
    let x = xp(i);
    set_x(i, moved(x, a * (rig_t + cross(rig_w, rounded(x) - rig_c))));
}

// ---- Vertex Block Descent per node (cpu_vbd.cpp, solve_node) ----------------------------------------

// The block of the vertex being solved: elastic (eg, eh) and damping and drag (dg, dh).
var<private> eg: vec3<f32>;
var<private> eh: mat3x3<f32>;
var<private> dg: vec3<f32>;
var<private> dh: mat3x3<f32>;

fn add_yarn(k: f32, b: f32, f: vec3<f32>) {
    let lambda = length(f);
    if (!(lambda > 0.0)) {
        return;
    }
    let u = (1.0 / lambda) * f;
    eg += (k * (lambda - 1.0) * b) * u;
    eh += outer(k * b * b, u);
    if (lambda > 1.0) {
        let geometric = k * (lambda - 1.0) / lambda * b * b;
        eh += diag(geometric) - outer(geometric, u);
    }
}

fn add_triangle(e: u32, local: u32, i: u32) {
    let tb = tbase(e);
    let v0 = T[tb];
    let v1 = T[tb + 1u];
    let v2 = T[tb + 2u];
    let x0 = xv(v0);
    let x1 = xv(v1);
    let x2 = xv(v2);
    let d0 = x0 - prev(v0);
    let d1 = x1 - prev(v1);
    let d2 = x2 - prev(v2);
    let f = tri_frame(tb, x0, x1, x2);
    let area = tf(tb + 8u);
    let b1u = tf(tb + 4u);
    let b1v = tf(tb + 5u);
    let b2u = tf(tb + 6u);
    let b2v = tf(tb + 7u);
    let bu_all = vec3<f32>(-b1u - b2u, b1u, b2u);
    let bv_all = vec3<f32>(-b1v - b2v, b1v, b2v);
    let bu = bu_all[local];
    let bv = bv_all[local];
    let lu = length(f.fu);
    let lv = length(f.fv);
    let compression = tf(tb + 12u);
    let ku = area * yarn_stiffness(tf(tb + 9u), compression, lu);
    let kv = area * yarn_stiffness(tf(tb + 10u), compression, lv);
    add_yarn(ku, bu, f.fu);
    add_yarn(kv, bv, f.fv);
    let ks = area * tf(tb + 11u);
    let s = dot(f.fu, f.fv);
    let ds = bu * f.fv + bv * f.fu;
    eg += (ks * s) * ds;
    eh += outer(ks, ds);
    let geometric = 2.0 * ks * s * bu * bv;
    if (geometric > 0.0) {
        eh += diag(geometric);
    }
    // Rayleigh damping (elements.hpp, membrane_block).
    let h = G.g_h.w;
    let beta = tf(tb + 15u) / h;
    if (beta > 0.0) {
        let dfu = bu_all.x * d0 + bu_all.y * d1 + bu_all.z * d2;
        let dfv = bv_all.x * d0 + bv_all.y * d1 + bv_all.z * d2;
        if (lu > 0.0) {
            let u = (1.0 / lu) * f.fu;
            dg += (beta * ku * bu * dot(u, dfu)) * u;
            dh += outer(beta * ku * bu * bu, u);
        }
        if (lv > 0.0) {
            let v = (1.0 / lv) * f.fv;
            dg += (beta * kv * bv * dot(v, dfv)) * v;
            dh += outer(beta * kv * bv * bv, v);
        }
        dg += (beta * ks * (dot(f.fv, dfu) + dot(f.fu, dfv))) * ds;
        dh += outer(beta * ks, ds);
    }
    // Strain limit (elements.hpp, strain_limit_block).
    let p = principal_stretch(f);
    let over = p.sigma - tf(tb + 13u);
    if (over > 0.0) {
        let k = area * tf(tb + 14u);
        let pb = bu * p.v.x + bv * p.v.y;
        eg += (k * over * pb) * p.u;
        eh += outer(k * pb * pb, p.u);
        // The curvature of sigma past the limit, with sigma - sigma2 kept above 1% of sigma.
        let w = vec2<f32>(-p.v.y, p.v.x);
        let fw = w.x * f.fu + w.y * f.fv;
        let sigma2 = length(fw);
        let nn = cross(f.fu, f.fv);
        let nl = length(nn);
        if (nl > 0.0) {
            let nu = (1.0 / nl) * nn;
            let u2 = select(cross(nu, p.u), (1.0 / sigma2) * fw, sigma2 > 0.0);
            let pb2 = bu * w.x + bv * w.y;
            let gap = max(p.sigma - sigma2, 0.01 * p.sigma);
            let c = k * over;
            eh += outer(c / (2.0 * gap), pb2 * p.u + pb * u2);
            eh += outer(c / (2.0 * (p.sigma + sigma2)), pb2 * p.u - pb * u2);
            eh += outer(c * pb * pb / p.sigma, nu);
        }
    }
    // Air drag on the normal velocity (elements.hpp, drag_coefficient).
    let p0 = prev(v0);
    let n = cross(prev(v1) - p0, prev(v2) - p0);
    let len = length(n);
    if (len > 0.0) {
        let normal = (1.0 / len) * n;
        let v = (1.0 / 3.0) * (vel(v0) + vel(v1) + vel(v2));
        let vn = abs(dot(v, normal));
        let c = 0.5 * AIR_DENSITY * G.misc.w * bitcast<f32>(T[tb + 3u]) * area * vn / 3.0;
        if (c > 0.0) {
            let dx = xv(i) - prev(i);
            dg += ((c / h) * dot(normal, dx)) * normal;
            dh += outer(c / h, normal);
        }
    }
}

fn add_hinge(e: u32, local: u32) {
    let hb = hbase(e);
    let scale = hinge_scale(hb);
    if (scale == 0.0) {
        return;
    }
    var v = array<u32, 4>(T[hb], T[hb + 1u], T[hb + 2u], T[hb + 3u]);
    let a = hinge_angle(xv(v[0]), xv(v[1]), xv(v[2]), xv(v[3]));
    if (!a.ok) {
        // A degenerate hinge has no gradient (elements.hpp, hinge_angle): it adds nothing.
        return;
    }
    var g = array<vec3<f32>, 4>(a.g0, a.g1, a.g2, a.g3);
    let d = a.theta - tf(hb + 8u);
    let k = scale * tf(hb + 6u);
    let s = tf(hb + 7u);
    let tangent = k * (1.0 + 3.0 * s * d * d);
    let gi = g[local];
    eg += (k * (d + s * d * d * d)) * gi;
    eh += outer(tangent, gi);
    let beta = tf(hb + 9u) / G.g_h.w;
    if (beta > 0.0) {
        var rate = 0.0;
        for (var j = 0u; j < 4u; j++) {
            rate += dot(g[j], xv(v[j]) - prev(v[j]));
        }
        dg += (beta * tangent * rate) * gi;
        dh += outer(beta * tangent, gi);
    }
}

fn add_spring(k: f32, coefficient: f32, residual: vec3<f32>) {
    eg += (k * coefficient) * residual;
    eh += diag(k * coefficient * coefficient);
}

fn spring_residual(s: u32) -> vec3<f32> {
    let b = spbase(s);
    var r = -vec3<f32>(tf(b + 3u), tf(b + 4u), tf(b + 5u));
    for (var l = 0u; l < T[b + 1u]; l++) {
        r += term_coef(T[b] + l) * xv(term_vertex(T[b] + l));
    }
    return r;
}

// Incidence entry: element << 5 | kind << 3 | local; kinds 0 triangle, 1 hinge, 2 sewing, 3 spring.
fn incidence(k: u32) -> u32 { return T[G.tb1.w + k]; }

// Adds every element's block at vertex i (cpu_vbd.cpp, accumulate): elastic to (eg, eh), damping
// and drag to (dg, dh); sewing springs only when asked.
fn accumulate(i: u32, with_sewing: bool) {
    for (var k = T[G.tb1.z + i]; k < T[G.tb1.z + i + 1u]; k++) {
        let packed = incidence(k);
        let e = packed >> 5u;
        let kind = (packed >> 3u) & 3u;
        let local = packed & 7u;
        switch kind {
            case 0u: {
                add_triangle(e, local, i);
            }
            case 1u: {
                add_hinge(e, local);
            }
            case 2u: {
                if (with_sewing) {
                    let sb = sbase(e);
                    add_spring(sewing_stiffness(e), select(-1.0, 1.0, local == 0u),
                               xv(T[sb]) - xv(T[sb + 1u]));
                }
            }
            default: {
                let sb = spbase(e);
                add_spring(tf(sb + 2u), term_coef(T[sb] + local), spring_residual(e));
            }
        }
    }
    let x = xp(i);
    let t = thickness(i);
    let kc = G.misc.y;
    for (var c = 0u; c < collider_count(); c++) {
        let col = collider(c, x);
        let depth = t - col.w;
        if (depth > 0.0) {
            eg -= (kc * depth) * col.xyz;
            eh += outer(kc, col.xyz);
        }
    }
    let fr = fric(i);
    if (fr.w > 0.0) {
        let dx = diff(x, prevp(i));
        let cf = friction_factor(fr.w, fr.xyz, dx, G.misc.z);
        eg += cf * tangential(fr.xyz, dx);
        eh += diag(cf) - outer(cf, fr.xyz);
    }
}

// The trial move of the line search: mv_s for vertex mv_vertex, or for every vertex of node mv_node.
var<private> mv_node: u32;
var<private> mv_vertex: u32;
var<private> mv_s: vec3<f32>;

fn moving(j: u32) -> bool {
    return j == mv_vertex || (mv_node != NONE && node_of(j) == mv_node);
}

fn tp(j: u32) -> vec3<f32> {
    if (moving(j)) {
        return xv(j) + mv_s;
    }
    return xv(j);
}

fn tpp(j: u32) -> Pos {
    if (moving(j)) {
        return moved(xp(j), mv_s);
    }
    return xp(j);
}

// The change of vertex i's share of the incremental potential under the trial move
// (cpu_vbd.cpp, energy): its inertia, contact and friction, and every element it belongs to.
fn vertex_energy_diff(i: u32, with_sewing: bool) -> f32 {
    let h = G.g_h.w;
    let x = xv(i);
    let xt = tp(i);
    let s = xt - x;
    var e = 0.5 * (mass(i) / (h * h)) * dot(s, 2.0 * (x - yv(i)) + s);
    for (var k = T[G.tb1.z + i]; k < T[G.tb1.z + i + 1u]; k++) {
        let packed = incidence(k);
        let el = packed >> 5u;
        let kind = (packed >> 3u) & 3u;
        switch kind {
            case 0u: {
                let tb = tbase(el);
                let a = T[tb];
                let b = T[tb + 1u];
                let c = T[tb + 2u];
                e += triangle_energy(tb, tp(a), tp(b), tp(c)) -
                     triangle_energy(tb, xv(a), xv(b), xv(c));
            }
            case 1u: {
                let hb = hbase(el);
                let scale = hinge_scale(hb);
                if (scale > 0.0) {
                    let a = T[hb];
                    let b = T[hb + 1u];
                    let c = T[hb + 2u];
                    let d = T[hb + 3u];
                    e += scale * (hinge_energy(hb, tp(a), tp(b), tp(c), tp(d)) -
                                  hinge_energy(hb, xv(a), xv(b), xv(c), xv(d)));
                }
            }
            case 2u: {
                if (with_sewing) {
                    let sb = sbase(el);
                    let r0 = xv(T[sb]) - xv(T[sb + 1u]);
                    let r1 = tp(T[sb]) - tp(T[sb + 1u]);
                    e += 0.5 * sewing_stiffness(el) * (dot(r1, r1) - dot(r0, r0));
                }
            }
            default: {
                let sb = spbase(el);
                var r0 = -vec3<f32>(tf(sb + 3u), tf(sb + 4u), tf(sb + 5u));
                var r1 = r0;
                for (var l = 0u; l < T[sb + 1u]; l++) {
                    let j = term_vertex(T[sb] + l);
                    let coef = term_coef(T[sb] + l);
                    r0 += coef * xv(j);
                    r1 += coef * tp(j);
                }
                e += 0.5 * tf(sb + 2u) * (dot(r1, r1) - dot(r0, r0));
            }
        }
    }
    return e + contact_energy(i, tpp(i)) - contact_energy(i, xp(i));
}

// Moves the node's vertices [first, last) of the node list by a d (cpu_vbd.cpp, descend): d itself
// when shorter than 10 µm, else the largest a of 1, 1/2, ..., 1/128 that does not raise their
// energy plus the quadratic model of the damping.
fn descend(first: u32, last: u32, with_sewing: bool, d: vec3<f32>) {
    let nb = G.tb2.y;
    if (dot(d, d) < WHOLE_STEP2) {
        for (var k = first; k < last; k++) {
            let i = T[nb + k];
            set_x(i, moved(xp(i), d));
        }
        return;
    }
    var a = 1.0;
    for (var attempt = 0u; attempt < LINE_SEARCH; attempt++) {
        let s = a * d;
        mv_s = s;
        var after = dot(dg, s) + 0.5 * dot(s, dh * s);
        for (var k = first; k < last; k++) {
            after += vertex_energy_diff(T[nb + k], with_sewing);
        }
        if (after <= 0.0) {
            for (var k = first; k < last; k++) {
                let i = T[nb + k];
                set_x(i, moved(xp(i), s));
            }
            return;
        }
        a *= 0.5;
    }
}

fn inertia(i: u32) {
    let h = G.g_h.w;
    let m = mass(i) / (h * h);
    eg = m * (xv(i) - yv(i));
    eh = diag(m);
}

fn solve_node(node: u32) {
    let first = T[G.tb2.x + node];
    let last = T[G.tb2.x + node + 1u];
    let nb = G.tb2.y;
    var any_frozen = false;
    for (var k = first; k < last; k++) {
        any_frozen = any_frozen || frozen(T[nb + k]);
    }
    // The node's common translation, without its own sewing springs.
    if (last - first > 1u && !any_frozen) {
        var sum_g = vec3<f32>(0.0);
        var sum_h = mat3x3<f32>();
        dg = vec3<f32>(0.0);
        dh = mat3x3<f32>();
        for (var k = first; k < last; k++) {
            let i = T[nb + k];
            inertia(i);
            accumulate(i, false);
            sum_g += eg;
            sum_h += eh;
        }
        let d = solve3(sum_h + dh, -(sum_g + dg));
        if (d.w != 0.0) {
            mv_node = node;
            mv_vertex = NONE;
            descend(first, last, false, d.xyz);
        }
    }
    for (var k = first; k < last; k++) {
        let i = T[nb + k];
        if (frozen(i)) {
            continue;
        }
        inertia(i);
        dg = vec3<f32>(0.0);
        dh = mat3x3<f32>();
        accumulate(i, true);
        let d = solve3(eh + dh, -(eg + dg));
        if (d.w != 0.0) {
            mv_node = NONE;
            mv_vertex = i;
            descend(k, k + 1u, true, d.xyz);
        }
    }
    // The largest move of the iteration, for the Chebyshev guard: a vertex's position is final for
    // the iteration once its colour is solved.
    for (var k = first; k < last; k++) {
        let i = T[nb + k];
        atomicMax(&F[G.work.y + Iter.x], bitcast<u32>(length(diff(xp(i), km1p(i)))));
    }
}

@compute @workgroup_size(64)
fn colour_solve(@builtin(global_invocation_id) id: vec3<u32>) {
    if (id.x >= Colour.y) {
        return;
    }
    solve_node(T[G.tb2.z + Colour.x + id.x]);
}

// ---- Chebyshev acceleration with its guard, end of substep -----------------------------------------

// Accelerates vertex i after iteration Iter.x while no iteration's largest move has grown since
// the one before (cpu_vbd.cpp): the moves are non-negative floats, whose bits order as the floats
// do. The last iteration's runs in finish.
fn accelerate(i: u32) {
    let it = Iter.x;
    for (var k = 1u; k <= it; k++) {
        if (atomicLoad(&F[G.work.y + k]) > atomicLoad(&F[G.work.y + k - 1u])) {
            return;
        }
    }
    var x = xp(i);
    if (it > 0u) {
        let back = km2p(i);
        x = moved(back, bitcast<f32>(Iter.y) * diff(x, back));
    }
    x = normal_form(x);
    put(8u, i, km1p(i));
    put(6u, i, x);
    put(0u, i, x);
}

@compute @workgroup_size(64)
fn chebyshev(@builtin(global_invocation_id) id: vec3<u32>) {
    let i = id.x;
    if (i < nv() && Iter.z != 0u && !frozen(i)) {
        accelerate(i);
    }
}

// The end of a substep: the last iteration's Chebyshev step, the velocity, and, but in the frame's
// last substep (Iter.w, which also records the fastest speed), the next substep's predict.
@compute @workgroup_size(64)
fn finish(@builtin(global_invocation_id) id: vec3<u32>) {
    let i = id.x;
    if (i >= nv()) {
        return;
    }
    if (Iter.z != 0u && !frozen(i)) {
        accelerate(i);
    }
    var v = vec3<f32>(0.0);
    if (!frozen(i)) {
        v = (G.misc.x / G.g_h.w) * diff(xp(i), prevp(i));
    }
    S[4u * nv() + i] = vec4<f32>(v, 0.0);
    if (Iter.w != 0u) {
        atomicMax(&F[0], bitcast<u32>(length(v)));
    } else {
        predict_vertex(i);
    }
}

// A welded pair that has come within CLOSED_DISTANCE stays closed.
@compute @workgroup_size(64)
fn latch(@builtin(global_invocation_id) id: vec3<u32>) {
    let p = id.x;
    if (p >= G.counts.y) {
        return;
    }
    let sb = sbase(p);
    if (T[sb + 2u] != 0u && !closed(p) && length(xv(T[sb]) - xv(T[sb + 1u])) < CLOSED_DISTANCE) {
        atomicStore(&F[G.work.z + p], 1u);
    }
}
