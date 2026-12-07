#!/usr/bin/env python3
"""Log the firmware's telemetry lines from a serial port into CSV files.

Protocol (see main/telemetry.h):
    H,<col>,<col>,...   header  -> starts a new runs/run_YYYYmmdd_HHMMSS.csv
    D,<val>,<val>,...   sample  -> one CSV row (flushed immediately)
    anything else       -> printed to the terminal as-is (ESP_LOGx output etc.)

While logging, a live matplotlib window shows distance, its trailing average
over the last --avg seconds, and setpoint vs time (last --window seconds). When a run ends (new header, Ctrl+C or the window is
closed) the whole run is saved as a PNG next to its CSV. --no-plot disables both.

The port is opened with DTR/RTS deasserted so the ESP32 is NOT reset on connect.
The header is printed once at boot, so to start a run press EN/RESET on the board
after the logger is running (or start the logger before powering the board).

Usage:
    python tools/serial_logger.py --port /dev/ttyACM0
    python tools/serial_logger.py --port /dev/ttyACM0 --window 60 --out runs/
    python tools/serial_logger.py --port /dev/ttyACM0 --no-plot
"""
import argparse
import csv
import os
import sys
import time
from datetime import datetime

import serial

PLOT_PERIOD_S = 0.1  # redraw rate of the live plot


def warn(msg):
    print(f"[logger] {msg}", file=sys.stderr, flush=True)


def open_port(port, baud):
    # Configure before open(): pyserial applies dtr/rts at open time, so the
    # auto-reset circuit (DTR->IO0, RTS->EN) never sees an edge.
    ser = serial.Serial()
    ser.port = port
    ser.baudrate = baud
    ser.timeout = 0.02  # short, so the plot keeps redrawing while the line is quiet
    ser.dtr = False
    ser.rts = False
    ser.open()
    return ser


def read_lines(ser, buf):
    """Return the complete lines received so far; keeps a partial tail in buf.

    (Serial.readline() would hand back half a line whenever it times out.)
    """
    buf += ser.read(ser.in_waiting or 1)
    *lines, rest = buf.split(b"\n")
    buf[:] = rest
    return [l.decode("utf-8", errors="replace").rstrip("\r") for l in lines]


class LivePlot:
    """Distance, its trailing average and setpoint vs time for the current run."""

    def __init__(self, window_s, avg_s):
        import matplotlib.pyplot as plt  # only needed when plotting

        self.plt = plt
        self.window_s = window_s
        self.avg_s = avg_s
        plt.ion()
        self.fig, self.ax = plt.subplots(figsize=(10, 5))
        (self.dist_line,) = self.ax.plot([], [], lw=1.2, label="distance")
        (self.sp_line,) = self.ax.plot([], [], "--", lw=1.0, label="setpoint")
        (self.avg_line,) = self.ax.plot([], [], lw=2.0, label=f"avg last {avg_s:g} s",
                                        visible=avg_s > 0)
        self.ax.set_xlabel("time [s]")
        self.ax.set_ylabel("distance [mm]")
        self.ax.grid(True, alpha=0.3)
        self.ax.legend(handles=[self.dist_line, self.sp_line] + ([self.avg_line] if avg_s > 0 else []),
                       loc="upper right")
        self.reset("waiting for header (press EN/RESET)")
        self.fig.tight_layout()
        plt.show(block=False)
        self.dirty = True
        self.last_draw = 0.0

    def reset(self, title):
        self.t, self.dist, self.sp, self.avg = [], [], [], []
        self.t0 = None
        self.avg_lo = 0  # first sample inside the averaging window
        self.avg_sum = 0.0  # sum of dist[avg_lo:]
        self.ax.set_title(title)
        self.dirty = True

    def add(self, row):
        """row: dict column -> string value. Ignores rows without the needed columns."""
        try:
            t_ms = float(row["t_ms"])
            dist = float(row["dist_mm"])
            sp = float(row["setpoint"])
        except (KeyError, ValueError):
            return
        if self.t0 is None:
            self.t0 = t_ms
        self.t.append((t_ms - self.t0) / 1000.0)
        self.dist.append(dist)
        self.sp.append(sp)
        # Trailing mean over the last avg_s seconds (fewer samples at the start of a run).
        self.avg_sum += dist
        while self.t[self.avg_lo] < self.t[-1] - self.avg_s:
            self.avg_sum -= self.dist[self.avg_lo]
            self.avg_lo += 1
        self.avg.append(self.avg_sum / (len(self.t) - self.avg_lo))
        self.dirty = True

    def is_open(self):
        return self.plt.fignum_exists(self.fig.number)

    def _redraw(self, full=False):
        t, dist, sp, avg = self.t, self.dist, self.sp, self.avg
        if t and not full and self.window_s > 0:
            # Only the last window_s seconds: find the first sample inside it.
            lo = len(t) - 1
            while lo > 0 and t[lo - 1] >= t[-1] - self.window_s:
                lo -= 1
            t, dist, sp, avg = t[lo:], dist[lo:], sp[lo:], avg[lo:]
        self.dist_line.set_data(t, dist)
        self.sp_line.set_data(t, sp)
        self.avg_line.set_data(t, avg)
        if t:
            right = max(t[-1], self.window_s if not full else t[-1])
            left = t[0] if full or self.window_s <= 0 else right - self.window_s
            self.ax.set_xlim(left, right if right > left else left + 1)
            lo_y, hi_y = min(min(dist), min(sp)), max(max(dist), max(sp))
            pad = max(5.0, 0.1 * (hi_y - lo_y))
            self.ax.set_ylim(lo_y - pad, hi_y + pad)

    def tick(self):
        """Redraw if there is new data, at most every PLOT_PERIOD_S. Cheap to call often."""
        now = time.monotonic()
        if self.dirty and now - self.last_draw >= PLOT_PERIOD_S:
            self._redraw()
            self.fig.canvas.draw_idle()
            self.last_draw = now
            self.dirty = False
        self.fig.canvas.flush_events()  # keeps the window responsive

    def save(self, png_path):
        """Save the whole run (not just the window) to png_path."""
        if not self.t:
            return
        self._redraw(full=True)
        self.fig.savefig(png_path, dpi=120)
        warn(f"saved plot {png_path}")
        self.dirty = True  # back to the windowed view on the next tick


class RunWriter:
    """One CSV file per H line."""

    def __init__(self, out_dir, plot=None):
        self.out_dir = out_dir
        self.plot = plot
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
        if self.plot:
            self.plot.reset(os.path.basename(path))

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
        if self.plot:
            self.plot.add(dict(zip(self.columns, values)))

    def close(self):
        if self.file is not None:
            self.file.close()
            warn(f"closed {self.path}: {self.rows} rows")
            if self.plot:
                self.plot.save(os.path.splitext(self.path)[0] + ".png")
            self.file = None
            self.writer = None


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", required=True, help="serial port, e.g. /dev/ttyACM0 or COM5")
    ap.add_argument("--baud", type=int, default=115200, help="baud rate (default 115200)")
    ap.add_argument("--out", default="runs/", help="output directory for CSV files (default runs/)")
    ap.add_argument("--no-plot", action="store_true", help="no live plot and no PNG")
    ap.add_argument("--window", type=float, default=30.0,
                    help="seconds shown in the live plot (default 30, 0 = whole run)")
    ap.add_argument("--avg", type=float, default=5.0,
                    help="trailing average of distance over this many seconds (default 5, 0 = off)")
    args = ap.parse_args()

    try:
        ser = open_port(args.port, args.baud)
    except serial.SerialException as e:
        warn(f"cannot open {args.port}: {e}")
        return 1

    plot = None if args.no_plot else LivePlot(args.window, args.avg)
    runs = RunWriter(args.out, plot)
    buf = bytearray()
    warn(f"listening on {args.port} @ {args.baud}, Ctrl+C (or close the plot) to stop")
    try:
        while True:
            for line in read_lines(ser, buf):
                if line.startswith("H,"):
                    runs.start(line.split(",")[1:])
                elif line.startswith("D,"):
                    runs.add(line.split(",")[1:])
                else:
                    print(line, flush=True)
            if plot:
                if not plot.is_open():
                    warn("plot window closed")
                    break
                plot.tick()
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
