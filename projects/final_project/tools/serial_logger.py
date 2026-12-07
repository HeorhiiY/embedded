#!/usr/bin/env python3
"""Log the firmware's telemetry lines from a serial port into CSV files.

Protocol (see main/telemetry.h):
    H,<col>,<col>,...   header  -> starts a new runs/run_YYYYmmdd_HHMMSS.csv
    D,<val>,<val>,...   sample  -> one CSV row (flushed immediately)
    anything else       -> printed to the terminal as-is (ESP_LOGx output etc.)

The port is opened with DTR/RTS deasserted so the ESP32 is NOT reset on connect.
The header is printed once at boot, so to start a run press EN/RESET on the board
after the logger is running (or start the logger before powering the board).

Usage:
    python tools/serial_logger.py --port /dev/ttyUSB0
    python tools/serial_logger.py --port /dev/ttyUSB0 --baud 115200 --out runs/
"""
import argparse
import csv
import os
import sys
from datetime import datetime

import serial


def warn(msg):
    print(f"[logger] {msg}", file=sys.stderr, flush=True)


def open_port(port, baud):
    # Configure before open(): pyserial applies dtr/rts at open time, so the
    # auto-reset circuit (DTR->IO0, RTS->EN) never sees an edge.
    ser = serial.Serial()
    ser.port = port
    ser.baudrate = baud
    ser.timeout = 0.5
    ser.dtr = False
    ser.rts = False
    ser.open()
    return ser


class RunWriter:
    """One CSV file per H line."""

    def __init__(self, out_dir):
        self.out_dir = out_dir
        self.file = None
        self.writer = None
        self.columns = None
        self.path = None
        self.rows = 0  # rows in the current file
        self.total_rows = 0  # rows across all files of this session
        self.warned_no_header = False

    def start(self, columns):
        self.close()
        os.makedirs(self.out_dir, exist_ok=True)
        name = datetime.now().strftime("run_%Y%m%d_%H%M%S.csv")
        path = os.path.join(self.out_dir, name)
        # Two resets within one second would collide: add a suffix instead of overwriting.
        n = 1
        while os.path.exists(path):
            path = os.path.join(self.out_dir, name[:-4] + f"_{n}.csv")
            n += 1
        self.file = open(path, "w", newline="")
        self.writer = csv.writer(self.file)
        self.writer.writerow(columns)
        self.file.flush()
        self.columns = columns
        self.path = path
        self.rows = 0
        self.warned_no_header = False
        warn(f"new run: {path} ({len(columns)} columns)")

    def add(self, values):
        if self.writer is None:
            if not self.warned_no_header:
                warn("D line before any H header -- skipping data; reset the board to start a run")
                self.warned_no_header = True
            return
        if len(values) != len(self.columns):
            warn(f"expected {len(self.columns)} fields, got {len(values)} -- skipped: {','.join(values)}")
            return
        self.writer.writerow(values)
        self.file.flush()
        self.rows += 1
        self.total_rows += 1

    def close(self):
        if self.file is not None:
            self.file.close()
            warn(f"closed {self.path}: {self.rows} rows")
            self.file = None
            self.writer = None


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", required=True, help="serial port, e.g. /dev/ttyUSB0 or COM5")
    ap.add_argument("--baud", type=int, default=115200, help="baud rate (default 115200)")
    ap.add_argument("--out", default="runs/", help="output directory for CSV files (default runs/)")
    args = ap.parse_args()

    try:
        ser = open_port(args.port, args.baud)
    except serial.SerialException as e:
        warn(f"cannot open {args.port}: {e}")
        return 1

    runs = RunWriter(args.out)
    warn(f"listening on {args.port} @ {args.baud}, Ctrl+C to stop")
    try:
        while True:
            raw = ser.readline()
            if not raw:
                continue  # timeout, keeps Ctrl+C responsive
            line = raw.decode("utf-8", errors="replace").rstrip("\r\n")
            if line.startswith("H,"):
                runs.start(line.split(",")[1:])
            elif line.startswith("D,"):
                runs.add(line.split(",")[1:])
            else:
                print(line, flush=True)
    except KeyboardInterrupt:
        pass
    except serial.SerialException as e:
        warn(f"serial error: {e}")
    finally:
        runs.close()
        ser.close()
        warn(f"done: {runs.total_rows} rows written")
    return 0


if __name__ == "__main__":
    sys.exit(main())
