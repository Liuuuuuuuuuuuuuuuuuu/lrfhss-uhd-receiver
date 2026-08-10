#!/usr/bin/env python3
"""Blindly discover CFO-shifted LR-FHSS frequency lattices from mixture IQ.

The detector deliberately consumes only complex IQ and waveform constants.  It
does not use isolated-user captures, packet contents, board identifiers, or
decoder results.  Each strong STFT peak is folded modulo the LR-FHSS grid step;
persistent modes in that circular residual space are candidate user lattices.
"""

import argparse
import json
from pathlib import Path

import numpy as np


def circular_delta(values: np.ndarray, reference: float, period: float) -> np.ndarray:
    """Return signed shortest differences in [-period/2, period/2)."""
    return np.remainder(values - reference + period / 2.0, period) - period / 2.0


def fold_to_grid(
    frequencies: np.ndarray, base_offset_hz: float, grid_step_hz: float
) -> np.ndarray:
    """Fold absolute frequencies into CFO residuals around one known PHY grid."""
    return circular_delta(frequencies, base_offset_hz, grid_step_hz)


def select_frame_peaks(
    power: np.ndarray,
    frequencies: np.ndarray,
    minimum_score_db: float,
    maximum_peaks: int,
    minimum_separation_hz: float,
    sample_rate: float,
) -> list[tuple[float, float]]:
    """Select separated spectral peaks and return (frequency, score_db)."""
    median_power = max(float(np.median(power)), np.finfo(np.float64).tiny)
    candidate_count = min(power.size, max(128, maximum_peaks * 32))
    candidate_indices = np.argpartition(power, -candidate_count)[-candidate_count:]
    candidate_indices = candidate_indices[np.argsort(power[candidate_indices])[::-1]]

    selected: list[tuple[float, float]] = []
    for index in candidate_indices:
        score_db = 10.0 * np.log10(max(float(power[index]), median_power) / median_power)
        if score_db < minimum_score_db:
            break
        frequency = float(frequencies[index])
        if any(
            abs(float(circular_delta(np.asarray([frequency]), previous, sample_rate)[0]))
            < minimum_separation_hz
            for previous, _ in selected
        ):
            continue
        selected.append((frequency, score_db))
        if len(selected) >= maximum_peaks:
            break
    return selected


def discover_modes(
    residuals: np.ndarray,
    frame_indices: np.ndarray,
    scores_db: np.ndarray,
    grid_step_hz: float,
    histogram_bin_hz: float,
    smoothing_hz: float,
    cluster_window_hz: float,
    minimum_mode_separation_hz: float,
    minimum_support_frames: int,
    relative_support: float,
    maximum_users: int,
) -> tuple[list[dict], dict]:
    """Find persistent circular modes and summarize their supporting peaks."""
    bin_count = max(32, int(np.ceil(grid_step_hz / histogram_bin_hz)))
    edges = np.linspace(-grid_step_hz / 2.0, grid_step_hz / 2.0, bin_count + 1)
    centers = (edges[:-1] + edges[1:]) / 2.0
    histogram, _ = np.histogram(residuals, bins=edges)

    smoothing_bins = max(0, int(round(smoothing_hz / (grid_step_hz / bin_count))))
    if smoothing_bins:
        padded = np.pad(histogram.astype(np.float64), smoothing_bins, mode="wrap")
        kernel = np.ones(2 * smoothing_bins + 1, dtype=np.float64)
        smoothed = np.convolve(padded, kernel, mode="valid")
    else:
        smoothed = histogram.astype(np.float64)

    local_maximum = (smoothed >= np.roll(smoothed, 1)) & (
        smoothed > np.roll(smoothed, -1)
    )
    peak_bins = np.flatnonzero(local_maximum)
    peak_bins = peak_bins[np.argsort(smoothed[peak_bins])[::-1]]

    candidates: list[dict] = []
    strongest_support = 0
    for peak_bin in peak_bins:
        initial = float(centers[peak_bin])
        if any(
            abs(float(circular_delta(np.asarray([initial]), item["offset_hz"], grid_step_hz)[0]))
            < minimum_mode_separation_hz
            for item in candidates
        ):
            continue

        close = np.abs(circular_delta(residuals, initial, grid_step_hz)) <= cluster_window_hz
        if not np.any(close):
            continue
        supporting_frames = np.unique(frame_indices[close])
        support = int(supporting_frames.size)
        strongest_support = max(strongest_support, support)
        if support < minimum_support_frames:
            continue
        if candidates and support < strongest_support * relative_support:
            continue

        unwrapped = initial + circular_delta(residuals[close], initial, grid_step_hz)
        estimate = float(np.median(unwrapped))
        estimate = float(fold_to_grid(np.asarray([estimate]), 0.0, grid_step_hz)[0])
        errors = circular_delta(residuals[close], estimate, grid_step_hz)
        median_error = float(np.median(errors))
        mad_hz = float(np.median(np.abs(errors - median_error)))
        candidates.append(
            {
                "offset_hz": estimate,
                "support_frames": support,
                "support_observations": int(np.count_nonzero(close)),
                "median_peak_score_db": float(np.median(scores_db[close])),
                "residual_mad_hz": mad_hz,
                "histogram_score": float(smoothed[peak_bin]),
            }
        )
        if len(candidates) >= maximum_users:
            break

    candidates.sort(key=lambda item: item["offset_hz"])
    histogram_summary = {
        "bin_hz": grid_step_hz / bin_count,
        "smoothing_hz": smoothing_hz,
        "peak_observations": int(residuals.size),
        "maximum_smoothed_count": float(np.max(smoothed)) if smoothed.size else 0.0,
    }
    return candidates, histogram_summary


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Discover persistent LR-FHSS CFO lattices from mixture-only cf32 IQ"
    )
    parser.add_argument("input")
    parser.add_argument("--output", required=True)
    parser.add_argument("--rate", type=float, default=2.5e6)
    parser.add_argument("--grid-step-hz", type=float, default=25390.625)
    parser.add_argument("--base-offset-hz", type=float, default=-12695.3125)
    parser.add_argument("--train-start-sec", type=float, default=0.0)
    parser.add_argument("--train-duration-sec", type=float, default=5.0)
    parser.add_argument("--nfft", type=int, default=32768)
    parser.add_argument("--hop", type=int, default=8192)
    parser.add_argument("--minimum-peak-score-db", type=float, default=35.0)
    parser.add_argument("--maximum-peaks-per-frame", type=int, default=4)
    parser.add_argument("--minimum-peak-separation-hz", type=float, default=1000.0)
    parser.add_argument("--histogram-bin-hz", type=float, default=50.0)
    parser.add_argument("--smoothing-hz", type=float, default=200.0)
    parser.add_argument("--cluster-window-hz", type=float, default=500.0)
    parser.add_argument("--minimum-mode-separation-hz", type=float, default=1000.0)
    parser.add_argument("--minimum-support-frames", type=int, default=20)
    parser.add_argument("--relative-support", type=float, default=0.15)
    parser.add_argument("--maximum-users", type=int, default=8)
    args = parser.parse_args()

    if args.rate <= 0 or args.grid_step_hz <= 0 or args.nfft <= 0 or args.hop <= 0:
        parser.error("rate, grid step, nfft, and hop must be positive")
    if args.hop > args.nfft or args.train_start_sec < 0 or args.train_duration_sec <= 0:
        parser.error("invalid STFT or training interval")
    if not (0.0 < args.relative_support <= 1.0):
        parser.error("relative support must be in (0, 1]")

    input_path = Path(args.input)
    sample_size = np.dtype("<c8").itemsize
    byte_count = input_path.stat().st_size
    if byte_count % sample_size:
        raise RuntimeError("input is not an integer number of complex float32 samples")
    total_samples = byte_count // sample_size
    train_start = int(round(args.train_start_sec * args.rate))
    requested_end = train_start + int(round(args.train_duration_sec * args.rate))
    train_end = min(total_samples, requested_end)
    if train_start >= train_end or train_end - train_start < args.nfft:
        raise RuntimeError("training interval is outside the input or shorter than one FFT")

    source = np.memmap(input_path, mode="r", dtype="<c8", shape=(total_samples,))
    window = np.hanning(args.nfft).astype(np.float64)
    frequencies = np.fft.fftfreq(args.nfft, d=1.0 / args.rate)
    residual_values: list[float] = []
    residual_frames: list[int] = []
    residual_scores: list[float] = []

    frame_count = 1 + (train_end - train_start - args.nfft) // args.hop
    for frame_index in range(frame_count):
        start = train_start + frame_index * args.hop
        spectrum = np.fft.fft(source[start : start + args.nfft] * window)
        power = np.square(np.abs(spectrum))
        selected = select_frame_peaks(
            power,
            frequencies,
            args.minimum_peak_score_db,
            args.maximum_peaks_per_frame,
            args.minimum_peak_separation_hz,
            args.rate,
        )
        for frequency, score_db in selected:
            residual_values.append(
                float(fold_to_grid(np.asarray([frequency]), args.base_offset_hz, args.grid_step_hz)[0])
            )
            residual_frames.append(frame_index)
            residual_scores.append(score_db)

    residuals = np.asarray(residual_values, dtype=np.float64)
    frame_indices = np.asarray(residual_frames, dtype=np.int64)
    scores_db = np.asarray(residual_scores, dtype=np.float64)
    if residuals.size == 0:
        raise RuntimeError("no spectral peaks exceeded the configured threshold")

    lattices, histogram = discover_modes(
        residuals,
        frame_indices,
        scores_db,
        args.grid_step_hz,
        args.histogram_bin_hz,
        args.smoothing_hz,
        args.cluster_window_hz,
        args.minimum_mode_separation_hz,
        args.minimum_support_frames,
        args.relative_support,
        args.maximum_users,
    )
    result = {
        "schema": "lrfhss-blind-cfo-discovery-v1",
        "input": str(input_path),
        "sample_rate_hz": args.rate,
        "total_duration_sec": total_samples / args.rate,
        "training_interval": {
            "start_sec": train_start / args.rate,
            "end_sec": train_end / args.rate,
            "duration_sec": (train_end - train_start) / args.rate,
            "frame_count": frame_count,
        },
        "waveform_prior": {
            "grid_step_hz": args.grid_step_hz,
            "base_offset_hz": args.base_offset_hz,
        },
        "detector": {
            "nfft": args.nfft,
            "hop": args.hop,
            "minimum_peak_score_db": args.minimum_peak_score_db,
            "maximum_peaks_per_frame": args.maximum_peaks_per_frame,
            "minimum_peak_separation_hz": args.minimum_peak_separation_hz,
            "cluster_window_hz": args.cluster_window_hz,
            "minimum_support_frames": args.minimum_support_frames,
            "relative_support": args.relative_support,
        },
        "histogram": histogram,
        "lattice_count": len(lattices),
        "lattices": [
            {"track_id": f"track-{index}", **lattice}
            for index, lattice in enumerate(lattices)
        ],
        "leakage_boundary": {
            "uses_mixture_iq": True,
            "uses_isolated_controls": False,
            "uses_board_identity": False,
            "uses_payload_or_decoder_truth": False,
        },
    }
    output_path = Path(args.output)
    output_path.parent.mkdir(parents=True, exist_ok=True)
    output_path.write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(result, indent=2))
    return 0 if lattices else 2


if __name__ == "__main__":
    raise SystemExit(main())
