#!/usr/bin/env python3
"""Compact cf32 capture diagnostics for LR-FHSS bring-up."""

import argparse
from pathlib import Path

import numpy as np


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("files", nargs="+")
    parser.add_argument("--rate", type=float, default=2.5e6)
    parser.add_argument("--freq", type=float, default=923.2e6)
    parser.add_argument("--nfft", type=int, default=32768)
    parser.add_argument("--step", type=int, default=8192)
    args = parser.parse_args()

    window = np.hanning(args.nfft).astype(np.float32)
    for filename in args.files:
        raw = np.fromfile(filename, dtype="<f4")
        iq = raw[0::2] + 1j * raw[1::2]
        power = np.abs(iq) ** 2
        scores = []
        peaks = []
        times = []
        for start in range(0, len(iq) - args.nfft + 1, args.step):
            spectrum = np.fft.fftshift(np.fft.fft(iq[start : start + args.nfft] * window))
            bins = np.abs(spectrum) ** 2
            peak = int(np.argmax(bins))
            scores.append(10 * np.log10((bins[peak] + 1e-30) / (np.median(bins) + 1e-30)))
            peaks.append((peak - args.nfft // 2) * args.rate / args.nfft)
            times.append((start + args.nfft / 2) / args.rate)

        scores = np.asarray(scores)
        peaks = np.asarray(peaks)
        times = np.asarray(times)
        best = int(np.argmax(scores))
        print(f"===== {Path(filename).name} =====")
        print(f"samples={len(iq)} duration={len(iq) / args.rate:.6f} s")
        print(f"rms={np.sqrt(np.mean(power)):.7f} peak={np.sqrt(np.max(power)):.7f}")
        print(
            f"FFT score: median={np.median(scores):.2f} dB "
            f"p95={np.percentile(scores, 95):.2f} dB max={scores[best]:.2f} dB"
        )
        print(
            f"strongest narrowband peak: t={times[best]:.6f} s "
            f"offset={peaks[best] / 1e3:+.3f} kHz RF={(args.freq + peaks[best]) / 1e6:.6f} MHz"
        )
        for threshold in (15, 20, 25, 30, 35):
            print(f"frames above {threshold:2d} dB: {np.count_nonzero(scores > threshold)}")


if __name__ == "__main__":
    main()
