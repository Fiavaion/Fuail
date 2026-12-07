// Spike A4: one patch Gauss–Seidel VBD iteration with Chebyshev acceleration, appended to
// vbd_common.wgsl. One workgroup solves one patch colour by colour: it reads its own patch's new
// positions from Out and every other patch's previous iterate from X. The host swaps the two
// buffers each iteration. Mirrors CpuVbdT::patch_iterations.

@group(0) @binding(0) var<uniform> P: Params;
@group(0) @binding(1) var<storage, read_write> Out: array<vec4<f32>>;
@group(0) @binding(2) var<storage, read_write> Km2: array<vec4<f32>>; // iterate k - 2
@group(0) @binding(3) var<storage, read> X: array<vec4<f32>>;         // iterate k - 1; w = mass
@group(0) @binding(4) var<storage, read> Aux: array<vec4<f32>>;       // xyz = inertial target
// vbd.wgsl's layout, then [patch of each vertex] [offsets, patch-major by colour] [vertex lists]
@group(0) @binding(5) var<storage, read> Index: array<u32>;
@group(0) @binding(6) var<storage, read> Tris: array<Tri>;
@group(0) @binding(7) var<storage, read> Hinges: array<Hinge>;

// Threads per workgroup. The host replaces this line with the largest colour in any patch,
// rounded up to a multiple of 32 and capped at 256.
const threads: u32 = 64u;

var<private> current: u32; // this workgroup's patch

fn pos(j: u32) -> vec3<f32> {
    if (Index[P.patches.x + j] == current) {
        return Out[j].xyz;
    }
    return X[j].xyz;
}

// P.bases.z, the Chebyshev mode: 0 off, 1 first iteration (store k - 1 only), 2 accelerate.
@compute @workgroup_size(threads)
fn patch_solve(@builtin(workgroup_id) wid: vec3<u32>,
               @builtin(local_invocation_id) lid: vec3<u32>) {
    current = wid.x;
    let colors = P.patches.w;
    let lists = P.patches.y + current * colors;
    let first = Index[lists];
    let last = Index[lists + colors];
    for (var k = first + lid.x; k < last; k += threads) {
        let i = Index[P.patches.z + k];
        Out[i] = X[i];
    }
    storageBarrier();
    let gamma = bitcast<f32>(P.bases.w);
    for (var c = 0u; c < colors; c++) {
        let end = Index[lists + c + 1u];
        for (var k = Index[lists + c] + lid.x; k < end; k += threads) {
            let i = Index[P.patches.z + k];
            let xi4 = Out[i];
            if (xi4.w != 0.0) {
                Out[i] = vec4<f32>(xi4.xyz + gamma * newton_step(i, xi4.xyz, xi4.w), xi4.w);
            }
        }
        storageBarrier();
    }
    let mode = P.bases.z;
    let omega = bitcast<f32>(P.bases.y);
    for (var k = first + lid.x; k < last; k += threads) {
        let i = Index[P.patches.z + k];
        let xi4 = X[i];
        if (xi4.w == 0.0 || mode == 0u) {
            continue;
        }
        if (mode == 2u) {
            let back = Km2[i].xyz;
            Out[i] = vec4<f32>(omega * (Out[i].xyz - back) + back, xi4.w);
        }
        Km2[i] = xi4;
    }
}
