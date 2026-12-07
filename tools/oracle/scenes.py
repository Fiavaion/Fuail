"""Oracle scene definitions (PRD D21, D22; M0 Spike B).

Every quantity here is SI (m, kg, s, N). Fabric values are entered once in the PRD's
units (g/m², µN·m, mm) and converted in `calico()`, the only unit boundary in this tool.

A scene is plain data: rest mesh, pinned vertices, material, colliders and solver settings.
`run.py` turns it into a Newton model. Scenes use no random numbers.
"""

import math
from dataclasses import dataclass, field

import numpy as np

GRAVITY = 9.81  # m/s², along -Z (Newton's default up axis is +Z)

# ORIGIN_NOTE: Newton and Warp simulate in float32. At 0.5 m from the origin a coordinate
# resolves to about 3e-8 m, a strain of about 1e-5 on a 2.5 mm edge, which is the order of
# calico's strain under its own weight. Every scene keeps its supported region at the origin
# so that rounding stays well below the quantities being measured.


@dataclass
class Fabric:
    name: str
    provenance: str
    areal_density: float  # kg/m²
    thickness: float  # m
    bending_warp: float  # N·m (bending rigidity per unit width), warp = +x of the rest grid
    bending_weft: float  # N·m, weft = +y of the rest grid
    stretch: float  # N/m, 2D Young's modulus (isotropic: Newton's membrane has one value)
    poisson: float  # dimensionless
    friction_body: float  # Coulomb µ, cloth to collider

    @property
    def lame_mu(self):  # N/m, also the in-plane shear stiffness
        return self.stretch / (2.0 * (1.0 + self.poisson))

    @property
    def lame_lambda(self):  # N/m, plane-stress first Lamé parameter
        return self.stretch * self.poisson / (1.0 - self.poisson**2)


def calico():
    """Calico, PRD §4.5.1 row 1 (provisional values), converted to SI.

    Stretch is not in the PRD table: 5000 N/m with Poisson 0.3 is this spike's provisional
    firm-woven default (strain under self-weight stays below 0.1%, so the sheet behaves as
    near-inextensible, as calico does). PRD §4.5.1 sets the real value in M2 from the hang test.
    """
    return Fabric(
        name="calico",
        provenance="provisional",
        areal_density=150.0e-3,  # 150 g/m²
        thickness=0.35e-3,  # 0.35 mm
        bending_warp=15.0e-6,  # 15 µN·m
        bending_weft=12.0e-6,  # 12 µN·m
        stretch=5000.0,
        poisson=0.3,
        friction_body=0.4,
    )


def hinge_stiffness(fabric, cell):
    """Newton `edge_ke` (N) for x-parallel, y-parallel and diagonal hinges of `grid()`.

    Newton's VBD hinge energy is 0.5 * edge_ke * |e| * theta^2. On the square grid of `grid()`,
    a smooth surface z = (kxx x^2 + 2 kxy x y + kyy y^2) / 2 bends y-parallel hinges by
    theta = kxx * a and x-parallel hinges by kyy * a, so edge_ke = B / a on the axis hinges
    reproduces the warp and weft rigidity exactly (to first order in a). Twist (kxy) bends the
    axis hinges too (by kxy * a in alternate cells) and the diagonals by sqrt(2) * kxy * a.
    The diagonals must be stiff, because a cell corner hangs on its diagonal hinge alone; with
    edge_ke = Bbias / (sqrt(2) a), Bbias = (Bwarp + Bweft) / 2, the twist rigidity is 2 * Bbias
    and a crease along a line of diagonals costs 0.71 of one along the grain.
    Valid only for this grid, not for general meshes.
    """
    bias = 0.5 * (fabric.bending_warp + fabric.bending_weft)
    return {
        "along_y": fabric.bending_warp / cell,  # warp curvature (along x) bends y-parallel hinges
        "along_x": fabric.bending_weft / cell,
        "diagonal": bias / (math.sqrt(2.0) * cell),
    }


def grid(nx, ny, cell):
    """Rest grid in its own plane: (nx+1)*(ny+1) vertices, row-major in x, 2 triangles per cell.

    Returns (uv, triangles): uv is (N, 2) in metres, triangles (M, 3) counter-clockwise.
    """
    xs, ys = np.meshgrid(np.arange(nx + 1) * cell, np.arange(ny + 1) * cell)
    uv = np.stack([xs.ravel(), ys.ravel()], axis=1)
    tris = []
    for j in range(ny):
        for i in range(nx):
            v0 = j * (nx + 1) + i
            v1, v3 = v0 + 1, v0 + nx + 1
            v2 = v3 + 1
            tris += [(v0, v1, v3), (v1, v2, v3)]
    return uv, np.asarray(tris, dtype=np.int32)


@dataclass
class Scene:
    name: str
    description: str
    fabric: Fabric
    cell: float  # m, grid spacing ("particle distance")
    uv: np.ndarray  # (N, 2) rest coordinates in the cloth plane, m
    positions: np.ndarray  # (N, 3) initial world positions, m (rest shape, unstretched)
    triangles: np.ndarray  # (M, 3)
    pinned: np.ndarray  # vertex indices held fixed
    spheres: list = field(default_factory=list)  # [(centre xyz, radius)], static colliders
    collision_radius: float = 0.0  # m, cloth particle radius against colliders
    self_contact: bool = False
    fps: int = 60
    substeps: int = 10
    iterations: int = 10
    membrane_damping: float = 0.0  # Newton tri_kd
    bending_damping: float = 0.0  # Newton edge_kd
    global_damping: float = 2.0  # 1/s, mass-proportional velocity damping (run.global_damping)
    # Warp RUN_TO_RUN determinism for the solver's atomics. Off for body contact: its
    # deterministic sort-reduce allocates ~0.5 GB per iteration and exhausts an 8 GB GPU.
    deterministic: bool = True
    rest_speed: float = 1.0e-3  # m/s: rest when every free vertex is slower than this ...
    rest_frames: int = 60  # ... for this many consecutive frames
    max_time: float = 30.0  # s, give up (rest_reached = false) after this much simulated time
    parameters: dict = field(default_factory=dict)  # scene-specific geometry, for the result file


def hanging_sheet(cell=0.01):
    """0.5 m x 0.5 m vertical sheet pinned at its two top corners, settling under gravity."""
    fabric = calico()
    size = 0.5
    n = round(size / cell)
    uv, tris = grid(n, n, cell)
    # Pinned corners at z = 0: Newton is float32, so scenes sit at the origin (see ORIGIN_NOTE).
    pos = np.stack([uv[:, 0] - size / 2, np.zeros(len(uv)), uv[:, 1] - size], axis=1)
    pinned = np.array([n * (n + 1), (n + 1) * (n + 1) - 1])  # top-left, top-right
    return Scene(
        name="hanging_sheet",
        description=hanging_sheet.__doc__,
        fabric=fabric,
        cell=cell,
        uv=uv,
        positions=pos,
        triangles=tris,
        pinned=pinned,
        membrane_damping=0.5,
        bending_damping=1.0e-3,
        parameters={"size_m": [size, size], "pinned_corner_height_m": 0.0},
    )


def sheet_on_sphere(cell=0.01):
    """1 m x 1 m horizontal sheet dropped onto a fixed sphere of radius 0.25 m, with friction."""
    fabric = calico()
    size, radius = 1.0, 0.25
    centre = (0.0, 0.0, 0.0)
    drop_gap = 0.05  # m between sphere top and sheet at the start
    n = round(size / cell)
    uv, tris = grid(n, n, cell)
    z0 = centre[2] + radius + drop_gap
    pos = np.stack([uv[:, 0] - size / 2, uv[:, 1] - size / 2, np.full(len(uv), z0)], axis=1)
    return Scene(
        name="sheet_on_sphere",
        description=sheet_on_sphere.__doc__,
        fabric=fabric,
        cell=cell,
        uv=uv,
        positions=pos,
        triangles=tris,
        pinned=np.zeros(0, dtype=np.int64),
        spheres=[(centre, radius)],
        collision_radius=2.5e-3,
        self_contact=True,
        deterministic=False,
        membrane_damping=0.5,
        bending_damping=1.0e-3,
        max_time=20.0,
        parameters={
            "size_m": [size, size],
            "sphere_centre_m": list(centre),
            "sphere_radius_m": radius,
            "initial_height_m": z0,
        },
    )


def cantilever_strip(cell=0.0025, overhang=None):
    """25 mm x 200 mm horizontal strip (warp along its length), clamped, free end overhanging.

    The clamp edge is at x = 0 and holds every vertex of the strip behind it (the part lying on
    the flexometer platform). The default overhang is the grid length nearest 2c, the overhang at which the tip reaches the 41.5° line of the Peirce /
    ASTM D1388 flexometer.
    """
    fabric = calico()
    length, width = 0.2, 0.025
    c = bending_length(fabric.bending_warp, fabric.areal_density)
    if overhang is None:
        overhang = round(2.0 * c / cell) * cell
    if not 0.0 < overhang < length:
        raise ValueError(f"overhang {overhang} m must lie inside the {length} m strip")
    nx, ny = round(length / cell), round(width / cell)
    uv, tris = grid(nx, ny, cell)
    # Clamp edge at the origin (float32 precision, see ORIGIN_NOTE); the strip runs along +x.
    clamp_x, height = 0.0, 0.0
    pos = np.stack([uv[:, 0] - (length - overhang), uv[:, 1] - width / 2, np.zeros(len(uv))], axis=1)
    pinned = np.nonzero(pos[:, 0] <= 1e-9)[0]
    return Scene(
        name="cantilever_strip",
        description=cantilever_strip.__doc__,
        fabric=fabric,
        cell=cell,
        uv=uv,
        positions=pos,
        triangles=tris,
        pinned=pinned,
        membrane_damping=0.5,
        bending_damping=1.0e-4,
        rest_speed=1.0e-4,
        parameters={
            "size_m": [length, width],
            "clamp_edge_x_m": clamp_x,
            "overhang_m": overhang,
            "height_m": height,
        },
    )


SCENES = {f.__name__: f for f in (hanging_sheet, sheet_on_sphere, cantilever_strip)}


# --- Cantilever analytics -------------------------------------------------------------------


def bending_length(rigidity, areal_density):
    """Peirce bending length c = (B / w)^(1/3), w = areal weight = areal density * g (m)."""
    return (rigidity / (areal_density * GRAVITY)) ** (1.0 / 3.0)


def peirce_bending_length(overhang, chord_angle):
    """Peirce (1930) estimate c = l * (cos(theta/2) / (8 tan theta))^(1/3) from the chord angle.

    theta is the angle below horizontal of the chord from the clamp edge to the tip. At
    theta = 41.5° it reduces to c = l / 2 (the flexometer). An approximation of the elastica.
    """
    return overhang * (math.cos(chord_angle / 2.0) / (8.0 * math.tan(chord_angle))) ** (1.0 / 3.0)


ELASTICA_MAX_RATIO = 4.0


def elastica_tip(ratio, steps=4000):
    """Exact inextensible elastica for a horizontal clamped strip under its own weight.

    `ratio` is overhang / bending length. In units of c the slope angle theta(s) (downward
    positive) obeys theta'' = -(ratio - s) cos(theta), theta(0) = 0, theta'(ratio) = 0; solved
    by shooting on theta'(0) with RK4. Returns (reach, drop) of the tip as fractions of the overhang.
    The bisection assumes theta'(ratio) rises with theta'(0), which holds for ratio <= 4.
    """
    if not 0.0 < ratio <= ELASTICA_MAX_RATIO:
        raise ValueError(f"overhang / bending length {ratio} outside (0, {ELASTICA_MAX_RATIO}]")

    def integrate(p):
        h = ratio / steps
        th, om, x, z, s = 0.0, p, 0.0, 0.0, 0.0

        def f(s, th, om):
            return om, -(ratio - s) * math.cos(th), math.cos(th), math.sin(th)

        for _ in range(steps):
            k1 = f(s, th, om)
            k2 = f(s + h / 2, th + h / 2 * k1[0], om + h / 2 * k1[1])
            k3 = f(s + h / 2, th + h / 2 * k2[0], om + h / 2 * k2[1])
            k4 = f(s + h, th + h * k3[0], om + h * k3[1])
            th += h / 6 * (k1[0] + 2 * k2[0] + 2 * k3[0] + k4[0])
            om += h / 6 * (k1[1] + 2 * k2[1] + 2 * k3[1] + k4[1])
            x += h / 6 * (k1[2] + 2 * k2[2] + 2 * k3[2] + k4[2])
            z += h / 6 * (k1[3] + 2 * k2[3] + 2 * k3[3] + k4[3])
            s += h
        return om, x, z

    lo, hi = 0.0, ratio * ratio  # theta'(ratio) rises with p; linear beam theory gives ratio^2/2
    for _ in range(60):
        mid = 0.5 * (lo + hi)
        if integrate(mid)[0] > 0.0:
            hi = mid
        else:
            lo = mid
    _, x, z = integrate(0.5 * (lo + hi))
    return x / ratio, z / ratio


def elastica_bending_length(overhang, drop):
    """Bending length c whose exact elastica gives this tip drop for this overhang (bisection)."""
    lo, hi = 0.05, ELASTICA_MAX_RATIO  # overhang / c; drop rises monotonically with the ratio
    for _ in range(60):
        mid = math.sqrt(lo * hi)
        if elastica_tip(mid, steps=1000)[1] * overhang < drop:
            lo = mid
        else:
            hi = mid
    return overhang / math.sqrt(lo * hi)
