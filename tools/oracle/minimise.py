"""Static energy minimiser: reference rest shapes for the solver's oracle scenes (PRD D21, M2 C3).

Development-time only: nothing here is linked into or shipped with Fuáil.

A settled drape is a minimum of elastic, constraint and gravity energy. This tool minimises the
energy of energy.py (written from docs/formats/simulation.md, independently of the solver) to a
tight gradient, and writes each scene's definition, reference positions and tolerance to
tests/golden/oracle/<scene>.json (docs/formats/oracle-result.md, version 2).

    python tools/oracle/minimise.py --scene-tests build/windows/tests/scenes/Release/fuail-scene-tests.exe \
        --out tests/golden/oracle

The scene definitions (mesh, fabrics, seams, pins) come from the scene-test executable's skipped
case "D21: write the oracle scene definitions", which also gives the solver's own energy and
gradient at random configurations; this tool compares them with its own before minimising and
refuses to write a reference if they disagree. A scene without a tolerance below is minimised and
reported but not written. The sphere contact's stiffness k_c comes from the scene definition
(the solver's StepSettings::contact_stiffness).
"""

import argparse
import json
import platform
import subprocess
import sys
import tempfile
import time
from pathlib import Path

import numpy as np
import scipy
import scipy.sparse
import scipy.sparse.linalg

import energy

FORMAT_VERSION = 2

# Per-scene tolerance on the solver's rest shape against the minimum (mean and max vertex
# distance, m), with its justification. See docs/formats/oracle-result.md.
JUSTIFICATION = (
    "The minimiser's result is within its remaining Newton step (under 1e-9 m) of the exact "
    "minimum. The solver reports float32 positions, which resolve about 1.5e-8 m at 0.2 m from "
    "the origin, and is run to rest at Fine until the watched mean distance changes by under 1% "
    "over 5 s; it then sat 1 to 3 nm (mean) and under 10 nm (max) from the minimum on Windows "
    "(2026-12-09). The tolerance is about 7x and 70x the float32 resolution: room for another "
    "platform's rounding, small enough that any real energy or convergence error fails."
)
TOLERANCES = {
    name: {"mean_vertex_distance_m": 1e-7, "max_vertex_distance_m": 1e-6, "justification": JUSTIFICATION}
    for name in ("hanging_sheet_calico", "hanging_sheet_satin", "cantilever_strip_calico", "cantilever_strip_satin")
}
SPHERE_JUSTIFICATION = (
    "Frictionless cloth folding round a sphere has more than one minimum: from the flat start the "
    "minimiser stops 2.4 mm (mean) and 14 mm (max) from where the solver comes to rest, at 0.7% "
    "higher energy. So the minimiser starts from the solver's rest (the scene tests' "
    "minimiser_start, Fine step settings) and converges from there; on Windows (2026-12-09) it moved "
    "7 nm (mean) and 44 nm (max) to a gradient of 3e-11 N, with a remaining Newton step under 1e-11 m. "
    "The check is that the solver's rest is a minimum of the independent energy with contact, within "
    "the same tolerance as the other scenes (14x and 23x what was measured). A platform whose solver "
    "comes to rest in another fold fails by millimetres; regenerate the reference there to confirm."
)
TOLERANCES["sheet_on_sphere_denim"] = {"mean_vertex_distance_m": 1e-7, "max_vertex_distance_m": 1e-6, "justification": SPHERE_JUSTIFICATION}

GRADIENT_TOLERANCE = 1e-5  # largest gradient component on a free vertex, of the largest vertex weight
# Or done when one more Newton step would move no vertex further than this (m): 1% of the scenes'
# mean tolerance. A yarn near its rest length switches between full and compression stiffness, so
# Newton can cycle there with the gradient just above its tolerance while the step that remains is
# a fraction of a nanometre (hanging_sheet_satin, compression ratio 0.01, 2026-12-10: gradient
# 2.2 times its tolerance after 500 iterations, remaining step 1.6e-10 m).
STEP_TOLERANCE = 1e-9
CHECK_TOLERANCE = 1e-5  # relative: the solver's parameters are float32


def dump_scenes(executable, directory):
    """Runs the scene tests' skipped case that writes the scene definitions."""
    subprocess.run([str(executable.resolve()), "--test-case=D21: write the oracle scene definitions", "--no-skip"], cwd=directory, check=True)
    return sorted(directory.glob("*.scene.json"))


def cross_check(model, definition):
    """Largest relative differences, term by term, between this energy and the solver's own."""
    worst = {}
    for check in definition["solver_checks"]:
        x = np.asarray(check["positions"], dtype=float).reshape(-1, 3)
        for name, theirs in check["terms"].items():
            grad = np.zeros_like(x)
            e = getattr(model, name)(x, grad)
            g = np.asarray(theirs["gradient_N"], dtype=float).reshape(-1, 3)
            de = abs(e - theirs["energy_J"]) / max(abs(theirs["energy_J"]), 1e-300)
            dg = float(np.abs(grad - g).max() / max(np.abs(g).max(), 1e-300))
            old = worst.get(name, {"energy": 0.0, "gradient": 0.0})
            worst[name] = {"energy": max(old["energy"], de), "gradient": max(old["gradient"], dg)}
    return {"configurations": len(definition["solver_checks"]), "max_relative_difference": worst}


def coupling(model):
    """Which vertices share an energy term: a sparse boolean (N, N) pattern, diagonal included."""
    groups = [model.tris, model.hinges, np.stack([model.spring_a, model.spring_b], axis=1), model.pin_tris]
    rows, cols = [np.arange(model.n)], [np.arange(model.n)]
    for g in groups:
        for i in range(g.shape[1]):
            for j in range(g.shape[1]):
                rows.append(g[:, i])
                cols.append(g[:, j])
    rows, cols = np.concatenate(rows), np.concatenate(cols)
    return scipy.sparse.csr_matrix((np.ones(len(rows), dtype=bool), (rows, cols)), shape=(model.n, model.n))


def colouring(pattern):
    """Greedy distance-2 colouring: no two vertices of a colour couple to a common vertex, so one
    gradient difference per colour and axis recovers every Hessian entry of that colour."""
    reach = (pattern.astype(np.int32) @ pattern.astype(np.int32)).tocsr()
    colour = np.full(pattern.shape[0], -1)
    for v in range(pattern.shape[0]):
        taken = set(colour[reach.indices[reach.indptr[v]:reach.indptr[v + 1]]])
        c = 0
        while c in taken:
            c += 1
        colour[v] = c
    return colour


def minimise(model, x_start):
    """Newton's method on a sparse Hessian from coloured finite differences of the exact gradient,
    damped (Levenberg) where the Hessian is indefinite, with a backtracking line search, from the
    world positions `x_start` (N, 3)."""
    free = ~model.fixed
    index = np.full(model.n, -1)
    index[free] = np.arange(free.sum())
    pattern = coupling(model)
    colour = colouring(pattern)
    coo = pattern.tocoo()
    keep = free[coo.row] & free[coo.col]
    pair_rows, pair_cols = coo.row[keep], coo.col[keep]

    def evaluate(x):
        e, g = model.energy(x)
        g[~free] = 0.0
        return e, g

    def hessian(x):
        eps = 1e-9  # m: a larger step straddles the compression kink of yarns near rest length
        rows, cols, vals = [], [], []
        for c in range(colour.max() + 1):
            members = colour == c
            for k in range(3):
                step = np.zeros_like(x)
                step[members, k] = eps
                diff = (evaluate(x + step)[1] - evaluate(x - step)[1]) / (2.0 * eps)
                # Each coupled pair (i, j) with j of this colour: d g_i / d x_j,k.
                sel = members[pair_cols]
                i, j = pair_rows[sel], pair_cols[sel]
                for a in range(3):
                    rows.append(3 * index[i] + a)
                    cols.append(3 * index[j] + k)
                    vals.append(diff[i, a])
        m = 3 * int(free.sum())
        h = scipy.sparse.csr_matrix((np.concatenate(vals), (np.concatenate(rows), np.concatenate(cols))), shape=(m, m))
        return 0.5 * (h + h.T)

    tolerance = GRADIENT_TOLERANCE * model.mass.max() * energy.GRAVITY  # N
    start = time.perf_counter()
    x = x_start.copy()
    e, g = evaluate(x)
    iterations, damping, newton_step = 0, 0.0, np.inf
    while np.abs(g).max() > tolerance and newton_step > STEP_TOLERANCE and iterations < 500:
        iterations += 1
        h = hessian(x)
        diag = np.abs(h.diagonal()).max()
        gf = g[free].ravel()
        accepted = False
        while not accepted:
            lhs = h + damping * diag * scipy.sparse.identity(h.shape[0], format="csr")
            p = scipy.sparse.linalg.spsolve(lhs.tocsc(), -gf)
            if damping == 0.0:
                newton_step = float(np.abs(p).max())
            if np.all(np.isfinite(p)) and p @ gf < 0.0:
                t = 1.0
                for _ in range(30):
                    trial = x.copy()
                    trial[free] += t * p.reshape(-1, 3)
                    e_new, g_new = evaluate(trial)
                    # Near the minimum the energy change is below rounding; then the gradient decides.
                    if e_new < e - 1e-4 * t * abs(p @ gf) or (abs(e_new - e) <= 1e-13 * abs(e) and np.linalg.norm(g_new) < np.linalg.norm(g)):
                        accepted = True
                        break
                    t *= 0.5
            if accepted:
                x, e, g = trial, e_new, g_new
                damping = damping / 10.0 if damping > 1e-12 else 0.0
            else:
                damping = max(10.0 * damping, 1e-10)
                if damping > 1.0:
                    raise RuntimeError("Newton step found no descent")
    # How far the minimum may still be from x: the size of one more Newton step.
    remaining = scipy.sparse.linalg.spsolve(hessian(x).tocsc(), -g[free].ravel())
    wall = time.perf_counter() - start
    return x, {
        "method": "Newton's method; sparse Hessian from coloured central differences of the exact gradient, Levenberg damping when indefinite, backtracking line search (SciPy SuperLU)",
        "gradient_tolerance_N": tolerance,
        "step_tolerance_m": STEP_TOLERANCE,
        "newton_iterations": iterations,
        "final_energy_J": float(e),
        "max_free_gradient_N": float(np.abs(g).max()),
        "gradient_norm_N": float(np.linalg.norm(g)),
        "remaining_newton_step_max_m": float(np.abs(remaining).max()),
        "max_vertex_weight_N": float(model.mass.max() * energy.GRAVITY),
        "wall_time_s": wall,
    }


def write_reference(definition, x, record, check, out_dir):
    name = definition["scene"]
    result = {k: v for k, v in definition.items() if k not in ("solver_checks", "minimiser_start")}
    mesh = dict(result["mesh"])
    mesh["pattern_mm"] = [round(v, 6) for v in mesh["pattern_mm"]]
    mesh["initial_positions"] = [round(v, 10) for v in mesh["initial_positions"]]
    result["mesh"] = mesh
    result["oracle"] = {**record, "energy_cross_check": check}
    result["environment"] = {"numpy_version": np.__version__, "scipy_version": scipy.__version__, "python_version": platform.python_version(), "os": platform.platform()}
    result["tolerance"] = TOLERANCES[name]
    result["result"] = {"positions": [round(v, 10) for v in x.ravel().tolist()]}
    path = out_dir / f"{name}.json"
    path.write_text(json.dumps(result, separators=(",", ":"), ensure_ascii=False) + "\n", encoding="utf-8", newline="\n")
    return path


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--scene-tests", required=True, type=Path, help="the fuail-scene-tests executable")
    parser.add_argument("--out", required=True, type=Path, help="tests/golden/oracle")
    parser.add_argument("--scene", action="append", help="only these scenes (repeatable)")
    args = parser.parse_args(argv)
    with tempfile.TemporaryDirectory() as tmp:
        files = dump_scenes(args.scene_tests, Path(tmp))
        definitions = [json.loads(f.read_text(encoding="utf-8")) for f in files]
    status = 0
    for definition in definitions:
        name = definition["scene"]
        if definition["format_version"] != FORMAT_VERSION:
            raise ValueError(f"{name}: scene definition is format version {definition['format_version']}, not {FORMAT_VERSION}")
        if args.scene and name not in args.scene:
            continue
        model = energy.Model(definition, definition["parameters"]["contact_stiffness_N_per_m"])
        check = cross_check(model, definition)
        terms = check["max_relative_difference"]
        summary = ", ".join(f"{t} {d['energy']:.1e} / {d['gradient']:.1e}" for t, d in terms.items())
        print(f"{name}: {model.n} vertices, {len(model.hinges)} hinges; against the solver over {check['configurations']} configurations, relative energy / gradient difference: {summary}", flush=True)
        if max(max(d.values()) for d in terms.values()) > CHECK_TOLERANCE:
            print(f"  the solver's energy differs from the oracle's beyond {CHECK_TOLERANCE:g}; no reference written")
            status = 1
            continue
        given = definition.get("minimiser_start")
        start = model.x0 if given is None else np.asarray(given["positions"], dtype=float).reshape(model.n, 3)
        x, record = minimise(model, start)
        moved = np.linalg.norm(x - start, axis=1)
        record["start"] = "mesh.initial_positions" if given is None else given["from"]
        record["moved_from_start_mean_m"] = float(moved.mean())
        record["moved_from_start_max_m"] = float(moved.max())
        print(f"  minimised from {record['start']}: energy {record['final_energy_J']:.9e} J, max free gradient {record['max_free_gradient_N']:.2e} N (largest vertex weight {record['max_vertex_weight_N']:.2e} N), remaining Newton step {record['remaining_newton_step_max_m']:.1e} m, moved {record['moved_from_start_mean_m']:.2e} m mean and {record['moved_from_start_max_m']:.2e} m max from the start, {record['wall_time_s']:.1f} s")
        if record["max_free_gradient_N"] > record["gradient_tolerance_N"] and record["remaining_newton_step_max_m"] > STEP_TOLERANCE:
            print("  reached neither the gradient nor the step tolerance; no reference written")
            status = 1
            continue
        if name not in TOLERANCES:
            print("  no tolerance recorded for this scene; no reference written")
            continue
        args.out.mkdir(parents=True, exist_ok=True)
        print(f"  -> {write_reference(definition, x, record, check, args.out)}")
    return status


if __name__ == "__main__":
    sys.exit(main())
