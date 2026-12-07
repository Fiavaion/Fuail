// Spike A: Vertex Block Descent cloth step. Mirrors vbd_cpu.cpp and cloth.cpp line for line.

struct Params {
    gravity_h: vec4<f32>, // xyz gravity (m/s²), w = substep h (s)
    misc: vec4<f32>,      // x = velocity keep factor, y = contact stiffness, z = thickness, w = init mode
    counts: vec4<u32>,    // x = colour start, y = colour size, z = vertex count, w = incidence base
    sphere: vec4<f32>,    // centre, radius
    cap_a: vec4<f32>,
    cap_b: vec4<f32>,     // w = capsule radius
    bases: vec4<u32>,     // x = colour list base
}

struct Tri {
    v: vec4<u32>,
    b: vec4<f32>, // b1.u, b1.v, b2.u, b2.v
    k: vec4<f32>, // area * warp, area * weft, area * shear, compression ratio
}

struct Hinge {
    v: vec4<u32>, // opposite, opposite, edge, edge
    k: vec4<f32>,
}

@group(0) @binding(0) var<uniform> P: Params;
@group(0) @binding(1) var<storage, read_write> X: array<vec4<f32>>;    // xyz, w = mass (0 = pinned)
@group(0) @binding(2) var<storage, read_write> Prev: array<vec4<f32>>;
@group(0) @binding(3) var<storage, read_write> Vel: array<vec4<f32>>;
@group(0) @binding(4) var<storage, read_write> Aux: array<vec4<f32>>;  // xyz = inertial target, w = last a.z
// [incidence offsets (n + 1)] [incidence entries] [colour lists]; entry = element << 3 | hinge << 2 | local
@group(0) @binding(5) var<storage, read> Index: array<u32>;
@group(0) @binding(6) var<storage, read> Tris: array<Tri>;
@group(0) @binding(7) var<storage, read> Hinges: array<Hinge>;

fn outer(s: f32, a: vec3<f32>) -> mat3x3<f32> {
    return mat3x3<f32>(s * a.x * a, s * a.y * a, s * a.z * a);
}

fn contact(x: vec3<f32>, closest: vec3<f32>, radius: f32, grad: ptr<function, vec3<f32>>,
           hess: ptr<function, mat3x3<f32>>) {
    let d = x - closest;
    let dist = length(d);
    let depth = radius - dist;
    if (depth <= 0.0 || dist <= 0.0) {
        return;
    }
    let n = (1.0 / dist) * d;
    *grad = *grad - (P.misc.y * depth) * n;
    *hess = *hess + outer(P.misc.y, n);
}

@compute @workgroup_size(64)
fn predict(@builtin(global_invocation_id) id: vec3<u32>) {
    let i = id.x;
    if (i >= P.counts.z) {
        return;
    }
    let xi = X[i];
    let m = xi.w;
    let h = P.gravity_h.w;
    let g = P.gravity_h.xyz;
    Prev[i] = xi;
    let a_z = Aux[i].w;
    if (m == 0.0) {
        Aux[i] = vec4<f32>(xi.xyz, a_z);
        return;
    }
    let v = Vel[i].xyz;
    let y = xi.xyz + h * v + (h * h) * g;
    var x0 = y;
    let mode = u32(P.misc.w);
    if (mode == 1u) {
        x0 = xi.xyz;
    } else if (mode == 2u) {
        let along = clamp(-a_z, 0.0, -g.z);
        x0 = xi.xyz + h * v + (h * h) * vec3<f32>(0.0, 0.0, -along);
    }
    Aux[i] = vec4<f32>(y, a_z);
    X[i] = vec4<f32>(x0, m);
}

@compute @workgroup_size(64)
fn solve(@builtin(global_invocation_id) id: vec3<u32>) {
    if (id.x >= P.counts.y) {
        return;
    }
    let i = Index[P.bases.x + P.counts.x + id.x];
    let xi4 = X[i];
    let m = xi4.w;
    if (m == 0.0) {
        return;
    }
    let xi = xi4.xyz;
    let h = P.gravity_h.w;
    let inertia = m / (h * h);
    var grad = inertia * (xi - Aux[i].xyz);
    var hess = mat3x3<f32>(inertia, 0.0, 0.0, 0.0, inertia, 0.0, 0.0, 0.0, inertia);

    for (var e = Index[i]; e < Index[i + 1u]; e++) {
        let packed = Index[P.counts.w + e];
        let local = packed & 3u;
        let elem = packed >> 3u;
        if ((packed & 4u) != 0u) {
            let hg = Hinges[elem];
            let p0 = X[hg.v.x].xyz;
            let p1 = X[hg.v.y].xyz;
            let p2 = X[hg.v.z].xyz;
            let p3 = X[hg.v.w].xyz;
            let ev = p3 - p2;
            let n1 = cross(p0 - p2, p0 - p3);
            let n2 = cross(p1 - p3, p1 - p2);
            let n1sq = dot(n1, n1);
            let n2sq = dot(n2, n2);
            let elen = length(ev);
            if (n1sq <= 0.0 || n2sq <= 0.0 || elen <= 0.0) {
                continue;
            }
            let m1 = (1.0 / sqrt(n1sq)) * n1;
            let m2 = (1.0 / sqrt(n2sq)) * n2;
            let theta = atan2(dot(cross(m1, m2), (1.0 / elen) * ev), dot(m1, m2));
            let g1 = (1.0 / n1sq) * n1;
            let g2 = (1.0 / n2sq) * n2;
            var gi: vec3<f32>;
            switch local {
                case 0u: { gi = -elen * g1; }
                case 1u: { gi = -elen * g2; }
                case 2u: { gi = -((dot(p0 - p3, ev) / elen) * g1 + (dot(p1 - p3, ev) / elen) * g2); }
                default: { gi = (dot(p0 - p2, ev) / elen) * g1 + (dot(p1 - p2, ev) / elen) * g2; }
            }
            grad = grad + (hg.k.x * theta) * gi;
            hess = hess + outer(hg.k.x, gi);
            continue;
        }
        let t = Tris[elem];
        let b0u = -t.b.x - t.b.z;
        let b0v = -t.b.y - t.b.w;
        let x0 = X[t.v.x].xyz;
        let x1 = X[t.v.y].xyz;
        let x2 = X[t.v.z].xyz;
        let fu = b0u * x0 + t.b.x * x1 + t.b.z * x2;
        let fv = b0v * x0 + t.b.y * x1 + t.b.w * x2;
        let euu = 0.5 * (dot(fu, fu) - 1.0);
        let evv = 0.5 * (dot(fv, fv) - 1.0);
        let euv = 0.5 * dot(fu, fv);
        let kw = t.k.x * select(1.0, t.k.w, euu < 0.0);
        let kf = t.k.y * select(1.0, t.k.w, evv < 0.0);
        let ks = t.k.z;
        var bu = b0u;
        var bv = b0v;
        if (local == 1u) {
            bu = t.b.x;
            bv = t.b.y;
        } else if (local == 2u) {
            bu = t.b.z;
            bv = t.b.w;
        }
        let gs = bu * fv + bv * fu;
        grad = grad + (kw * euu * bu) * fu + (kf * evv * bv) * fv + (2.0 * ks * euv) * gs;
        hess = hess + outer(kw * bu * bu, fu) + outer(kf * bv * bv, fv) + outer(ks, gs);
        let geometric = kw * euu * bu * bu + kf * evv * bv * bv + 4.0 * ks * euv * bu * bv;
        if (geometric > 0.0) {
            hess = hess + mat3x3<f32>(geometric, 0.0, 0.0, 0.0, geometric, 0.0, 0.0, 0.0, geometric);
        }
    }

    contact(xi, P.sphere.xyz, P.sphere.w + P.misc.z, &grad, &hess);
    let ab = P.cap_b.xyz - P.cap_a.xyz;
    let s = clamp(dot(xi - P.cap_a.xyz, ab) / dot(ab, ab), 0.0, 1.0);
    contact(xi, P.cap_a.xyz + s * ab, P.cap_b.w + P.misc.z, &grad, &hess);

    // Solve hess * d = -grad by cofactors, as cloth.cpp does.
    let f = -grad;
    let hxx = hess[0].x;
    let hyy = hess[1].y;
    let hzz = hess[2].z;
    let hxy = hess[0].y;
    let hxz = hess[0].z;
    let hyz = hess[1].z;
    let c00 = hyy * hzz - hyz * hyz;
    let c01 = hxz * hyz - hxy * hzz;
    let c02 = hxy * hyz - hxz * hyy;
    let c11 = hxx * hzz - hxz * hxz;
    let c12 = hxy * hxz - hxx * hyz;
    let c22 = hxx * hyy - hxy * hxy;
    let det = hxx * c00 + hxy * c01 + hxz * c02;
    let scale = max(abs(hxx), max(abs(hyy), abs(hzz)));
    if (!(abs(det) > 1e-12 * scale * scale * scale)) {
        return;
    }
    let inv = 1.0 / det;
    let d = vec3<f32>(inv * (c00 * f.x + c01 * f.y + c02 * f.z), inv * (c01 * f.x + c11 * f.y + c12 * f.z),
                      inv * (c02 * f.x + c12 * f.y + c22 * f.z));
    X[i] = vec4<f32>(xi + d, m);
}

@compute @workgroup_size(64)
fn finish(@builtin(global_invocation_id) id: vec3<u32>) {
    let i = id.x;
    if (i >= P.counts.z) {
        return;
    }
    let h = P.gravity_h.w;
    let v_new = (1.0 / h) * (X[i].xyz - Prev[i].xyz);
    let a = (1.0 / h) * (v_new - Vel[i].xyz);
    let aux = Aux[i];
    Aux[i] = vec4<f32>(aux.xyz, a.z);
    Vel[i] = vec4<f32>(P.misc.x * v_new, 0.0);
}
