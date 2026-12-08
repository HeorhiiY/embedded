#!/usr/bin/env python3
"""Log the firmware's telemetry lines from a serial port into CSV files.

Protocol (see main/telemetry.h):
    H,<col>,<col>,...   header  -> starts a new runs/run_YYYYmmdd_HHMMSS.csv
    D,<val>,<val>,...   sample  -> one CSV row (flushed immediately)
    anything else       -> printed to the terminal as-is (ESP_LOGx output etc.)

While logging, a live matplotlib window shows distance, its trailing averages
over the last --avg seconds (5 s and 20 s by default) and setpoint vs time, the controller's P, I and
D terms (Kp*err, integral, D) and their sum in a second panel and fan power in a third (last --window seconds). When a run ends (new header, Ctrl+C or the window is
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
import math
import csv
import os
import sys
import time
from datetime import datetime

import serial

PLOT_PERIOD_S = 0.1  # redraw rate of the live plot

# Full-scale fan duty in raw LEDC ticks: FAN_DUTY_MAX in components/fan/include/fan.h.
# The firmware and CSV carry raw ticks; only the plot shows percent.
FAN_DUTY_MAX = 2048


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


class TrailingMean:
    """Mean of the samples in the last span_s seconds, updated one sample at a time.

    Shares the run's t/x lists; fewer samples are averaged at the start of a run.
    """

    def __init__(self, span_s, t, x):
        self.span_s, self.t, self.x = span_s, t, x
        self.lo = 0  # first sample inside the span
        self.sum = 0.0  # sum of x[lo:]
        self.values = []

    def update(self):
        """Call after appending a sample to t and x."""
        self.sum += self.x[-1]
        while self.t[self.lo] < self.t[-1] - self.span_s:
            self.sum -= self.x[self.lo]
            self.lo += 1
        self.values.append(self.sum / (len(self.t) - self.lo))


# Controller terms plotted in the middle panel: CSV column -> legend label.
TERMS = {"p": "P = Kp*err", "i": "I = sum(Ki*err*dt)", "d": "D = -Kd*d(dist)/dt"}


class LivePlot:
    """Three panels sharing the time axis for the current run:
    top: distance, its trailing averages and setpoint; middle: the P, I and D
    terms of the controller output and their sum; bottom: fan power."""

    def __init__(self, window_s, avg_spans):
        import matplotlib.pyplot as plt  # only needed when plotting

        self.plt = plt
        self.window_s = window_s
        self.avg_spans = [a for a in avg_spans if a > 0]
        plt.ion()
        self.fig, (self.ax, self.ax_terms, self.ax_pwm) = plt.subplots(
            3, 1, sharex=True, figsize=(10, 9), gridspec_kw={"height_ratios": [2, 1, 1]})
        (self.dist_line,) = self.ax.plot([], [], lw=1.2, label="distance")
        (self.sp_line,) = self.ax.plot([], [], "--", lw=1.0, label="setpoint")
        self.avg_lines = [self.ax.plot([], [], lw=2.0, label=f"avg last {a:g} s")[0]
                          for a in self.avg_spans]
        self.ax.set_ylabel("distance [mm]")
        self.ax.grid(True, alpha=0.3)
        self.ax.legend(loc="upper right")
        self.term_lines = {k: self.ax_terms.plot([], [], lw=1.2, label=label)[0]
                           for k, label in TERMS.items()}
        self.term_lines["sum"] = self.ax_terms.plot(  # what the controller adds to the bias
            [], [], lw=1.6, color="k", label="P+I+D = u - bias")[0]
        self.ax_terms.axhline(0.0, color="0.5", lw=0.8)
        self.ax_terms.set_ylabel("terms [% duty]")
        self.ax_terms.grid(True, alpha=0.3)
        self.ax_terms.legend(loc="upper right")
        (self.pwm_line,) = self.ax_pwm.plot([], [], lw=1.2, color="tab:purple", label="fan power")
        self.ax_pwm.set_xlabel("time [s]")
        self.ax_pwm.set_ylabel("fan power [%]")
        self.ax_pwm.grid(True, alpha=0.3)
        self.reset("waiting for header (press EN/RESET)")
        self.fig.tight_layout()
        plt.show(block=False)
        self.dirty = True
        self.last_draw = 0.0

    def reset(self, title):
        self.t, self.dist, self.sp, self.pwm = [], [], [], []
        self.terms = {k: [] for k in [*TERMS, "sum"]}
        self.t0 = None
        self.avgs = [TrailingMean(a, self.t, self.dist) for a in self.avg_spans]
        self.ax.set_title(title)
        self.dirty = True

    def add(self, row):
        """row: dict column -> string value. Ignores rows without the needed columns."""
        try:
            t_ms = float(row["t_ms"])
            dist = float(row["dist_mm"])
            sp = float(row["setpoint"])
            pwm = 100.0 * float(row["pwm"]) / FAN_DUTY_MAX  # ticks -> % for display
        except (KeyError, ValueError):
            return
        terms = {}
        for k in TERMS:  # raw ticks -> % like the fan power; NaN (not drawn) if missing
            try:
                terms[k] = 100.0 * float(row[k]) / FAN_DUTY_MAX
            except (KeyError, ValueError):
                terms[k] = math.nan
        terms["sum"] = sum(terms.values())  # NaN if any term is missing
        if self.t0 is None:
            self.t0 = t_ms
        self.t.append((t_ms - self.t0) / 1000.0)
        self.dist.append(dist)
        self.sp.append(sp)
        self.pwm.append(pwm)
        for k, v in terms.items():
            self.terms[k].append(v)
        for avg in self.avgs:
            avg.update()
        self.dirty = True

    def is_open(self):
        return self.plt.fignum_exists(self.fig.number)

    def _redraw(self, full=False):
        t = self.t
        lo = 0
        if t and not full and self.window_s > 0:
            # Only the last window_s seconds: find the first sample inside it.
            lo = len(t) - 1
            while lo > 0 and t[lo - 1] >= t[-1] - self.window_s:
                lo -= 1
        t, dist, sp, pwm = t[lo:], self.dist[lo:], self.sp[lo:], self.pwm[lo:]
        self.dist_line.set_data(t, dist)
        self.sp_line.set_data(t, sp)
        for line, avg in zip(self.avg_lines, self.avgs):
            line.set_data(t, avg.values[lo:])
        self.pwm_line.set_data(t, pwm)
        term_vals = []
        for k, line in self.term_lines.items():
            vals = self.terms[k][lo:]
            line.set_data(t, vals)
            term_vals += [v for v in vals if not math.isnan(v)]
        if t:
            right = max(t[-1], self.window_s if not full else t[-1])
            left = t[0] if full or self.window_s <= 0 else right - self.window_s
            self.ax.set_xlim(left, right if right > left else left + 1)
            lo_y, hi_y = min(min(dist), min(sp)), max(max(dist), max(sp))
            pad = max(5.0, 0.1 * (hi_y - lo_y))
            self.ax.set_ylim(lo_y - pad, hi_y + pad)  # x is shared with the other panels
            if term_vals:
                lo_y, hi_y = min(min(term_vals), 0.0), max(max(term_vals), 0.0)  # keep 0 in view
                pad = max(0.5, 0.1 * (hi_y - lo_y))
                self.ax_terms.set_ylim(lo_y - pad, hi_y + pad)
            self.ax_pwm.set_ylim(max(0.0, min(pwm) - 3), min(100.0, max(pwm) + 3) + 1e-3)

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
    ap.add_argument("--avg", type=float, nargs="*", default=[5.0, 20.0], metavar="S",
                    help="trailing averages of distance, one line per span in seconds "
                         "(default: 5 20; --avg with no value = none)")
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
