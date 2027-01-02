// The GPU cloth solver (D5, ADR 0004, ADR 0008, NFR-QUAL-04): the CPU solver's algorithm
// (cpu_vbd.cpp, collision.cpp) in float32, in the garment-local frame. Every energy, gradient and
// Hessian block repeats elements.hpp, body.hpp and collision.hpp line for line. The host
// (gpu_solver.cpp) records one compute pass per frame; per substep:
//   common_partials, detect, start_energy, start_choose, start_clamp,
//   per iteration: detect, lag_pairs, rigid_gather, rigid_solve, rigid_energy, rigid_apply,
//                  rigid_move, snapshot, colour_solve and commit per colour, chebyshev (but after
//                  the last iteration),
//   finish (the last Chebyshev step and the next substep's predict), latch;
// with one predict before the first substep. "detect" is the proximity detection of ADR 0008:
// plan, prep, count, scan_blocks, scan_sums, scan_offsets, fill, near, edges, spread (4 passes),
// reference, bound, keep, finalize. plan decides whether it runs (always at the substep start;
// in an iteration once enough moves have been clamped), and every later pass of it returns at
// once when it does not. The contact passes are left out while contact is off.
// Line searches compare energy differences summed term by term, not two sums: in float32 the
// difference of two sums over a body or a vertex's elements is lost in their rounding.
//
// Positions are kept as two parts (Pos): h on a grid of 2^-20 m and the rest l. Contact needs
// it: under its own weight a vertex rests 10 to 50 nm into a collider at the default contact
// stiffness, less than a float32 step of a position 0.5 m from the origin, and friction is
// lagged from that depth. Plane and sphere distances are summed exactly from 12-bit halves
// (exact_add), and contact pairs measure every distance from differences of two-part positions,
// so the depth is resolved to about 1e-12 m (planes, spheres) and a float32 step of the pair's
// size (pairs). Elastic energies use h + l rounded to float32, as before.
//
// Proximity detection runs on uniform hash grids built by counting sort with atomics. Each
// triangle, edge and body triangle is filed once, in the cell of its box's centre, and a query
// widens its box by the largest item's half-size, so it finds every item the CPU solver's box
// grid finds; the pair tests are the same. Pairs go to a record list and the kept ones to each
// vertex's list of LIST entries, sorted, so the sums do not depend on the order atomics gave.
// Records or list entries without room are counted (SolverStats::pair_overflow).

const NONE: u32 = 0xffffffffu;
const WG: u32 = 64u;
// A vertex step shorter than 10 µm is taken whole (cpu_vbd.cpp, whole_step_m), squared.
const WHOLE_STEP2: f32 = 1e-10;
const CLOSED_DISTANCE: f32 = 1e-4; // m (sim.hpp, closed_distance_m)
const AIR_DENSITY: f32 = 1.2;      // kg/m³ (elements.hpp)
const LINE_SEARCH: u32 = 8u;       // attempts, halving the step each time
const TWO_PI: f32 = 6.2831853071795865;

struct Globals {
    g_h: vec4<f32>,       // gravity xyz (m/s²), substep h (s)
    misc: vec4<f32>,      // velocity keep factor, contact stiffness (N/m), friction eps (m), air damping
    sew: vec4<f32>,       // sewing stiffness, closed stiffness (N/m), sewing force (N), -
    counts: vec4<u32>,    // vertices, sewing pairs, bodies, chunks
    colliders: vec4<u32>, // planes, spheres, whether the body moves, iterations
    tb0: vec4<u32>,       // Topo bases: triangles, hinges, vertices, sewing pairs
    tb1: vec4<u32>,       // springs, terms, incidence offsets, incidence entries
    tb2: vec4<u32>,       // node offsets, node vertices, colour nodes, bodies
    tb3: vec4<u32>,       // body vertices, body items, chunks, body vertex count
    tb4: vec4<u32>,       // cloth edges, triangle flags and neighbours, edge and triangle counts
    tb5: vec4<u32>,       // seam offsets, seams, -, -
    work: vec4<u32>,      // W: body states; F: changes, closed flags; W: the common move
    ct: vec4<f32>,        // query base, least contact distance, cloth cell, body cell (m)
    cf: vec4<u32>,        // contact on; self-collision, 1 on, 3 with cloth astray; clamps before
                          // redetection; period
    cb: vec4<u32>,        // body vertices, body triangles, record capacity, kept capacity
    tables: vec4<u32>,    // hash table sizes: cloth triangles, edges, body triangles; blocks
    ka: vec4<u32>,        // A bases: bounds, spread flags, list counts, bucket counts
    kk0: vec4<u32>,       // K bases: bucket offsets, block sums, entries, item cells
    kk1: vec4<u32>,       // K bases: wrong-side flags, list counts, lists, body triangles
    kr: vec4<u32>,        // R bases: records, kept pairs, their lagged friction; K base: flags
}

@group(0) @binding(0) var<uniform> G: Globals;
// Colour slot: first entry in the colour's node list, count, colour_solve's pass; or a spread pass's
// number.
@group(0) @binding(1) var<uniform> Colour: vec4<u32>;
// Iteration slot: iteration (NONE at the substep start), omega (f32 bits), accelerate, record speed.
@group(0) @binding(2) var<uniform> Iter: vec4<u32>;
// Per vertex, n each: x, x at the substep start, v, inertial target y, Chebyshev x(k-1) and
// x(k-2), the lagged friction (unit normal, mu * normal force), and for contact x as committed for
// contact partners, x at the last detection, the reference move and bound, and the predicted move
// and query radius.
@group(0) @binding(3) var<storage, read_write> S: array<vec4<f32>>;
// The topology and the element parameters (f32 as bits); layouts in gpu_solver.cpp.
@group(0) @binding(4) var<storage, read> T: array<u32>;
// Planes (unit normal, offset), spheres (centre, radius), then the body this substep: per vertex
// its end position (h, then l), its move over the substep and its pseudo-normal; per triangle its
// normal, then three per triangle, its edges' pseudo-normals. Garment-local.
@group(0) @binding(5) var<storage, read> C: array<vec4<f32>>;
// Contact atomics: per vertex its bound (f32 bits) and spread flag and list length; per hash
// bucket its item count.
@group(0) @binding(6) var<storage, read_write> A: array<atomic<u32>>;
// Per chunk, 27 partial sums (rigid step) at 0; per body, 12 floats of state from G.work.x:
// centre of mass xyz, mass, translation xyz, ok, rotation xyz, -; from G.work.w the cloth's common
// predicted move, then per vertex workgroup its partial sum.
@group(0) @binding(7) var<storage, read_write> W: array<f32>;
// [0] the fastest speed of the frame (f32 bits); [1, 24) contact counters (F_*); from G.work.y the
// largest move of each iteration (f32 bits, for the Chebyshev guard); from G.work.z a flag per
// sewing pair, 1 once closed, then per vertex, bit 0 when it started on the wrong side of the other
// layers, bit 1 while its cloth crosses one of them, and bit 2 while it crosses its own layer or
// the cloth across a seam (hooks).
@group(0) @binding(8) var<storage, read_write> F: array<atomic<u32>>;
// Contact work: bucket offsets, block sums, entries and item cells of the hash grids; per vertex
// its wrong-side flag, list length and list; the body's triangles; a copy of F's vertex flags.
@group(0) @binding(9) var<storage, read_write> K: array<u32>;
// Contact records (6 words each), the kept ones' record indices and their lagged friction.
@group(0) @binding(10) var<storage, read_write> R: array<u32>;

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
// 6, 7 and 8, 9 Chebyshev x(k-1) and x(k-2); 10 the lagged friction (unit normal, mu * force);
// 11, 12 x committed for contact partners; 13, 14 x at the last detection; 15 the reference move
// and the bound (m); 16 the predicted move and the query radius (m).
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
fn xcp(i: u32) -> Pos { return pos(11u, i); }
fn xdetp(i: u32) -> Pos { return pos(13u, i); }
fn refb(i: u32) -> vec4<f32> { return S[15u * nv() + i]; }
fn predq(i: u32) -> vec4<f32> { return S[16u * nv() + i]; }

fn tf(k: u32) -> f32 { return bitcast<f32>(T[k]); }

// Vertex record: mass, thickness, friction against colliders and the body, friction against cloth,
// frozen, body, node, colour, layer.
fn vbase(i: u32) -> u32 { return G.tb0.z + 9u * i; }
fn mass(i: u32) -> f32 { return tf(vbase(i)); }
fn thickness(i: u32) -> f32 { return tf(vbase(i) + 1u); }
fn friction_mu(i: u32) -> f32 { return tf(vbase(i) + 2u); }
fn friction_cloth(i: u32) -> f32 { return tf(vbase(i) + 3u); }
fn frozen(i: u32) -> bool { return T[vbase(i) + 4u] != 0u; }
fn body_of(i: u32) -> u32 { return T[vbase(i) + 5u]; }
fn node_of(i: u32) -> u32 { return T[vbase(i) + 6u]; }
fn colour_of(i: u32) -> u32 { return T[vbase(i) + 7u]; }
fn layer_of(i: u32) -> u32 { return T[vbase(i) + 8u]; }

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

// A sewing pair's energy over 0.5 k: |r|² within the reach f / k, then reach (2 |r| - reach), so an
// open pair pulls with at most the sewing force f; a closed one is a plain spring (elements.hpp,
// sewing_energy and sewing_block). Differences of it are taken before the factor, as for |r|².
fn sewing_measure(p: u32, r: vec3<f32>) -> f32 {
    let len2 = dot(r, r);
    let reach = G.sew.z / sewing_stiffness(p);
    if (closed(p) || len2 <= reach * reach) {
        return len2;
    }
    return reach * (2.0 * sqrt(len2) - reach);
}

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

// The hinge's turn from its rest angle, wrapped to [-pi, pi] as in elements.hpp.
fn hinge_turn(theta: f32, rest: f32) -> f32 {
    let d = theta - rest;
    return d - TWO_PI * round(d / TWO_PI);
}

fn hinge_energy(hb: u32, p0: vec3<f32>, p1: vec3<f32>, p2: vec3<f32>, p3: vec3<f32>) -> f32 {
    let d = hinge_turn(hinge_angle(p0, p1, p2, p3).theta, tf(hb + 8u));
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

// ---- Colliders (sim.hpp) --------------------------------------------------------------------------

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

fn collider_count() -> u32 { return G.colliders.x + G.colliders.y; }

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

// ---- Contact pairs (ADR 0008, collision.hpp) -------------------------------------------------------

const BIG: f32 = 3.0e38;
const DEPTH_BODY: f32 = 0.02;  // m (ProximitySettings::depth_obstacle)
const DEPTH_FACE: f32 = 0.005; // m (depth_obstacle_face)
const LAYER_STIFFNESS: f32 = 3.0; // collision.hpp, layer_stiffness
const DEPTH_LAYER: f32 = 0.01; // m (depth_layer)
const GAMMA: f32 = 0.4;        // the bound's share of the nearest distance
const LIST: u32 = 96u;         // list entries per vertex
const SPREAD_PASSES: u32 = 4u;
// Pair kinds (collision.hpp, PairKind).
const VF: u32 = 0u;
const EE: u32 = 1u;
const VB: u32 = 2u;
const BF: u32 = 3u;
// Counters in F.
const F_TRUNC: u32 = 1u;      // moves clamped since the last detection
const F_RECORDS: u32 = 2u;    // records of this detection
const F_KEPT: u32 = 3u;       // kept pairs of this detection
const F_VF: u32 = 4u;         // kept pairs by kind, 4 to 7
const F_OVERFLOW: u32 = 8u;   // records and list entries without room, this step
const F_DETECTIONS: u32 = 9u; // detections this step
const F_DETECT: u32 = 10u;    // 1 while a detection runs
const F_PREDICTED: u32 = 11u; // 1 when it is the substep start's, with predicted moves
const F_H: u32 = 12u;         // per grid, the largest item half-size (f32 bits), 12 to 14
const F_CHANGED: u32 = 15u;   // per spread pass, 1 when it replaced a reference, 15 to 18

fn contact_on() -> bool { return G.cf.x != 0u; }

// Whether vertex v is still away from the vertex it is sewn to by entry s of the seam lines
// (side, partner, pair), and that pair never latched closed.
fn sewn_open(v: u32, s: u32) -> bool {
    return !closed(T[s + 2u]) && length(diff(xp(v), xp(T[s + 1u]))) > G.ct.y;
}

// One point of the cloth, or on the two sides of one seam that is open at either (collision.hpp,
// SeamLines): no pair between them.
fn joined(a: u32, b: u32) -> bool {
    if (node_of(a) == node_of(b)) {
        return true;
    }
    for (var i = T[G.tb5.x + a]; i < T[G.tb5.x + a + 1u]; i++) {
        for (var j = T[G.tb5.x + b]; j < T[G.tb5.x + b + 1u]; j++) {
            let s = G.tb5.y + 3u * i;
            let t = G.tb5.y + 3u * j;
            if (T[s] == (T[t] ^ 1u) && (sewn_open(a, s) || sewn_open(b, t))) {
                return true;
            }
        }
    }
    return false;
}

// The body this substep (C, after the planes and spheres).
fn body_first() -> u32 { return G.colliders.x + G.colliders.y; }
fn nbv() -> u32 { return G.cb.x; }
fn nbt() -> u32 { return G.cb.y; }
fn body_end(j: u32) -> Pos { return Pos(C[body_first() + j].xyz, C[body_first() + nbv() + j].xyz); }
fn body_motion(j: u32) -> vec3<f32> { return C[body_first() + 2u * nbv() + j].xyz; }
fn body_vnormal(j: u32) -> vec3<f32> { return C[body_first() + 3u * nbv() + j].xyz; }
fn body_fnormal(t: u32) -> vec3<f32> { return C[body_first() + 4u * nbv() + t].xyz; }
fn body_enormal(t: u32, k: u32) -> vec3<f32> {
    return C[body_first() + 4u * nbv() + nbt() + 3u * t + k].xyz;
}
fn body_tri(t: u32) -> vec3<u32> {
    let b = G.kk1.w + 3u * t;
    return vec3<u32>(K[b], K[b + 1u], K[b + 2u]);
}
// The body's pseudo-normal at feature f of triangle t (collision.hpp, pseudo_normal).
fn body_pseudo(t: u32, f: u32) -> vec3<f32> {
    if (f == 0u) {
        return body_fnormal(t);
    }
    if (f <= 3u) {
        return body_enormal(t, f - 1u);
    }
    return body_vnormal(body_tri(t)[f - 4u]);
}

// Where on a triangle its closest point lies: barycentric weights, and the feature as
// collision.hpp's Feature (0 face, 1 to 3 edge k - 1, 4 to 6 corner k - 4).
struct TriPoint {
    w: vec3<f32>,
    feature: u32,
}

const DEGENERATE: u32 = 7u;

fn segment_parameter(p: vec3<f32>, a: vec3<f32>, b: vec3<f32>) -> f32 {
    let ab = b - a;
    let len2 = dot(ab, ab);
    if (len2 > 0.0) {
        return clamp(dot(p - a, ab) / len2, 0.0, 1.0);
    }
    return 0.0;
}

// The closest point of a degenerate triangle: the nearest of its three edges.
fn closest_on_edges(p: vec3<f32>, a: vec3<f32>, b: vec3<f32>, c: vec3<f32>) -> TriPoint {
    // Edge by edge without a local array (see add_hinge).
    var best = TriPoint(vec3<f32>(1.0, 0.0, 0.0), 4u);
    let s0 = segment_parameter(p, a, b);
    let s1 = segment_parameter(p, b, c);
    let s2 = segment_parameter(p, c, a);
    let e0 = p - (a + s0 * (b - a));
    let e1 = p - (b + s1 * (c - b));
    let e2 = p - (c + s2 * (a - c));
    var best_d2 = BIG;
    if (dot(e0, e0) < best_d2) {
        best_d2 = dot(e0, e0);
        best = on_edge(s0, vec3<f32>(1.0 - s0, s0, 0.0), 0u);
    }
    if (dot(e1, e1) < best_d2) {
        best_d2 = dot(e1, e1);
        best = on_edge(s1, vec3<f32>(0.0, 1.0 - s1, s1), 1u);
    }
    if (dot(e2, e2) < best_d2) {
        best = on_edge(s2, vec3<f32>(s2, 0.0, 1.0 - s2), 2u);
    }
    return best;
}

// The point at parameter s along edge k (from corner k to corner k + 1), weights w: the edge, or
// a corner at either end.
fn on_edge(s: f32, w: vec3<f32>, k: u32) -> TriPoint {
    if (s <= 0.0) {
        return TriPoint(w, 4u + k);
    }
    if (s >= 1.0) {
        return TriPoint(w, 4u + (k + 1u) % 3u);
    }
    return TriPoint(w, 1u + k);
}

// The point of triangle (a, b, c) closest to p (Ericson 5.1.5), as collision.cpp. FXC inlines
// every call, so each function with a large body is called from one place where it can be.
fn closest_on_triangle(p: vec3<f32>, a: vec3<f32>, b: vec3<f32>, c: vec3<f32>) -> TriPoint {
    let t = triangle_region(p, a, b, c);
    if (t.feature == DEGENERATE) {
        return closest_on_edges(p, a, b, c);
    }
    return t;
}

// closest_on_triangle's regions, or the feature DEGENERATE.
fn triangle_region(p: vec3<f32>, a: vec3<f32>, b: vec3<f32>, c: vec3<f32>) -> TriPoint {
    let ab = b - a;
    let ac = c - a;
    let ap = p - a;
    let d1 = dot(ab, ap);
    let d2 = dot(ac, ap);
    if (d1 <= 0.0 && d2 <= 0.0) {
        return TriPoint(vec3<f32>(1.0, 0.0, 0.0), 4u);
    }
    let bp = p - b;
    let d3 = dot(ab, bp);
    let d4 = dot(ac, bp);
    if (d3 >= 0.0 && d4 <= d3) {
        return TriPoint(vec3<f32>(0.0, 1.0, 0.0), 5u);
    }
    let vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0 && d1 >= 0.0 && d3 <= 0.0) {
        let den = d1 - d3;
        if (!(den > 0.0)) {
            return TriPoint(vec3<f32>(0.0), DEGENERATE);
        }
        let v = d1 / den;
        return TriPoint(vec3<f32>(1.0 - v, v, 0.0), 1u);
    }
    let cp = p - c;
    let d5 = dot(ab, cp);
    let d6 = dot(ac, cp);
    if (d6 >= 0.0 && d5 <= d6) {
        return TriPoint(vec3<f32>(0.0, 0.0, 1.0), 6u);
    }
    let vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0 && d2 >= 0.0 && d6 <= 0.0) {
        let den = d2 - d6;
        if (!(den > 0.0)) {
            return TriPoint(vec3<f32>(0.0), DEGENERATE);
        }
        let w = d2 / den;
        return TriPoint(vec3<f32>(1.0 - w, 0.0, w), 3u);
    }
    let va = d3 * d6 - d5 * d4;
    if (va <= 0.0 && (d4 - d3) >= 0.0 && (d5 - d6) >= 0.0) {
        let den = (d4 - d3) + (d5 - d6);
        if (!(den > 0.0)) {
            return TriPoint(vec3<f32>(0.0), DEGENERATE);
        }
        let w = (d4 - d3) / den;
        return TriPoint(vec3<f32>(0.0, 1.0 - w, w), 2u);
    }
    let sum = va + vb + vc;
    if (!(sum > 0.0 && sum < BIG)) {
        return TriPoint(vec3<f32>(0.0), DEGENERATE);
    }
    let v = vb / sum;
    let w = vc / sum;
    return TriPoint(vec3<f32>(1.0 - v - w, v, w), 0u);
}

// Parameters (s, t) of the closest points of segments p0 p1 and q0 q1 (Ericson 5.1.9), as
// collision.cpp; segments within float32 rounding of parallel take the middle of their overlap.
fn closest_on_segments(p0: vec3<f32>, p1: vec3<f32>, q0: vec3<f32>, q1: vec3<f32>) -> vec2<f32> {
    let d1 = p1 - p0;
    let d2 = q1 - q0;
    let r = p0 - q0;
    let a = dot(d1, d1);
    let e = dot(d2, d2);
    let f = dot(d2, r);
    let tiny = 1e-30;
    if (a <= tiny && e <= tiny) {
        return vec2<f32>(0.0, 0.0);
    }
    if (a <= tiny) {
        return vec2<f32>(0.0, clamp(f / e, 0.0, 1.0));
    }
    let c = dot(d1, r);
    if (e <= tiny) {
        return vec2<f32>(clamp(-c / a, 0.0, 1.0), 0.0);
    }
    let b = dot(d1, d2);
    let denom = a * e - b * b;
    var s = 0.0;
    if (denom > 1e-6 * a * e) {
        s = clamp((b * f - c * e) / denom, 0.0, 1.0);
    } else {
        let t0 = clamp(-c / a, 0.0, 1.0);
        let t1 = clamp((b - c) / a, 0.0, 1.0);
        s = 0.5 * (t0 + t1);
    }
    var t = (b * s + f) / e;
    if (t < 0.0) {
        t = 0.0;
        s = clamp(-c / a, 0.0, 1.0);
    } else if (t > 1.0) {
        t = 1.0;
        s = clamp((b - c) / a, 0.0, 1.0);
    }
    return vec2<f32>(s, t);
}

// Records (6 words): kind | side << 2 | keep << 4 (side 0 unsigned, 1 above, 2 below, 3 dropped:
// a pair with another layer that the `sides` pass took out, ADR 0008) | drawn << 5 | tri << 6; the
// distance at detection (f32 bits, BIG for body pairs; for a drawn pair, whose limit is BIG too,
// its direction, packed); v0 to v3 as in collision.hpp's ContactPair, but a
// vb pair keeps its body triangle in v1 and a bf pair its body vertex in v3.
fn rbase(r: u32) -> u32 { return G.kr.x + 6u * r; }
fn rec_kind(r: u32) -> u32 { return R[rbase(r)] & 3u; }
fn rec_side_code(r: u32) -> u32 { return (R[rbase(r)] >> 2u) & 3u; }
fn rec_side(r: u32) -> f32 {
    let s = rec_side_code(r);
    return select(select(0.0, 1.0, s == 1u), -1.0, s == 2u);
}
fn rec_keep(r: u32) -> bool { return ((R[rbase(r)] >> 4u) & 1u) != 0u; }
// Draws an edge out of the triangle it passes through (collision.hpp, ContactPair::drawn).
fn rec_drawn(r: u32) -> bool { return ((R[rbase(r)] >> 5u) & 1u) != 0u; }
fn rec_tri(r: u32) -> u32 { return R[rbase(r)] >> 6u; } // VF: the cloth triangle
fn rec_dist(r: u32) -> f32 { return bitcast<f32>(R[rbase(r) + 1u]); }
fn rec_v(r: u32, j: u32) -> u32 { return R[rbase(r) + 2u + j]; }
// The cloth vertices of a pair of this kind: v0 to v(count - 1).
fn cloth_count(kind: u32) -> u32 {
    if (kind == VB) {
        return 1u;
    }
    if (kind == BF) {
        return 3u;
    }
    return 4u;
}
fn records() -> u32 { return min(atomicLoad(&F[F_RECORDS]), G.cb.z); }
fn kept_count() -> u32 { return min(atomicLoad(&F[F_KEPT]), G.cb.w); }
fn kept_rec(k: u32) -> u32 { return R[G.kr.y + k]; }
fn lag_of(k: u32) -> vec4<f32> {
    let b = G.kr.z + 4u * k;
    return vec4<f32>(bitcast<f32>(R[b]), bitcast<f32>(R[b + 1u]), bitcast<f32>(R[b + 2u]),
                     bitcast<f32>(R[b + 3u]));
}
fn set_lag(k: u32, v: vec4<f32>) {
    let b = G.kr.z + 4u * k;
    R[b] = bitcast<u32>(v.x);
    R[b + 1u] = bitcast<u32>(v.y);
    R[b + 2u] = bitcast<u32>(v.z);
    R[b + 3u] = bitcast<u32>(v.w);
}

fn mean3(a: f32, b: f32, c: f32) -> f32 { return (a + b + c) / 3.0; }

// The pair's contact distance r, depth and friction coefficient (collision.cpp, Detector::detect).
fn pair_radius(r: u32) -> f32 {
    if (rec_drawn(r)) {
        return G.ct.y;
    }
    let kind = rec_kind(r);
    let v0 = rec_v(r, 0u);
    var t = 0.0;
    if (kind == VF) {
        t = 0.5 * (thickness(v0) +
                   mean3(thickness(rec_v(r, 1u)), thickness(rec_v(r, 2u)), thickness(rec_v(r, 3u))));
    } else if (kind == EE) {
        let ta = 0.5 * (thickness(v0) + thickness(rec_v(r, 1u)));
        let tb = 0.5 * (thickness(rec_v(r, 2u)) + thickness(rec_v(r, 3u)));
        t = 0.5 * (ta + tb);
    } else if (kind == VB) {
        t = thickness(v0);
    } else {
        t = mean3(thickness(v0), thickness(rec_v(r, 1u)), thickness(rec_v(r, 2u)));
    }
    return max(t, G.ct.y);
}

fn pair_depth(r: u32) -> f32 {
    let kind = rec_kind(r);
    if (kind == VB) {
        return DEPTH_BODY;
    }
    if (kind == BF) {
        return DEPTH_FACE;
    }
    return select(0.0, DEPTH_LAYER, kind == VF && rec_side_code(r) != 0u);
}

fn pair_mu(r: u32) -> f32 {
    if (rec_drawn(r)) {
        return 0.0;
    }
    let kind = rec_kind(r);
    let v0 = rec_v(r, 0u);
    if (kind == VF) {
        return 0.5 * (friction_cloth(v0) + mean3(friction_cloth(rec_v(r, 1u)),
                                                 friction_cloth(rec_v(r, 2u)),
                                                 friction_cloth(rec_v(r, 3u))));
    }
    if (kind == EE) {
        return 0.25 * (friction_cloth(v0) + friction_cloth(rec_v(r, 1u)) +
                       friction_cloth(rec_v(r, 2u)) + friction_cloth(rec_v(r, 3u)));
    }
    if (kind == VB) {
        return friction_mu(v0);
    }
    return mean3(friction_mu(v0), friction_mu(rec_v(r, 1u)), friction_mu(rec_v(r, 2u)));
}

// Where pair evaluation reads cloth vertex k: pm_mode 0 at x; 1 staged for vertex pm_own (pm_own
// at pm_own_at, which is x or its trial move; every other vertex as committed for its colour); 2 at
// the body configuration (cpp). FXC inlines every call, and its time grows much faster than the
// code: pm_own_at is worked out once, not at each of a pair's points, which alone took a minute.
var<private> pm_mode: u32;
var<private> pm_own: u32;
var<private> pm_own_at: Pos;

fn pair_pos(k: u32) -> Pos {
    if (pm_mode == 2u) {
        return cpp(k);
    }
    if (pm_mode == 1u) {
        if (k != pm_own) {
            return xcp(k);
        }
        return pm_own_at;
    }
    return xp(k);
}

// The cloth's pseudo-normal at feature `feature` of triangle f, whose corners relative to
// `origin` are a, b, c, each face normal turned to point away from the body; every other vertex
// is read where pair_pos reads it (collision.hpp, cloth_pseudo_normal). Not unit.
fn cloth_pseudo(f: u32, feature: u32, a: vec3<f32>, b: vec3<f32>, c: vec3<f32>,
                origin: Pos) -> vec3<f32> {
    let face = facing(f) * unit_or_zero(cross(b - a, c - a));
    if (feature == 0u) {
        return face;
    }
    if (feature <= 3u) {
        let g = T[G.tb4.y + 4u * f + feature];
        if (g == NONE) {
            return face;
        }
        let o = tri_v(g);
        let oa = diff(pair_pos(o.x), origin);
        return face + facing(g) * unit_or_zero(cross(diff(pair_pos(o.y), origin) - oa,
                                                     diff(pair_pos(o.z), origin) - oa));
    }
    let v = tri_v(f)[feature - 4u];
    let pv = pair_pos(v);
    var n = vec3<f32>(0.0);
    for (var k = T[G.tb1.z + v]; k < T[G.tb1.z + v + 1u]; k++) {
        let packed = incidence(k);
        if (((packed >> 3u) & 3u) != 0u) {
            continue; // not a triangle
        }
        let ring_f = packed >> 5u;
        let t = tri_v(ring_f);
        let corner = packed & 7u;
        let u = diff(pair_pos(t[(corner + 1u) % 3u]), pv);
        let w = diff(pair_pos(t[(corner + 2u) % 3u]), pv);
        let lu = length(u);
        let lw = length(w);
        if (lu > 0.0 && lw > 0.0) {
            n += (facing(ring_f) * acos(clamp(dot(u, w) / (lu * lw), -1.0, 1.0))) *
                 unit_or_zero(cross(u, w));
        }
    }
    return n;
}

fn unit_or_zero(v: vec3<f32>) -> vec3<f32> {
    let len = length(v);
    return select(vec3<f32>(0.0), (1.0 / len) * v, len > 0.0);
}

// A pair's geometry (collision.hpp, evaluate), every distance taken from differences of two-part
// positions about one of the pair's points.
struct PairGeo {
    near: bool,
    d: f32,           // signed for one-sided pairs
    n: vec3<f32>,     // unit, the direction that increases the distance
    c: vec4<f32>,     // coefficients of the cloth vertices
    motion: vec3<f32>, // the body point's move over the substep
}

// The unit vector that `octahedron` below laid out on a square.
fn octahedral(e: vec2<f32>) -> vec3<f32> {
    var v = vec3<f32>(e, 1.0 - abs(e.x) - abs(e.y));
    if (v.z < 0.0) {
        v = vec3<f32>((1.0 - abs(e.yx)) * select(vec2<f32>(-1.0), vec2<f32>(1.0), e >= vec2<f32>()),
                      v.z);
    }
    return normalize(v);
}

fn octahedron(n: vec3<f32>) -> vec2<f32> {
    let e = n.xy / (abs(n.x) + abs(n.y) + abs(n.z));
    if (n.z < 0.0) {
        return (1.0 - abs(e.yx)) * select(vec2<f32>(-1.0), vec2<f32>(1.0), e >= vec2<f32>());
    }
    return e;
}

fn pair_geo(r: u32) -> PairGeo {
    var g: PairGeo;
    g.near = false;
    g.d = 0.0;
    g.n = vec3<f32>(0.0, 1.0, 0.0);
    g.c = vec4<f32>(0.0);
    g.motion = vec3<f32>(0.0);
    let kind = rec_kind(r);
    if (rec_side_code(r) == 3u) {
        return g; // dropped
    }
    // The cloth points, and the triangle's corners, relative to the query point: the cloth vertex
    // v0, or a bf pair's body vertex.
    // Four named points, not a local array (see add_hinge).
    let p0 = pair_pos(rec_v(r, 0u));
    var origin = p0;
    if (kind == BF) {
        origin = body_end(rec_v(r, 3u));
    }
    let q0 = diff(p0, origin);
    var q1 = vec3<f32>(0.0);
    var q2 = vec3<f32>(0.0);
    var q3 = vec3<f32>(0.0);
    if (kind == VB) {
        let v = body_tri(rec_v(r, 1u));
        q1 = diff(body_end(v.x), origin);
        q2 = diff(body_end(v.y), origin);
        q3 = diff(body_end(v.z), origin);
    } else {
        q1 = diff(pair_pos(rec_v(r, 1u)), origin);
        q2 = diff(pair_pos(rec_v(r, 2u)), origin);
        if (kind != BF) {
            q3 = diff(pair_pos(rec_v(r, 3u)), origin);
        }
    }
    var delta = vec3<f32>(0.0);
    var fallback = vec3<f32>(0.0, 1.0, 0.0);
    var sgn = 1.0;
    var one_sided = kind != VF && kind != EE;
    if (kind == EE) {
        let st = closest_on_segments(vec3<f32>(0.0), q1, q2, q3);
        if (!(st.x > 0.0 && st.x < 1.0 && st.y > 0.0 && st.y < 1.0)) {
            return g;
        }
        delta = st.x * q1 - (q2 + st.y * (q3 - q2));
        g.c = vec4<f32>(1.0 - st.x, st.x, -(1.0 - st.y), -st.y);
        let n = cross(q1, q3 - q2);
        let len = length(n);
        if (len > 0.0) {
            fallback = (1.0 / len) * n;
        }
    } else {
        // VF and VB: the triangle q1 q2 q3 against v0; BF: the cloth triangle q0 q1 q2 against
        // the body vertex.
        let bf = kind == BF;
        let a = select(q1, q0, bf);
        let b = select(q2, q1, bf);
        let c = select(q3, q2, bf);
        let t = closest_on_triangle(vec3<f32>(0.0), a, b, c);
        var on = t.w.x * a + t.w.y * b + t.w.z * c;
        if (t.feature == 0u) {
            // On the face the closest point lies along the face normal. Its offset is taken from
            // the projection, not from the barycentric sum, whose float32 rounding swamps the
            // direction of a gap of a few micrometres.
            var nf = cross(b - a, c - a);
            if (kind == VB) {
                nf = body_fnormal(rec_v(r, 1u));
            }
            let lf = length(nf);
            if (lf > 0.0) {
                nf = (1.0 / lf) * nf;
                on = dot(a, nf) * nf;
            }
        }
        if (kind == VF) {
            delta = -on;
            g.c = vec4<f32>(1.0, -t.w.x, -t.w.y, -t.w.z);
            if (rec_drawn(r)) {
                g.n = octahedral(unpack2x16snorm(R[rbase(r) + 1u]));
                g.d = dot(g.n, delta);
                g.near = true;
                return g;
            }
            let n = cross(b - a, c - a);
            let len = length(n);
            if (len > 0.0) {
                fallback = (1.0 / len) * n;
            }
            if (rec_side_code(r) != 0u) {
                one_sided = true;
                let pseudo = cloth_pseudo(rec_tri(r), t.feature, a, b, c, origin);
                let lp = length(pseudo);
                if (lp > 0.0) {
                    fallback = (1.0 / lp) * pseudo;
                }
                fallback = rec_side(r) * fallback;
                sgn = select(-1.0, 1.0, dot(delta, fallback) >= 0.0);
            }
        } else if (kind == VB) {
            let tri = rec_v(r, 1u);
            let v = body_tri(tri);
            g.motion = t.w.x * body_motion(v.x) + t.w.y * body_motion(v.y) +
                       t.w.z * body_motion(v.z);
            delta = -on;
            g.c = vec4<f32>(1.0, 0.0, 0.0, 0.0);
            fallback = body_pseudo(tri, t.feature);
            sgn = select(-1.0, 1.0, dot(delta, fallback) >= 0.0);
        } else {
            if (t.feature != 0u) {
                return g;
            }
            let qv = rec_v(r, 3u);
            delta = on;
            g.c = vec4<f32>(t.w, 0.0);
            g.motion = body_motion(qv);
            fallback = body_vnormal(qv);
            sgn = select(-1.0, 1.0, dot(delta, fallback) >= 0.0);
        }
    }
    let len = length(delta);
    g.d = sgn * len;
    g.n = select(fallback, (sgn / len) * delta, len > 1e-12);
    g.near = g.d < pair_radius(r) && (!one_sided || g.d > -pair_depth(r));
    return g;
}

// Component j of v, selected rather than indexed (see add_hinge).
fn component(v: vec4<f32>, j: u32) -> f32 {
    return select(select(v.w, v.z, j == 2u), select(v.y, v.x, j == 0u), j < 2u);
}

// The pair's sliding over the substep: its points' relative displacement.
fn sliding(r: u32, g: PairGeo) -> vec3<f32> {
    var u = -g.motion;
    // Four passes whatever the kind: FXC refuses a later barrier after a loop of varying length
    // here (colour_solve).
    let count = cloth_count(rec_kind(r));
    for (var j = 0u; j < 4u; j++) {
        if (j < count) {
            let k = rec_v(r, j);
            u += component(g.c, j) * diff(pair_pos(k), prevp(k));
        }
    }
    return u;
}

// Pair r's energy, the force that opens it and the force's slope, at its distance (collision.hpp,
// pair_law): between cloth and cloth the force grows as 1/d from half the contact distance inwards.
fn pair_law(r: u32, g: PairGeo) -> vec3<f32> {
    if (!g.near) {
        return vec3<f32>();
    }
    var kc = G.misc.y;
    let radius = pair_radius(r);
    let depth = radius - g.d;
    let near_half = 0.5 * radius;
    if (rec_drawn(r)) {
        return vec3<f32>(kc * radius * depth, kc * radius, 0.0);
    }
    let kind = rec_kind(r);
    let body = kind == VB || kind == BF;
    if (!body && layer_of(rec_v(r, 0u)) != layer_of(rec_v(r, 3u))) {
        kc *= LAYER_STIFFNESS;
    }
    if (body || g.d < 0.0 || g.d >= near_half) {
        return vec3<f32>(0.5 * kc * depth * depth, kc * depth, kc);
    }
    let d = max(g.d, 0.01 * radius);
    let wall = kc * near_half * near_half;
    let force = wall / d;
    return vec3<f32>(0.5 * wall + wall * log(near_half / d) + force * (d - g.d), force, force / d);
}

// A pair's contact and lagged friction energy at the current pm_* positions.
fn pair_total(r: u32, k: u32) -> f32 {
    let g = pair_geo(r);
    let lag = lag_of(k);
    return pair_law(r, g).x + friction_energy(lag.w, lag.xyz, sliding(r, g), G.misc.z);
}

// Vertex i's list (kept pair << 2 | slot in the pair).
fn list_len(i: u32) -> u32 { return K[G.kk1.y + i]; }
fn list_entry(i: u32, s: u32) -> u32 { return K[G.kk1.z + LIST * i + s]; }

// How many of pair r's cloth vertices are solved at once with vertex i: those of i's colour
// (cpu_vbd.cpp, concurrent).
fn concurrent(r: u32, i: u32) -> f32 {
    var m = 0.0;
    for (var j = 0u; j < cloth_count(rec_kind(r)); j++) {
        if (colour_of(rec_v(r, j)) == colour_of(i)) {
            m += 1.0;
        }
    }
    return m;
}

// The number of vertex i's contact pairs, and the most a vertex can have.
fn pair_count(i: u32) -> u32 { return select(0u, list_len(i), contact_on()); }
fn list_room() -> u32 { return select(0u, LIST, contact_on()); }

// Adds vertex i's pair in list slot s to its elastic block (eg, eh), partners as committed for its
// colour (cpu_vbd.cpp, pair_terms).
fn add_pair(i: u32, s: u32) {
    pm_mode = 1u;
    pm_own = i;
    pm_own_at = xp(i);
    let e = list_entry(i, s);
    let k = e >> 2u;
    let r = kept_rec(k);
    let g = pair_geo(r);
    let c = component(g.c, e & 3u);
    let share = concurrent(r, i);
    if (g.near) {
        let law = pair_law(r, g);
        eg -= (law.y * c) * g.n;
        eh += outer(share * law.z * c * c, g.n);
    }
    let lag = lag_of(k);
    if (lag.w > 0.0) {
        let u = sliding(r, g);
        let cf = friction_factor(lag.w, lag.xyz, u, G.misc.z);
        eg += (c * cf) * tangential(lag.xyz, u);
        eh += diag(share * c * c * cf) - outer(share * c * c * cf, lag.xyz);
    }
}

// The change of the energy of vertex i's pair in list slot s under its trial move.
fn pair_energy_diff(i: u32, s: u32) -> f32 {
    pm_mode = 1u;
    pm_own = i;
    let k = list_entry(i, s) >> 2u;
    var after = 0.0;
    var e = 0.0;
    for (var c = 0u; c < 2u; c++) {
        pm_own_at = xp(i);
        if (c == 0u) {
            pm_own_at = tpp(i);
        }
        e = pair_total(kept_rec(k), k);
        if (c == 0u) {
            after = e;
        }
    }
    return after - e;
}

// True when pair r's first vertex in body b is at `slot`, so a body counts each pair once.
fn first_in_body(r: u32, slot: u32, b: u32) -> bool {
    for (var j = 0u; j < slot; j++) {
        if (body_of(rec_v(r, j)) == b) {
            return false;
        }
    }
    return true;
}

// The energy of the pairs body cfg_body carries through vertex i, at the body configuration
// (cpu_vbd.cpp, body_pair_energy).
fn body_pairs_energy(i: u32) -> f32 {
    if (!contact_on()) {
        return 0.0;
    }
    pm_mode = 2u;
    var e = 0.0;
    for (var s = 0u; s < list_len(i); s++) {
        let entry = list_entry(i, s);
        let k = entry >> 2u;
        let r = kept_rec(k);
        if (first_in_body(r, entry & 3u, cfg_body)) {
            e += pair_total(r, k);
        }
    }
    return e;
}

// Keeps vertex i within its bound of where the last detection saw it plus its reference move
// (cpu_vbd.cpp, clamp).
fn beyond(i: u32, p: Pos) -> bool {
    if (!contact_on()) {
        return false;
    }
    let rb = refb(i);
    return length(diff(p, xdetp(i)) - rb.xyz) > rb.w;
}

fn clamp_move(i: u32, p: Pos) -> Pos {
    if (!contact_on()) {
        return p;
    }
    let rb = refb(i);
    let d = diff(p, xdetp(i)) - rb.xyz;
    let len = length(d);
    if (len > rb.w) {
        return moved(xdetp(i), rb.xyz + (rb.w / len) * d);
    }
    return p;
}

// clamp_move, counting the clamp towards the next detection.
fn clamp_counted(i: u32, p: Pos) -> Pos {
    if (beyond(i, p)) {
        atomicAdd(&F[F_TRUNC], 1u);
        return clamp_move(i, p);
    }
    return p;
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
        return 0.5 * sewing_stiffness(e) * sewing_measure(e, cp(T[sb]) - cp(T[sb + 1u]));
    }
    let r = spring_residual_cp(e);
    return 0.5 * tf(spbase(e) + 2u) * dot(r, r);
}

// red[lid][k] = an item's energy at configuration a = 2^-k, less at configuration 0, for k <
// count; the energy at configuration 0 is evaluated once. A vertex item is its inertia, contact,
// friction and the contact pairs its body carries through it, with the inertia difference in the
// form 0.5 m/h² s.(2 r + s), which keeps its precision. In the rigid step a vertex item also sets
// red[lid][LINE_SEARCH + k] to 1 when configuration k takes it beyond its bound.
fn item_diffs(item: u32, count: u32, lid: u32) {
    let vertex = (item >> 29u) == 0u;
    let i = item & 0x1fffffffu;
    var m = 0.0;
    var p0: Pos;
    var r = vec3<f32>(0.0);
    var e0 = 0.0;
    var a = 1.0;
    // Configuration 0, then a = 1, 1/2, ...: each energy evaluated from one place, as FXC inlines
    // every call.
    for (var k = 0u; k <= count; k++) {
        cfg_a = select(a, 0.0, k == 0u);
        var e = 0.0;
        if (vertex) {
            let p = cpp(i);
            if (k == 0u) {
                p0 = p;
                r = rounded(p0) - yv(i);
                m = mass(i) / (G.g_h.w * G.g_h.w);
            }
            let s = diff(p, p0);
            e = 0.5 * m * dot(s, 2.0 * r + s) + contact_energy(i, p) + body_pairs_energy(i);
            if (k > 0u && cfg_mode == 1u && beyond(i, p)) {
                red[lid][LINE_SEARCH + k - 1u] = 1.0;
            }
        } else {
            e = element_energy(item);
        }
        if (k == 0u) {
            e0 = e;
        } else {
            red[lid][k - 1u] = e - e0;
            a *= 0.5;
        }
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
    let last = T[bb + 3u];
    // Four chunks at a time, whose loads do not wait on one another: one workgroup reads them all.
    var c = T[bb + 2u] + lid;
    for (; c + 3u * WG < last; c += 4u * WG) {
        for (var k = 0u; k < count; k++) {
            red[lid][k] += (W[27u * c + k] + W[27u * (c + WG) + k]) +
                           (W[27u * (c + 2u * WG) + k] + W[27u * (c + 3u * WG) + k]);
        }
    }
    for (; c < last; c += WG) {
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

// Vertex i's substep start x_prev, inertial target y and predicted move: its inertial move when
// that is at least a third of the base query radius, else zero; while the body moves, the move its
// speed gives it, and gravity's share as that grows (cpu_vbd.cpp, step). The first substep of a
// frame runs it as predict; every other substep's runs in the finish of the one before.
fn predict_vertex(i: u32) {
    let x = xp(i);
    let h = G.g_h.w;
    put(2u, i, x);
    var y = rounded(x);
    var predicted = vec3<f32>(0.0);
    if (!frozen(i)) {
        let carried = h * vel(i);
        let gravity = (h * h) * G.g_h.xyz;
        let step_move = carried + gravity;
        y = y + step_move;
        if (G.colliders.z != 0u) {
            let far = length(carried) / G.ct.x;
            predicted = min(1.0, 20.0 * far) * carried + min(1.0, 3.0 * far) * gravity;
        } else if (length(step_move) >= G.ct.x / 3.0) {
            predicted = step_move;
        }
    }
    S[5u * nv() + i] = vec4<f32>(y, 0.0);
    S[16u * nv() + i] = vec4<f32>(predicted, predq(i).w);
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

// Contact pairs body b carries through vertex i, each once per body, as one point: weight s and
// arm qp are the sums of the coefficients and of the coefficient-weighted arms of the pair's
// vertices in the body (cpu_vbd.cpp, rigid_row).
fn add_body_pairs(i: u32, b: u32, c: vec3<f32>) {
    if (!contact_on()) {
        return;
    }
    let kc = G.misc.y;
    pm_mode = 0u;
    for (var at = 0u; at < list_len(i); at++) {
        let entry = list_entry(i, at);
        let k = entry >> 2u;
        let r = kept_rec(k);
        if (!first_in_body(r, entry & 3u, b)) {
            continue;
        }
        let g = pair_geo(r);
        var s = 0.0;
        var qp = vec3<f32>(0.0);
        for (var j = 0u; j < cloth_count(rec_kind(r)); j++) {
            let v = rec_v(r, j);
            if (body_of(v) == b) {
                let cj = component(g.c, j);
                s += cj;
                qp += cj * (xv(v) - c);
            }
        }
        if (g.near) {
            let law = pair_law(r, g);
            add_point(s, qp, -law.y * g.n, 0.0, law.z, g.n);
        }
        let lag = lag_of(k);
        if (lag.w > 0.0) {
            let u = sliding(r, g);
            let cf = friction_factor(lag.w, lag.xyz, u, G.misc.z);
            add_point(s, qp, cf * tangential(lag.xyz, u), cf, -cf, lag.xyz);
        }
    }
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
            add_body_pairs(e, b, c);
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

// Per chunk: the change of each item's energy under the rigid motion scaled by 1, 1/2, ..., 1/128,
// and how many vertices each scale takes beyond their bounds.
@compute @workgroup_size(64)
fn rigid_energy(@builtin(workgroup_id) wid: vec3<u32>, @builtin(local_invocation_index) lid: u32) {
    let chunk = wid.x;
    let b = chunk_body(chunk);
    let ok = load_rigid(b);
    cfg_mode = 1u;
    cfg_body = b;
    for (var k = 0u; k < 2u * LINE_SEARCH; k++) {
        red[lid][k] = 0.0;
    }
    if (ok && lid < chunk_count(chunk)) {
        item_diffs(chunk_item(chunk, lid), LINE_SEARCH, lid);
    }
    reduce(lid, 2u * LINE_SEARCH);
    write_partials(chunk, lid, 2u * LINE_SEARCH);
}

// Per body: records the largest scale of the rigid motion that does not raise its energy and
// takes no vertex beyond its bound (0 for none) in W.
@compute @workgroup_size(64)
fn rigid_apply(@builtin(workgroup_id) wid: vec3<u32>, @builtin(local_invocation_index) lid: u32) {
    let b = wid.x;
    gather_partials(b, lid, 2u * LINE_SEARCH);
    reduce(lid, 2u * LINE_SEARCH);
    if (lid != 0u) {
        return;
    }
    let ok = load_rigid(b);
    var chosen = 0.0;
    var a = 1.0;
    for (var k = 0u; k < LINE_SEARCH; k++) {
        if (red[0][k] <= 0.0 && red[0][LINE_SEARCH + k] == 0.0) {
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
    // No local arrays: FXC keeps a dynamically indexed one in slow indexable memory.
    let v0 = T[hb];
    let v1 = T[hb + 1u];
    let v2 = T[hb + 2u];
    let v3 = T[hb + 3u];
    let a = hinge_angle(xv(v0), xv(v1), xv(v2), xv(v3));
    if (!a.ok) {
        // A degenerate hinge has no gradient (elements.hpp, hinge_angle): it adds nothing.
        return;
    }
    let d = hinge_turn(a.theta, tf(hb + 8u));
    let k = scale * tf(hb + 6u);
    let s = tf(hb + 7u);
    let tangent = k * (1.0 + 3.0 * s * d * d);
    let gi = select(select(a.g3, a.g2, local == 2u), select(a.g1, a.g0, local == 0u), local < 2u);
    eg += (k * (d + s * d * d * d)) * gi;
    eh += outer(tangent, gi);
    let beta = tf(hb + 9u) / G.g_h.w;
    if (beta > 0.0) {
        var rate = dot(a.g0, xv(v0) - prev(v0));
        rate += dot(a.g1, xv(v1) - prev(v1));
        rate += dot(a.g2, xv(v2) - prev(v2));
        rate += dot(a.g3, xv(v3) - prev(v3));
        dg += (beta * tangent * rate) * gi;
        dh += outer(beta * tangent, gi);
    }
}

fn add_spring(k: f32, coefficient: f32, residual: vec3<f32>) {
    eg += (k * coefficient) * residual;
    eh += diag(k * coefficient * coefficient);
}

fn add_sewing(p: u32, coefficient: f32, residual: vec3<f32>) {
    let k = sewing_stiffness(p);
    let len = length(residual);
    if (closed(p) || len <= G.sew.z / k) {
        add_spring(k, coefficient, residual);
        return;
    }
    let n = residual / len;
    let iso = coefficient * coefficient * G.sew.z / len;
    eg += (G.sew.z * coefficient) * n;
    eh += diag(iso) - outer(iso, n);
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

// Adds the block of vertex i's incidence entry k (cpu_vbd.cpp, accumulate): elastic to (eg, eh),
// damping and drag to (dg, dh); a sewing spring only when asked.
fn add_element(i: u32, k: u32, with_sewing: bool) {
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
                add_sewing(e, select(-1.0, 1.0, local == 0u), xv(T[sb]) - xv(T[sb + 1u]));
            }
        }
        default: {
            let sb = spbase(e);
            add_spring(tf(sb + 2u), term_coef(T[sb] + local), spring_residual(e));
        }
    }
}

// Adds this invocation's share of vertex i's block (cpu_vbd.cpp, accumulate): invocation lid takes
// every SOLVE_WG-th of the vertex's elements and then contact pairs; invocation 0 also its inertia,
// collider contact and friction.
fn accumulate(i: u32, with_sewing: bool, lid: u32) {
    let first = T[G.tb1.z + i];
    let elements = T[G.tb1.z + i + 1u] - first;
    let pairs = pair_count(i);
    for (var base = 0u; base < elements + list_room(); base += SOLVE_WG) {
        let j = base + lid;
        if (j < elements) {
            add_element(i, first + j, with_sewing);
        } else if (j - elements < pairs) {
            add_pair(i, j - elements);
        }
    }
    if (lid != 0u) {
        return;
    }
    inertia(i);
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

// A trial position: moved, then held within the vertex's bound (cpu_vbd.cpp, descend).
fn tpp(j: u32) -> Pos {
    if (moving(j)) {
        return clamp_move(j, moved(xp(j), mv_s));
    }
    return xp(j);
}

fn tp(j: u32) -> vec3<f32> { return rounded(tpp(j)); }

// Vertex j after the trial move when ve_trial, else as it is.
var<private> ve_trial: bool;

fn vp(j: u32) -> vec3<f32> {
    if (ve_trial) {
        return tp(j);
    }
    return xv(j);
}

// The change of the energy of vertex i's incidence entry k under the trial move: the element's
// energy after the trial move (ve_trial), then before it.
fn element_energy_diff(k: u32, with_sewing: bool) -> f32 {
    let packed = incidence(k);
    let el = packed >> 5u;
    let kind = (packed >> 3u) & 3u;
    if (kind == 2u && !with_sewing) {
        return 0.0;
    }
    var after = 0.0;
    var e = 0.0;
    for (var c = 0u; c < 2u; c++) {
        ve_trial = c == 0u;
        var v = 0.0;
        switch kind {
            case 0u: {
                let tb = tbase(el);
                v = triangle_energy(tb, vp(T[tb]), vp(T[tb + 1u]), vp(T[tb + 2u]));
            }
            case 1u: {
                let hb = hbase(el);
                let scale = hinge_scale(hb);
                if (scale > 0.0) {
                    v = hinge_energy(hb, vp(T[hb]), vp(T[hb + 1u]), vp(T[hb + 2u]),
                                     vp(T[hb + 3u]));
                }
            }
            case 2u: {
                let sb = sbase(el);
                v = sewing_measure(el, vp(T[sb]) - vp(T[sb + 1u]));
            }
            default: {
                let sb = spbase(el);
                var r = -vec3<f32>(tf(sb + 3u), tf(sb + 4u), tf(sb + 5u));
                for (var l = 0u; l < T[sb + 1u]; l++) {
                    r += term_coef(T[sb] + l) * vp(term_vertex(T[sb] + l));
                }
                v = dot(r, r);
            }
        }
        if (ve_trial) {
            after = v;
        } else if (kind == 0u) {
            e = after - v;
        } else if (kind == 1u) {
            e = hinge_scale(hbase(el)) * (after - v);
        } else if (kind == 2u) {
            e = 0.5 * sewing_stiffness(el) * (after - v);
        } else {
            e = 0.5 * tf(spbase(el) + 2u) * (after - v);
        }
    }
    return e;
}

// This invocation's share of the change of vertex i's part of the incremental potential under the
// trial move (cpu_vbd.cpp, energy), split as in accumulate: every element it belongs to and its
// contact pairs, and on invocation 0 its inertia and collider contact.
fn vertex_energy_diff(i: u32, with_sewing: bool, lid: u32) -> f32 {
    var e = 0.0;
    let first = T[G.tb1.z + i];
    let elements = T[G.tb1.z + i + 1u] - first;
    let pairs = pair_count(i);
    for (var base = 0u; base < elements + list_room(); base += SOLVE_WG) {
        let j = base + lid;
        if (j < elements) {
            e += element_energy_diff(first + j, with_sewing);
        } else if (j - elements < pairs) {
            e += pair_energy_diff(i, j - elements);
        }
    }
    if (lid == 0u) {
        let h = G.g_h.w;
        let s = diff(tpp(i), xp(i));
        e += 0.5 * (mass(i) / (h * h)) * dot(s, 2.0 * (xv(i) - yv(i)) + s);
        e += contact_energy(i, tpp(i)) - contact_energy(i, xp(i));
    }
    return e;
}

// ---- Vertex Block Descent, a workgroup per node --------------------------------------------------
//
// colour_solve runs one pass of every node of a colour, a workgroup of SOLVE_WG invocations per
// node; a node's passes are dispatched in turn. Each invocation sums its share of the node's block
// or line-search energies, and a tree in workgroup memory with a fixed pairing adds the shares, so
// a result is the same from run to run on one device.
//
// FXC, which compiles the shaders on D3D12, refuses a barrier inside a loop whose body holds the
// element and contact-pair loops, so every barrier here is outside any loop but a reduction's own:
// one pass per dispatch, and the line search in two rounds, its first step, then the other seven
// at once.

const SOLVE_WG: u32 = 32u;
const BLOCK: u32 = 24u; // eg, eh's columns, dg, dh's columns

var<workgroup> vb_block: array<array<f32, BLOCK>, SOLVE_WG>;
var<workgroup> vb_energy: array<array<f32, LINE_SEARCH>, SOLVE_WG>;
var<workgroup> vb_step: vec4<f32>;

fn put3(lid: u32, at: u32, v: vec3<f32>) {
    vb_block[lid][at] = v.x;
    vb_block[lid][at + 1u] = v.y;
    vb_block[lid][at + 2u] = v.z;
}

fn sum3(at: u32) -> vec3<f32> {
    return vec3<f32>(vb_block[0][at], vb_block[0][at + 1u], vb_block[0][at + 2u]);
}

// Adds every invocation's (eg, eh, dg, dh) into invocation 0's.
fn reduce_block(lid: u32) {
    put3(lid, 0u, eg);
    put3(lid, 3u, eh[0]);
    put3(lid, 6u, eh[1]);
    put3(lid, 9u, eh[2]);
    put3(lid, 12u, dg);
    put3(lid, 15u, dh[0]);
    put3(lid, 18u, dh[1]);
    put3(lid, 21u, dh[2]);
    workgroupBarrier();
    for (var stride = SOLVE_WG / 2u; stride > 0u; stride >>= 1u) {
        if (lid < stride) {
            for (var c = 0u; c < BLOCK; c++) {
                vb_block[lid][c] += vb_block[lid + stride][c];
            }
        }
        workgroupBarrier();
    }
    if (lid == 0u) {
        eg = sum3(0u);
        eh = mat3x3<f32>(sum3(3u), sum3(6u), sum3(9u));
        dg = sum3(12u);
        dh = mat3x3<f32>(sum3(15u), sum3(18u), sum3(21u));
    }
}

// Adds every invocation's line-search energies vb_energy[lid][first, LINE_SEARCH) into
// vb_energy[0].
fn reduce_energies(lid: u32, first: u32) {
    workgroupBarrier();
    for (var stride = SOLVE_WG / 2u; stride > 0u; stride >>= 1u) {
        if (lid < stride) {
            for (var m = first; m < LINE_SEARCH; m++) {
                vb_energy[lid][m] += vb_energy[lid + stride][m];
            }
        }
        workgroupBarrier();
    }
}

// The trial step of line-search attempt m: d halved m times.
fn attempt_step(d: vec3<f32>, m: u32) -> vec3<f32> { return ldexp(1.0, -i32(m)) * d; }

// This invocation's share of the energy change of the node's vertices [lo, hi) of the node list
// under the trial step s; invocation 0 adds the quadratic model of the damping.
fn trial_energy(lo: u32, hi: u32, with_sewing: bool, s: vec3<f32>, lid: u32) -> f32 {
    let nb = G.tb2.y;
    mv_s = s;
    var e = 0.0;
    if (lid == 0u) {
        e = dot(dg, s) + 0.5 * dot(s, dh * s);
    }
    for (var k = lo; k < hi; k++) {
        e += vertex_energy_diff(T[nb + k], with_sewing, lid);
    }
    return e;
}

// Counts the vertices [lo, hi) that the trial step s takes beyond their bound.
fn count_beyond(lo: u32, hi: u32, s: vec3<f32>) {
    let nb = G.tb2.y;
    for (var k = lo; k < hi; k++) {
        let i = T[nb + k];
        if (beyond(i, moved(xp(i), s))) {
            atomicAdd(&F[F_TRUNC], 1u);
        }
    }
}

// Moves the vertices [lo, hi) by s, each held within its bound.
fn take_step(lo: u32, hi: u32, s: vec3<f32>) {
    let nb = G.tb2.y;
    for (var k = lo; k < hi; k++) {
        let i = T[nb + k];
        set_x(i, clamp_move(i, moved(xp(i), s)));
    }
}

// Moves the node's vertices [lo, hi) of the node list by d.xyz when d.w is not 0 (cpu_vbd.cpp,
// descend): d itself when shorter than 10 µm, else the largest a of 1, 1/2, ..., 1/128 that does
// not raise their energy plus the quadratic model of the damping, which invocation 0 holds. Every
// move is held within the vertex's bound, and each clamp, tried or taken, counts towards the next
// detection, as on the CPU. Invocation 0 moves the vertices. The steps after the first are tried
// at once, and the first that does not raise the energy is taken, as in turn.
fn descend(lo: u32, hi: u32, with_sewing: bool, d: vec4<f32>, lid: u32) {
    var done = d.w == 0.0;
    let nb = G.tb2.y;
    if (!done && dot(d.xyz, d.xyz) < WHOLE_STEP2) {
        if (lid == 0u) {
            for (var k = lo; k < hi; k++) {
                let i = T[nb + k];
                set_x(i, clamp_counted(i, moved(xp(i), d.xyz)));
            }
        }
        done = true;
    }
    // The first step.
    var e = 0.0;
    if (!done) {
        if (lid == 0u) {
            count_beyond(lo, hi, d.xyz);
        }
        e = trial_energy(lo, hi, with_sewing, d.xyz, lid);
    }
    vb_energy[lid][0] = e;
    reduce_energies(lid, 0u);
    // workgroupUniformLoad of a scalar: the whole workgroup takes the same branch.
    if (workgroupUniformLoad(&vb_energy[0][0]) <= 0.0) {
        if (lid == 0u && !done) {
            take_step(lo, hi, d.xyz);
        }
        done = true;
    }
    // The other seven, when the first raised the energy.
    for (var m = 1u; m < LINE_SEARCH; m++) {
        var em = 0.0;
        if (!done) {
            em = trial_energy(lo, hi, with_sewing, attempt_step(d.xyz, m), lid);
        }
        vb_energy[lid][m] = em;
    }
    reduce_energies(lid, 1u);
    if (lid == 0u && !done) {
        for (var m = 1u; m < LINE_SEARCH; m++) {
            let s = attempt_step(d.xyz, m);
            count_beyond(lo, hi, s);
            if (vb_energy[0][m] <= 0.0) {
                take_step(lo, hi, s);
                break;
            }
        }
    }
}

fn inertia(i: u32) {
    let h = G.g_h.w;
    let m = mass(i) / (h * h);
    eg += m * (xv(i) - yv(i));
    eh += diag(m);
}

// Pass Colour.z of each node of the colour, a workgroup per node (cpu_vbd.cpp, solve_node): pass
// 0 the node's common translation, without its own sewing springs, when it has more than one
// vertex and none frozen; pass 1 + j its vertex j unless frozen. A node's last pass records the
// largest move of the iteration for the Chebyshev guard: a vertex's position is final for the
// iteration once its colour is solved.
@compute @workgroup_size(SOLVE_WG)
fn colour_solve(@builtin(workgroup_id) wid: vec3<u32>,
                @builtin(local_invocation_index) lid: u32) {
    let node = T[G.tb2.z + Colour.x + wid.x];
    let first = T[G.tb2.x + node];
    let last = T[G.tb2.x + node + 1u];
    let nb = G.tb2.y;
    let pass_k = Colour.z;
    var any_frozen = false;
    for (var k = first; k < last; k++) {
        any_frozen = any_frozen || frozen(T[nb + k]);
    }
    var lo = first;
    var hi = last;
    var solving = last - first > 1u && !any_frozen;
    if (pass_k > 0u) {
        lo = first + pass_k - 1u;
        hi = lo + 1u;
        solving = lo < last && !frozen(T[nb + min(lo, last - 1u)]);
    }
    eg = vec3<f32>(0.0);
    eh = mat3x3<f32>();
    dg = vec3<f32>(0.0);
    dh = mat3x3<f32>();
    if (solving) {
        for (var k = lo; k < hi; k++) {
            accumulate(T[nb + k], pass_k > 0u, lid);
        }
    }
    reduce_block(lid);
    if (lid == 0u) {
        vb_step = select(vec4<f32>(0.0), solve3(eh + dh, -(eg + dg)), solving);
    }
    mv_node = select(NONE, node, pass_k == 0u);
    mv_vertex = select(T[nb + min(lo, last - 1u)], NONE, pass_k == 0u);
    descend(lo, hi, pass_k > 0u, workgroupUniformLoad(&vb_step), lid);
    if (lid == 0u && pass_k == last - first) {
        for (var k = first; k < last; k++) {
            let i = T[nb + k];
            atomicMax(&F[G.work.y + Iter.x], bitcast<u32>(length(diff(xp(i), km1p(i)))));
        }
    }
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
    x = normal_form(clamp_counted(i, x));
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

// ---- Contact in the substep (cpu_vbd.cpp, step) ---------------------------------------------------

// After the substep's start is chosen, every vertex is held within its bound.
@compute @workgroup_size(64)
fn start_clamp(@builtin(global_invocation_id) id: vec3<u32>) {
    let i = id.x;
    if (i >= nv()) {
        return;
    }
    let x = normal_form(clamp_counted(i, xp(i)));
    put(0u, i, x);
    put(6u, i, x);
}

// Contact partners read the positions committed when their colour started: all of them before the
// colours of an iteration (snapshot), and each colour's own once it is solved (commit).
@compute @workgroup_size(64)
fn snapshot(@builtin(global_invocation_id) id: vec3<u32>) {
    if (id.x < nv()) {
        put(11u, id.x, xp(id.x));
    }
}

@compute @workgroup_size(64)
fn commit(@builtin(global_invocation_id) id: vec3<u32>) {
    if (id.x >= Colour.y) {
        return;
    }
    let node = T[G.tb2.z + Colour.x + id.x];
    for (var k = T[G.tb2.x + node]; k < T[G.tb2.x + node + 1u]; k++) {
        let i = T[G.tb2.y + k];
        put(11u, i, xp(i));
    }
}

// Each kept pair's friction for this iteration, from its normal force at x
// (cpu_vbd.cpp, lag_pair).
@compute @workgroup_size(64)
fn lag_pairs(@builtin(global_invocation_id) id: vec3<u32>,
             @builtin(num_workgroups) groups: vec3<u32>) {
    pm_mode = 0u;
    for (var k = id.x; k < kept_count(); k += groups.x * WG) {
        let r = kept_rec(k);
        let g = pair_geo(r);
        let mu = pair_mu(r);
        var mu_lambda = 0.0;
        if (g.near && mu > 0.0) {
            mu_lambda = mu * pair_law(r, g).y;
        }
        set_lag(k, vec4<f32>(g.n, mu_lambda));
    }
}

// ---- Proximity detection (collision.cpp, Detector) --------------------------------------------------

var<workgroup> wg_u: u32;
var<workgroup> wsum: array<u32, 64>;

// Whether a detection runs now, uniform across the workgroup. Every detection pass starts with it.
fn detecting(lid: u32) -> bool {
    if (lid == 0u) {
        wg_u = atomicLoad(&F[F_DETECT]);
    }
    return workgroupUniformLoad(&wg_u) != 0u;
}

// The exclusive prefix sum of v over the workgroup, in lid order. Call from uniform control flow.
fn workgroup_scan(lid: u32, v: u32) -> u32 {
    wsum[lid] = v;
    for (var stride = 1u; stride < WG; stride *= 2u) {
        workgroupBarrier();
        var add = 0u;
        if (lid >= stride) {
            add = wsum[lid - stride];
        }
        workgroupBarrier();
        wsum[lid] += add;
    }
    workgroupBarrier();
    return wsum[lid] - v;
}

// The cloth's mean predicted move (W, from G.work.w).
fn common_move() -> vec3<f32> { return vec3<f32>(W[G.work.w], W[G.work.w + 1u], W[G.work.w + 2u]); }

// Per vertex workgroup, the sum of its predicted moves, for common_move().
@compute @workgroup_size(64)
fn common_partials(@builtin(global_invocation_id) id: vec3<u32>,
                   @builtin(workgroup_id) wid: vec3<u32>,
                   @builtin(local_invocation_index) lid: u32) {
    var p = vec3<f32>(0.0);
    if (id.x < nv()) {
        p = predq(id.x).xyz;
    }
    red[lid][0] = p.x;
    red[lid][1] = p.y;
    red[lid][2] = p.z;
    reduce(lid, 3u);
    if (lid < 3u) {
        W[G.work.w + 4u + 4u * wid.x + lid] = red[0][lid];
    }
}

// Decides whether a detection runs now: always at the substep start (Iter.x NONE, with predicted
// moves), else once a hundredth of the vertices have been clamped or on the collision period.
// Starts its counters; at the substep start, sums the common move.
@compute @workgroup_size(64)
fn plan(@builtin(local_invocation_index) lid: u32) {
    let start = Iter.x == NONE;
    if (lid == 0u) {
        var go = start;
        if (!start) {
            go = atomicLoad(&F[F_TRUNC]) >= G.cf.z ||
                 (Iter.x > 0u && G.cf.w > 0u && Iter.x % G.cf.w == 0u);
        }
        wg_u = select(0u, 1u, go);
    }
    if (workgroupUniformLoad(&wg_u) == 0u) {
        if (lid == 0u) {
            atomicStore(&F[F_DETECT], 0u);
        }
        return;
    }
    if (start) {
        let groups = (nv() + WG - 1u) / WG;
        var sum = vec3<f32>(0.0);
        for (var g = lid; g < groups; g += WG) {
            let b = G.work.w + 4u + 4u * g;
            sum += vec3<f32>(W[b], W[b + 1u], W[b + 2u]);
        }
        red[lid][0] = sum.x;
        red[lid][1] = sum.y;
        red[lid][2] = sum.z;
        reduce(lid, 3u);
        if (lid < 3u && nv() > 0u) {
            W[G.work.w + lid] = red[0][lid] / f32(nv());
        }
    }
    if (lid == 0u) {
        atomicStore(&F[F_DETECT], 1u);
        atomicStore(&F[F_PREDICTED], select(0u, 1u, start));
        for (var k = F_TRUNC; k < F_OVERFLOW; k++) {
            atomicStore(&F[k], 0u);
        }
        for (var k = F_H; k < F_CHANGED + SPREAD_PASSES; k++) {
            atomicStore(&F[k], 0u);
        }
        atomicAdd(&F[F_DETECTIONS], 1u);
    }
}

// Grid items: cloth triangles, then cloth edges, then body triangles; grid kind 0, 1, 2.
fn nt() -> u32 { return G.tb4.w; }
fn ne() -> u32 { return G.tb4.z; }
fn items() -> u32 { return nt() + ne() + nbt(); }
fn item_kind(t: u32) -> u32 {
    if (t < nt()) {
        return 0u;
    }
    if (t < nt() + ne()) {
        return 1u;
    }
    return 2u;
}
fn edge_v(e: u32) -> vec2<u32> { return vec2<u32>(T[G.tb4.x + 2u * e], T[G.tb4.x + 2u * e + 1u]); }
fn tri_v(f: u32) -> vec3<u32> {
    let tb = tbase(f);
    return vec3<u32>(T[tb], T[tb + 1u], T[tb + 2u]);
}

// Triangle f's flags (gpu_solver.cpp, triangle_flags): bit 0 says its piece faces the body back to
// front; corner k on the cloth's border is bit 1 + k.
fn tri_flags(f: u32) -> u32 { return T[G.tb4.y + 4u * f]; }
fn facing(f: u32) -> f32 { return select(1.0, -1.0, (tri_flags(f) & 1u) != 0u); }

// What the pair tests ask of their own vertex each time, read once.
struct Own {
    v: u32,
    node: u32,
    seams: bool,  // on a seam line
    hooked: bool, // where cloth passes through cloth (hooks), from the copy that the draws pass makes
}
fn own(v: u32) -> Own {
    return Own(v, node_of(v), T[G.tb5.x + v] != T[G.tb5.x + v + 1u], (K[G.kr.w + v] & 4u) != 0u);
}

// Whether the two make no pair: joined, or both where cloth passes through cloth (collision.cpp,
// detect).
fn meet(a: Own, b: u32) -> bool {
    if (a.node == node_of(b)) {
        return true;
    }
    if (a.seams && joined(a.v, b)) {
        return true;
    }
    return a.hooked && (K[G.kr.w + b] & 4u) != 0u;
}

fn apart(a: Own, f: u32) -> bool {
    let t = tri_v(f);
    return !(meet(a, t.x) || meet(a, t.y) || meet(a, t.z));
}

// Whether vertex i's contact at feature `feature` of triangle f counts for f, of the triangles
// sharing that edge or corner: the lowest-numbered one i makes pairs with (collision.cpp, detect).
fn counts(i: Own, f: u32, feature: u32) -> bool {
    if (feature == 0u) {
        return true;
    }
    // The triangle across the edge, or those round the corner.
    let edge = feature <= 3u;
    var first = 0u;
    var last = 1u;
    if (!edge) {
        let v = tri_v(f)[feature - 4u];
        first = T[G.tb1.z + v];
        last = T[G.tb1.z + v + 1u];
    }
    for (var k = first; k < last; k++) {
        var other = NONE; // above every triangle
        if (edge) {
            other = T[G.tb4.y + 4u * f + feature];
        } else {
            let packed = incidence(k);
            if (((packed >> 3u) & 3u) != 0u) {
                continue; // not a triangle
            }
            other = packed >> 5u;
        }
        if (other < f && apart(i, other)) {
            return false;
        }
    }
    return true;
}

// Whether feature `feature` of triangle f lies on the cloth's border (collision.hpp, on_border).
fn on_border(f: u32, feature: u32) -> bool {
    if (feature == 0u) {
        return false;
    }
    if (feature <= 3u) {
        return T[G.tb4.y + 4u * f + feature] == NONE;
    }
    return ((tri_flags(f) >> (feature - 3u)) & 1u) != 0u;
}

// Vertex j's query radius: at the substep start's prep, from its predicted move; else as prep
// stored it.
fn query_of(j: u32, in_prep: bool) -> f32 {
    if (in_prep && atomicLoad(&F[F_PREDICTED]) != 0u) {
        return G.ct.x + 3.0 * length(predq(j).xyz - common_move());
    }
    return predq(j).w;
}

// Item t's box: its centre, its half-size (the largest over the axes), and the query radius of a
// cloth item, by which collision.cpp inflates its box.
struct Extent {
    centre: vec3<f32>,
    half: f32,
    inflate: f32,
}
fn item_extent(t: u32, in_prep: bool) -> Extent {
    var lo = vec3<f32>(BIG);
    var hi = vec3<f32>(-BIG);
    var inflate = 0.0;
    let kind = item_kind(t);
    if (kind == 0u) {
        let v = tri_v(t);
        for (var k = 0u; k < 3u; k++) {
            let p = xv(v[k]);
            lo = min(lo, p);
            hi = max(hi, p);
            inflate = max(inflate, query_of(v[k], in_prep));
        }
    } else if (kind == 1u) {
        let v = edge_v(t - nt());
        for (var k = 0u; k < 2u; k++) {
            let p = xv(v[k]);
            lo = min(lo, p);
            hi = max(hi, p);
            inflate = max(inflate, query_of(v[k], in_prep));
        }
    } else {
        let v = body_tri(t - nt() - ne());
        for (var k = 0u; k < 3u; k++) {
            let p = rounded(body_end(v[k]));
            lo = min(lo, p);
            hi = max(hi, p);
        }
    }
    let half = 0.5 * (hi - lo);
    return Extent(lo + half, max(half.x, max(half.y, half.z)), inflate);
}

// Grid kind k: its largest item half-size, cell size, and first bucket.
fn grid_half(kind: u32) -> f32 { return bitcast<f32>(atomicLoad(&F[F_H + kind])); }
fn cell_size(kind: u32) -> f32 {
    return max(select(G.ct.z, G.ct.w, kind == 2u), grid_half(kind));
}
fn table_first(kind: u32) -> u32 {
    if (kind == 0u) {
        return 0u;
    }
    if (kind == 1u) {
        return G.tables.x;
    }
    return G.tables.x + G.tables.y;
}
fn table_size(kind: u32) -> u32 {
    if (kind == 0u) {
        return G.tables.x;
    }
    if (kind == 1u) {
        return G.tables.y;
    }
    return G.tables.z;
}
fn total_buckets() -> u32 { return G.tables.x + G.tables.y + G.tables.z; }
fn cell_of(p: vec3<f32>, cell: f32) -> vec3<i32> { return vec3<i32>(floor(p / cell)); }
// collision.hpp, HashGrid::hash.
fn bucket(c: vec3<i32>, kind: u32) -> u32 {
    let h = (u32(c.x) * 73856093u) ^ (u32(c.y) * 19349663u) ^ (u32(c.z) * 83492791u);
    return table_first(kind) + (h & (table_size(kind) - 1u));
}
// The layer of a cloth item; 0 for the body's.
fn item_layer(t: u32) -> u32 {
    let kind = item_kind(t);
    if (kind == 0u) {
        return layer_of(tri_v(t).x);
    }
    if (kind == 1u) {
        return layer_of(edge_v(t - nt()).x);
    }
    return 0u;
}
fn item_cell(t: u32) -> vec3<i32> {
    let b = G.kk0.w + 3u * t;
    return vec3<i32>(bitcast<i32>(K[b]), bitcast<i32>(K[b + 1u]), bitcast<i32>(K[b + 2u]));
}
fn bucket_begin(b: u32) -> u32 { return K[G.kk0.x + b]; }

// Entry k of the grids: its item, the item's cell, box and layer. All in one place, so that a
// search turns down an item out of its reach on this one read: a thread waits for each read that
// depends on the one before, and a dispatch for its slowest thread.
const ENTRY: u32 = 10u;
struct Entry {
    item: u32,
    cell: vec3<i32>,
    centre: vec3<f32>,
    half: f32,
    inflate: f32,
    layer: u32,
}
fn entry(k: u32) -> Entry {
    let b = G.kk0.z + ENTRY * k;
    return Entry(
        K[b], vec3<i32>(bitcast<i32>(K[b + 1u]), bitcast<i32>(K[b + 2u]), bitcast<i32>(K[b + 3u])),
        vec3<f32>(bitcast<f32>(K[b + 4u]), bitcast<f32>(K[b + 5u]), bitcast<f32>(K[b + 6u])),
        bitcast<f32>(K[b + 7u]), bitcast<f32>(K[b + 8u]), K[b + 9u]);
}
// No more than the distance from the box [lo, hi] to the item, whatever the rounding.
fn least_gap(e: Entry, lo: vec3<f32>, hi: vec3<f32>) -> f32 {
    let g = max(lo - e.centre, e.centre - hi);
    return (max(g.x, max(g.y, g.z)) - e.half) * 0.9999 - 1e-6;
}
// The cells a query of half-size `reach` round the box [lo, hi] must visit in grid `kind`: every
// item whose own box, widened by the query, overlaps it has its centre in one of them.
fn cells_lo(lo: vec3<f32>, reach: f32, kind: u32) -> vec3<i32> {
    return cell_of(lo - vec3<f32>((reach + grid_half(kind)) * 1.0001 + 1e-7), cell_size(kind));
}
fn cells_hi(hi: vec3<f32>, reach: f32, kind: u32) -> vec3<i32> {
    return cell_of(hi + vec3<f32>((reach + grid_half(kind)) * 1.0001 + 1e-7), cell_size(kind));
}

// Starts a detection: each vertex's query radius (at the substep start), its position as the
// detection sees it, its flags and list; each item's half-size into its grid's largest.
@compute @workgroup_size(64)
fn prep(@builtin(global_invocation_id) id: vec3<u32>, @builtin(num_workgroups) groups: vec3<u32>,
        @builtin(local_invocation_index) lid: u32) {
    if (!detecting(lid)) {
        return;
    }
    let stride = groups.x * WG;
    for (var i = id.x; i < nv(); i += stride) {
        S[16u * nv() + i].w = query_of(i, true);
        put(13u, i, xp(i));
        atomicAnd(&F[G.work.z + G.counts.y + i], 1u);
        K[G.kk1.x + i] = 0u;
        atomicStore(&A[G.ka.y + i], 0u);
        atomicStore(&A[G.ka.z + i], 0u);
    }
    for (var t = id.x; t < items(); t += stride) {
        let box = item_extent(t, true);
        atomicMax(&F[F_H + item_kind(t)], bitcast<u32>(box.half + box.inflate));
    }
}

// Counting sort, 1: each item's cell, and its bucket's count.
@compute @workgroup_size(64)
fn count(@builtin(global_invocation_id) id: vec3<u32>, @builtin(num_workgroups) groups: vec3<u32>,
         @builtin(local_invocation_index) lid: u32) {
    if (!detecting(lid)) {
        return;
    }
    for (var t = id.x; t < items(); t += groups.x * WG) {
        let kind = item_kind(t);
        let c = cell_of(item_extent(t, false).centre, cell_size(kind));
        let b = G.kk0.w + 3u * t;
        K[b] = bitcast<u32>(c.x);
        K[b + 1u] = bitcast<u32>(c.y);
        K[b + 2u] = bitcast<u32>(c.z);
        atomicAdd(&A[G.ka.w + bucket(c, kind)], 1u);
    }
}

// Counting sort, 2 to 4: bucket offsets by an exclusive scan of the counts, blocks of 256 buckets.
@compute @workgroup_size(64)
fn scan_blocks(@builtin(workgroup_id) wid: vec3<u32>, @builtin(num_workgroups) groups: vec3<u32>,
               @builtin(local_invocation_index) lid: u32) {
    if (!detecting(lid)) {
        return;
    }
    for (var block = wid.x; block < G.tables.w; block += groups.x) {
        var sum = 0u;
        for (var k = 0u; k < 4u; k++) {
            let b = 256u * block + 4u * lid + k;
            if (b < total_buckets()) {
                sum += atomicLoad(&A[G.ka.w + b]);
            }
        }
        let before = workgroup_scan(lid, sum);
        if (lid == WG - 1u) {
            K[G.kk0.y + block] = before + sum;
        }
        workgroupBarrier();
    }
}

@compute @workgroup_size(64)
fn scan_sums(@builtin(local_invocation_index) lid: u32) {
    if (!detecting(lid)) {
        return;
    }
    let blocks = G.tables.w;
    let per = (blocks + WG - 1u) / WG;
    let first = min(lid * per, blocks);
    let last = min(first + per, blocks);
    var sum = 0u;
    for (var k = first; k < last; k++) {
        sum += K[G.kk0.y + k];
    }
    var run = workgroup_scan(lid, sum);
    for (var k = first; k < last; k++) {
        let v = K[G.kk0.y + k];
        K[G.kk0.y + k] = run;
        run += v;
    }
}

@compute @workgroup_size(64)
fn scan_offsets(@builtin(workgroup_id) wid: vec3<u32>, @builtin(num_workgroups) groups: vec3<u32>,
                @builtin(local_invocation_index) lid: u32) {
    if (!detecting(lid)) {
        return;
    }
    for (var block = wid.x; block < G.tables.w; block += groups.x) {
        var counts = vec4<u32>(0u);
        for (var k = 0u; k < 4u; k++) {
            let b = 256u * block + 4u * lid + k;
            if (b < total_buckets()) {
                counts[k] = atomicLoad(&A[G.ka.w + b]);
            }
        }
        var run = K[G.kk0.y + block] + workgroup_scan(lid, counts.x + counts.y + counts.z + counts.w);
        for (var k = 0u; k < 4u; k++) {
            let b = 256u * block + 4u * lid + k;
            if (b < total_buckets()) {
                K[G.kk0.x + b] = run;
                run += counts[k];
                if (b + 1u == total_buckets()) {
                    K[G.kk0.x + b + 1u] = run;
                }
            }
        }
        workgroupBarrier();
    }
}

// Counting sort, 5: each item into its bucket. The counts return to zero, ready for the next.
@compute @workgroup_size(64)
fn fill(@builtin(global_invocation_id) id: vec3<u32>, @builtin(num_workgroups) groups: vec3<u32>,
        @builtin(local_invocation_index) lid: u32) {
    if (!detecting(lid)) {
        return;
    }
    for (var t = id.x; t < items(); t += groups.x * WG) {
        let b = bucket(item_cell(t), item_kind(t));
        let slot = bucket_begin(b) + atomicSub(&A[G.ka.w + b], 1u) - 1u;
        let box = item_extent(t, false);
        let cell = item_cell(t);
        let e = G.kk0.z + ENTRY * slot;
        K[e] = t;
        K[e + 1u] = bitcast<u32>(cell.x);
        K[e + 2u] = bitcast<u32>(cell.y);
        K[e + 3u] = bitcast<u32>(cell.z);
        K[e + 4u] = bitcast<u32>(box.centre.x);
        K[e + 5u] = bitcast<u32>(box.centre.y);
        K[e + 6u] = bitcast<u32>(box.centre.z);
        K[e + 7u] = bitcast<u32>(box.half);
        K[e + 8u] = bitcast<u32>(box.inflate);
        K[e + 9u] = item_layer(t);
    }
}

// Appends a record; one without room is counted. tri is a VF record's cloth triangle, else 0.
// The record written, or NONE when the list is full.
fn put_record(kind: u32, side: u32, keep: bool, d: f32, v: vec4<u32>, tri: u32) -> u32 {
    let r = atomicAdd(&F[F_RECORDS], 1u);
    if (r >= G.cb.z) {
        atomicAdd(&F[F_OVERFLOW], 1u);
        return NONE;
    }
    let b = rbase(r);
    R[b] = kind | (side << 2u) | (select(0u, 1u, keep) << 4u) | (tri << 6u);
    R[b + 1u] = bitcast<u32>(d);
    R[b + 2u] = v.x;
    R[b + 3u] = v.y;
    R[b + 4u] = v.z;
    R[b + 5u] = v.w;
    return r;
}

// collision.hpp, flat_crossing.
const FLAT: f32 = 1e-4;

// Whether the segment from 0 to q passes through triangle a, b, c (collision.cpp, pierces).
fn pierces(q: vec3<f32>, a: vec3<f32>, b: vec3<f32>, c: vec3<f32>) -> bool {
    let e1 = b - a;
    let e2 = c - a;
    let h = cross(q, e2);
    let det = dot(e1, h);
    if (abs(det) <= FLAT * length(q) * length(e1) * length(e2)) {
        return false;
    }
    let u = dot(-a, h) / det;
    let r = cross(-a, e1);
    let v = dot(q, r) / det;
    let t = dot(e2, r) / det;
    return u >= 0.0 && v >= 0.0 && u + v <= 1.0 && t >= 0.0 && t <= 1.0;
}

fn hook(v: u32, bits: u32) {
    atomicOr(&F[G.work.z + G.counts.y + v], bits);
}

// One vertex, or sewn to each other and closed: an edge meets a triangle there and passes through nothing.
fn touch(a: u32, b: u32) -> bool {
    return node_of(a) == node_of(b) && (a == b || length(diff(xp(a), xp(b))) <= G.ct.y);
}

fn touches(a: u32, t: vec3<u32>) -> bool {
    return touch(a, t.x) || touch(a, t.y) || touch(a, t.z);
}

// Whether edge v has a vertex on one side of a seam and triangle t one on the other
// (collision.cpp, across).
fn across(v: vec2<u32>, t: vec3<u32>) -> bool {
    for (var c = 0u; c < 6u; c++) {
        let a = v[c / 3u];
        let b = t[c % 3u];
        for (var i = T[G.tb5.x + a]; i < T[G.tb5.x + a + 1u]; i++) {
            for (var j = T[G.tb5.x + b]; j < T[G.tb5.x + b + 1u]; j++) {
                if (T[G.tb5.y + 3u * i] == (T[G.tb5.y + 3u * j] ^ 1u)) {
                    return true;
                }
            }
        }
    }
    return false;
}

// Record r, of an edge that passes through a triangle (hooks), becomes the pair that moves the edge
// along the triangle the way that shortens the line in which the two sheets cross
// (collision.cpp, detect).
fn draw_out(r: u32) {
    let v = vec2<u32>(rec_v(r, 0u), rec_v(r, 1u));
    let f = rec_v(r, 2u);
    let t = tri_v(f);
    let origin = xp(v.x);
    let q = diff(xp(v.y), origin);
    let a = diff(xp(t.x), origin);
    let normal = unit_or_zero(cross(diff(xp(t.y), origin) - a, diff(xp(t.z), origin) - a));
    let along = unit_or_zero(q);
    let rise = dot(along, normal);
    var pull = vec3<f32>(0.0);
    for (var k = T[G.tb1.z + v.x]; k < T[G.tb1.z + v.x + 1u]; k++) {
        let packed = incidence(k);
        if (((packed >> 3u) & 3u) != 0u) {
            continue; // not a triangle
        }
        let g = tri_v(packed >> 5u);
        if (g.x != v.y && g.y != v.y && g.z != v.y) {
            continue;
        }
        let into = diff(xp(g.x ^ g.y ^ g.z ^ v.x ^ v.y), origin);
        // Into triangle g from the edge, along the line it shares with t.
        var line = unit_or_zero(cross(normal, cross(along, into)));
        if (dot(line, into - dot(into, along) * along) < 0.0) {
            line = -line;
        }
        pull += line;
        if (rise != 0.0) {
            pull -= (2.0 * dot(along, line) / rise) * normal;
        }
    }
    let size = length(pull);
    if (!(size > 0.1)) {
        return; // the record is not kept
    }
    let nearer = abs(dot(a, normal)) <= abs(dot(q - a, normal));
    let b = rbase(r);
    R[b] = VF | (3u << 4u) | (f << 6u);
    R[b + 1u] = pack2x16snorm(octahedron(pull / size));
    R[b + 2u] = select(v.y, v.x, nearer);
    R[b + 3u] = t.x;
    R[b + 4u] = t.y;
    R[b + 5u] = t.z;
}

// Only the hooks pass has made records yet. Its flags are now final: a copy for `own` and `meet`,
// as atomic reads are slow.
@compute @workgroup_size(64)
fn draws(@builtin(global_invocation_id) id: vec3<u32>, @builtin(num_workgroups) groups: vec3<u32>,
         @builtin(local_invocation_index) lid: u32) {
    if (!detecting(lid)) {
        return;
    }
    for (var r = id.x; r < records(); r += groups.x * WG) {
        draw_out(r);
    }
    for (var i = id.x; i < nv(); i += groups.x * WG) {
        K[G.kr.w + i] = atomicLoad(&F[G.work.z + G.counts.y + i]);
    }
}

// Flags the vertices of each edge that passes through a triangle, and the triangle's: bit 1 between
// layers; bit 2 within a layer or across a seam the edge lies on, which also makes a record of the
// edge and the triangle for the draws pass (collision.cpp, find_hooked). prep clears the flags.
@compute @workgroup_size(64)
fn hooks(@builtin(global_invocation_id) id: vec3<u32>, @builtin(num_workgroups) groups: vec3<u32>,
         @builtin(local_invocation_index) lid: u32) {
    if (!detecting(lid)) {
        return;
    }
    let any_astray = (G.cf.y & 2u) != 0u;
    for (var e = id.x; e < ne(); e += groups.x * WG) {
        let v = edge_v(e);
        let x0 = xp(v.x);
        let q = diff(xp(v.y), x0);
        let low = min(rounded(x0), xv(v.y));
        let high = max(rounded(x0), xv(v.y));
        let lo = cells_lo(low, 0.0, 0u);
        let hi = cells_hi(high, 0.0, 0u);
        for (var z = lo.z; z <= hi.z; z++) {
            for (var y = lo.y; y <= hi.y; y++) {
                for (var x = lo.x; x <= hi.x; x++) {
                    let c = vec3<i32>(x, y, z);
                    let b = bucket(c, 0u);
                    for (var k = bucket_begin(b); k < bucket_begin(b + 1u); k++) {
                        let item = entry(k);
                        if (any(item.cell != c) || least_gap(item, low, high) > 0.0) {
                            continue;
                        }
                        let f = item.item;
                        let t = tri_v(f);
                        if (!pierces(q, diff(xp(t.x), x0), diff(xp(t.y), x0), diff(xp(t.z), x0))) {
                            continue;
                        }
                        let layers = layer_of(v.x) != layer_of(t.x);
                        var bits = select(0u, 2u, layers && any_astray);
                        if ((!layers || across(v, t)) && !touches(v.x, t) && !touches(v.y, t)) {
                            bits |= 4u;
                            put_record(EE, 0u, false, BIG, vec4<u32>(v, f, NONE), 0u);
                        }
                        hook(v.x, bits);
                        hook(v.y, bits);
                        hook(t.x, bits);
                        hook(t.y, bits);
                        hook(t.z, bits);
                    }
                }
            }
        }
    }
}

// Vertex i's vertex-triangle pairs (collision.cpp, Detector::detect), and its word in K: bit 0
// set when it is free to pass through another layer, being on its wrong side, and above it 1 + the record of its
// one-sided pair, 0 when none is (the `sides` pass reads it).
fn near_cloth(i: u32) {
    pm_mode = 0u;
    let x0 = xp(i);
    let p = rounded(x0);
    let q = predq(i).w;
    let lo = cells_lo(p, q, 0u);
    let hi = cells_hi(p, q, 0u);
    var nearest = BIG;
    var nearest_f = NONE;
    var nearest_side = 1.0;
    var nearest_r = NONE;
    var nearest_border = false;
    var nearest_joined = BIG; // how near cloth of another layer joined to i by a seam comes
    let me = own(i);
    let layer = layer_of(i);
    let widest = q + grid_half(0u); // no triangle farther than this makes a pair with i
    for (var z = lo.z; z <= hi.z; z++) {
        for (var y = lo.y; y <= hi.y; y++) {
            for (var x = lo.x; x <= hi.x; x++) {
                let c = vec3<i32>(x, y, z);
                let b = bucket(c, 0u);
                for (var k = bucket_begin(b); k < bucket_begin(b + 1u); k++) {
                    let e = entry(k);
                    if (any(e.cell != c)) {
                        continue;
                    }
                    let layers = e.layer != layer;
                    let gap = least_gap(e, p, p);
                    // Cloth of another layer is wanted beyond the query, for nearest_joined.
                    if (gap >= widest || (gap >= q + e.inflate && !layers)) {
                        continue;
                    }
                    let f = e.item;
                    let t = tri_v(f);
                    let a = diff(xp(t.x), x0);
                    let bb = diff(xp(t.y), x0);
                    let cc = diff(xp(t.z), x0);
                    let tp = closest_on_triangle(vec3<f32>(0.0), a, bb, cc);
                    let on = tp.w.x * a + tp.w.y * bb + tp.w.z * cc;
                    let d = length(on);
                    let within = d < q + e.inflate;
                    if (!within && !layers) {
                        continue;
                    }
                    if (!apart(me, f)) {
                        if (layers) {
                            nearest_joined = min(nearest_joined, d);
                        }
                        continue;
                    }
                    if (!within) {
                        continue;
                    }
                    let feature = tp.feature;
                    let keep = counts(me, f, feature);
                    // Between layers: one-sided for the nearest of them only (the `sides` pass).
                    let side = select(0u, select(2u, 1u, layer > e.layer), layers);
                    let r = put_record(VF, side, keep, d, vec4<u32>(i, t.x, t.y, t.z), f);
                    if (side != 0u && (d < nearest || (d == nearest && f < nearest_f))) {
                        nearest = d;
                        nearest_f = f;
                        nearest_r = r;
                        nearest_border = on_border(f, feature);
                        nearest_side = select(-1.0, 1.0, side == 1u) *
                                       dot(-on, cloth_pseudo(f, feature, a, bb, cc, x0));
                    }
                }
            }
        }
    }
    // Only the nearest other layer's closest point says which side of it the vertex is on, unless
    // that point is on the border or seam-joined cloth of another layer is nearer still
    // (collision.cpp). A vertex on the wrong side from the start must be free to cross back, and
    // while its cloth crosses the other layer; any other came round an edge, and its pairs stay
    // plain contact.
    let start = atomicLoad(&F[G.work.z + G.counts.y + i]) & 3u;
    let hooked = start == 3u;
    if (nearest_r != NONE && !nearest_border && nearest < nearest_joined &&
        (nearest_side >= 0.0 || start != 0u)) {
        K[G.kk1.x + i] = ((nearest_r + 1u) << 1u) | select(0u, 1u, hooked || nearest_side < 0.0);
    } else {
        K[G.kk1.x + i] = select(0u, 1u, hooked);
    }
}

// Settles the side of each vertex-triangle pair between layers from its vertex's word in K
// (near_cloth): the vertex's one-sided pair keeps its side; when the vertex is on the wrong side
// its other pairs with other layers are dropped, otherwise they are plain contact.
@compute @workgroup_size(64)
fn sides(@builtin(global_invocation_id) id: vec3<u32>, @builtin(num_workgroups) groups: vec3<u32>,
         @builtin(local_invocation_index) lid: u32) {
    if (!detecting(lid)) {
        return;
    }
    for (var r = id.x; r < records(); r += groups.x * WG) {
        if (rec_kind(r) != VF || rec_side_code(r) == 0u) {
            continue;
        }
        let w = K[G.kk1.x + rec_v(r, 0u)];
        if ((w >> 1u) == r + 1u) {
            continue;
        }
        let b = rbase(r);
        let cleared = R[b] & ~(3u << 2u);
        if ((w & 1u) != 0u) {
            R[b] = (cleared | (3u << 2u)) & ~(1u << 4u); // dropped, and not kept
        } else {
            R[b] = cleared;
        }
    }
}

// Vertex i's nearest body triangle within reach; a farther one in the cells visited never wins.
fn near_body(i: u32) {
    let x0 = xp(i);
    let p = rounded(x0);
    var reach = predq(i).w + DEPTH_BODY;
    if (atomicLoad(&F[F_PREDICTED]) != 0u) {
        reach += 3.0 * length(predq(i).xyz);
    }
    let lo = cells_lo(p, reach, 2u);
    let hi = cells_hi(p, reach, 2u);
    var best = BIG;
    var best_f = NONE;
    let first = nt() + ne();
    for (var z = lo.z; z <= hi.z; z++) {
        for (var y = lo.y; y <= hi.y; y++) {
            for (var x = lo.x; x <= hi.x; x++) {
                let c = vec3<i32>(x, y, z);
                let b = bucket(c, 2u);
                for (var k = bucket_begin(b); k < bucket_begin(b + 1u); k++) {
                    let e = entry(k);
                    if (any(e.cell != c)) {
                        continue;
                    }
                    let gap = least_gap(e, p, p);
                    if (gap >= reach || gap > best) {
                        continue;
                    }
                    let f = e.item - first;
                    let v = body_tri(f);
                    let a = diff(body_end(v.x), x0);
                    let bb = diff(body_end(v.y), x0);
                    let cc = diff(body_end(v.z), x0);
                    let tp = closest_on_triangle(vec3<f32>(0.0), a, bb, cc);
                    let d = length(tp.w.x * a + tp.w.y * bb + tp.w.z * cc);
                    if (d < reach && (d < best || (d == best && f < best_f))) {
                        best = d;
                        best_f = f;
                    }
                }
            }
        }
    }
    if (best_f != NONE) {
        put_record(VB, 0u, true, BIG, vec4<u32>(i, best_f, NONE, NONE), 0u);
    }
}

// Body vertex j through the nearest cloth triangle of a layer within the query (its depth plus the
// triangle's query radius); a farther one in the cells visited never wins. Returns the next layer
// that may be within it, or NONE.
fn near_face(j: u32, layer: u32) -> u32 {
    let q0 = body_end(j);
    let p = rounded(q0);
    let normal = body_vnormal(j);
    let lo = cells_lo(p, DEPTH_FACE, 0u);
    let hi = cells_hi(p, DEPTH_FACE, 0u);
    var next = NONE;
    var best = BIG;
    var best_f = NONE;
    var best_signed = 0.0;
    for (var z = lo.z; z <= hi.z; z++) {
        for (var y = lo.y; y <= hi.y; y++) {
            for (var x = lo.x; x <= hi.x; x++) {
                let c = vec3<i32>(x, y, z);
                let b = bucket(c, 0u);
                for (var k = bucket_begin(b); k < bucket_begin(b + 1u); k++) {
                    let e = entry(k);
                    if (any(e.cell != c) || least_gap(e, p, p) >= DEPTH_FACE + e.inflate) {
                        continue;
                    }
                    if (e.layer != layer) {
                        next = select(next, min(next, e.layer), e.layer > layer);
                        continue;
                    }
                    let f = e.item;
                    let t = tri_v(f);
                    let a = diff(xp(t.x), q0);
                    let bb = diff(xp(t.y), q0);
                    let cc = diff(xp(t.z), q0);
                    let tp = closest_on_triangle(vec3<f32>(0.0), a, bb, cc);
                    let on = tp.w.x * a + tp.w.y * bb + tp.w.z * cc;
                    let d = length(on);
                    if (d < DEPTH_FACE + e.inflate && (d < best || (d == best && f < best_f))) {
                        best = d;
                        best_f = f;
                        best_signed = select(-d, d, dot(on, normal) >= 0.0);
                    }
                }
            }
        }
    }
    if (best_f == NONE) {
        return next;
    }
    let t = tri_v(best_f);
    let tq = max(predq(t.x).w, max(predq(t.y).w, predq(t.z).w));
    if (best_signed > -DEPTH_FACE && best_signed < tq) {
        put_record(BF, 0u, true, BIG, vec4<u32>(t.x, t.y, t.z, j), 0u);
    }
    return next;
}

// Vertex-triangle and vertex-body pairs per cloth vertex, then body vertex-triangle pairs.
@compute @workgroup_size(64)
fn near(@builtin(global_invocation_id) id: vec3<u32>, @builtin(num_workgroups) groups: vec3<u32>,
        @builtin(local_invocation_index) lid: u32) {
    if (!detecting(lid)) {
        return;
    }
    for (var t = id.x; t < nv() + nbv(); t += groups.x * WG) {
        if (t >= nv()) {
            // One pair for each layer of cloth on it (collision.cpp, detect).
            for (var layer = 0u; layer != NONE;) {
                layer = near_face(t - nv(), layer);
            }
            continue;
        }
        if (G.cf.y != 0u) {
            near_cloth(t);
        }
        if (nbt() > 0u) {
            near_body(t);
        }
    }
}

// Whether vertex v is on the wrong side of another layer, and free to cross back (near_cloth).
fn wrong(v: u32) -> bool { return (K[G.kk1.x + v] & 1u) != 0u; }

// Edge-edge pairs, each once, from its lower-numbered edge, once every vertex's side is known.
@compute @workgroup_size(64)
fn edges(@builtin(global_invocation_id) id: vec3<u32>, @builtin(num_workgroups) groups: vec3<u32>,
         @builtin(local_invocation_index) lid: u32) {
    if (!detecting(lid)) {
        return;
    }
    for (var e1 = id.x; e1 < ne(); e1 += groups.x * WG) {
        let a = edge_v(e1);
        let x0 = xp(a.x);
        let pa = rounded(x0);
        let pb = xv(a.y);
        let q1 = max(predq(a.x).w, predq(a.y).w);
        let low = min(pa, pb);
        let high = max(pa, pb);
        let lo = cells_lo(low, q1, 1u);
        let hi = cells_hi(high, q1, 1u);
        let own_x = own(a.x);
        let own_y = own(a.y);
        let layer = layer_of(a.x);
        let bb = diff(xp(a.y), x0);
        let wrong_a = wrong(a.x) || wrong(a.y);
        for (var z = lo.z; z <= hi.z; z++) {
            for (var y = lo.y; y <= hi.y; y++) {
                for (var x = lo.x; x <= hi.x; x++) {
                    let c = vec3<i32>(x, y, z);
                    let b = bucket(c, 1u);
                    for (var k = bucket_begin(b); k < bucket_begin(b + 1u); k++) {
                        let e = entry(k);
                        if (any(e.cell != c) || e.item <= e1 + nt() ||
                            least_gap(e, low, high) >= q1 + e.inflate) {
                            continue;
                        }
                        let o = edge_v(e.item - nt());
                        let cc = diff(xp(o.x), x0);
                        let dd = diff(xp(o.y), x0);
                        let st = closest_on_segments(vec3<f32>(0.0), bb, cc, dd);
                        let d = length(st.x * bb - (cc + st.y * (dd - cc)));
                        if (!(d < q1 + e.inflate)) {
                            continue;
                        }
                        if (meet(own_x, o.x) || meet(own_y, o.x) || meet(own_x, o.y) ||
                            meet(own_y, o.y)) {
                            continue;
                        }
                        if (layer != e.layer && (wrong_a || wrong(o.x) || wrong(o.y))) {
                            continue;
                        }
                        let keep = st.x > 0.0 && st.x < 1.0 && st.y > 0.0 && st.y < 1.0;
                        put_record(EE, 0u, keep, d, vec4<u32>(a.x, a.y, o.x, o.y), 0u);
                    }
                }
            }
        }
    }
}

// The record's distance as it limits the bounds: BIG for a body, a drawn or a dropped pair, and for
// a one-sided pair whose vertex is on the wrong side of it.
fn rec_limit(r: u32) -> f32 {
    if (rec_drawn(r)) {
        return BIG;
    }
    if (rec_kind(r) == VF && rec_side_code(r) != 0u &&
        (rec_side_code(r) == 3u || wrong(rec_v(r, 0u)))) {
        return BIG;
    }
    return rec_dist(r);
}

// Vertex v's reference move in spread pass `k` (1 to SPREAD_PASSES), or as the reference pass
// fixed it (pass 0).
fn reference_of(v: u32, pass_k: u32) -> vec3<f32> {
    if (pass_k == 0u) {
        return refb(v).xyz;
    }
    let flag = atomicLoad(&A[G.ka.y + v]);
    if (flag != 0u && flag < pass_k) {
        return common_move();
    }
    return predq(v).xyz;
}

// The largest difference between the reference moves of the record's two sides.
fn rec_spread(r: u32, pass_k: u32) -> f32 {
    let split = select(2u, 1u, rec_kind(r) == VF);
    var most = 0.0;
    for (var a = 0u; a < split; a++) {
        let ra = reference_of(rec_v(r, a), pass_k);
        for (var b = split; b < 4u; b++) {
            most = max(most, length(ra - reference_of(rec_v(r, b), pass_k)));
        }
    }
    return most;
}

// Predictions that would close a record's gap by half or more are replaced by the common move for
// every vertex of the record (collision.cpp, finish). Pass k reads the replacements of the passes
// before it, so the result does not depend on the order of the threads; after SPREAD_PASSES
// passes that still replace, every vertex takes the common move.
@compute @workgroup_size(64)
fn spread(@builtin(global_invocation_id) id: vec3<u32>, @builtin(num_workgroups) groups: vec3<u32>,
          @builtin(local_invocation_index) lid: u32) {
    if (!detecting(lid)) {
        return;
    }
    let pass_k = Colour.x;
    if (atomicLoad(&F[F_PREDICTED]) == 0u ||
        (pass_k > 1u && atomicLoad(&F[F_CHANGED + pass_k - 2u]) == 0u)) {
        return;
    }
    for (var r = id.x; r < records(); r += groups.x * WG) {
        let d = rec_limit(r);
        if (!(d < BIG) || !(rec_spread(r, pass_k) > 0.5 * d)) {
            continue;
        }
        for (var j = 0u; j < 4u; j++) {
            let v = rec_v(r, j);
            if (atomicLoad(&A[G.ka.y + v]) == 0u) {
                atomicStore(&A[G.ka.y + v], pass_k);
                atomicStore(&F[F_CHANGED + pass_k - 1u], 1u);
            }
        }
    }
}

// Each vertex's reference move, and its bound's start: its query radius.
@compute @workgroup_size(64)
fn reference(@builtin(global_invocation_id) id: vec3<u32>,
             @builtin(num_workgroups) groups: vec3<u32>,
             @builtin(local_invocation_index) lid: u32) {
    if (!detecting(lid)) {
        return;
    }
    let predicted = atomicLoad(&F[F_PREDICTED]) != 0u;
    let all = atomicLoad(&F[F_CHANGED + SPREAD_PASSES - 1u]) != 0u;
    for (var i = id.x; i < nv(); i += groups.x * WG) {
        var r = vec3<f32>(0.0);
        if (predicted) {
            r = select(predq(i).xyz, common_move(), all || atomicLoad(&A[G.ka.y + i]) != 0u);
        }
        S[15u * nv() + i] = vec4<f32>(r, BIG);
        atomicStore(&A[G.ka.x + i], bitcast<u32>(predq(i).w));
    }
}

// Each vertex of a pair moves at most gamma (distance - spread) from its reference.
@compute @workgroup_size(64)
fn bound(@builtin(global_invocation_id) id: vec3<u32>, @builtin(num_workgroups) groups: vec3<u32>,
         @builtin(local_invocation_index) lid: u32) {
    if (!detecting(lid)) {
        return;
    }
    for (var r = id.x; r < records(); r += groups.x * WG) {
        let d = rec_limit(r);
        if (!(d < BIG)) {
            continue;
        }
        let slack = bitcast<u32>(max(d - rec_spread(r, 0u), 0.0));
        for (var j = 0u; j < 4u; j++) {
            atomicMin(&A[G.ka.x + rec_v(r, j)], slack);
        }
    }
}

fn bound_now(v: u32) -> f32 { return GAMMA * bitcast<f32>(atomicLoad(&A[G.ka.x + v])); }

// Keeps the pairs that can close to their contact distance within the bounds, and lists each in
// its cloth vertices' lists.
@compute @workgroup_size(64)
fn keep(@builtin(global_invocation_id) id: vec3<u32>, @builtin(num_workgroups) groups: vec3<u32>,
        @builtin(local_invocation_index) lid: u32) {
    if (!detecting(lid)) {
        return;
    }
    for (var r = id.x; r < records(); r += groups.x * WG) {
        if (!rec_keep(r)) {
            continue;
        }
        let kind = rec_kind(r);
        let d = rec_limit(r);
        if (d < BIG) {
            let split = select(2u, 1u, kind == VF);
            var side_a = 0.0;
            var side_b = 0.0;
            for (var j = 0u; j < 4u; j++) {
                if (j < split) {
                    side_a = max(side_a, bound_now(rec_v(r, j)));
                } else {
                    side_b = max(side_b, bound_now(rec_v(r, j)));
                }
            }
            if (!(d - rec_spread(r, 0u) - side_a - side_b < pair_radius(r))) {
                continue;
            }
        }
        let k = atomicAdd(&F[F_KEPT], 1u);
        if (k >= G.cb.w) {
            atomicAdd(&F[F_OVERFLOW], 1u);
            continue;
        }
        R[G.kr.y + k] = r;
        set_lag(k, vec4<f32>(0.0));
        atomicAdd(&F[F_VF + kind], 1u);
        for (var j = 0u; j < cloth_count(kind); j++) {
            let v = rec_v(r, j);
            let s = atomicAdd(&A[G.ka.z + v], 1u);
            if (s < LIST) {
                K[G.kk1.z + LIST * v + s] = (k << 2u) | j;
            } else {
                    atomicAdd(&F[F_OVERFLOW], 1u);
            }
        }
    }
}

// Whether list entry e comes before f: by its pair's kind and vertices, then its slot.
fn entry_before(e: u32, f: u32) -> bool {
    let a = kept_rec(e >> 2u);
    let b = kept_rec(f >> 2u);
    for (var w = 0u; w < 6u; w++) {
        if (w == 1u && !rec_drawn(a)) {
            continue; // the distance
        }
        var x = R[rbase(a) + w];
        var y = R[rbase(b) + w];
        if (w == 0u) {
            x = x & 35u; // the kind, and whether it is drawn
            y = y & 35u;
        }
        if (x != y) {
            return x < y;
        }
    }
    return (e & 3u) < (f & 3u);
}

// Each vertex's bound, and its list in a fixed order.
@compute @workgroup_size(64)
fn finalize(@builtin(global_invocation_id) id: vec3<u32>,
            @builtin(num_workgroups) groups: vec3<u32>,
            @builtin(local_invocation_index) lid: u32) {
    if (!detecting(lid)) {
        return;
    }
    for (var i = id.x; i < nv(); i += groups.x * WG) {
        S[15u * nv() + i].w = bound_now(i);
        let n = min(atomicLoad(&A[G.ka.z + i]), LIST);
        K[G.kk1.y + i] = n;
        let first = G.kk1.z + LIST * i;
        for (var s = 1u; s < n; s++) {
            let e = K[first + s];
            var t = s;
            while (t > 0u && entry_before(e, K[first + t - 1u])) {
                K[first + t] = K[first + t - 1u];
                t--;
            }
            K[first + t] = e;
        }
    }
}
