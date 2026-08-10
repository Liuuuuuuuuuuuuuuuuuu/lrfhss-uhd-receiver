#!/usr/bin/env python3
"""Unit tests for hop-level collision accounting."""

import importlib.util
from pathlib import Path
import unittest


SCRIPT = Path(__file__).resolve().parents[1] / "scripts" / "analyze_hop_collisions.py"
SPEC = importlib.util.spec_from_file_location("analyze_hop_collisions", SCRIPT)
MODULE = importlib.util.module_from_spec(SPEC)
assert SPEC.loader is not None
SPEC.loader.exec_module(MODULE)


def packet(device: str, sequence: int, offset: float, start: float) -> dict:
    return {
        "device": device,
        "session_id": 1 if device == "A" else 2,
        "sequence": sequence,
        "window_start_sec": start,
        "active_start_sec": start,
        "active_end_sec": start + 2.0,
        "hop_common_offset_hz": offset,
        "doppler_rate_hz_per_sec": 0.0,
        "hops": [
            {
                "number": 1,
                "type": "header",
                "global_start_sec": start,
                "global_end_sec": start + 1.0,
                "theoretical_rf_hz": 1000000.0,
            },
            {
                "number": 2,
                "type": "payload",
                "global_start_sec": start + 1.0,
                "global_end_sec": start + 2.0,
                "theoretical_rf_hz": 1020000.0,
            },
        ],
    }


class HopCollisionTest(unittest.TestCase):
    def test_interval_boundary_is_not_positive_overlap(self) -> None:
        self.assertEqual(MODULE.overlap_seconds(0.0, 1.0, 1.0, 2.0), 0.0)

    def test_nominal_and_modeled_collision_are_distinct(self) -> None:
        result = MODULE.analyze_packets(
            [packet("A", 0, -1300.0, 0.0), packet("B", 0, 1300.0, 0.5)],
            nominal_tolerance_hz=1.0,
            separation_thresholds_hz=[488.28125, 3000.0],
        )
        self.assertEqual(result["cross_user_active_packet_pair_count"], 1)
        self.assertEqual(result["hop_time_overlap_event_count"], 3)
        self.assertEqual(result["nominal_same_center"]["event_count"], 2)
        self.assertEqual(result["modeled_separation_thresholds"]["le_488.28125_hz"]["event_count"], 0)
        self.assertEqual(result["modeled_separation_thresholds"]["le_3000_hz"]["event_count"], 2)
        self.assertAlmostEqual(result["total_hop_time_overlap_sec"], 1.5)


if __name__ == "__main__":
    unittest.main()
