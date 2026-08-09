#!/usr/bin/env python3
"""Send a diagnostic/control command to autonomous LR1121 firmware."""

import argparse
import time

import serial


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("ports", nargs="+")
    parser.add_argument("--command", default="STATUS")
    parser.add_argument("--timeout", type=float, default=5.0)
    args = parser.parse_args()

    failed = False
    for port in args.ports:
        try:
            with serial.Serial(port, 115200, timeout=0.25) as connection:
                time.sleep(0.2)
                connection.reset_input_buffer()
                connection.write((args.command + "\n").encode("ascii"))
                deadline = time.monotonic() + args.timeout
                lines: list[str] = []
                while time.monotonic() < deadline:
                    line = connection.readline().decode(errors="replace").strip()
                    if not line:
                        continue
                    lines.append(line)
                    if line.startswith("AUTOTX") or line.startswith("OK ") or line.startswith("ERR "):
                        break
                print(f"{port}: " + (lines[-1] if lines else "NO RESPONSE"))
                failed |= not lines
        except serial.SerialException as error:
            print(f"{port}: ERROR {error}")
            failed = True
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
