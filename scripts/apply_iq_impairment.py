#!/usr/bin/env python3
"""Apply reproducible CFO, Doppler-rate and AWGN impairments to cf32 IQ."""

import argparse
import hashlib
import json
from pathlib import Path

import numpy as np


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as source:
        while chunk := source.read(1024 * 1024):
            digest.update(chunk)
    return digest.hexdigest()


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("input", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--rate", type=float, default=2.5e6)
    parser.add_argument("--cfo-hz", type=float, default=0.0)
    parser.add_argument("--doppler-rate-hz-s", type=float, default=0.0)
    parser.add_argument("--doppler-accel-hz-s2", type=float, default=0.0)
    parser.add_argument("--amplitude-db", type=float, default=0.0)
    parser.add_argument(
        "--snr-db", type=float,
        help="complex-sample SNR referenced to mean capture power, not Eb/N0",
    )
    parser.add_argument("--seed", type=int, default=1)
    parser.add_argument("--chunk-samples", type=int, default=1_000_000)
    args = parser.parse_args()

    if args.rate <= 0 or args.chunk_samples <= 0:
        parser.error("rate and chunk size must be positive")
    byte_count = args.input.stat().st_size
    if byte_count % 8:
        parser.error("input is not interleaved little-endian float32 IQ")
    sample_count = byte_count // 8
    if sample_count == 0:
        parser.error("input contains no IQ samples")
    raw = np.memmap(args.input, dtype="<f4", mode="r", shape=(sample_count, 2))

    power_sum = 0.0
    for start in range(0, sample_count, args.chunk_samples):
        stop = min(sample_count, start + args.chunk_samples)
        block = raw[start:stop]
        power_sum += float(np.sum(block[:, 0].astype(np.float64) ** 2 +
                                  block[:, 1].astype(np.float64) ** 2))
    input_mean_power = power_sum / sample_count if sample_count else 0.0
    amplitude = 10.0 ** (args.amplitude_db / 20.0)
    signal_mean_power = input_mean_power * amplitude * amplitude
    noise_power = 0.0 if args.snr_db is None else signal_mean_power / (10.0 ** (args.snr_db / 10.0))
    noise_sigma = np.sqrt(noise_power / 2.0)

    args.output.parent.mkdir(parents=True, exist_ok=True)
    output = np.memmap(args.output, dtype="<f4", mode="w+", shape=(sample_count, 2))
    rng = np.random.default_rng(args.seed)
    two_pi = 2.0 * np.pi
    for start in range(0, sample_count, args.chunk_samples):
        stop = min(sample_count, start + args.chunk_samples)
        index = np.arange(start, stop, dtype=np.float64)
        time = index / args.rate
        cycles = (args.cfo_hz * time +
                  0.5 * args.doppler_rate_hz_s * time * time +
                  (args.doppler_accel_hz_s2 / 6.0) * time * time * time)
        rotation = np.exp(1j * np.remainder(two_pi * cycles, two_pi))
        block = (raw[start:stop, 0].astype(np.float64) +
                 1j * raw[start:stop, 1].astype(np.float64))
        impaired = amplitude * block * rotation
        if args.snr_db is not None:
            impaired += noise_sigma * (rng.standard_normal(stop - start) +
                                       1j * rng.standard_normal(stop - start))
        output[start:stop, 0] = impaired.real.astype(np.float32)
        output[start:stop, 1] = impaired.imag.astype(np.float32)
    output.flush()

    duration = sample_count / args.rate
    final_frequency_offset = (args.cfo_hz + args.doppler_rate_hz_s * duration +
                              0.5 * args.doppler_accel_hz_s2 * duration * duration)
    metadata = {
        "schema": "lrfhss-iq-impairment-v1",
        "input": str(args.input.resolve()),
        "output": str(args.output.resolve()),
        "input_sha256": sha256_file(args.input),
        "output_sha256": sha256_file(args.output),
        "sample_rate_hz": args.rate,
        "sample_count": sample_count,
        "duration_sec": duration,
        "cfo_hz": args.cfo_hz,
        "doppler_rate_hz_per_sec": args.doppler_rate_hz_s,
        "doppler_acceleration_hz_per_sec2": args.doppler_accel_hz_s2,
        "final_frequency_offset_hz": final_frequency_offset,
        "amplitude_db": args.amplitude_db,
        "snr_db_complex_sample_mean_capture_power": args.snr_db,
        "input_mean_power": input_mean_power,
        "noise_power": noise_power,
        "seed": args.seed,
        "phase_model_cycles": "cfo*t + 0.5*doppler_rate*t^2 + doppler_accel*t^3/6"
    }
    metadata_path = args.output.with_suffix(args.output.suffix + ".json")
    metadata_path.write_text(json.dumps(metadata, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(metadata, indent=2))
    print(f"metadata: {metadata_path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
