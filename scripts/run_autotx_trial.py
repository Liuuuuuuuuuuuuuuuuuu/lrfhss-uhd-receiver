#!/usr/bin/env python3
"""Run a bounded autonomous-TX conducted trial with exact board-side truth."""

import argparse
import hashlib
import json
from pathlib import Path
import re
import signal
import subprocess
import threading
import time

import serial


STATUS_RE = re.compile(
    r"AUTOTX board=(?P<board>.) build=(?P<build>\S+) enabled=(?P<enabled>[01]) "
    r"session=0x(?P<session>[0-9A-Fa-f]+) next_seq=(?P<next_seq>\d+) "
    r"tx_ok=(?P<tx_ok>\d+) tx_errors=(?P<tx_errors>\d+) last_radio=(?P<last_radio>-?\d+)"
    r"(?: random_hop=(?P<random_hop>[01]) gap_min_ms=(?P<gap_min_ms>\d+) "
    r"gap_max_ms=(?P<gap_max_ms>\d+) last_hop=(?P<last_hop>\d+) "
    r"next_gap_ms=(?P<next_gap_ms>\d+)"
    r"(?: last_config=(?P<last_config>-?\d+) last_tx=(?P<last_tx>-?\d+)"
    r"(?: phy=(?P<phy>\S+) sync=(?P<sync>0x[0-9A-Fa-f]{8}) "
    r"cr=(?P<cr>\d+) headers=(?P<headers>\d+) bw=(?P<bw>\d+))?)?)?"
)


def handle_termination(_signum: int, _frame: object) -> None:
    raise KeyboardInterrupt


def exchange(connection: serial.Serial, command: str, timeout: float = 8.0) -> str:
    connection.reset_input_buffer()
    connection.write((command + "\n").encode("ascii"))
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        line = connection.readline().decode(errors="replace").strip()
        if not line:
            continue
        if command == "STATUS" and line.startswith("AUTOTX "):
            return line
        if command != "STATUS" and (line.startswith("OK ") or line.startswith("ERR ")):
            return line
    raise RuntimeError(f"board did not answer {command!r} within {timeout} seconds")


def read_status(connection: serial.Serial) -> dict[str, int | str | bool]:
    line = exchange(connection, "STATUS")
    match = STATUS_RE.fullmatch(line)
    if not match:
        raise RuntimeError(f"unrecognized autonomous status: {line}")
    fields = match.groupdict()
    status = {
        "board": fields["board"],
        "firmware_build": fields["build"],
        "enabled": fields["enabled"] == "1",
        "session_id": int(fields["session"], 16),
        "next_sequence": int(fields["next_seq"]),
        "tx_ok": int(fields["tx_ok"]),
        "tx_errors": int(fields["tx_errors"]),
        "last_radio_code": int(fields["last_radio"]),
        "raw": line,
    }
    if fields["random_hop"] is not None:
        status.update({
            "random_hop": fields["random_hop"] == "1",
            "gap_min_ms": int(fields["gap_min_ms"]),
            "gap_max_ms": int(fields["gap_max_ms"]),
            "last_hop": int(fields["last_hop"]),
            "next_gap_ms": int(fields["next_gap_ms"]),
        })
        if fields["last_config"] is not None:
            status.update({
                "last_config_code": int(fields["last_config"]),
                "last_transmit_code": int(fields["last_tx"]),
            })
        if fields["phy"] is not None:
            status.update({
                "phy_profile": fields["phy"],
                "sync_word": fields["sync"],
                "coding_rate_code": int(fields["cr"]),
                "header_count": int(fields["headers"]),
                "bandwidth_code": int(fields["bw"]),
            })
    return status


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as source:
        while chunk := source.read(1024 * 1024):
            digest.update(chunk)
    return digest.hexdigest()


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--port", default="/dev/ttyACM0")
    parser.add_argument("--board", default="B")
    parser.add_argument("--channel", type=int, default=0)
    duration = parser.add_mutually_exclusive_group()
    duration.add_argument("--seconds", type=float)
    duration.add_argument("--packets", type=int)
    parser.add_argument("--gain", type=float, default=0.0)
    parser.add_argument("--rate", type=float, default=2.5e6)
    parser.add_argument("--phy-profile", choices=("legacy", "rp002"), default="legacy")
    parser.add_argument("--lead", type=float, default=2.0)
    parser.add_argument("--tail", type=float, default=4.0)
    parser.add_argument("--packetizer-end-silence-ms", type=float, default=200.0)
    parser.add_argument("--num-recv-frames", type=int, default=512)
    parser.add_argument("--output-dir", default="outputs/autotx")
    parser.add_argument("--save-first-valid")
    args = parser.parse_args()
    signal.signal(signal.SIGTERM, handle_termination)
    if args.seconds is None and args.packets is None:
        args.seconds = 60.0
    if args.seconds is not None and args.seconds <= 0:
        parser.error("--seconds must be positive")
    if args.packets is not None and args.packets <= 0:
        parser.error("--packets must be positive")
    if args.packetizer_end_silence_ms <= 0:
        parser.error("--packetizer-end-silence-ms must be positive")
    if args.num_recv_frames <= 0:
        parser.error("--num-recv-frames must be positive")
    if args.rate <= 0:
        parser.error("--rate must be positive")

    project = Path(__file__).resolve().parents[1]
    receiver_binary = project / "build/lrfhss_rx"
    receiver_source_commit = subprocess.check_output(
        ["git", "rev-parse", "HEAD"], cwd=project, text=True
    ).strip()
    receiver_source_dirty = bool(subprocess.check_output(
        ["git", "status", "--porcelain"], cwd=project, text=True
    ).strip())
    receiver_binary_sha256 = sha256_file(receiver_binary)
    output_dir = project / args.output_dir
    output_dir.mkdir(parents=True, exist_ok=True)
    stamp = time.strftime("%Y%m%dT%H%M%SZ", time.gmtime())
    prefix = output_dir / f"board-{args.board.lower()}-{stamp}"
    events_path = prefix.with_suffix(".jsonl")
    log_path = prefix.with_suffix(".log")
    manifest_path = prefix.with_suffix(".manifest.json")
    failure_dir = output_dir / f"{prefix.name}-failures"

    with serial.Serial(args.port, 115200, timeout=0.25) as board:
        exchange(board, "STOP")
        before = read_status(board)
        if before["board"] != args.board:
            raise RuntimeError(f"{args.port} is board {before['board']}, expected {args.board}")

        command = [
            str(receiver_binary),
            "--uhd", "--stream", "--expect-autotx",
            "--device", f"type=b200,serial=8000304,num_recv_frames={args.num_recv_frames}",
            "--images", str(project / "uhd_images"),
            "--channel", str(args.channel), "--antenna", "RX2",
            "--freq", "923.2e6", "--rate", str(args.rate), "--gain", str(args.gain),
            "--phy-profile", args.phy_profile,
            "--packetizer-end-silence", str(args.packetizer_end_silence_ms / 1000.0),
            "--jsonl", str(events_path),
            "--failure-dir", str(failure_dir),
        ]
        if args.save_first_valid:
            command.extend(["--save-first-valid", str(Path(args.save_first_valid).resolve())])
        process = subprocess.Popen(
            command,
            cwd=project,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            bufsize=1,
        )
        ready = threading.Event()
        lines: list[str] = []

        def copy_output() -> None:
            assert process.stdout is not None
            with log_path.open("w", encoding="utf-8") as log:
                for line in process.stdout:
                    lines.append(line)
                    print(line, end="", flush=True)
                    log.write(line)
                    log.flush()
                    if "UHD locked settings:" in line:
                        ready.set()

        reader = threading.Thread(target=copy_output, daemon=True)
        reader.start()
        try:
            if not ready.wait(20.0):
                raise RuntimeError("receiver did not become ready")
            time.sleep(args.lead)
            answer = exchange(board, "START")
            if answer != "OK START":
                raise RuntimeError(answer)
            started_utc = time.time()
            if args.packets is not None:
                target_tx_ok = int(before["tx_ok"]) + args.packets
                completed = 0
                gap_min_sec = float(before.get("gap_min_ms", 500)) / 1000.0
                final_poll_sec = min(0.2, max(0.02, gap_min_sec / 3.0))
                while True:
                    remaining = args.packets - completed
                    # Poll coarsely during a long run, then well inside the
                    # configured minimum gap near the target so STOP is exact.
                    delay = min(10.0, max(final_poll_sec, (remaining - 1) * 1.5))
                    time.sleep(delay)
                    progress = read_status(board)
                    completed = int(progress["tx_ok"]) - int(before["tx_ok"])
                    print(
                        f"TRIAL_PROGRESS packets={completed}/{args.packets} "
                        f"tx_errors={progress['tx_errors']}"
                    )
                    if int(progress["tx_ok"]) >= target_tx_ok:
                        break
            else:
                time.sleep(args.seconds)
            answer = exchange(board, "STOP")
            if answer != "OK STOP":
                raise RuntimeError(answer)
            stopped_utc = time.time()
            after = read_status(board)
            time.sleep(args.tail)
            process.send_signal(signal.SIGINT)
            return_code = process.wait(timeout=30.0)
            reader.join(timeout=5.0)
        finally:
            try:
                exchange(board, "STOP", timeout=3.0)
            except Exception:
                pass
            if process.poll() is None:
                process.terminate()
                process.wait(timeout=5.0)

    summaries = []
    packet_events = []
    if events_path.exists():
        for line in events_path.read_text(encoding="utf-8").splitlines():
            event = json.loads(line)
            if event.get("type") == "summary":
                summaries.append(event)
            elif event.get("type") == "packet" and event.get("unique"):
                packet_events.append(event)
    if not summaries:
        raise RuntimeError("receiver produced no JSONL summary")
    summary = summaries[-1]
    transmitted = int(after["tx_ok"]) - int(before["tx_ok"])
    received = int(summary["unique_packets"])
    lost = transmitted - received
    hop_sequences = [
        int(event["hop_sequence"]) for event in packet_events
        if event.get("hop_sequence") is not None
    ]
    gaps_after_ms = [
        int(event["gap_after_ms"]) for event in packet_events
        if event.get("gap_after_ms") is not None
    ]
    hop_mismatches = sum(
        event.get("payload_hop_sequence") != event.get("hop_sequence")
        for event in packet_events if event.get("payload_hop_sequence") is not None
    )
    observed_profile = {
        "packets_with_hop_metadata": len(hop_sequences),
        "unique_hop_sequences": len(set(hop_sequences)),
        "hop_sequence_min": min(hop_sequences) if hop_sequences else None,
        "hop_sequence_max": max(hop_sequences) if hop_sequences else None,
        "consecutive_hop_repeats": sum(
            current == previous
            for previous, current in zip(hop_sequences, hop_sequences[1:])
        ),
        "payload_header_hop_mismatches": hop_mismatches,
        "packets_with_gap_metadata": len(gaps_after_ms),
        "gap_after_ms_min": min(gaps_after_ms) if gaps_after_ms else None,
        "gap_after_ms_max": max(gaps_after_ms) if gaps_after_ms else None,
        "gap_after_ms_mean": (
            sum(gaps_after_ms) / len(gaps_after_ms) if gaps_after_ms else None
        ),
    }
    manifest = {
        "schema": "lrfhss-autotx-trial-v2",
        "board": args.board,
        "port": args.port,
        "usrp_serial": "8000304",
        "channel": args.channel,
        "frequency_hz": 923_200_000,
        "sample_rate": args.rate,
        "rx_gain_db": args.gain,
        "receiver_phy_profile": args.phy_profile,
        "receiver_source_commit": receiver_source_commit,
        "receiver_source_dirty": receiver_source_dirty,
        "receiver_binary_sha256": receiver_binary_sha256,
        "receiver_command": command,
        "uhd_num_recv_frames": args.num_recv_frames,
        "packetizer_end_silence_ms": args.packetizer_end_silence_ms,
        "transmitter_profile": {
            "random_hop": before.get("random_hop"),
            "gap_min_ms": before.get("gap_min_ms"),
            "gap_max_ms": before.get("gap_max_ms"),
            "phy_profile": before.get("phy_profile"),
            "sync_word": before.get("sync_word"),
            "coding_rate_code": before.get("coding_rate_code"),
            "header_count": before.get("header_count"),
            "bandwidth_code": before.get("bandwidth_code"),
        },
        "observed_profile": observed_profile,
        "requested_tx_window_sec": args.seconds,
        "requested_packets": args.packets,
        "actual_tx_window_sec": stopped_utc - started_utc,
        "before": before,
        "after": after,
        "transmitted_packets": transmitted,
        "received_unique_packets": received,
        "lost_packets": lost,
        "packet_error_rate": (lost / transmitted) if transmitted else None,
        "receiver": summary,
        "receiver_exit_code": return_code,
        "saved_first_valid_iq": (
            str(Path(args.save_first_valid).resolve()) if args.save_first_valid else None
        ),
        "events": str(events_path),
        "log": str(log_path),
        "failure_iq_dir": str(failure_dir),
    }
    manifest_path.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(manifest, indent=2))
    print(f"manifest: {manifest_path}")
    packet_target_met = args.packets is None or transmitted >= args.packets
    return 0 if return_code == 0 and transmitted > 0 and lost == 0 and packet_target_met else 1


if __name__ == "__main__":
    raise SystemExit(main())
