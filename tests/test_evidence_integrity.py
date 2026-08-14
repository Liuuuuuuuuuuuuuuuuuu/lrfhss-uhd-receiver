#!/usr/bin/env python3
import contextlib
import hashlib
import json
import os
from pathlib import Path
import select
import shlex
import signal
import subprocess
import sys
import tempfile
import unittest

import numpy as np


SCRIPT = Path(__file__).resolve().parents[1] / "scripts" / "adversarial_mixture.py"
RECEIVER = Path(os.environ.get("LRFHSS_RX", SCRIPT.parents[1] / "build" / "lrfhss_rx"))


class EvidenceIntegrityTest(unittest.TestCase):
    def test_receiver_timeout_terminates_stuck_extraction(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            source = root / "source.cf32"
            receiver = root / "stuck-receiver"
            child_pid_path = root / "child.pid"
            output = root / "matrix.json"
            np.zeros(2, dtype="<c8").tofile(source)
            receiver.write_text(
                "#!/bin/sh\nsleep 1000 &\n"
                f"echo $! > {shlex.quote(str(child_pid_path))}\nwait\n",
                encoding="utf-8",
            )
            receiver.chmod(0o700)

            result = subprocess.run(
                [
                    sys.executable, str(SCRIPT), str(source), str(source),
                    "--output", str(output), "--source-provenance", "synthetic-test",
                    "--receiver", str(receiver), "--receiver-timeout-sec", "0.5",
                    "--rate", "2", "--duration-sec", "1", "--nfft", "2", "--hop", "2",
                    "--cfo-separations-hz", "0", "--near-far-db", "0", "--overlaps", "full",
                    "--minimum-peak-separation-hz", "1", "--match-tolerance-hz", "1",
                ],
                check=False,
                capture_output=True,
                text=True,
                timeout=3,
            )

            self.assertNotEqual(result.returncode, 0)
            self.assertIn("receiver candidate extraction timed out", result.stderr)
            self.assertFalse(output.exists())
            child_pid = int(child_pid_path.read_text(encoding="utf-8"))
            try:
                with self.assertRaises(ProcessLookupError):
                    os.kill(child_pid, 0)
            finally:
                with contextlib.suppress(ProcessLookupError):
                    os.kill(child_pid, signal.SIGKILL)

    def test_report_hashes_exact_consumed_source_and_receiver_snapshots(self) -> None:
        rate = 1024.0
        index = np.arange(1024, dtype=np.float64)
        original = np.exp(2j * np.pi * 100.0 * index / rate).astype("<c8")
        replacement = np.zeros(1024, dtype="<c8")

        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            source_a = root / "a.cf32"
            source_b = root / "b.cf32"
            replacement_a = root / "replacement-a.cf32"
            replacement_b = root / "replacement-b.cf32"
            output = root / "matrix.json"
            ready = root / "ready"
            release = root / "release"
            receiver = root / "receiver"
            replacement_receiver = root / "replacement-receiver"
            original.tofile(source_a)
            original.tofile(source_b)
            replacement.tofile(replacement_a)
            replacement.tofile(replacement_b)
            os.mkfifo(ready)
            os.mkfifo(release)
            receiver.write_text(
                "#!/bin/sh\nprintf 'ready\\n' > '" + str(ready) + "'\n"
                "read token < '" + str(release) + "'\nexec '" + str(RECEIVER) + "' \"$@\"\n",
                encoding="utf-8",
            )
            replacement_receiver.write_text(
                "#!/bin/sh\n# replacement\nexec '" + str(RECEIVER) + "' \"$@\"\n",
                encoding="utf-8",
            )
            receiver.chmod(0o700)
            replacement_receiver.chmod(0o700)
            expected_source_sha = hashlib.sha256(source_a.read_bytes()).hexdigest()
            expected_receiver_sha = hashlib.sha256(receiver.read_bytes()).hexdigest()
            process = subprocess.Popen(
                [
                    sys.executable, str(SCRIPT), str(source_a), str(source_b),
                    "--output", str(output), "--source-provenance", "synthetic-test",
                    "--receiver", str(receiver), "--rate", str(rate),
                    "--duration-sec", "1", "--nfft", "256", "--hop", "128",
                    "--minimum-score-db", "10", "--cfo-separations-hz", "0",
                    "--near-far-db", "0", "--overlaps", "full",
                    "--minimum-peak-separation-hz", "100", "--match-tolerance-hz", "40",
                ],
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                text=True,
            )
            with os.fdopen(
                os.open(ready, os.O_RDWR | os.O_NONBLOCK), encoding="utf-8",
            ) as signal:
                readable, _, _ = select.select([signal], [], [], 30)
                self.assertEqual(
                    readable, [signal], "receiver snapshot did not signal readiness",
                )
                self.assertEqual(signal.read(), "ready\n")
            replacement_a.replace(source_a)
            replacement_b.replace(source_b)
            replacement_receiver.replace(receiver)
            with release.open("w", encoding="utf-8") as signal:
                signal.write("continue\n")
            stdout, stderr = process.communicate(timeout=30)
            self.assertEqual(process.returncode, 0, stderr or stdout)
            report = json.loads(output.read_text(encoding="utf-8"))

        self.assertEqual(report["sources"]["a"]["sha256"], expected_source_sha)
        self.assertEqual(report["sources"]["b"]["sha256"], expected_source_sha)
        self.assertEqual(report["detector"]["receiver_sha256"], expected_receiver_sha)

    def test_report_hashes_only_the_bounded_consumed_slice(self) -> None:
        if not RECEIVER.is_file():
            self.skipTest("lrfhss_rx is not built")
        consumed = np.asarray([1 + 2j, 3 + 4j, 5 + 6j, 7 + 8j], dtype="<c8")
        expected_sha = hashlib.sha256(consumed.tobytes()).hexdigest()

        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            source = root / "long-source.cf32"
            output = root / "matrix.json"
            consumed.tofile(source)
            with source.open("r+b") as destination:
                destination.truncate(10_000_001 * np.dtype("<c8").itemsize)
            result = subprocess.run(
                [
                    sys.executable, str(SCRIPT), str(source), str(source),
                    "--output", str(output), "--source-provenance", "synthetic-test",
                    "--receiver", str(RECEIVER), "--rate", "4", "--duration-sec", "1",
                    "--nfft", "2", "--hop", "2", "--cfo-separations-hz", "0",
                    "--near-far-db", "0", "--overlaps", "full",
                    "--minimum-peak-separation-hz", "1", "--match-tolerance-hz", "1",
                ],
                check=False,
                capture_output=True,
                text=True,
            )
            self.assertEqual(result.returncode, 0, result.stderr)
            report = json.loads(output.read_text(encoding="utf-8"))

        self.assertEqual(report["sources"]["a"]["sha256"], expected_sha)
        self.assertEqual(report["sources"]["b"]["sha256"], expected_sha)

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
            self.assertIn("IQ file exceeds sample limit", result.stderr)
            self.assertFalse(output.exists())

            result = subprocess.run(
                [
                    str(RECEIVER), "--file", str(nonfinite),
                    "--candidate-jsonl", str(output),
                    "--candidate-nfft", "1048577",
                ],
                check=False,
                capture_output=True,
                text=True,
            )
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("candidate FFT/step configuration is invalid", result.stderr)
            self.assertFalse(output.exists())

            expensive = root / "expensive.cf32"
            with expensive.open("wb") as destination:
                destination.truncate(10_000_000 * np.dtype("<c8").itemsize)
            try:
                result = subprocess.run(
                    [
                        str(RECEIVER), "--file", str(expensive),
                        "--candidate-jsonl", str(output),
                        "--candidate-nfft", "1048576", "--candidate-step", "2198",
                        "--maximum-peaks-per-frame", "1",
                    ],
                    check=False,
                    capture_output=True,
                    text=True,
                    timeout=3,
                )
            except subprocess.TimeoutExpired:
                self.fail("combined FFT work limit was not enforced before extraction")
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("spectral candidate work exceeds limit", result.stderr)
            self.assertFalse(output.exists())


if __name__ == "__main__":
    unittest.main()
