// Spike A3: one Jacobi VBD iteration with Chebyshev acceleration, appended to vbd_common.wgsl.
// Every free vertex steps from the previous iterate X and writes Out; the host swaps the two
// buffers each iteration. Mirrors CpuVbdT::jacobi_iterations.

@group(0) @binding(0) var<uniform> P: Params;
@group(0) @binding(1) var<storage, read_write> Out: array<vec4<f32>>;
@group(0) @binding(2) var<storage, read_write> Km2: array<vec4<f32>>; // iterate k - 2
@group(0) @binding(3) var<storage, read> X: array<vec4<f32>>;         // iterate k - 1; w = mass
@group(0) @binding(4) var<storage, read> Aux: array<vec4<f32>>;       // xyz = inertial target
@group(0) @binding(5) var<storage, read> Index: array<u32>;
@group(0) @binding(6) var<storage, read> Tris: array<Tri>;
@group(0) @binding(7) var<storage, read> Hinges: array<Hinge>;

fn pos(j: u32) -> vec3<f32> {
    return X[j].xyz;
}

// P.bases.z, the Chebyshev mode: 0 off, 1 first iteration (store k - 1 only), 2 accelerate.
@compute @workgroup_size(32)
fn jacobi(@builtin(global_invocation_id) id: vec3<u32>) {
    let i = id.x;
    if (i >= P.counts.z) {
        return;
    }
    let xi4 = X[i];
    if (xi4.w == 0.0) {
        Out[i] = xi4;
        return;
    }
    let gamma = bitcast<f32>(P.bases.w);
    var x = xi4.xyz + gamma * newton_step(i, xi4.xyz, xi4.w);
    let mode = P.bases.z;
    if (mode == 2u) {
        let omega = bitcast<f32>(P.bases.y);
        let back = Km2[i].xyz;
        x = omega * (x - back) + back;
    }
    if (mode != 0u) {
        Km2[i] = xi4;
    }
    Out[i] = vec4<f32>(x, xi4.w);
}
