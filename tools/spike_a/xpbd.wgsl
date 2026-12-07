// Spike A: minimal XPBD cloth step. Mirrors CpuXpbd in xpbd.cpp.

struct Params {
    gravity_h: vec4<f32>, // xyz gravity, w = substep h
    misc: vec4<f32>,      // x = velocity keep factor, z = thickness
    counts: vec4<u32>,    // x = colour start, y = colour size, z = vertex count, w = constraint count
    sphere: vec4<f32>,
    cap_a: vec4<f32>,
    cap_b: vec4<f32>,     // w = capsule radius
}

struct Constraint {
    v: vec4<u32>,
    p: vec4<f32>, // x = rest length, y = compliance, z = 1 for a hinge
}

@group(0) @binding(0) var<uniform> P: Params;
@group(0) @binding(1) var<storage, read_write> X: array<vec4<f32>>; // w = mass (0 = pinned)
@group(0) @binding(2) var<storage, read_write> Prev: array<vec4<f32>>;
@group(0) @binding(3) var<storage, read_write> Vel: array<vec4<f32>>;
@group(0) @binding(4) var<storage, read_write> Lambda: array<f32>;
@group(0) @binding(5) var<storage, read> Cons: array<Constraint>;

fn inv_mass(i: u32) -> f32 {
    let m = X[i].w;
    return select(0.0, 1.0 / m, m > 0.0);
}

fn move_by(i: u32, d: vec3<f32>) {
    let x = X[i];
    X[i] = vec4<f32>(x.xyz + d, x.w);
}

@compute @workgroup_size(64)
fn predict(@builtin(global_invocation_id) id: vec3<u32>) {
    let i = id.x;
    if (i < P.counts.w) {
        Lambda[i] = 0.0;
    }
    if (i >= P.counts.z) {
        return;
    }
    let x = X[i];
    Prev[i] = x;
    if (x.w > 0.0) {
        let v = Vel[i].xyz + P.gravity_h.w * P.gravity_h.xyz;
        Vel[i] = vec4<f32>(v, 0.0);
        X[i] = vec4<f32>(x.xyz + P.gravity_h.w * v, x.w);
    }
}

@compute @workgroup_size(64)
fn project(@builtin(global_invocation_id) id: vec3<u32>) {
    if (id.x >= P.counts.y) {
        return;
    }
    let k = P.counts.x + id.x;
    let c = Cons[k];
    let h = P.gravity_h.w;
    let alpha = c.p.y / (h * h);
    if (c.p.z == 0.0) {
        let d = X[c.v.x].xyz - X[c.v.y].xyz;
        let len = length(d);
        let w0 = inv_mass(c.v.x);
        let w1 = inv_mass(c.v.y);
        if (len <= 0.0 || w0 + w1 <= 0.0) {
            return;
        }
        let n = (1.0 / len) * d;
        let dl = (-(len - c.p.x) - alpha * Lambda[k]) / (w0 + w1 + alpha);
        Lambda[k] = Lambda[k] + dl;
        move_by(c.v.x, (w0 * dl) * n);
        move_by(c.v.y, -(w1 * dl) * n);
        return;
    }
    let p0 = X[c.v.x].xyz;
    let p1 = X[c.v.y].xyz;
    let p2 = X[c.v.z].xyz;
    let p3 = X[c.v.w].xyz;
    let ev = p3 - p2;
    let n1 = cross(p0 - p2, p0 - p3);
    let n2 = cross(p1 - p3, p1 - p2);
    let n1sq = dot(n1, n1);
    let n2sq = dot(n2, n2);
    let elen = length(ev);
    if (n1sq <= 0.0 || n2sq <= 0.0 || elen <= 0.0) {
        return;
    }
    let m1 = (1.0 / sqrt(n1sq)) * n1;
    let m2 = (1.0 / sqrt(n2sq)) * n2;
    let theta = atan2(dot(cross(m1, m2), (1.0 / elen) * ev), dot(m1, m2));
    let g1 = (1.0 / n1sq) * n1;
    let g2 = (1.0 / n2sq) * n2;
    let q0 = -elen * g1;
    let q1 = -elen * g2;
    let q2 = -((dot(p0 - p3, ev) / elen) * g1 + (dot(p1 - p3, ev) / elen) * g2);
    let q3 = (dot(p0 - p2, ev) / elen) * g1 + (dot(p1 - p2, ev) / elen) * g2;
    let w0 = inv_mass(c.v.x);
    let w1 = inv_mass(c.v.y);
    let w2 = inv_mass(c.v.z);
    let w3 = inv_mass(c.v.w);
    let denom = alpha + w0 * dot(q0, q0) + w1 * dot(q1, q1) + w2 * dot(q2, q2) + w3 * dot(q3, q3);
    if (denom <= 0.0) {
        return;
    }
    let dl = (-theta - alpha * Lambda[k]) / denom;
    Lambda[k] = Lambda[k] + dl;
    move_by(c.v.x, (w0 * dl) * q0);
    move_by(c.v.y, (w1 * dl) * q1);
    move_by(c.v.z, (w2 * dl) * q2);
    move_by(c.v.w, (w3 * dl) * q3);
}

fn push_out(x: vec3<f32>, closest: vec3<f32>, radius: f32) -> vec3<f32> {
    let d = x - closest;
    let dist = length(d);
    if (dist < radius && dist > 0.0) {
        return closest + (radius / dist) * d;
    }
    return x;
}

@compute @workgroup_size(64)
fn collide(@builtin(global_invocation_id) id: vec3<u32>) {
    let i = id.x;
    if (i >= P.counts.z) {
        return;
    }
    let x4 = X[i];
    if (x4.w == 0.0) {
        return;
    }
    var x = push_out(x4.xyz, P.sphere.xyz, P.sphere.w + P.misc.z);
    let ab = P.cap_b.xyz - P.cap_a.xyz;
    let s = clamp(dot(x - P.cap_a.xyz, ab) / dot(ab, ab), 0.0, 1.0);
    x = push_out(x, P.cap_a.xyz + s * ab, P.cap_b.w + P.misc.z);
    X[i] = vec4<f32>(x, x4.w);
}

@compute @workgroup_size(64)
fn finish(@builtin(global_invocation_id) id: vec3<u32>) {
    let i = id.x;
    if (i >= P.counts.z) {
        return;
    }
    let v = (1.0 / P.gravity_h.w) * (X[i].xyz - Prev[i].xyz);
    Vel[i] = vec4<f32>(P.misc.x * v, 0.0);
}
