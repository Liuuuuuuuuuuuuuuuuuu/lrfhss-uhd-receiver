#!/usr/bin/env python3
"""Unit tests for mixture-only CFO-lattice discovery."""

import importlib.util
from pathlib import Path
import unittest

import numpy as np


SCRIPT = Path(__file__).resolve().parents[1] / "scripts" / "discover_cfo_lattices.py"
SPEC = importlib.util.spec_from_file_location("discover_cfo_lattices", SCRIPT)
MODULE = importlib.util.module_from_spec(SPEC)
assert SPEC.loader is not None
SPEC.loader.exec_module(MODULE)


class BlindDiscoveryTest(unittest.TestCase):
    def test_fold_is_invariant_to_hop_number(self) -> None:
        grid = 25390.625
        base = -12695.3125
        offset = -2260.0
        hops = np.asarray([-31, -2, 0, 7, 43], dtype=np.float64)
        frequencies = base + offset + hops * grid
        folded = MODULE.fold_to_grid(frequencies, base, grid)
        np.testing.assert_allclose(folded, offset, atol=1e-8)

    def test_two_persistent_users_are_recovered_amid_outliers(self) -> None:
        rng = np.random.default_rng(1121)
        grid = 25390.625
        frame_count = 500
        first = rng.normal(-2260.0, 75.0, frame_count)
        second = rng.normal(350.0, 90.0, frame_count)
        outliers = rng.uniform(-grid / 2, grid / 2, 200)
        residuals = np.concatenate((first, second, outliers))
        frames = np.concatenate(
            (np.arange(frame_count), np.arange(frame_count), rng.integers(0, frame_count, 200))
        )
        scores = np.concatenate(
            (
                rng.normal(72.0, 2.0, frame_count),
                rng.normal(68.0, 2.0, frame_count),
                rng.normal(38.0, 1.0, 200),
            )
        )

        lattices, _ = MODULE.discover_modes(
            residuals=residuals,
            frame_indices=frames,
            scores_db=scores,
            grid_step_hz=grid,
            histogram_bin_hz=50.0,
            smoothing_hz=200.0,
            cluster_window_hz=500.0,
            minimum_mode_separation_hz=1000.0,
            minimum_support_frames=100,
            relative_support=0.15,
            maximum_users=4,
        )
        self.assertEqual(len(lattices), 2)
        self.assertAlmostEqual(lattices[0]["offset_hz"], -2260.0, delta=25.0)
        self.assertAlmostEqual(lattices[1]["offset_hz"], 350.0, delta=25.0)


if __name__ == "__main__":
    unittest.main()
