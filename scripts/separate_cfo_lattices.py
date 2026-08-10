#!/usr/bin/env python3
"""Separate two LR-FHSS users by their stable CFO-shifted frequency lattices."""

import argparse
import json
from pathlib import Path

import numpy as np


def lattice_mask(
    frequencies: np.ndarray,
    base_offset_hz: float,
    common_offset_hz: float,
    grid_step_hz: float,
    half_width_hz: float,
) -> np.ndarray:
    center = base_offset_hz + common_offset_hz
    residual = np.remainder(frequencies - center + grid_step_hz / 2, grid_step_hz)
    residual -= grid_step_hz / 2
    return np.abs(residual) <= half_width_hz


def persistent_activity(activity: np.ndarray, minimum_frames: int, pad_frames: int) -> np.ndarray:
    """Remove short time-frequency impulses and pad genuine activity runs."""
    retained = np.zeros_like(activity)
    for channel in range(activity.shape[1]):
        values = activity[:, channel]
        transitions = np.diff(np.concatenate(([False], values, [False])).astype(np.int8))
        starts = np.flatnonzero(transitions == 1)
        ends = np.flatnonzero(transitions == -1)
        for start, end in zip(starts, ends):
            if end - start < minimum_frames:
                continue
            first = max(0, start - pad_frames)
            last = min(activity.shape[0], end + pad_frames)
            retained[first:last, channel] = True
    return retained


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("input")
    parser.add_argument("--output-a", required=True)
    parser.add_argument("--output-b", required=True)
    parser.add_argument("--rate", type=float, default=2.5e6)
    parser.add_argument("--nfft", type=int, default=32768)
    parser.add_argument("--hop", type=int, default=8192)
    parser.add_argument("--grid-step-hz", type=float, default=25390.625)
    parser.add_argument("--base-offset-hz", type=float, default=-12695.3125)
    parser.add_argument("--offset-a-hz", type=float, default=-2372.945)
    parser.add_argument("--offset-b-hz", type=float, default=255.9466)
    parser.add_argument(
        "--discovery-json",
        help=(
            "use the first two offset_hz values from mixture-only blind discovery; "
            "the lower offset is routed to output-a and the higher to output-b"
        ),
    )
    parser.add_argument("--mask-half-width-hz", type=float, default=1000.0)
    parser.add_argument(
        "--activation-db", type=float, default=12.0,
        help="retain only lattice bins near peaks this many dB above frame noise",
    )
    parser.add_argument("--min-active-frames", type=int, default=6)
    parser.add_argument("--activity-pad-frames", type=int, default=4)
    args = parser.parse_args()
    if args.discovery_json:
        discovery = json.loads(Path(args.discovery_json).read_text(encoding="utf-8"))
        offsets = sorted(float(item["offset_hz"]) for item in discovery["lattices"])
        if len(offsets) != 2:
            parser.error("discovery JSON must contain exactly two lattices")
        args.offset_a_hz, args.offset_b_hz = offsets
        print(
            "blind_offsets_hz "
            f"output_a={args.offset_a_hz:.6f} output_b={args.offset_b_hz:.6f}",
            flush=True,
        )
    if args.rate <= 0 or args.nfft <= 0 or args.hop <= 0 or args.hop > args.nfft:
        parser.error("invalid rate/nfft/hop")
    if args.nfft % args.hop != 0:
        parser.error("nfft must be an integer multiple of hop")
    if args.min_active_frames <= 0 or args.activity_pad_frames < 0:
        parser.error("invalid activity persistence configuration")
    if 2 * args.mask_half_width_hz >= abs(args.offset_b_hz - args.offset_a_hz):
        parser.error("A/B masks overlap at the configured CFO separation")

    input_path = Path(args.input)
    byte_count = input_path.stat().st_size
    if byte_count % np.dtype("<c8").itemsize:
        raise RuntimeError("input is not an integer number of complex float32 samples")
    sample_count = byte_count // np.dtype("<c8").itemsize
    source = np.memmap(input_path, mode="r", dtype="<c8", shape=(sample_count,))

    window = np.hanning(args.nfft).astype(np.float64)
    window_squared = window * window
    frequencies = np.fft.fftfreq(args.nfft, d=1.0 / args.rate)
    masks = {
        "A": lattice_mask(
            frequencies, args.base_offset_hz, args.offset_a_hz,
            args.grid_step_hz, args.mask_half_width_hz
        ),
        "B": lattice_mask(
            frequencies, args.base_offset_hz, args.offset_b_hz,
            args.grid_step_hz, args.mask_half_width_hz
        ),
    }
    if np.any(masks["A"] & masks["B"]):
        raise RuntimeError("discrete FFT masks overlap")

    centers = {
        "A": args.base_offset_hz + args.offset_a_hz,
        "B": args.base_offset_hz + args.offset_b_hz,
    }
    group_maps = {}
    group_counts = {}
    for label in masks:
        lattice_number = np.rint(
            (frequencies - centers[label]) / args.grid_step_hz
        ).astype(np.int32)
        numbers = np.unique(lattice_number[masks[label]])
        group_map = np.full(args.nfft, -1, dtype=np.int16)
        group_map[masks[label]] = np.searchsorted(
            numbers, lattice_number[masks[label]]
        ).astype(np.int16)
        group_maps[label] = group_map
        group_counts[label] = len(numbers)

    frame_count = (sample_count + args.hop - 1) // args.hop
    activity = {
        label: np.zeros((frame_count, group_counts[label]), dtype=bool)
        for label in masks
    }
    frame = np.zeros(args.nfft, dtype=np.complex128)
    for frame_index, start in enumerate(range(0, sample_count, args.hop)):
        frame.fill(0)
        available = min(args.nfft, sample_count - start)
        frame[:available] = source[start : start + available]
        spectrum = np.fft.fft(frame * window)
        power = np.square(np.abs(spectrum))
        activation_threshold = np.median(power) * (10.0 ** (args.activation_db / 10.0))
        for label in masks:
            maxima = np.zeros(group_counts[label], dtype=np.float64)
            np.maximum.at(
                maxima,
                group_maps[label][masks[label]],
                power[masks[label]],
            )
            activity[label][frame_index] = maxima >= activation_threshold
        if frame_index % 1000 == 0 or frame_index + 1 == frame_count:
            print(f"analyze_frames={frame_index + 1}/{frame_count}", flush=True)

    activity = {
        label: persistent_activity(
            values, args.min_active_frames, args.activity_pad_frames
        )
        for label, values in activity.items()
    }
    outputs = {
        "A": np.memmap(args.output_a, mode="w+", dtype="<c8", shape=(sample_count,)),
        "B": np.memmap(args.output_b, mode="w+", dtype="<c8", shape=(sample_count,)),
    }

    accumulators = {label: np.zeros(args.nfft, dtype=np.complex128) for label in outputs}
    normalization = np.zeros(args.nfft, dtype=np.float64)
    output_position = 0
    for frame_index, start in enumerate(range(0, sample_count, args.hop)):
        frame.fill(0)
        available = min(args.nfft, sample_count - start)
        frame[:available] = source[start : start + available]
        spectrum = np.fft.fft(frame * window)
        power = np.square(np.abs(spectrum))
        activation_threshold = np.median(power) * (10.0 ** (args.activation_db / 10.0))
        for label in outputs:
            # Preserve the broadband noise floor so the downstream detector's
            # max/median spectral score remains meaningful. Strong peaks not
            # assigned to a persistent target-lattice track are nulled as
            # competing-user energy. Short wideband hop transients fail the
            # persistence test and therefore do not create false target hops.
            target = masks[label] & activity[label][frame_index][group_maps[label]]
            retained = target | (power < activation_threshold)
            separated = np.fft.ifft(spectrum * retained)
            accumulators[label] += separated * window
        normalization += window_squared

        take = min(args.hop, sample_count - output_position)
        denominator = np.maximum(normalization[:take], 1e-12)
        for label, destination in outputs.items():
            destination[output_position : output_position + take] = (
                accumulators[label][:take] / denominator
            ).astype(np.complex64)
            accumulators[label][:-args.hop] = accumulators[label][args.hop:]
            accumulators[label][-args.hop:] = 0
        normalization[:-args.hop] = normalization[args.hop:]
        normalization[-args.hop:] = 0
        output_position += take
        if frame_index % 1000 == 0 or frame_index + 1 == frame_count:
            print(
                f"reconstruct_frames={frame_index + 1}/{frame_count} "
                f"samples={output_position}/{sample_count}",
                flush=True,
            )

    edge_samples = min(args.nfft, sample_count)
    for destination in outputs.values():
        destination[:edge_samples] = 0
        destination[-edge_samples:] = 0
        destination.flush()
    print(
        f"mask_bins A={np.count_nonzero(masks['A'])} "
        f"B={np.count_nonzero(masks['B'])} total={args.nfft}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
