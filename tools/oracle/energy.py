"""The discrete cloth energy of Fuáil's solver, for the static minimiser (PRD D21, M2 criterion C3).

Development-time only: nothing here is linked into or shipped with Fuáil.

Written from the formulas in docs/formats/simulation.md and the bending rule in sim.hpp, not from
the solver's code, so that a settled drape can be checked against a minimum computed
independently. Only the mesh (from Fuáil's mesher) is shared. A scene definition
(docs/formats/oracle-result.md) gives the mesh, each piece's fabric in its display units, the
grainlines, frozen pieces, seams and pins; this module does the SI conversion (D10), the material
sampling, the bending stiffness, the lumped masses and the pin binding itself.

Energy terms, all in SI with +Y up:
- membrane: A (k_w/2 (|f_u| - 1)² + k_f/2 (|f_v| - 1)² + k_s/2 (f_u · f_v)²), f_u and f_v the
  deformed warp and weft directions, a yarn shorter than at rest keeping the compression ratio of
  its stiffness;
- strain limit: A k_lim/2 (σ - (1 + limit))² past the limit, σ the largest singular value of F,
  k_lim = 100 × the stiffer yarn;
- bending: per hinge k/2 (θ² + s θ⁴ / 2), k = 3 |e|² / (A₁ + A₂) × β(ψ);
- sewing springs k/2 |x_a - x_b|², welded pairs taken as closed;
- pins k/2 |Σ w_i x_i - target|², bound by barycentric weights in pattern space;
- gravity Σ m g y, m = density × area / 3 per corner;
- optionally analytic spheres, k_c/2 (t - φ)² while φ = |x - c| - r < t, t the thickness.
Damping, drag and inertia vanish at rest, so they have no place in a static energy.
"""

import math

import numpy as np

GRAVITY = 9.81  # m/s², along -Y
MM = 1e-3  # m per mm
UN_M = 1e-6  # N·m per µN·m
G_M2 = 1e-3  # kg/m² per g/m²
LIMIT_FACTOR = 100.0  # strain-limit stiffness, times the stiffer yarn
BETA_FLOOR = 1.0 / 20.0  # bending floor, of the smaller of B_warp and B_weft


def bending_beta(fabric, du, dv):
    """β(ψ) in N·m for hinge edges (du, dv) in the grain frame; ψ is the angle of the edge's
    in-plane normal from the warp (sim.hpp, build_simulation)."""
    bw = fabric["bending_warp_un_m"]
    bf = fabric["bending_weft_un_m"]
    bias = fabric.get("bending_bias_un_m")
    bb = 0.5 * (bw + bf) if bias is None else bias
    psi = np.arctan2(dv, du) + 0.5 * math.pi
    b4 = 0.25 * (bw + bf - 2.0 * bb)
    beta = (3.0 * bw + bf) / 12.0 + ((bw - bf) / 6.0 + b4) * np.cos(2.0 * psi) + ((bf - bw) / 12.0 + b4) * np.cos(4.0 * psi)
    return np.maximum(beta, BETA_FLOOR * min(bw, bf)) * UN_M


def grain_frame(grainline_mm):
    """Unit warp and weft directions in pattern space; the warp is pattern +x without a grainline."""
    if grainline_mm is not None:
        d = np.array(grainline_mm[2:], dtype=float) - np.array(grainline_mm[:2], dtype=float)
        n = np.hypot(*d)
        if n > 0.0:
            warp = d / n
            return warp, np.array([-warp[1], warp[0]])
    return np.array([1.0, 0.0]), np.array([0.0, 1.0])


def barycentric(a, b, c, p):
    """Barycentric weights of 2D point p in triangle(s) (a, b, c)."""
    cross = lambda u, v: u[..., 0] * v[..., 1] - u[..., 1] * v[..., 0]
    det = cross(b - a, c - a)
    w1 = cross(p - a, c - a) / det
    w2 = cross(b - a, p - a) / det
    return np.stack([1.0 - w1 - w2, w1, w2], axis=-1)


class Model:
    """The energy of one scene definition. Positions are (N, 3) world arrays in metres."""

    def __init__(self, definition, contact_stiffness=None):
        mesh = definition["mesh"]
        params = definition["parameters"]
        n = mesh["vertex_count"]
        self.n = n
        self.x0 = np.asarray(mesh["initial_positions"], dtype=float).reshape(n, 3)
        pattern = np.asarray(mesh["pattern_mm"], dtype=float).reshape(n, 2)
        tris = np.asarray(mesh["triangles"], dtype=np.int64).reshape(-1, 3)
        self.tris = tris

        # Per vertex: piece, grain coordinates (m), thickness; per piece: fabric, frozen.
        piece_of = np.empty(n, dtype=np.int64)
        uv = np.empty((n, 2))
        thickness = np.empty(n)
        self.fixed = np.zeros(n, dtype=bool)
        pieces = mesh["pieces"]
        for i, p in enumerate(pieces):
            lo, hi = p["vertex_offset"], p["vertex_offset"] + p["vertex_count"]
            piece_of[lo:hi] = i
            warp, weft = grain_frame(p["grainline_mm"])
            uv[lo:hi] = np.stack([pattern[lo:hi] @ warp, pattern[lo:hi] @ weft], axis=1) * MM
            thickness[lo:hi] = p["fabric"]["thickness_mm"] * MM
            self.fixed[lo:hi] = p["frozen"]
        self.thickness = thickness
        tri_piece = piece_of[tris[:, 0]]
        fabrics = [p["fabric"] for p in pieces]
        frozen = [p["frozen"] for p in pieces]

        # Membrane and strain limit: rest matrix inverse, area and stiffness per triangle.
        d1 = uv[tris[:, 1]] - uv[tris[:, 0]]
        d2 = uv[tris[:, 2]] - uv[tris[:, 0]]
        rest = np.stack([d1, d2], axis=2)  # (M, 2, 2): columns are the rest edge vectors
        self.rest_inverse = np.linalg.inv(rest)
        self.area = 0.5 * np.abs(np.linalg.det(rest))
        column = lambda key: np.array([fabrics[i][key] for i in tri_piece], dtype=float)
        self.k_warp = column("stretch_warp_n_m")
        self.k_weft = column("stretch_weft_n_m")
        self.k_shear = column("shear_n_m")
        self.compression = column("compression_ratio")
        self.limit = 1.0 + column("strain_limit_percent") / 100.0
        self.k_limit = LIMIT_FACTOR * np.maximum(self.k_warp, self.k_weft)

        # Lumped masses.
        self.mass = np.zeros(n)
        corner_mass = column("density_g_m2") * G_M2 * self.area / 3.0
        for j in range(3):
            np.add.at(self.mass, tris[:, j], corner_mass)

        # Hinges inside each piece: every edge with a triangle on each side.
        sides = {}
        for t, tri in enumerate(tris):
            for j in range(3):
                a, b, opposite = int(tri[j]), int(tri[(j + 1) % 3]), int(tri[(j + 2) % 3])
                sides.setdefault((min(a, b), max(a, b)), []).append((t, opposite))
        hinges, stiffness, stiffening = [], [], []
        for (a, b), s in sides.items():
            if len(s) != 2:
                continue
            fabric = fabrics[piece_of[a]]
            du, dv = uv[b] - uv[a]
            k = 3.0 * (du * du + dv * dv) / (self.area[s[0][0]] + self.area[s[1][0]]) * bending_beta(fabric, du, dv)
            hinges.append((s[0][1], s[1][1], a, b))
            stiffness.append(k)
            stiffening.append(fabric["bend_stiffening"])

        # Seams: zero-length springs, and hinges across welded ones from consecutive pairs whose
        # edges lie on the outline of each side (one triangle each).
        spring_a, spring_b, spring_k = [], [], []
        for seam in mesh["seams"]:
            pairs = np.asarray(seam["pairs"], dtype=np.int64).reshape(-1, 2)
            welded = seam["welded"]
            k = params["closed_stiffness_N_per_m"] if welded else params["sewing_stiffness_N_per_m"]
            for a, b in pairs:
                if a != b:
                    spring_a.append(a)
                    spring_b.append(b)
                    spring_k.append(k)
            if not welded:
                continue
            for (a0, b0), (a1, b1) in zip(pairs[:-1], pairs[1:]):
                if piece_of[a0] != piece_of[a1] or piece_of[b0] != piece_of[b1]:
                    continue
                side_a = sides.get((min(a0, a1), max(a0, a1)), [])
                side_b = sides.get((min(b0, b1), max(b0, b1)), [])
                if len(side_a) != 1 or len(side_b) != 1:
                    continue
                pa, pb = piece_of[a0], piece_of[b0]
                ea = uv[a1] - uv[a0]
                eb = uv[b1] - uv[b0]
                beta_a = bending_beta(fabrics[pa], *ea)
                beta_b = bending_beta(fabrics[pb], *eb)
                area_a, area_b = self.area[side_a[0][0]], self.area[side_b[0][0]]
                # A frozen side cannot bend: only the free side's cloth counts.
                if frozen[pa] != frozen[pb]:
                    beta, area = (beta_b, area_b) if frozen[pa] else (beta_a, area_a)
                else:
                    beta, area = 0.5 * (beta_a + beta_b), area_a + area_b
                hinges.append((side_a[0][1], side_b[0][1], a0, a1))
                stiffness.append(3.0 * (ea @ ea) / area * beta)
                stiffening.append(fabrics[pb if frozen[pa] else pa]["bend_stiffening"])
        self.hinges = np.asarray(hinges, dtype=np.int64).reshape(-1, 4)
        self.k_hinge = np.asarray(stiffness, dtype=float)
        self.stiffening = np.asarray(stiffening, dtype=float)
        self.spring_a = np.asarray(spring_a, dtype=np.int64)
        self.spring_b = np.asarray(spring_b, dtype=np.int64)
        self.k_spring = np.asarray(spring_k, dtype=float)

        # Pins: the triangle of the piece holding the pattern point, by barycentric weights.
        pin_tris, pin_weights, pin_targets = [], [], []
        for pin in mesh["pins"]:
            in_piece = np.nonzero(tri_piece == pin["piece"])[0]
            t = tris[in_piece]
            w = barycentric(pattern[t[:, 0]], pattern[t[:, 1]], pattern[t[:, 2]], np.asarray(pin["point_mm"], dtype=float))
            best = int(np.argmax(w.min(axis=1)))
            if w[best].min() < -1e-9:
                raise ValueError(f"pin at {pin['point_mm']} mm lies outside piece {pin['piece']}")
            weights = np.clip(w[best], 0.0, None)
            pin_tris.append(t[best])
            pin_weights.append(weights / weights.sum())
            pin_targets.append(pin["target_m"])
        self.pin_tris = np.asarray(pin_tris, dtype=np.int64).reshape(-1, 3)
        self.pin_weights = np.asarray(pin_weights, dtype=float).reshape(-1, 3)
        self.pin_targets = np.asarray(pin_targets, dtype=float).reshape(-1, 3)
        self.k_pin = params["pin_stiffness_N_per_m"]

        self.spheres = [(np.asarray(s["centre_m"], dtype=float), s["radius_m"]) for s in params["spheres"]]
        if self.spheres and contact_stiffness is None:
            raise ValueError("a scene with spheres needs a contact stiffness")
        self.k_contact = contact_stiffness

    # ---- energy and gradient --------------------------------------------------------------

    def membrane(self, x, grad):
        t = self.tris
        ds = np.stack([x[t[:, 1]] - x[t[:, 0]], x[t[:, 2]] - x[t[:, 0]]], axis=2)  # (M, 3, 2)
        f = ds @ self.rest_inverse  # deformation gradient, columns f_u (warp) and f_v (weft)
        fu, fv = f[:, :, 0], f[:, :, 1]
        lu, lv = np.linalg.norm(fu, axis=1), np.linalg.norm(fv, axis=1)
        s = np.einsum("ij,ij->i", fu, fv)
        ku = np.where(lu < 1.0, self.k_warp * self.compression, self.k_warp)
        kv = np.where(lv < 1.0, self.k_weft * self.compression, self.k_weft)
        a = self.area
        energy = a * (0.5 * ku * (lu - 1.0) ** 2 + 0.5 * kv * (lv - 1.0) ** 2 + 0.5 * self.k_shear * s * s)
        du = a[:, None] * ((ku * (lu - 1.0) / lu)[:, None] * fu + (self.k_shear * s)[:, None] * fv)
        dv = a[:, None] * ((kv * (lv - 1.0) / lv)[:, None] * fv + (self.k_shear * s)[:, None] * fu)
        df = np.stack([du, dv], axis=2)

        # Strain limit on the largest singular value of F.
        c = np.einsum("mki,mkj->mij", f, f)
        eigval, eigvec = np.linalg.eigh(c)
        sigma = np.sqrt(np.maximum(eigval[:, 1], 0.0))
        over = sigma - self.limit
        on = over > 0.0
        energy = energy + np.where(on, 0.5 * a * self.k_limit * over * over, 0.0)
        if on.any():
            v = eigvec[on, :, 1]  # rest direction of the largest stretch
            fvv = np.einsum("mij,mj->mi", f[on], v)
            coef = (a * self.k_limit * over)[on] / sigma[on]
            df[on] += coef[:, None, None] * np.einsum("mi,mj->mij", fvv, v)

        dds = df @ np.transpose(self.rest_inverse, (0, 2, 1))  # dE/d(edge vectors)
        np.add.at(grad, t[:, 1], dds[:, :, 0])
        np.add.at(grad, t[:, 2], dds[:, :, 1])
        np.add.at(grad, t[:, 0], -dds[:, :, 0] - dds[:, :, 1])
        return energy.sum()

    def bending(self, x, grad):
        if not len(self.hinges):
            return 0.0
        h = self.hinges
        x0, x1, x2, x3 = x[h[:, 0]], x[h[:, 1]], x[h[:, 2]], x[h[:, 3]]
        e = x3 - x2
        n1 = np.cross(x2 - x0, x3 - x0)  # triangle (x0, x2, x3)
        n2 = np.cross(x3 - x1, x2 - x1)  # triangle (x1, x3, x2): the same normal when flat
        el = np.linalg.norm(e, axis=1)
        n1sq = np.einsum("ij,ij->i", n1, n1)
        n2sq = np.einsum("ij,ij->i", n2, n2)
        m1 = n1 / np.sqrt(n1sq)[:, None]
        m2 = n2 / np.sqrt(n2sq)[:, None]
        sin = np.einsum("ij,ij->i", np.cross(m1, m2), e / el[:, None])
        cos = np.einsum("ij,ij->i", m1, m2)
        theta = np.arctan2(sin, cos)
        k, s = self.k_hinge, self.stiffening
        energy = 0.5 * k * (theta**2 + 0.5 * s * theta**4)
        moment = k * (theta + s * theta**3)
        # dθ/dx for the dihedral angle (Bridson, Marino and Fedkiw 2003), in this sign convention.
        g1 = n1 / n1sq[:, None]
        g2 = n2 / n2sq[:, None]
        unit = e / el[:, None]
        dot = lambda a, b: np.einsum("ij,ij->i", a, b)
        d0 = -el[:, None] * g1
        d1 = -el[:, None] * g2
        d2 = -dot(x0 - x3, unit)[:, None] * g1 - dot(x1 - x3, unit)[:, None] * g2
        d3 = dot(x0 - x2, unit)[:, None] * g1 + dot(x1 - x2, unit)[:, None] * g2
        for j, d in enumerate((d0, d1, d2, d3)):
            np.add.at(grad, h[:, j], moment[:, None] * d)
        return energy.sum()

    def constraints(self, x, grad):
        energy = 0.0
        if len(self.spring_a):
            r = x[self.spring_a] - x[self.spring_b]
            energy += 0.5 * (self.k_spring * np.einsum("ij,ij->i", r, r)).sum()
            f = self.k_spring[:, None] * r
            np.add.at(grad, self.spring_a, f)
            np.add.at(grad, self.spring_b, -f)
        if len(self.pin_tris):
            p = np.einsum("pj,pjk->pk", self.pin_weights, x[self.pin_tris])
            r = p - self.pin_targets
            energy += 0.5 * self.k_pin * (r * r).sum()
            for j in range(3):
                np.add.at(grad, self.pin_tris[:, j], self.k_pin * self.pin_weights[:, j, None] * r)
        return energy

    def gravity(self, x, grad):
        grad[:, 1] += self.mass * GRAVITY
        return (self.mass * GRAVITY * x[:, 1]).sum()

    def contact(self, x, grad):
        energy = 0.0
        for centre, radius in self.spheres:
            d = x - centre
            dist = np.linalg.norm(d, axis=1)
            depth = self.thickness - (dist - radius)
            on = depth > 0.0
            energy += 0.5 * self.k_contact * (depth[on] ** 2).sum()
            grad[on] -= (self.k_contact * depth[on] / dist[on])[:, None] * d[on]
        return energy

    def energy(self, x, with_contact=True):
        """Total energy (J) and its gradient (N) at world positions x (N, 3)."""
        grad = np.zeros_like(x)
        e = self.membrane(x, grad) + self.bending(x, grad) + self.constraints(x, grad) + self.gravity(x, grad)
        if with_contact:
            e += self.contact(x, grad)
        return e, grad
