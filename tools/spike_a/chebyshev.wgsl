// Spike A2: Chebyshev semi-iterative acceleration of one VBD iteration. Mirrors vbd_cpu.cpp.

struct Params {
    gravity_h: vec4<f32>,
    misc: vec4<f32>,
    counts: vec4<u32>, // z = vertex count
    sphere: vec4<f32>,
    cap_a: vec4<f32>,
    cap_b: vec4<f32>,
    bases: vec4<u32>,  // y = omega (f32 bits), z = mode: 0 start, 1 first iteration, 2 accelerate
}

@group(0) @binding(0) var<uniform> P: Params;
@group(0) @binding(1) var<storage, read_write> X: array<vec4<f32>>; // xyz, w = mass (0 = pinned)
@group(0) @binding(2) var<storage, read_write> Km1: array<vec4<f32>>;
@group(0) @binding(3) var<storage, read_write> Km2: array<vec4<f32>>;

@compute @workgroup_size(32)
fn chebyshev(@builtin(global_invocation_id) id: vec3<u32>) {
    let i = id.x;
    if (i >= P.counts.z) {
        return;
    }
    let xi = X[i];
    let mode = P.bases.z;
    if (mode == 0u) {
        Km1[i] = xi;
        return;
    }
    if (xi.w == 0.0) {
        return;
    }
    var x = xi.xyz;
    if (mode == 2u) {
        let omega = bitcast<f32>(P.bases.y);
        let back = Km2[i].xyz;
        x = omega * (x - back) + back;
    }
    Km2[i] = Km1[i];
    let next = vec4<f32>(x, xi.w);
    Km1[i] = next;
    X[i] = next;
}
