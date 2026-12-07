// Spike A: Vertex Block Descent cloth step (Gauss–Seidel by colour), appended to vbd_common.wgsl.
// Mirrors vbd_cpu.cpp line for line.

@group(0) @binding(0) var<uniform> P: Params;
@group(0) @binding(1) var<storage, read_write> X: array<vec4<f32>>;    // xyz, w = mass (0 = pinned)
@group(0) @binding(2) var<storage, read_write> Prev: array<vec4<f32>>;
@group(0) @binding(3) var<storage, read_write> Vel: array<vec4<f32>>;
@group(0) @binding(4) var<storage, read_write> Aux: array<vec4<f32>>;  // xyz = inertial target, w = last a.z
// [incidence offsets (n + 1)] [incidence entries] [colour lists]; entry = element << 3 | hinge << 2 | local
@group(0) @binding(5) var<storage, read> Index: array<u32>;
@group(0) @binding(6) var<storage, read> Tris: array<Tri>;
@group(0) @binding(7) var<storage, read> Hinges: array<Hinge>;

fn pos(j: u32) -> vec3<f32> {
    return X[j].xyz;
}

@compute @workgroup_size(32)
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

@compute @workgroup_size(32)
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
    X[i] = vec4<f32>(xi4.xyz + newton_step(i, xi4.xyz, m), m);
}

@compute @workgroup_size(32)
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
