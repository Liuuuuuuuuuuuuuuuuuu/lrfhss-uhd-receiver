#!/usr/bin/env python3
"""Run a bounded, reproducible multi-seed AWGN replay sweep."""

import argparse
import hashlib
import json
import math
from pathlib import Path
import re
import subprocess
import tempfile


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as source:
        while chunk := source.read(1024 * 1024):
            digest.update(chunk)
    return digest.hexdigest()


def wilson_95(successes: int, trials: int) -> list[float]:
    if trials == 0:
        return [0.0, 1.0]
    z = 1.959963984540054
    proportion = successes / trials
    denominator = 1.0 + z * z / trials
    center = (proportion + z * z / (2.0 * trials)) / denominator
    half = (z / denominator) * math.sqrt(
        proportion * (1.0 - proportion) / trials + z * z / (4.0 * trials * trials)
    )
    return [max(0.0, center - half), min(1.0, center + half)]


def classify(output: str, return_code: int) -> str:
    if return_code == 0:
        return "pass"
    if "no LR-FHSS-like signal detected" in output:
        return "acquisition_no_signal"
    if "no Header-like hop was detected" in output:
        return "acquisition_no_header"
    if "Header CRC-8 failed" in output:
        return "header_crc"
    if "Payload CRC-16     : FAIL" in output:
        return "payload_crc"
    if "Hop sequence       : FAIL" in output:
        return "hop_sequence"
    return "decoder_error"


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--cr13", type=Path, required=True)
    parser.add_argument("--cr23", type=Path, required=True)
    parser.add_argument("--snr-db", type=float, nargs="+", required=True)
    parser.add_argument("--seeds", type=int, default=10)
    parser.add_argument("--seed-start", type=int, default=20260810)
    parser.add_argument("--detector-score-db", type=float, default=15.0)
    parser.add_argument("--rate", type=float, default=2.5e6)
    parser.add_argument("--frequency", type=float, default=923.2e6)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    if args.seeds <= 0:
        parser.error("--seeds must be positive")

    project = Path(__file__).resolve().parents[1]
    receiver = project / "build/lrfhss_rx"
    impairment = project / "scripts/apply_iq_impairment.py"
    baselines = {"cr13": args.cr13.resolve(), "cr23": args.cr23.resolve()}
    for baseline in baselines.values():
        if not baseline.is_file():
            parser.error(f"missing baseline: {baseline}")

    trials = []
    with tempfile.TemporaryDirectory(prefix="lrfhss-awgn-sweep-") as temporary:
        impaired = Path(temporary) / "impaired.cf32"
        for profile, baseline in baselines.items():
            for snr_db in args.snr_db:
                for offset in range(args.seeds):
                    seed = args.seed_start + offset
                    apply_command = [
                        "python3", str(impairment), str(baseline), str(impaired),
                        "--rate", str(args.rate), "--snr-db", str(snr_db),
                        "--seed", str(seed),
                    ]
                    subprocess.run(
                        apply_command, cwd=project, check=True,
                        stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT,
                    )
                    decode_command = [
                        str(receiver), "--file", str(impaired),
                        "--freq", str(args.frequency), "--rate", str(args.rate),
                        "--phy-profile", "rp002", "--expect-autotx",
                        "--detector-score-db", str(args.detector_score_db),
                    ]
                    completed = subprocess.run(
                        decode_command, cwd=project, text=True,
                        stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                    )
                    output = completed.stdout
                    sync = re.search(r"Sync bit errors\s+: (\d+) / 32", output)
                    attempts = re.search(r"candidates tried (\d+)", output)
                    result = classify(output, completed.returncode)
                    trial = {
                        "profile": profile,
                        "snr_db": snr_db,
                        "seed": seed,
                        "result": result,
                        "return_code": completed.returncode,
                        "sync_bit_errors": int(sync.group(1)) if sync else None,
                        "timing_candidates_tried": int(attempts.group(1)) if attempts else None,
                    }
                    trials.append(trial)
                    print(
                        f"profile={profile} snr_db={snr_db:g} seed={seed} "
                        f"result={result}", flush=True
                    )

    summaries = []
    for profile in baselines:
        for snr_db in args.snr_db:
            selected = [
                trial for trial in trials
                if trial["profile"] == profile and trial["snr_db"] == snr_db
            ]
            counts: dict[str, int] = {}
            for trial in selected:
                counts[trial["result"]] = counts.get(trial["result"], 0) + 1
            passes = counts.get("pass", 0)
            summaries.append({
                "profile": profile,
                "snr_db": snr_db,
                "trials": len(selected),
                "passes": passes,
                "success_rate": passes / len(selected),
                "success_rate_wilson_95": wilson_95(passes, len(selected)),
                "outcome_counts": counts,
            })

    result = {
        "schema": "lrfhss-awgn-seed-sweep-v1",
        "definition": "Added complex AWGN relative to mean complete-burst power; not Eb/N0",
        "sample_rate_hz": args.rate,
        "frequency_hz": args.frequency,
        "detector_score_db": args.detector_score_db,
        "seeds": args.seeds,
        "seed_start": args.seed_start,
        "snr_db": args.snr_db,
        "receiver_source_commit": subprocess.check_output(
            ["git", "rev-parse", "HEAD"], cwd=project, text=True
        ).strip(),
        "receiver_source_dirty": bool(subprocess.check_output(
            ["git", "status", "--porcelain"], cwd=project, text=True
        ).strip()),
        "receiver_binary_sha256": sha256_file(receiver),
        "baselines": {
            profile: {"path": str(path), "sha256": sha256_file(path)}
            for profile, path in baselines.items()
        },
        "summaries": summaries,
        "trials": trials,
    }
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    print(f"result: {args.output}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
