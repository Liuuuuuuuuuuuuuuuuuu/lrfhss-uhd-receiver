#!/usr/bin/env python3
"""Read-only LR1121 bench protocol query (v2 sequenced grammar)."""

import argparse
import time

import serial


def exchange(port: str) -> None:
    print(f"===== {port} =====")
    with serial.Serial(port, 115200, timeout=0.25) as device:
        time.sleep(0.2)
        device.reset_input_buffer()

        commands = ["HELLO?", "1 IDENT?", "2 CAPS?", "3 STATUS?", "4 CFG?"]
        for command in commands:
            print(f"> {command}")
            device.write((command + "\n").encode())
            device.flush()
            deadline = time.monotonic() + 3.0
            while time.monotonic() < deadline:
                line = device.readline().decode(errors="replace").strip()
                if not line:
                    continue
                print(line)
                if line == "0 OK" or line.startswith("0 ERR "):
                    break
                if command != "HELLO?":
                    seq = command.split()[0]
                    if line == f"{seq} OK" or line.startswith(f"{seq} ERR "):
                        break


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("ports", nargs="+", default=["/dev/ttyACM0", "/dev/ttyACM1"])
    args = parser.parse_args()
    for port in args.ports:
        exchange(port)


if __name__ == "__main__":
    main()
