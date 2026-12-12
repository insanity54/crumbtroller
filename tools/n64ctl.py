#!/usr/bin/env python3
"""Minimal CLI for crumbtroller USB CDC line protocol.

Examples:
  ./tools/n64ctl.py /dev/ttyACM0 ping
  ./tools/n64ctl.py /dev/ttyACM0 state
  ./tools/n64ctl.py /dev/ttyACM0 set 8000 0 0   # press A
  ./tools/n64ctl.py /dev/ttyACM0 neutral
  ./tools/n64ctl.py /dev/ttyACM0 press START
"""

from __future__ import annotations

import argparse
import sys
import time

try:
    import serial  # pyserial
except Exception as e:  # pragma: no cover
    serial = None


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("port", help="Serial device, e.g. /dev/ttyACM0 or COM3")
    ap.add_argument("cmd", nargs="+", help="Command to send")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--timeout", type=float, default=1.0)
    args = ap.parse_args()

    if serial is None:
        print("pyserial is required: python -m pip install pyserial", file=sys.stderr)
        return 2

    cmd = " ".join(args.cmd).strip()
    with serial.Serial(args.port, args.baud, timeout=args.timeout) as ser:
        # Allow device to reset after opening port on some boards.
        time.sleep(0.1)
        ser.reset_input_buffer()
        ser.write((cmd + "\n").encode("utf-8"))
        ser.flush()
        deadline = time.time() + args.timeout
        lines = []
        while time.time() < deadline:
            line = ser.readline()
            if not line:
                continue
            text = line.decode("utf-8", errors="replace").rstrip("\r\n")
            lines.append(text)
            # Heuristic: return after first response line for simple commands.
            if text.startswith("OK") or text.startswith("ERR") or text.startswith("PONG") or text.startswith("STATE") or text.startswith("INFO"):
                break
    for l in lines:
        print(l)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
