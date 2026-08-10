#!/usr/bin/env python3
"""Capture continuous B210 IQ for one or two bounded autonomous transmitters."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import threading
import time

import serial

from run_autotx_trial import exchange, read_status


PORTS = {
    "A": "/dev/serial/by-id/usb-STMicroelectronics_STM32_STLink_0670FF3234584D3043215150-if02",
    "B": "/dev/serial/by-id/usb-STMicroelectronics_STM32_STLink_066CFF3031454D3043073845-if02",
}


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as source:
        while chunk := source.read(4 * 1024 * 1024):
            digest.update(chunk)
    return digest.hexdigest()


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--boards", nargs="+", choices=("A", "B"), default=("A", "B"))
    parser.add_argument("--packets", type=int, default=10)
    parser.add_argument("--duration", type=float, default=48.0)
    parser.add_argument("--rate", type=float, default=2.5e6)
    parser.add_argument("--freq", type=float, default=923.2e6)
    parser.add_argument("--gain", type=float, default=0.0)
    parser.add_argument("--channel", type=int, default=0)
    parser.add_argument("--lead", type=float, default=2.0)
    parser.add_argument("--output-dir", default="outputs/ota/dual-cr13-iq")
    args = parser.parse_args()
    if args.packets <= 0 or args.duration <= 0 or args.rate <= 0:
        parser.error("packets, duration and rate must be positive")
    active_board_ids = tuple(dict.fromkeys(args.boards))

    project = Path(__file__).resolve().parents[1]
    output_dir = project / args.output_dir
    output_dir.mkdir(parents=True, exist_ok=True)
    stamp = time.strftime("%Y%m%dT%H%M%SZ", time.gmtime())
    active_label = "".join(board_id.lower() for board_id in active_board_ids)
    prefix = output_dir / f"{active_label}-active-{stamp}"
    capture_path = prefix.with_suffix(".cf32")
    log_path = prefix.with_suffix(".recorder.log")
    manifest_path = prefix.with_suffix(".manifest.json")
    sample_count = round(args.duration * args.rate)

    boards = {
        board_id: serial.Serial(port, 115200, timeout=0.25)
        for board_id, port in PORTS.items()
    }
    recorder = None
    before = {}
    after = {}
    starts = {}
    stops = {}
    worker_errors: list[str] = []
    lock = threading.Lock()
    try:
        for board_id, connection in boards.items():
            exchange(connection, "STOP")
            status = read_status(connection)
            if status["board"] != board_id:
                raise RuntimeError(f"{PORTS[board_id]} is Board {status['board']}")
            if status.get("phy_profile") != "rp002-cr13":
                raise RuntimeError(f"Board {board_id} is not rp002-cr13: {status['raw']}")
            before[board_id] = status

        command = [
            "uhd_rx_cfile",
            "-a", "type=b200,serial=8000304,num_recv_frames=512",
            "-c", str(args.channel),
            "-A", "RX2",
            "-r", str(args.rate),
            "-f", str(args.freq),
            "-g", str(args.gain),
            "-N", str(sample_count),
            "-v", str(capture_path),
        ]
        environment = os.environ.copy()
        environment["UHD_IMAGES_DIR"] = str(project / "uhd_images")
        environment["PYTHONUNBUFFERED"] = "1"
        recorder = subprocess.Popen(
            command,
            cwd=project,
            env=environment,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            bufsize=1,
        )
        ready = threading.Event()
        recorder_lines: list[str] = []

        def copy_recorder_output() -> None:
            assert recorder is not None and recorder.stdout is not None
            with log_path.open("w", encoding="utf-8") as log:
                for line in recorder.stdout:
                    recorder_lines.append(line)
                    print(line, end="", flush=True)
                    log.write(line)
                    log.flush()
                    if "Output file(s):" in line:
                        ready.set()

        reader = threading.Thread(target=copy_recorder_output, daemon=True)
        reader.start()
        if not ready.wait(20.0):
            raise RuntimeError("IQ recorder did not become ready")
        time.sleep(args.lead)

        barrier = threading.Barrier(len(active_board_ids) + 1)

        def start_board(board_id: str) -> None:
            connection = boards[board_id]
            barrier.wait()
            sent_ns = time.time_ns()
            answer = exchange(connection, "START")
            acknowledged_ns = time.time_ns()
            if answer != "OK START":
                raise RuntimeError(f"Board {board_id}: {answer}")
            with lock:
                starts[board_id] = {
                    "command_sent_unix_ns": sent_ns,
                    "acknowledged_unix_ns": acknowledged_ns,
                    "answer": answer,
                }

        start_threads = [
            threading.Thread(target=start_board, args=(board_id,))
            for board_id in active_board_ids
        ]
        for thread in start_threads:
            thread.start()
        barrier.wait()
        for thread in start_threads:
            thread.join()
        if len(starts) != len(active_board_ids):
            raise RuntimeError("one or more START commands failed")

        def stop_at_target(board_id: str) -> None:
            try:
                connection = boards[board_id]
                initial_tx = int(before[board_id]["tx_ok"])
                target = initial_tx + args.packets
                completed = 0
                gap_min_sec = float(before[board_id]["gap_min_ms"]) / 1000.0
                final_poll_sec = min(0.15, max(0.02, gap_min_sec / 3.0))
                while completed < args.packets:
                    remaining = args.packets - completed
                    time.sleep(min(3.0, max(final_poll_sec, (remaining - 1) * 1.5)))
                    status = read_status(connection)
                    completed = int(status["tx_ok"]) - initial_tx
                    print(f"DUAL_PROGRESS board={board_id} packets={completed}/{args.packets}", flush=True)
                stop_sent_ns = time.time_ns()
                answer = exchange(connection, "STOP")
                if answer != "OK STOP":
                    raise RuntimeError(f"Board {board_id}: {answer}")
                final = read_status(connection)
                if int(final["tx_ok"]) != target:
                    raise RuntimeError(
                        f"Board {board_id} stopped at {final['tx_ok']}, expected {target}"
                    )
                with lock:
                    after[board_id] = final
                    stops[board_id] = {
                        "command_sent_unix_ns": stop_sent_ns,
                        "answer": answer,
                    }
            except Exception as error:  # preserve the other board and IQ capture
                with lock:
                    worker_errors.append(f"Board {board_id}: {error}")

        stop_threads = [
            threading.Thread(target=stop_at_target, args=(board_id,))
            for board_id in active_board_ids
        ]
        for thread in stop_threads:
            thread.start()
        for thread in stop_threads:
            thread.join(timeout=args.duration)
        for thread in stop_threads:
            if thread.is_alive():
                worker_errors.append("board counter worker exceeded capture duration")

        return_code = recorder.wait(timeout=args.duration + 20.0)
        reader.join(timeout=5.0)
        expected_bytes = sample_count * 8
        actual_bytes = capture_path.stat().st_size
        if return_code != 0:
            raise RuntimeError(f"IQ recorder exited {return_code}")
        if actual_bytes != expected_bytes:
            raise RuntimeError(f"IQ size {actual_bytes}, expected {expected_bytes}")
        if worker_errors:
            raise RuntimeError("; ".join(worker_errors))

        inactive_board_ids = tuple(
            board_id for board_id in ("A", "B") if board_id not in active_board_ids
        )
        inactive_after = {
            board_id: read_status(boards[board_id]) for board_id in inactive_board_ids
        }
        start_sent = [
            starts[board_id]["command_sent_unix_ns"] for board_id in active_board_ids
        ]
        manifest = {
            "schema": "lrfhss-bounded-autotx-iq-capture-v2",
            "date_utc": stamp,
            "purpose": "Preserve complete single-RF-input IQ for bounded LR-FHSS transmitters",
            "geometry": {
                "description": "Board A, Board B and B210 RX A form an equilateral triangle",
                "pairwise_distance_m": 0.15,
                "antenna_models": "not recorded",
            },
            "receiver": {
                "usrp": "B210 serial 8000304",
                "input": "RF A/RX2",
                "channel": args.channel,
                "frequency_hz": args.freq,
                "sample_rate_hz": args.rate,
                "gain_db": args.gain,
                "num_recv_frames": 512,
            },
            "transmitters": {
                board_id: {
                    "port": PORTS[board_id],
                    "before": before[board_id],
                    "start": starts[board_id],
                    "stop": stops[board_id],
                    "after": after[board_id],
                    "transmitted_packets": int(after[board_id]["tx_ok"]) - int(before[board_id]["tx_ok"]),
                }
                for board_id in active_board_ids
            },
            "inactive_boards": {
                board_id: {
                    "before": before[board_id],
                    "after": inactive_after[board_id],
                    "transmitted_packets": (
                        int(inactive_after[board_id]["tx_ok"])
                        - int(before[board_id]["tx_ok"])
                    ),
                }
                for board_id in inactive_board_ids
            },
            "start_command_skew_us": (
                (max(start_sent) - min(start_sent)) / 1000.0
                if len(start_sent) > 1 else 0.0
            ),
            "capture": {
                "path": str(capture_path),
                "format": "little-endian complex float32, interleaved IQ",
                "sample_count": sample_count,
                "duration_sec": sample_count / args.rate,
                "size_bytes": actual_bytes,
                "sha256": sha256_file(capture_path),
                "complete_size_check": True,
            },
            "recorder_command": command,
            "recorder_log": str(log_path),
            "interpretation": "Raw IQ retention run; realtime decode success is not an acceptance condition",
        }
        manifest_path.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
        print(json.dumps(manifest, indent=2), flush=True)
        print(f"capture: {capture_path}", flush=True)
        print(f"manifest: {manifest_path}", flush=True)
        return 0
    finally:
        for connection in boards.values():
            try:
                exchange(connection, "STOP", timeout=2.0)
            except Exception:
                pass
            connection.close()
        if recorder is not None and recorder.poll() is None:
            recorder.terminate()
            try:
                recorder.wait(timeout=3.0)
            except subprocess.TimeoutExpired:
                recorder.kill()


if __name__ == "__main__":
    raise SystemExit(main())
