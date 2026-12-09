"""Run an oracle scene in Newton (VBD) to rest and write a self-describing result (PRD D21).

Development-time only: nothing here is linked into or shipped with Fuáil.

    python tools/oracle/run.py --scene cantilever_strip --out <dir>
    python tools/oracle/run.py --scene all --out <dir> [--repeat 2]

Writes <dir>/<scene>.json in the format of docs/formats/oracle-result.md. With --repeat 2 the
scene runs twice in fresh models and the result records the largest vertex difference.
"""

import argparse
import json
import math
import platform
import sys
import time
from pathlib import Path

import numpy as np
import warp as wp

import newton

import scenes

wp.config.quiet = True

FORMAT = "fuail-oracle-result"
FORMAT_VERSION = 2  # docs/formats/oracle-result.md; version 2 only adds keys and a choice of frame


@wp.kernel
def global_damping(qd: wp.array[wp.vec3], mass: wp.array[float], rate: float, f: wp.array[wp.vec3]):
    """Mass-proportional velocity damping f = -rate * m * v, as an external force.

    Newton's VBD has no air drag or global damping, and its membrane and hinge damping act on
    strain rates only, so rigid swinging never decays without this.
    """
    i = wp.tid()
    f[i] = f[i] - rate * mass[i] * qd[i]


def build(scene):
    """Newton model and VBD solver for a scene."""
    fabric = scene.fabric
    builder = newton.ModelBuilder(gravity=(0.0, 0.0, -scenes.GRAVITY))  # Z up
    # Rest shape is the initial geometry, so pass world positions with identity transform.
    builder.add_cloth_mesh(
        pos=wp.vec3(0.0, 0.0, 0.0),
        rot=wp.quat_identity(),
        scale=1.0,
        vel=wp.vec3(0.0, 0.0, 0.0),
        vertices=[wp.vec3(*p) for p in scene.positions],
        indices=scene.triangles.ravel().tolist(),
        density=fabric.areal_density,
        tri_ke=fabric.lame_mu,
        tri_ka=fabric.lame_lambda,
        tri_kd=scene.membrane_damping,
        tri_drag=0.0,
        tri_lift=0.0,
        edge_ke=0.0,
        edge_kd=scene.bending_damping,
        particle_radius=max(scene.collision_radius, 1.0e-4),
    )
    # Orthotropic hinge stiffness by the rest direction of each hinge edge (scenes.hinge_stiffness).
    ke = scenes.hinge_stiffness(fabric, scene.cell)
    for e, (_, _, k, l) in enumerate(builder.edge_indices):
        du, dv = np.abs(scene.uv[l] - scene.uv[k])
        kind = "along_x" if dv < 1e-9 else "along_y" if du < 1e-9 else "diagonal"
        builder.edge_bending_properties[e] = (ke[kind], scene.bending_damping)
    for v in scene.pinned:
        builder.particle_mass[v] = 0.0
        builder.particle_flags[v] = builder.particle_flags[v] & ~newton.ParticleFlags.ACTIVE

    shape_cfg = builder.default_shape_cfg.copy()
    shape_cfg.mu = fabric.friction_body
    for centre, radius in scene.spheres:
        builder.add_shape_sphere(body=-1, xform=wp.transform(wp.vec3(*centre), wp.quat_identity()), radius=radius, cfg=shape_cfg)

    builder.color(include_bending=True)
    model = builder.finalize()
    # VBD averages particle-side and shape-side contact material; keep both equal.
    model.soft_contact_mu = fabric.friction_body
    model.soft_contact_ke = shape_cfg.ke
    model.soft_contact_kd = shape_cfg.kd

    solver_args = dict(
        iterations=scene.iterations,
        deterministic=wp.DeterministicMode.RUN_TO_RUN if scene.deterministic else wp.DeterministicMode.NOT_GUARANTEED,
        enable_fast_math=False,
        particle_enable_self_contact=scene.self_contact,
    )
    if scene.self_contact:
        solver_args.update(particle_self_contact_margin=scene.collision_radius, particle_self_contact_gap=scene.collision_radius)
    solver = newton.solvers.SolverVBD(model, **solver_args)
    return model, solver, solver_args, shape_cfg


def simulate(scene):
    """Run to rest. Returns (final positions float32 (N,3), run record dict)."""
    model, solver, solver_args, shape_cfg = build(scene)
    state_0, state_1 = model.state(), model.state()
    control = model.control()
    pipeline = newton.CollisionPipeline(model) if scene.spheres else None
    contacts = pipeline.contacts() if pipeline else None
    dt = 1.0 / (scene.fps * scene.substeps)

    def substeps():
        nonlocal state_0, state_1
        for _ in range(scene.substeps):
            state_0.clear_forces()
            wp.launch(global_damping, model.particle_count, inputs=[state_0.particle_qd, model.particle_mass, scene.global_damping, state_0.particle_f])
            if pipeline:
                pipeline.collide(state_0, contacts)
            solver.step(state_0, state_1, control, contacts, dt)
            state_0, state_1 = state_1, state_0

    # One CUDA graph per frame, captured after a first plain frame has made the solver and
    # collision pipeline allocate their buffers (allocation inside a capture fails). An even
    # substep count leaves each frame's result in state_0.
    if scene.substeps % 2:
        raise ValueError(f"{scene.name}: substeps must be even for graph replay")
    graph = None

    def frame():
        nonlocal graph
        if graph:
            wp.capture_launch(graph)
            return
        substeps()
        if wp.get_device().is_cuda:
            with wp.ScopedCapture() as capture:
                substeps()
            graph = capture.graph

    free = np.ones(model.particle_count, dtype=bool)
    free[scene.pinned] = False
    max_frames = int(round(scene.max_time * scene.fps))
    wp.synchronize()
    start = time.perf_counter()
    calm, frames, speed = 0, 0, math.inf
    while frames < max_frames and calm < scene.rest_frames:
        frame()
        frames += 1
        qd = state_0.particle_qd.numpy()[free]
        speed = float(np.sqrt((qd * qd).sum(axis=1)).max())
        if not math.isfinite(speed):
            raise RuntimeError(f"{scene.name}: simulation diverged at frame {frames}")
        calm = calm + 1 if speed < scene.rest_speed else 0
    wall = time.perf_counter() - start
    positions = state_0.particle_q.numpy().astype(np.float32)
    run = {
        "frames": frames,
        "steps": frames * scene.substeps,
        "simulated_time_s": frames / scene.fps,
        "wall_time_s": wall,
        "rest_reached": calm >= scene.rest_frames,
        "max_free_vertex_speed_at_end_m_per_s": speed,
    }
    solver_record = {
        "name": "newton.solvers.SolverVBD",
        "frame_rate_hz": scene.fps,
        "substeps_per_frame": scene.substeps,
        "step_dt_s": dt,
        "iterations": scene.iterations,
        "deterministic": solver_args["deterministic"].name,
        "fast_math": solver_args["enable_fast_math"],
        "self_contact": scene.self_contact,
        "self_contact_margin_m": solver_args.get("particle_self_contact_margin"),
        "self_contact_gap_m": solver_args.get("particle_self_contact_gap"),
        "collision_radius_m": scene.collision_radius,
        "contact_ke": float(shape_cfg.ke) if scene.spheres else None,
        "contact_kd": float(shape_cfg.kd) if scene.spheres else None,
        "membrane": "stable Neo-Hookean (Newton VBD), isotropic",
        "membrane_mu_N_per_m": scene.fabric.lame_mu,
        "membrane_lambda_N_per_m": scene.fabric.lame_lambda,
        "membrane_damping": scene.membrane_damping,
        "bending": "dihedral hinge, energy 0.5 * edge_ke * |e| * (theta - theta0)^2",
        "bending_edge_ke_N": scenes.hinge_stiffness(scene.fabric, scene.cell),
        "bending_damping": scene.bending_damping,
        "global_damping_per_s": scene.global_damping,
    }
    return positions, run, solver_record


def cantilever_analysis(scene, positions):
    """Compare the settled strip with the bending length of its fabric."""
    p = scene.parameters
    fabric = scene.fabric
    tip = np.isclose(scene.uv[:, 0], scene.uv[:, 0].max())
    clamp_x, height, overhang = p["clamp_edge_x_m"], p["height_m"], p["overhang_m"]
    reach = float(positions[tip, 0].mean()) - clamp_x
    drop = height - float(positions[tip, 2].mean())
    chord = math.atan2(drop, reach)
    c = scenes.bending_length(fabric.bending_warp, fabric.areal_density)
    ex_reach, ex_drop = scenes.elastica_tip(overhang / c)
    c_peirce = scenes.peirce_bending_length(overhang, chord)
    c_elastica = scenes.elastica_bending_length(overhang, drop)
    return {
        "formula": "c = (B / (rho_A * g))^(1/3) (Peirce 1930); reference tip from the exact "
        "inextensible elastica B*theta'' = -w*(L - s)*cos(theta)",
        "bending_length_analytic_m": c,
        "overhang_over_c": overhang / c,
        "tip_reach_m": reach,
        "tip_drop_m": drop,
        "chord_angle_deg": math.degrees(chord),
        "elastica_tip_reach_m": ex_reach * overhang,
        "elastica_tip_drop_m": ex_drop * overhang,
        "elastica_chord_angle_deg": math.degrees(math.atan2(ex_drop, ex_reach)),
        "tip_drop_error_pct": 100.0 * (drop / (ex_drop * overhang) - 1.0),
        "bending_length_from_elastica_m": c_elastica,
        "bending_length_from_elastica_error_pct": 100.0 * (c_elastica / c - 1.0),
        "bending_length_peirce_m": c_peirce,
        "bending_length_peirce_error_pct": 100.0 * (c_peirce / c - 1.0),
    }


def flat(a, digits):
    """Row-major flat list, rounded to `digits` significant digits (9 round-trips float32)."""
    return [float(f"{x:.{digits}g}") for x in np.asarray(a, dtype=np.float64).ravel()]


def environment():
    device = wp.get_device()
    driver = wp.get_cuda_driver_version() if device.is_cuda else None
    return {
        "newton_version": newton.__version__,
        "warp_version": wp.config.version,
        "numpy_version": np.__version__,
        "python_version": platform.python_version(),
        "os": platform.platform(),
        "device": device.alias,
        "gpu_name": device.name if device.is_cuda else None,
        "cuda_driver_version": ".".join(map(str, driver)) if driver else None,
    }


def run_scene(name, out_dir, repeat):
    scene = scenes.SCENES[name]()
    positions, run, solver_record = simulate(scene)
    if repeat > 1:
        diffs = [float(np.abs(simulate(scene)[0] - positions).max()) for _ in range(repeat - 1)]
        run["repeat_runs"] = repeat
        run["repeat_max_vertex_difference_m"] = max(diffs)
    fabric = scene.fabric
    result = {
        "format": FORMAT,
        "format_version": FORMAT_VERSION,
        "scene": scene.name,
        "description": " ".join(scene.description.split()),
        "units": {"length": "m", "mass": "kg", "time": "s", "force": "N"},
        "frame": {"up_axis": "+Z", "gravity_m_per_s2": [0.0, 0.0, -scenes.GRAVITY], "handedness": "right"},
        "seed": None,
        "parameters": {
            "fabric": {
                "name": fabric.name,
                "provenance": fabric.provenance,
                "areal_density_kg_per_m2": fabric.areal_density,
                "thickness_m": fabric.thickness,
                "bending_warp_N_m": fabric.bending_warp,
                "bending_weft_N_m": fabric.bending_weft,
                "warp_direction": "+u of the rest grid (mesh.rest_uv)",
                "stretch_N_per_m": fabric.stretch,
                "poisson_ratio": fabric.poisson,
                "shear_N_per_m": fabric.lame_mu,
                "friction_cloth_body": fabric.friction_body,
            },
            "particle_distance_m": scene.cell,
            **scene.parameters,
            "spheres": [{"centre_m": list(c), "radius_m": r} for c, r in scene.spheres],
        },
        "solver": solver_record,
        "rest_criterion": {
            "max_free_vertex_speed_m_per_s": scene.rest_speed,
            "consecutive_frames": scene.rest_frames,
            "max_simulated_time_s": scene.max_time,
        },
        "run": run,
        "environment": environment(),
        "mesh": {
            "vertex_count": len(scene.positions),
            "triangle_count": len(scene.triangles),
            "triangles": scene.triangles.ravel().tolist(),
            "rest_uv": flat(scene.uv, 9),
            "initial_positions": flat(scene.positions, 9),
            "pinned_vertices": [int(v) for v in scene.pinned],
        },
        "result": {"positions": flat(positions, 9)},
    }
    if name == "cantilever_strip":
        result["analytic"] = cantilever_analysis(scene, positions)
    out_dir.mkdir(parents=True, exist_ok=True)
    path = out_dir / f"{name}.json"
    path.write_text(json.dumps(result, separators=(",", ":")) + "\n", encoding="utf-8")
    return path, result


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--scene", required=True, choices=[*scenes.SCENES, "all"])
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--repeat", type=int, default=1, help="runs per scene; >1 records run-to-run difference")
    args = parser.parse_args(argv)
    names = list(scenes.SCENES) if args.scene == "all" else [args.scene]
    for name in names:
        path, r = run_scene(name, args.out, args.repeat)
        run = r["run"]
        summary = (
            f"{name}: {r['mesh']['vertex_count']} vertices, {run['steps']} steps, "
            f"{run['wall_time_s']:.1f} s wall, rest {'reached' if run['rest_reached'] else 'NOT reached'} "
            f"(max speed {run['max_free_vertex_speed_at_end_m_per_s']:.2e} m/s)"
        )
        if "repeat_max_vertex_difference_m" in run:
            summary += f", run-to-run max diff {run['repeat_max_vertex_difference_m']:.3e} m"
        if "analytic" in r:
            a = r["analytic"]
            summary += (
                f"\n  tip drop {a['tip_drop_m'] * 1e3:.2f} mm vs elastica {a['elastica_tip_drop_m'] * 1e3:.2f} mm "
                f"({a['tip_drop_error_pct']:+.1f}%); bending length {a['bending_length_from_elastica_m'] * 1e3:.2f} mm "
                f"vs {a['bending_length_analytic_m'] * 1e3:.2f} mm ({a['bending_length_from_elastica_error_pct']:+.1f}%)"
            )
        print(f"{summary}\n  -> {path}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
