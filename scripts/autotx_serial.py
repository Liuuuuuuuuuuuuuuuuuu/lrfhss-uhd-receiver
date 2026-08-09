#!/usr/bin/env python3
"""Send a diagnostic/control command to autonomous LR1121 firmware."""

import argparse
import os
from pathlib import Path
import time

import serial


def active_qualification(project: Path) -> tuple[int, str] | None:
    pid_file = project / "outputs/qualification/active.pid"
    if not pid_file.exists():
        return None
    try:
        pid = int(pid_file.read_text(encoding="ascii").strip())
        os.kill(pid, 0)
        command = Path(f"/proc/{pid}/cmdline").read_bytes().replace(b"\0", b" ").decode(
            errors="replace"
        )
    except (OSError, ValueError):
        return None
    if "scripts/run_autotx_trial.py" not in command:
        return None
    return pid, command.strip()


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("ports", nargs="+")
    parser.add_argument("--command", default="STATUS")
    parser.add_argument("--timeout", type=float, default=5.0)
    parser.add_argument(
        "--force",
        action="store_true",
        help="allow START/STOP while a bounded qualification controller is active",
    )
    args = parser.parse_args()

    command_name = args.command.strip().split(maxsplit=1)[0].upper()
    active = active_qualification(Path(__file__).resolve().parents[1])
    if command_name in {"START", "STOP"} and active and not args.force:
        pid, command = active
        print(
            f"refusing {command_name}: qualification PID {pid} is active ({command}); "
            "use --force only for an intentional intervention"
        )
        return 2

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
