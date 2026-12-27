"""Finite-difference checks of the oracle energy's gradient (tools/oracle/energy.py).

    python -m unittest discover -s tools/oracle/tests

Needs the oracle's virtual environment (NumPy, SciPy; tools/oracle/requirements.txt).
"""

import sys
import unittest
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import energy  # noqa: E402

FABRIC = {
    "density_g_m2": 150.0,
    "thickness_mm": 0.35,
    "stretch_warp_n_m": 5000.0,
    "stretch_weft_n_m": 4000.0,
    "shear_n_m": 60.0,
    "compression_ratio": 0.1,
    "bending_warp_un_m": 15.0,
    "bending_weft_un_m": 12.0,
    "bending_bias_un_m": None,
    "bend_stiffening": 0.3,
    "strain_limit_percent": 10.0,
}


def two_piece_definition():
    """A 2 x 2-cell square piece welded to a frozen 1-cell strip, with a pin and a sphere."""
    pattern, tris = [], []
    for j in range(3):
        for i in range(3):
            pattern += [10.0 * i, 10.0 * j]
    for j in range(2):
        for i in range(2):
            v = 3 * j + i
            tris += [v, v + 1, v + 3, v + 1, v + 4, v + 3]
    # The frozen piece: x from -10 to 0, sharing the left edge (vertices 9 to 14).
    for j in range(3):
        pattern += [-10.0, 10.0 * j, 0.0, 10.0 * j]
    for j in range(2):
        v = 9 + 2 * j
        tris += [v, v + 1, v + 2, v + 1, v + 3, v + 2]
    pattern = np.asarray(pattern).reshape(-1, 2)
    x0 = np.stack([pattern[:, 0], np.zeros(len(pattern)), -pattern[:, 1]], axis=1) * 1e-3
    return {
        "parameters": {
            "sewing_stiffness_N_per_m": 1e3,
            "closed_stiffness_N_per_m": 1e5,
            "pin_stiffness_N_per_m": 1e5,
            "spheres": [{"centre_m": [0.01, -0.02, -0.01], "radius_m": 0.0205}],
        },
        "mesh": {
            "vertex_count": len(pattern),
            "pieces": [
                {"vertex_offset": 0, "vertex_count": 9, "frozen": False, "grainline_mm": [0, 0, 1, 1], "fabric": FABRIC},
                {"vertex_offset": 9, "vertex_count": 6, "frozen": True, "grainline_mm": None, "fabric": FABRIC},
            ],
            "pattern_mm": pattern.ravel().tolist(),
            "triangles": tris,
            "initial_positions": x0.ravel().tolist(),
            "seams": [{"welded": True, "pairs": [10, 0, 12, 3, 14, 6]}, {"welded": False, "pairs": [2, 8]}],
            "pins": [{"piece": 0, "point_mm": [20.0, 15.0], "target_m": [0.02, 0.001, -0.015]}],
        },
    }


class GradientTest(unittest.TestCase):
    def test_gradient_matches_finite_differences(self):
        model = energy.Model(two_piece_definition(), contact_stiffness=1e3)
        self.assertEqual(len(model.hinges), 8 + 3 + 2)  # in the square, in the strip, across the weld
        rng = np.random.default_rng(7)
        for amplitude in (2e-4, 1e-3, 3e-3):  # small to past the strain limit and into contact
            x = model.x0 + rng.uniform(-amplitude, amplitude, model.x0.shape)
            e, g = model.energy(x)
            fd = np.zeros_like(g)
            h = 1e-8
            for i in range(x.shape[0]):
                for k in range(3):
                    xp, xm = x.copy(), x.copy()
                    xp[i, k] += h
                    xm[i, k] -= h
                    fd[i, k] = (model.energy(xp)[0] - model.energy(xm)[0]) / (2 * h)
            np.testing.assert_allclose(g, fd, rtol=1e-5, atol=1e-6 * np.abs(g).max())

    def test_grain_aligned_hinges_get_a_third_of_the_rigidity(self):
        # Along the warp the hinge gets B_weft / 3, along the weft B_warp / 3 (sim.hpp).
        self.assertAlmostEqual(energy.bending_beta(FABRIC, 1.0, 0.0) / energy.UN_M, 12.0 / 3.0)
        self.assertAlmostEqual(energy.bending_beta(FABRIC, 0.0, 1.0) / energy.UN_M, 15.0 / 3.0)

    def test_flat_sheet_has_no_elastic_energy(self):
        model = energy.Model(two_piece_definition(), contact_stiffness=1e3)
        grad = np.zeros_like(model.x0)
        self.assertLess(model.membrane(model.x0, grad) + model.bending(model.x0, grad), 1e-20)


if __name__ == "__main__":
    unittest.main()
