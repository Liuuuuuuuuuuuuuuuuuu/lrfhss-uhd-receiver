#!/usr/bin/env python3
# noqa: SIZE_OK - one executable keeps mixture coordinates and evidence accounting together.

import argparse
import contextlib
from dataclasses import asdict, dataclass
import hashlib
import json
import math
import os
from pathlib import Path
import shutil
import signal
import subprocess
import tempfile
import time
from typing import Final, Literal

import numpy as np
from numpy.typing import NDArray

from discover_cfo_lattices import select_frame_peaks


Overlap = Literal["no", "partial", "full"]
MAXIMUM_CASES: Final = 1000
MAXIMUM_NFFT: Final = 1_048_576
MAXIMUM_PEAKS_PER_FRAME: Final = 64
MAXIMUM_SOURCE_SAMPLES: Final = 10_000_000
MAXIMUM_RETAINED_IQ_BYTES: Final = 16 * 1024**3
MAXIMUM_FRAMES: Final = 4096
MAXIMUM_CANDIDATES: Final = 200_000
MAXIMUM_FFT_POINTS: Final = 67_108_864
FFT_EXTRACTIONS_PER_CASE: Final = 4
MAXIMUM_MATRIX_FFT_POINTS: Final = 536_870_912
MAXIMUM_RECEIVER_TIMEOUT_SEC: Final = 60.0


@dataclass(frozen=True, slots=True)
class DetectorSettings:
    sample_rate_hz: float
    nfft: int
    hop: int
    minimum_score_db: float
    maximum_peaks_per_frame: int
    minimum_peak_separation_hz: float
    match_tolerance_hz: float


@dataclass(frozen=True, slots=True)
class Peak:
    frame_index: int
    frequency_hz: float
    score_db: float


@dataclass(frozen=True, slots=True)
class CandidateMetrics:
    candidate_count: int
    source_a_isolated_candidate_count: int
    source_b_isolated_candidate_count: int
    expected_source_candidate_count: int
    matched_source_candidate_count: int
    missed_source_candidate_count: int
    false_candidate_count: int
    collision_frame_count: int
    collision_observation_count: int
    user_count_error_frame_count: int


@dataclass(frozen=True, slots=True)
class Coordinates:
    cfo_separation_hz: float
    near_far_db: float
    overlap: Overlap


@dataclass(frozen=True, slots=True)
class PhyMetrics:
    header_recovery: None = None
    payload_recovery: None = None
    association_error: None = None
    reason: str = "candidate_extraction_only"


@dataclass(frozen=True, slots=True)
class CaseResult:
    case_id: str
    coordinates: Coordinates
    target_a_cfo_hz: float
    target_b_cfo_hz: float
    b_start_sample: int
    mixture_sample_count: int
    sample_overlap_count: int
    analysis_elapsed_sec: float
    working_iq_bytes: int
    retained_iq: str | None
    candidate_metrics: CandidateMetrics
    single_max_baseline: CandidateMetrics
    phy_metrics: PhyMetrics


@dataclass(frozen=True, slots=True)
class ReceiverExtractor:
    executable: Path
    scratch: Path
    settings: DetectorSettings
    timeout_sec: float

    def extract(
        self, samples: NDArray[np.complex64], name: str,
    ) -> tuple[list[Peak], list[Peak]]:
        iq_path = self.scratch / f"{name}.cf32"
        shared_path = self.scratch / f"{name}-shared.jsonl"
        baseline_path = self.scratch / f"{name}-baseline.jsonl"
        np.asarray(samples, dtype="<c8").tofile(iq_path)
        command = [
            str(self.executable), "--file", str(iq_path),
            "--candidate-jsonl", str(shared_path),
            "--candidate-baseline-jsonl", str(baseline_path),
            "--rate", str(self.settings.sample_rate_hz),
            "--detector-score-db", str(self.settings.minimum_score_db),
            "--maximum-peaks-per-frame", str(self.settings.maximum_peaks_per_frame),
            "--minimum-peak-separation-hz", str(self.settings.minimum_peak_separation_hz),
            "--candidate-nfft", str(self.settings.nfft),
            "--candidate-step", str(self.settings.hop),
        ]
        try:
            process = subprocess.Popen(
                command, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
                start_new_session=True,
            )
            try:
                _, stderr = process.communicate(timeout=self.timeout_sec)
            except subprocess.TimeoutExpired as error:
                with contextlib.suppress(ProcessLookupError):
                    os.killpg(process.pid, signal.SIGKILL)
                process.communicate()
                raise RuntimeError(  # noqa: GENERIC_ERR_OK - CLI boundary context.
                    f"receiver candidate extraction timed out after {self.timeout_sec:g} "
                    f"seconds for {name}"
                ) from error
            if process.returncode != 0:
                raise RuntimeError(  # noqa: GENERIC_ERR_OK - receiver stderr is boundary context.
                    f"receiver candidate extraction failed for {name}: "
                    f"{stderr.strip()}"
                )
            return self._read(shared_path), self._read(baseline_path)
        finally:
            iq_path.unlink(missing_ok=True)
            shared_path.unlink(missing_ok=True)
            baseline_path.unlink(missing_ok=True)

    @staticmethod
    def _read(path: Path) -> list[Peak]:
        records = [
            json.loads(line) for line in path.read_text(encoding="utf-8").splitlines()
        ]
        return [
            Peak(record["frame_index"], record["frequency_offset_hz"], record["score_db"])
            for record in records if record["type"] == "spectral_candidate"
        ]


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as source:
        while chunk := source.read(1024 * 1024):
            digest.update(chunk)
    return digest.hexdigest()


def read_slice(path: Path, start_sec: float, duration_sec: float,
               sample_rate: float) -> tuple[NDArray[np.complex64], str]:
    with path.open("rb") as source:
        opened = os.fstat(source.fileno())
        if opened.st_size % np.dtype("<c8").itemsize:
            raise ValueError(  # noqa: GENERIC_ERR_OK - path-specific CLI boundary error.
                f"{path} is not interleaved little-endian complex float32 IQ"
            )
        total = opened.st_size // np.dtype("<c8").itemsize
        start = round(start_sec * sample_rate)
        count = round(duration_sec * sample_rate)
        if start < 0 or count <= 0 or start + count > total:
            raise ValueError(  # noqa: GENERIC_ERR_OK - path-specific CLI boundary error.
                f"requested slice is outside {path}"
            )
        source.seek(start * np.dtype("<c8").itemsize)
        raw = source.read(count * np.dtype("<c8").itemsize)
        digest = hashlib.sha256(raw).hexdigest()
        closed = os.fstat(source.fileno())
    if (opened.st_dev, opened.st_ino, opened.st_size, opened.st_mtime_ns,
        opened.st_ctime_ns) != (closed.st_dev, closed.st_ino, closed.st_size,
                               closed.st_mtime_ns, closed.st_ctime_ns):
        raise ValueError(  # noqa: GENERIC_ERR_OK - concurrent mutation invalidates evidence.
            f"{path} changed while it was being read"
        )
    samples = np.frombuffer(raw, dtype="<c8").astype(np.complex64, copy=True)
    if not np.isfinite(samples).all():
        raise ValueError(  # noqa: GENERIC_ERR_OK - path-specific CLI boundary error.
            f"{path} contains non-finite IQ"
        )
    return samples, digest


def frequency_shift(samples: NDArray[np.complex64], source_cfo_hz: float,
                    target_cfo_hz: float, sample_rate: float,
                    amplitude: float) -> NDArray[np.complex64]:
    index = np.arange(samples.size, dtype=np.float64)
    shift_hz = math.remainder(target_cfo_hz - source_cfo_hz, sample_rate)
    rotation = np.exp(2j * np.pi * shift_hz * index / sample_rate)
    return np.asarray(amplitude * samples * rotation, dtype=np.complex64)


def overlap_start(overlap: Overlap, sample_count: int) -> int:
    return {"no": sample_count, "partial": sample_count // 2, "full": 0}[overlap]


def place(samples: NDArray[np.complex64], start: int,
          total: int) -> NDArray[np.complex64]:
    output = np.zeros(total, dtype=np.complex64)
    output[start : start + samples.size] = samples
    return output


def extract_peaks(samples: NDArray[np.complex64], settings: DetectorSettings,
                  maximum_peaks: int) -> list[Peak]:
    if samples.size < settings.nfft:
        return []
    frame_count = 1 + (samples.size - settings.nfft) // settings.hop
    if frame_count > MAXIMUM_FRAMES:
        raise ValueError("analysis exceeds 4096 frames")  # noqa: GENERIC_ERR_OK
    if frame_count * maximum_peaks > MAXIMUM_CANDIDATES:
        raise ValueError("analysis exceeds 200000 candidates")  # noqa: GENERIC_ERR_OK
    if frame_count > MAXIMUM_FFT_POINTS // settings.nfft:
        raise ValueError("analysis exceeds 67108864 FFT points")  # noqa: GENERIC_ERR_OK
    window = np.hanning(settings.nfft).astype(np.float64)
    frequencies = np.fft.fftfreq(settings.nfft, d=1.0 / settings.sample_rate_hz)
    peaks: list[Peak] = []
    for frame_index in range(frame_count):
        start = frame_index * settings.hop
        spectrum = np.fft.fft(samples[start : start + settings.nfft] * window)
        power = np.square(np.abs(spectrum))
        strict_threshold = math.nextafter(settings.minimum_score_db, math.inf)
        selected = select_frame_peaks(
            power, frequencies, strict_threshold, maximum_peaks,
            settings.minimum_peak_separation_hz, settings.sample_rate_hz,
        )
        peaks.extend(Peak(frame_index, frequency, score) for frequency, score in selected)
    return peaks


def circular_distance(first: float, second: float, sample_rate: float) -> float:
    distance = abs(first - second)
    return min(distance, sample_rate - distance)


def candidate_metrics(expected_a: list[Peak], expected_b: list[Peak],
                      detected: list[Peak], settings: DetectorSettings) -> CandidateMetrics:
    by_frame_a = {peak.frame_index: peak for peak in expected_a}
    by_frame_b = {peak.frame_index: peak for peak in expected_b}
    by_frame_detected: dict[int, list[Peak]] = {}
    for peak in detected:
        by_frame_detected.setdefault(peak.frame_index, []).append(peak)

    expected_count = 0
    matched_count = 0
    missed_count = 0
    false_count = 0
    collision_frames = 0
    collision_observations = 0
    user_count_errors = 0
    frames = set(by_frame_a) | set(by_frame_b) | set(by_frame_detected)
    for frame in frames:
        source_peaks = [peak for peak in (by_frame_a.get(frame), by_frame_b.get(frame)) if peak]
        observed = by_frame_detected.get(frame, [])
        if len(source_peaks) == 2 and circular_distance(
            source_peaks[0].frequency_hz, source_peaks[1].frequency_hz,
            settings.sample_rate_hz,
        ) <= settings.match_tolerance_hz:
            collision_frames += 1
            matching_collision = int(any(
                circular_distance(peak.frequency_hz, source_peaks[0].frequency_hz,
                                  settings.sample_rate_hz) <= settings.match_tolerance_hz
                for peak in observed
            ))
            collision_observations += matching_collision
            false_count += len(observed) - matching_collision
            continue

        expected_count += len(source_peaks)
        unused = set(range(len(observed)))
        frame_matched = 0
        for source_peak in sorted(source_peaks, key=lambda peak: peak.score_db, reverse=True):
            matches = [
                index for index in unused
                if circular_distance(observed[index].frequency_hz, source_peak.frequency_hz,
                                     settings.sample_rate_hz) <= settings.match_tolerance_hz
            ]
            if matches:
                best = min(matches, key=lambda index: circular_distance(
                    observed[index].frequency_hz, source_peak.frequency_hz,
                    settings.sample_rate_hz,
                ))
                unused.remove(best)
                matched_count += 1
                frame_matched += 1
            else:
                missed_count += 1
        false_count += len(unused)
        user_count_errors += int(frame_matched != len(source_peaks))

    return CandidateMetrics(
        candidate_count=len(detected),
        source_a_isolated_candidate_count=len(expected_a),
        source_b_isolated_candidate_count=len(expected_b),
        expected_source_candidate_count=expected_count,
        matched_source_candidate_count=matched_count,
        missed_source_candidate_count=missed_count,
        false_candidate_count=false_count,
        collision_frame_count=collision_frames,
        collision_observation_count=collision_observations,
        user_count_error_frame_count=user_count_errors,
    )


def parse_overlap(value: str) -> Overlap:
    match value:  # noqa: MATCH_OK - argparse passes an open string, not a closed variant.
        case "no" | "partial" | "full":
            return value
        case _:
            raise argparse.ArgumentTypeError("overlap must be no, partial, or full")


def finite_float(value: str) -> float:
    parsed = float(value)
    if not math.isfinite(parsed):
        raise argparse.ArgumentTypeError("value must be finite")
    return parsed


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("source_a", type=Path)
    parser.add_argument("source_b", type=Path)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--receiver", type=Path, required=True)
    parser.add_argument("--receiver-timeout-sec", type=finite_float, default=10.0)
    parser.add_argument(
        "--source-provenance", choices=("real-lr1121", "synthetic-test", "unknown"),
        required=True, help="caller declaration only; hardware origin is not authenticated",
    )
    parser.add_argument("--rate", type=finite_float, default=2.5e6)
    parser.add_argument("--source-a-start-sec", type=finite_float, default=0.0)
    parser.add_argument("--source-b-start-sec", type=finite_float, default=0.0)
    parser.add_argument("--duration-sec", type=finite_float, required=True)
    parser.add_argument("--source-a-cfo-hz", type=finite_float, default=0.0)
    parser.add_argument("--source-b-cfo-hz", type=finite_float, default=0.0)
    parser.add_argument(
        "--cfo-separations-hz", type=finite_float, nargs="+",
        default=(3000, 2500, 2000, 1500, 1000, 750, 500, 250, 0),
    )
    parser.add_argument(
        "--near-far-db", type=finite_float, nargs="+", default=(0, 3, 6, 10, 15),
    )
    parser.add_argument(
        "--overlaps", type=parse_overlap, nargs="+", default=("no", "partial", "full"),
    )
    parser.add_argument("--nfft", type=int, default=32768)
    parser.add_argument("--hop", type=int, default=8192)
    parser.add_argument("--minimum-score-db", type=finite_float, default=35.0)
    parser.add_argument("--maximum-peaks-per-frame", type=int, default=4)
    parser.add_argument("--minimum-peak-separation-hz", type=finite_float, default=150.0)
    parser.add_argument("--match-tolerance-hz", type=finite_float, default=150.0)
    parser.add_argument("--retain-iq-dir", type=Path)
    args = parser.parse_args()

    if args.rate <= 0 or args.duration_sec <= 0 or args.nfft <= 1 or args.hop <= 0:
        parser.error("rate, duration, nfft, and hop must be positive")
    if not 0 < args.receiver_timeout_sec <= MAXIMUM_RECEIVER_TIMEOUT_SEC:
        parser.error(
            f"receiver timeout must be in (0, {MAXIMUM_RECEIVER_TIMEOUT_SEC:g}] seconds"
        )
    if args.nfft > MAXIMUM_NFFT:
        parser.error(f"nfft must not exceed {MAXIMUM_NFFT}")
    if args.hop > args.nfft or not 1 <= args.maximum_peaks_per_frame <= MAXIMUM_PEAKS_PER_FRAME:
        parser.error("hop/peak configuration is invalid")
    if args.minimum_peak_separation_hz < 0 or args.match_tolerance_hz < 0:
        parser.error("frequency tolerances must be non-negative")
    if any(value < 0 for value in [*args.cfo_separations_hz, *args.near_far_db]):
        parser.error("CFO separation and near-far coordinates must be non-negative")
    if any(value > args.rate for value in args.cfo_separations_hz):
        parser.error("CFO separation must not exceed the sample rate")
    if any(value > 300 for value in args.near_far_db):
        parser.error("near-far coordinates must not exceed 300 dB")
    if any(
        abs(value) > args.rate / 2
        for value in (args.source_a_cfo_hz, args.source_b_cfo_hz)
    ):
        parser.error("declared source CFO must be inside the sampled Nyquist interval")
    if max(args.minimum_peak_separation_hz, args.match_tolerance_hz) > args.rate / 2:
        parser.error("frequency tolerances must not exceed half the sample rate")
    case_count = len(args.cfo_separations_hz) * len(args.near_far_db) * len(args.overlaps)
    if case_count > MAXIMUM_CASES:
        parser.error(f"matrix exceeds {MAXIMUM_CASES} cases")
    source_samples = args.duration_sec * args.rate
    if not math.isfinite(source_samples) or source_samples > MAXIMUM_SOURCE_SAMPLES:
        parser.error(f"source slice must not exceed {MAXIMUM_SOURCE_SAMPLES} samples")
    source_sample_count = round(source_samples)
    maximum_mixture_samples = max(
        source_sample_count,
        max(overlap_start(overlap, source_sample_count) + source_sample_count
            for overlap in args.overlaps),
    )
    if maximum_mixture_samples > MAXIMUM_SOURCE_SAMPLES:
        parser.error(f"generated mixture must not exceed {MAXIMUM_SOURCE_SAMPLES} samples")
    frame_count = 1 + (maximum_mixture_samples - args.nfft) // args.hop
    if maximum_mixture_samples >= args.nfft and frame_count > MAXIMUM_FRAMES:
        parser.error(f"analysis exceeds {MAXIMUM_FRAMES} frames")
    if (maximum_mixture_samples >= args.nfft and
            frame_count * args.maximum_peaks_per_frame > MAXIMUM_CANDIDATES):
        parser.error(f"analysis exceeds {MAXIMUM_CANDIDATES} candidates")
    if (maximum_mixture_samples >= args.nfft and
            frame_count > MAXIMUM_FFT_POINTS // args.nfft):
        parser.error(f"analysis exceeds {MAXIMUM_FFT_POINTS} FFT points")
    if (maximum_mixture_samples >= args.nfft and
            case_count * frame_count * args.nfft * FFT_EXTRACTIONS_PER_CASE
            > MAXIMUM_MATRIX_FFT_POINTS):
        parser.error(
            f"matrix analysis exceeds {MAXIMUM_MATRIX_FFT_POINTS} FFT points"
        )
    if not args.receiver.is_file():
        parser.error(f"receiver executable does not exist: {args.receiver}")
    if args.retain_iq_dir:
        retained_samples = sum(
            max(source_sample_count, overlap_start(overlap, source_sample_count)
                + source_sample_count)
            for overlap in args.overlaps
        ) * len(args.cfo_separations_hz) * len(args.near_far_db)
        if retained_samples * np.dtype("<c8").itemsize > MAXIMUM_RETAINED_IQ_BYTES:
            parser.error("retained IQ matrix would exceed 16 GiB")

    source_a, source_a_sha256 = read_slice(
        args.source_a, args.source_a_start_sec, args.duration_sec, args.rate,
    )
    source_b, source_b_sha256 = read_slice(
        args.source_b, args.source_b_start_sec, args.duration_sec, args.rate,
    )
    settings = DetectorSettings(
        args.rate, args.nfft, args.hop, args.minimum_score_db,
        args.maximum_peaks_per_frame, args.minimum_peak_separation_hz,
        args.match_tolerance_hz,
    )
    if args.retain_iq_dir:
        args.retain_iq_dir.mkdir(parents=True, exist_ok=True)

    cases: list[CaseResult] = []
    with tempfile.TemporaryDirectory(prefix="lrfhss-adversarial-") as scratch_directory:
        scratch = Path(scratch_directory)
        receiver_snapshot = scratch / "lrfhss_rx.snapshot"
        shutil.copy2(args.receiver, receiver_snapshot)
        receiver_sha256 = sha256_file(receiver_snapshot)
        extractor = ReceiverExtractor(
            receiver_snapshot, scratch, settings, args.receiver_timeout_sec,
        )
        for separation in args.cfo_separations_hz:
            target_a = -separation / 2.0
            target_b = separation / 2.0
            shifted_a = frequency_shift(
                source_a, args.source_a_cfo_hz, target_a, args.rate, 1.0,
            )
            for near_far in args.near_far_db:
                shifted_b = frequency_shift(
                    source_b, args.source_b_cfo_hz, target_b, args.rate,
                    10.0 ** (-near_far / 20.0),
                )
                for overlap in args.overlaps:
                    started = time.perf_counter()
                    b_start = overlap_start(overlap, source_a.size)
                    total = max(source_a.size, b_start + source_b.size)
                    placed_a = place(shifted_a, 0, total)
                    placed_b = place(shifted_b, b_start, total)
                    mixture = placed_a + placed_b
                    expected_a = extract_peaks(placed_a, settings, 1)
                    expected_b = extract_peaks(placed_b, settings, 1)
                    case_id = f"case-{len(cases):04d}"
                    shared, baseline = extractor.extract(mixture, case_id)
                    retained: str | None = None
                    if args.retain_iq_dir:
                        retained_path = args.retain_iq_dir / f"{case_id}.cf32"
                        np.asarray(mixture, dtype="<c8").tofile(retained_path)
                        retained = str(retained_path)
                    cases.append(CaseResult(
                        case_id=case_id,
                        coordinates=Coordinates(float(separation), float(near_far), overlap),
                        target_a_cfo_hz=target_a,
                        target_b_cfo_hz=target_b,
                        b_start_sample=b_start,
                        mixture_sample_count=total,
                        sample_overlap_count=max(0, source_a.size - b_start),
                        analysis_elapsed_sec=time.perf_counter() - started,
                        working_iq_bytes=placed_a.nbytes + placed_b.nbytes + mixture.nbytes,
                        retained_iq=retained,
                        candidate_metrics=candidate_metrics(
                            expected_a, expected_b, shared, settings,
                        ),
                        single_max_baseline=candidate_metrics(
                            expected_a, expected_b, baseline, settings,
                        ),
                        phy_metrics=PhyMetrics(),
                    ))

    report = {
        "schema": "lrfhss-adversarial-mixture-v1",
        "source_provenance": {
            "declared": args.source_provenance,
            "verification": "caller-declared-unverified",
        },
        "sources": {
            "a": {"path": str(args.source_a), "sha256": source_a_sha256,
                  "declared_cfo_hz": args.source_a_cfo_hz,
                  "slice_start_sec": args.source_a_start_sec},
            "b": {"path": str(args.source_b), "sha256": source_b_sha256,
                  "declared_cfo_hz": args.source_b_cfo_hz,
                  "slice_start_sec": args.source_b_start_sec},
            "slice_duration_sec": args.duration_sec,
        },
        "noise_accounting": (
            "The mixture adds both source recordings and therefore two independent receiver-noise "
            "realizations; near-far coordinates are relative amplitude transforms, not absolute OTA SNR."
        ),
        "candidate_scope": (
            "Metrics stop at unresolved spectral candidate generation. Header, association, payload, "
            "FEC, and application recovery are not run and remain null."
        ),
        "near_far_direction": "source_a_strong_source_b_attenuated",
        "detector": {
            **asdict(settings),
            "implementation": "lrfhss_rx",
            "receiver_path": str(args.receiver),
            "receiver_sha256": receiver_sha256,
        },
        "cases": [asdict(case) for case in cases],
    }
    args.output.parent.mkdir(parents=True, exist_ok=True)
    temporary_output: Path | None = None
    try:
        with tempfile.NamedTemporaryFile(
            "w", encoding="utf-8", dir=args.output.parent,
            prefix=f".{args.output.name}.", suffix=".tmp", delete=False,
        ) as destination:
            temporary_output = Path(destination.name)
            destination.write(json.dumps(report, indent=2, allow_nan=False) + "\n")
            destination.flush()
            os.fsync(destination.fileno())
        os.replace(temporary_output, args.output)
    finally:
        if temporary_output is not None:
            temporary_output.unlink(missing_ok=True)
    print(f"wrote {len(cases)} adversarial cases to {args.output}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
