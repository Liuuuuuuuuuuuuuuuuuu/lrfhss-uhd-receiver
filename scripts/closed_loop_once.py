#!/usr/bin/env python3
"""Configure one LR1121, capture one B210 input, transmit once, and decode."""

import argparse
from pathlib import Path
import subprocess
import sys
import time


DEFAULT_PAYLOAD = bytes.fromhex(
    "B7 F8 00 C8 01 02 59 08 C9 23 9E 1A 32 C4 0F 2F "
    "13 0B 2C 96 2F 2D 91 BE F1 80 87 D0 7C 32 3F 5B"
)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--port", required=True)
    parser.add_argument("--channel", required=True, type=int)
    parser.add_argument("--board", required=True)
    parser.add_argument("--freq", type=int, default=923_200_000)
    parser.add_argument("--tx-power", type=int, default=-9)
    parser.add_argument("--rx-gain", type=float, default=0.0)
    parser.add_argument("--duration", type=float, default=2.0)
    parser.add_argument("--payload", default=DEFAULT_PAYLOAD.hex())
    parser.add_argument(
        "--bench-src", default="/home/liuuu/LEO-LinkScope-dualrx/src"
    )
    args = parser.parse_args()

    sys.path.insert(0, args.bench_src)
    from bench.protocol import BoardClient, SerialTransport  # pylint: disable=import-error

    project = Path(__file__).resolve().parents[1]
    receiver = project / "build" / "lrfhss_rx"
    capture = project / f"closed_loop_board_{args.board.lower()}.cf32"
    payload = bytes.fromhex(args.payload)

    client = BoardClient(SerialTransport(args.port, 115200, 2.0), args.port)
    process = None
    output_lines: list[str] = []
    try:
        info = client.identify()
        if info.board_id != args.board:
            raise RuntimeError(
                f"port {args.port} reports board {info.board_id}, expected {args.board}"
            )
        if info.caps.get("lrfhss_tx") != "1":
            raise RuntimeError("board does not advertise lrfhss_tx=1")

        client.configure(
            {"phy": "lrfhss", "freq": args.freq, "pow": args.tx_power}
        )
        committed = client.read_config()
        print(f"board {args.board} committed config: {committed}", flush=True)

        command = [
            str(receiver),
            "--uhd",
            "--device", "type=b200,serial=8000304",
            "--images", str(project / "uhd_images"),
            "--channel", str(args.channel),
            "--antenna", "RX2",
            "--freq", str(args.freq),
            "--rate", "2.5e6",
            "--gain", str(args.rx_gain),
            "--duration", str(args.duration),
            "--repeat", "1",
            "--save", str(capture),
        ]
        process = subprocess.Popen(
            command,
            cwd=project,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            bufsize=1,
        )
        ready = False
        assert process.stdout is not None
        for line in process.stdout:
            output_lines.append(line)
            print(line, end="", flush=True)
            if "UHD locked settings:" in line:
                ready = True
                break
        if not ready:
            raise RuntimeError("receiver exited before UHD capture became ready")

        time.sleep(0.10)
        tx_result = client.transmit(
            f"board-{args.board}-once", payload, timeout_s=10.0
        )
        print(f"board {args.board} TX result: {tx_result}", flush=True)

        remaining, _ = process.communicate(timeout=args.duration + 10.0)
        if remaining:
            output_lines.append(remaining)
            print(remaining, end="", flush=True)
        status, errors = client.status()
        print(f"board {args.board} final status: {status}; errors={errors}")
        print(f"capture: {capture}")
        return process.returncode
    finally:
        if process is not None and process.poll() is None:
            process.terminate()
            try:
                process.wait(timeout=2)
            except subprocess.TimeoutExpired:
                process.kill()
        client.close()


if __name__ == "__main__":
    raise SystemExit(main())
