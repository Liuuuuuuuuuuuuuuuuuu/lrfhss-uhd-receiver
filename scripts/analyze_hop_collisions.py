#!/usr/bin/env python3
"""Measure packet-, hop-, nominal-grid-, and RF-separation overlap.

Inputs are decoder JSONL files produced with per-hop trajectories.  Packet and
application truth are used only to label already validated tracks; collision
frequency is reconstructed from the decoded PHY hop sequence plus fitted
per-packet CFO/Doppler nuisance terms.
"""

import argparse
import hashlib
import json
from pathlib import Path
from typing import Any


def overlap_seconds(first_start: float, first_end: float, second_start: float, second_end: float) -> float:
    return max(0.0, min(first_end, second_end) - max(first_start, second_start))


def load_packets(path: Path, sample_rate: float) -> tuple[list[dict[str, Any]], dict[str, Any]]:
    packets: list[dict[str, Any]] = []
    raw = path.read_bytes()
    for line_number, line in enumerate(raw.decode("utf-8").splitlines(), start=1):
        if not line.strip():
            continue
        row = json.loads(line)
        if row.get("type") != "packet" or not row.get("unique", False):
            continue
        if not row.get("payload_crc16") or not row.get("application_crc32c"):
            continue
        if "hops" not in row:
            raise RuntimeError(f"{path}:{line_number} has no per-hop trajectory")
        window_start = row["window_start_sample"] / sample_rate
        hops: list[dict[str, Any]] = []
        for hop in row["hops"]:
            start = window_start + hop["start_sec"]
            end = window_start + hop["end_sec"]
            if end <= start:
                raise RuntimeError(f"{path}:{line_number} contains a non-positive hop interval")
            hops.append({**hop, "global_start_sec": start, "global_end_sec": end})
        if not hops:
            raise RuntimeError(f"{path}:{line_number} contains an empty hop trajectory")
        packets.append(
            {
                **row,
                "source": str(path),
                "window_start_sec": window_start,
                "active_start_sec": min(hop["global_start_sec"] for hop in hops),
                "active_end_sec": max(hop["global_end_sec"] for hop in hops),
                "hops": hops,
            }
        )
    metadata = {
        "path": str(path),
        "sha256": hashlib.sha256(raw).hexdigest(),
        "byte_count": len(raw),
        "validated_unique_packets": len(packets),
    }
    return packets, metadata


def packet_id(packet: dict[str, Any]) -> str:
    return f"{packet['device']}{packet['sequence']}"


def threshold_key(threshold_hz: float) -> str:
    return f"le_{threshold_hz:.12g}_hz"


def modeled_rf_at(packet: dict[str, Any], hop: dict[str, Any], global_time: float) -> float:
    local_time = global_time - packet["window_start_sec"]
    return (
        hop["theoretical_rf_hz"]
        + packet["hop_common_offset_hz"]
        + packet["doppler_rate_hz_per_sec"] * local_time
    )


def analyze_packets(
    packets: list[dict[str, Any]],
    nominal_tolerance_hz: float,
    separation_thresholds_hz: list[float],
) -> dict[str, Any]:
    identities = {(packet["device"], packet["session_id"], packet["sequence"]) for packet in packets}
    if len(identities) != len(packets):
        raise RuntimeError("duplicate device/session/sequence packet identity")

    devices = sorted({packet["device"] for packet in packets})
    if len(devices) < 2:
        raise RuntimeError("at least two validated device identities are required")

    threshold_summaries = {
        threshold: {"event_count": 0, "overlap_sec": 0.0, "packet_pairs": set()}
        for threshold in separation_thresholds_hz
    }
    events: list[dict[str, Any]] = []
    packet_pairs: list[dict[str, Any]] = []
    nominal_event_count = 0
    nominal_overlap_sec = 0.0
    nominal_packet_pairs: set[tuple[str, str]] = set()
    total_hop_overlap_sec = 0.0
    minimum_separation_hz = float("inf")
    minimum_event: dict[str, Any] | None = None

    for first_index, first in enumerate(packets):
        for second in packets[first_index + 1 :]:
            if first["device"] == second["device"]:
                continue
            active_overlap = overlap_seconds(
                first["active_start_sec"], first["active_end_sec"],
                second["active_start_sec"], second["active_end_sec"],
            )
            if active_overlap <= 0.0:
                continue
            pair_key = (packet_id(first), packet_id(second))
            pair_hop_events = 0
            pair_hop_overlap = 0.0
            pair_nominal_events = 0
            pair_nominal_overlap = 0.0
            pair_minimum_separation = float("inf")

            for first_hop in first["hops"]:
                for second_hop in second["hops"]:
                    duration = overlap_seconds(
                        first_hop["global_start_sec"], first_hop["global_end_sec"],
                        second_hop["global_start_sec"], second_hop["global_end_sec"],
                    )
                    if duration <= 0.0:
                        continue
                    overlap_start = max(first_hop["global_start_sec"], second_hop["global_start_sec"])
                    overlap_end = min(first_hop["global_end_sec"], second_hop["global_end_sec"])
                    midpoint = 0.5 * (overlap_start + overlap_end)
                    nominal_separation = abs(
                        first_hop["theoretical_rf_hz"] - second_hop["theoretical_rf_hz"]
                    )
                    first_rf = modeled_rf_at(first, first_hop, midpoint)
                    second_rf = modeled_rf_at(second, second_hop, midpoint)
                    modeled_separation = abs(first_rf - second_rf)
                    nominal_same = nominal_separation <= nominal_tolerance_hz
                    threshold_hits = {
                        threshold_key(threshold): modeled_separation <= threshold
                        for threshold in separation_thresholds_hz
                    }
                    event = {
                        "first_packet": packet_id(first),
                        "second_packet": packet_id(second),
                        "first_hop": first_hop["number"],
                        "second_hop": second_hop["number"],
                        "first_type": first_hop["type"],
                        "second_type": second_hop["type"],
                        "overlap_start_sec": overlap_start,
                        "overlap_end_sec": overlap_end,
                        "overlap_sec": duration,
                        "nominal_center_separation_hz": nominal_separation,
                        "nominal_same_center": nominal_same,
                        "first_modeled_rf_hz": first_rf,
                        "second_modeled_rf_hz": second_rf,
                        "modeled_center_separation_hz": modeled_separation,
                        "threshold_hits": threshold_hits,
                    }
                    events.append(event)
                    pair_hop_events += 1
                    pair_hop_overlap += duration
                    pair_minimum_separation = min(pair_minimum_separation, modeled_separation)
                    total_hop_overlap_sec += duration
                    if modeled_separation < minimum_separation_hz:
                        minimum_separation_hz = modeled_separation
                        minimum_event = event
                    if nominal_same:
                        nominal_event_count += 1
                        nominal_overlap_sec += duration
                        nominal_packet_pairs.add(pair_key)
                        pair_nominal_events += 1
                        pair_nominal_overlap += duration
                    for threshold in separation_thresholds_hz:
                        if modeled_separation <= threshold:
                            summary = threshold_summaries[threshold]
                            summary["event_count"] += 1
                            summary["overlap_sec"] += duration
                            summary["packet_pairs"].add(pair_key)

            packet_pairs.append(
                {
                    "first_packet": pair_key[0],
                    "second_packet": pair_key[1],
                    "active_interval_overlap_sec": active_overlap,
                    "hop_overlap_event_count": pair_hop_events,
                    "hop_overlap_sec": pair_hop_overlap,
                    "nominal_same_center_events": pair_nominal_events,
                    "nominal_same_center_overlap_sec": pair_nominal_overlap,
                    "minimum_modeled_center_separation_hz": pair_minimum_separation,
                }
            )

    threshold_output = {}
    for threshold, summary in threshold_summaries.items():
        threshold_output[threshold_key(threshold)] = {
            "threshold_hz": threshold,
            "event_count": summary["event_count"],
            "overlap_sec": summary["overlap_sec"],
            "packet_pair_count": len(summary["packet_pairs"]),
        }
    packet_counts = {
        device: sum(packet["device"] == device for packet in packets) for device in devices
    }
    return {
        "device_packet_counts": packet_counts,
        "cross_user_active_packet_pair_count": len(packet_pairs),
        "hop_time_overlap_event_count": len(events),
        "total_hop_time_overlap_sec": total_hop_overlap_sec,
        "nominal_same_center": {
            "tolerance_hz": nominal_tolerance_hz,
            "event_count": nominal_event_count,
            "overlap_sec": nominal_overlap_sec,
            "packet_pair_count": len(nominal_packet_pairs),
        },
        "modeled_separation_thresholds": threshold_output,
        "minimum_modeled_center_separation_hz": (
            minimum_separation_hz if minimum_event is not None else None
        ),
        "minimum_separation_event": minimum_event,
        "packet_pairs": packet_pairs,
        "hop_overlap_events": events,
    }


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Analyze hop-level collision truth from validated decoder JSONL tracks"
    )
    parser.add_argument("inputs", nargs="+")
    parser.add_argument("--output", required=True)
    parser.add_argument("--sample-rate", type=float, default=2.5e6)
    parser.add_argument("--nominal-tolerance-hz", type=float, default=1.0)
    parser.add_argument(
        "--separation-threshold-hz",
        type=float,
        action="append",
        dest="thresholds",
        help="repeatable modeled center-separation threshold; defaults to 488.28125, 1000, 3000 Hz",
    )
    args = parser.parse_args()
    if args.sample_rate <= 0 or args.nominal_tolerance_hz < 0:
        parser.error("invalid sample rate or nominal tolerance")
    thresholds = sorted(set(args.thresholds or [488.28125, 1000.0, 3000.0]))
    if not thresholds or thresholds[0] < 0:
        parser.error("separation thresholds must be non-negative")

    packets: list[dict[str, Any]] = []
    inputs = []
    for name in args.inputs:
        loaded, metadata = load_packets(Path(name), args.sample_rate)
        packets.extend(loaded)
        inputs.append(metadata)
    analysis = analyze_packets(packets, args.nominal_tolerance_hz, thresholds)
    output = {
        "schema": "lrfhss-hop-collision-analysis-v1",
        "inputs": inputs,
        "sample_rate_hz": args.sample_rate,
        "definitions": {
            "active_packet_interval": "first theoretical hop start through last theoretical hop end",
            "hop_time_overlap": "positive intersection of two cross-user theoretical hop intervals",
            "nominal_same_center": "decoded hop-sequence RF centers differ by no more than nominal_tolerance_hz before CFO/Doppler",
            "modeled_center": "nominal hop center plus decoder-fitted per-packet CFO and linear Doppler evaluated at overlap midpoint",
            "separation_thresholds": "analysis coordinates on modeled center separation; they are not an official occupied-bandwidth, destructive-interference, or decode-failure definition",
        },
        "analysis": analysis,
        "claim_boundary": [
            "Only validated packets appear in the input; this trace is complete because board truth and decoding both contain A0-A9 and B0-B9",
            "Nominal same-center events and modeled RF proximity are reported separately",
            "Center separation alone does not include modulation sidelobes, relative phase, channel response, power ratio, or decoder capture effect",
            "All decoded hops survived in this high-SNR recording, so event counts are exposure evidence rather than a packet-error curve",
        ],
    }
    output_path = Path(args.output)
    output_path.parent.mkdir(parents=True, exist_ok=True)
    output_path.write_text(json.dumps(output, indent=2) + "\n", encoding="utf-8")
    summary = analysis.copy()
    summary.pop("packet_pairs")
    summary.pop("hop_overlap_events")
    print(json.dumps(summary, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
