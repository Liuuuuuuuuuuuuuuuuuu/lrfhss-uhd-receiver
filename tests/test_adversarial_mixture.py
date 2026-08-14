#!/usr/bin/env python3
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

import numpy as np


SCRIPT = Path(__file__).resolve().parents[1] / "scripts" / "adversarial_mixture.py"
RECEIVER = Path(os.environ.get("LRFHSS_RX", SCRIPT.parents[1] / "build" / "lrfhss_rx"))


class AdversarialMixtureTest(unittest.TestCase):
    def test_matrix_preserves_collision_ambiguity_and_single_max_loss(self) -> None:
        rate = 4096.0
        sample_count = 4096
        index = np.arange(sample_count, dtype=np.float64)
        rng = np.random.default_rng(1121)
        noise_a = 0.01 * (
            rng.standard_normal(sample_count) + 1j * rng.standard_normal(sample_count)
        )
        noise_b = 0.01 * (
            rng.standard_normal(sample_count) + 1j * rng.standard_normal(sample_count)
        )
        source_a = (np.exp(2j * np.pi * 300.0 * index / rate) + noise_a).astype("<c8")
        source_b = (np.exp(2j * np.pi * 300.0 * index / rate) + noise_b).astype("<c8")

        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            path_a = root / "a.cf32"
            path_b = root / "b.cf32"
            output = root / "matrix.json"
            source_a.tofile(path_a)
            source_b.tofile(path_b)
            subprocess.run(
                [
                    sys.executable, str(SCRIPT), str(path_a), str(path_b),
                    "--output", str(output), "--source-provenance", "synthetic-test",
                    "--rate", str(rate), "--duration-sec", "1",
                    "--source-a-cfo-hz", "300",
                    "--source-b-cfo-hz", "300", "--nfft", "256", "--hop", "128",
                    "--minimum-score-db", "10", "--maximum-peaks-per-frame", "4",
                    "--minimum-peak-separation-hz", "100", "--match-tolerance-hz", "40",
                ],
                check=True,
                capture_output=True,
                text=True,
            )
            report = json.loads(output.read_text(encoding="utf-8"))

        self.assertEqual(report["schema"], "lrfhss-adversarial-mixture-v1")
        self.assertEqual(len(report["cases"]), 135)
        self.assertEqual(
            {case["coordinates"]["cfo_separation_hz"] for case in report["cases"]},
            {3000.0, 2500.0, 2000.0, 1500.0, 1000.0, 750.0, 500.0, 250.0, 0.0},
        )
        self.assertEqual(
            {case["coordinates"]["near_far_db"] for case in report["cases"]},
            {0.0, 3.0, 6.0, 10.0, 15.0},
        )
        self.assertEqual(
            {case["coordinates"]["overlap"] for case in report["cases"]},
            {"no", "partial", "full"},
        )
        collision = next(
            case for case in report["cases"]
            if case["coordinates"] == {
                "cfo_separation_hz": 0.0,
                "near_far_db": 0.0,
                "overlap": "full",
            }
        )
        self.assertGreater(collision["candidate_metrics"]["collision_frame_count"], 0)
        self.assertEqual(
            collision["candidate_metrics"]["false_candidate_count"],
            collision["candidate_metrics"]["candidate_count"]
            - collision["candidate_metrics"]["collision_observation_count"],
        )
        self.assertEqual(collision["phy_metrics"]["header_recovery"], None)
        equal_cfo_sequential = next(
            case for case in report["cases"]
            if case["coordinates"] == {
                "cfo_separation_hz": 0.0,
                "near_far_db": 0.0,
                "overlap": "no",
            }
        )
        self.assertEqual(
            equal_cfo_sequential["candidate_metrics"]["missed_source_candidate_count"], 0
        )
        self.assertEqual(equal_cfo_sequential["sample_overlap_count"], 0)
        close = next(
            case for case in report["cases"]
            if case["coordinates"] == {
                "cfo_separation_hz": 250.0,
                "near_far_db": 0.0,
                "overlap": "full",
            }
        )
        self.assertLess(
            close["candidate_metrics"]["missed_source_candidate_count"],
            close["single_max_baseline"]["missed_source_candidate_count"],
        )
        weak = next(
            case for case in report["cases"]
            if case["coordinates"] == {
                "cfo_separation_hz": 500.0,
                "near_far_db": 15.0,
                "overlap": "full",
            }
        )
        self.assertGreater(
            weak["single_max_baseline"]["missed_source_candidate_count"], 0
        )
        self.assertLess(
            weak["candidate_metrics"]["missed_source_candidate_count"],
            weak["single_max_baseline"]["missed_source_candidate_count"],
        )

    def test_rejects_unbounded_or_nonfinite_work_coordinates(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            source = root / "source.cf32"
            np.zeros(1, dtype="<c8").tofile(source)

            cases = (
                (["--nfft", "1048577"], "nfft must not exceed"),
                (["--rate", "nan"], "must be finite"),
                (
                    ["--rate", "1e308", "--duration-sec", "1e308"],
                    "source slice must not exceed",
                ),
                (
                    ["--cfo-separations-hz", *("1" for _ in range(1001))],
                    "matrix exceeds",
                ),
            )
            for extra, expected_error in cases:
                result = subprocess.run(
                    [
                        sys.executable, str(SCRIPT), str(source), str(source),
                        "--output", str(root / "matrix.json"),
                        "--source-provenance", "synthetic-test",
                        "--duration-sec", "1", *extra,
                    ],
                    check=False,
                    capture_output=True,
                    text=True,
                )
                self.assertNotEqual(result.returncode, 0)
                self.assertIn(expected_error, result.stderr)

    def test_candidate_cli_rejects_nonfinite_iq_and_oversized_capture(self) -> None:
        if not RECEIVER.is_file():
            self.skipTest("lrfhss_rx is not built")
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            output = root / "candidates.jsonl"
            nonfinite = root / "nonfinite.cf32"
            np.full(32768, complex(float("nan"), 0), dtype="<c8").tofile(nonfinite)
            result = subprocess.run(
                [str(RECEIVER), "--file", str(nonfinite), "--candidate-jsonl", str(output)],
                check=False,
                capture_output=True,
                text=True,
            )
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("non-finite IQ", result.stderr)
            self.assertFalse(output.exists())

            oversized = root / "oversized.cf32"
            with oversized.open("wb") as destination:
                destination.truncate(10_000_001 * np.dtype("<c8").itemsize)
            result = subprocess.run(
                [str(RECEIVER), "--file", str(oversized), "--candidate-jsonl", str(output)],
                check=False,
                capture_output=True,
                text=True,
            )
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("candidate input exceeds", result.stderr)
            self.assertFalse(output.exists())


if __name__ == "__main__":
    unittest.main()
