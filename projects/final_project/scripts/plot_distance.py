#!/usr/bin/env python3
"""Distance (mm) vs time from the firmware's serial log.

Works with any log line that carries a distance -- the tof, fan+dist and p-ctl
logs all contain "<N> mm" plus the ESP-IDF "(<ms>)" boot timestamp. Time is read
from that timestamp, in seconds relative to the first sample.

Capture a run, then plot it:
    idf.py monitor | tee run.log
    python scripts/plot_distance.py run.log
Or pipe live / save to a file / just print a table:
    idf.py monitor | python scripts/plot_distance.py
    python scripts/plot_distance.py run.log --save distance.png
    python scripts/plot_distance.py run.log --text
"""
import argparse
import re
import sys

TS_RE = re.compile(r"\((\d+)\)")    # ESP-IDF timestamp, milliseconds since boot
MM_RE = re.compile(r"(\d+)\s*mm")   # the distance, "<N> mm"


def parse(lines):
    t, d = [], []
    for line in lines:
        ts, mm = TS_RE.search(line), MM_RE.search(line)
        if ts and mm:
            t.append(int(ts.group(1)) / 1000.0)
            d.append(int(mm.group(1)))
    return t, d


def main():
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("logfile", nargs="?", type=argparse.FileType("r"), default=sys.stdin,
                    help="log to read (default: stdin)")
    ap.add_argument("--save", metavar="PNG", help="write a PNG instead of opening a window")
    ap.add_argument("--text", action="store_true", help="print a table instead of plotting")
    args = ap.parse_args()

    t, d = parse(args.logfile)
    if not t:
        sys.exit("no '<N> mm' samples with a timestamp found in the input")

    t0 = t[0]
    t = [x - t0 for x in t]
    print(f"{len(d)} samples over {t[-1]:.1f} s, distance {min(d)}..{max(d)} mm",
          file=sys.stderr)

    if args.text:
        print("time_s\tdist_mm")
        for ts, mm in zip(t, d):
            print(f"{ts:.3f}\t{mm}")
        return

    import matplotlib
    if args.save:
        matplotlib.use("Agg")           # no display needed when just saving a file
    import matplotlib.pyplot as plt

    plt.figure(figsize=(10, 4))
    plt.plot(t, d, lw=1)
    plt.xlabel("time (s)")
    plt.ylabel("distance (mm)")
    plt.title("Distance vs time")
    plt.grid(True, alpha=0.3)
    plt.tight_layout()
    if args.save:
        plt.savefig(args.save, dpi=120)
        print(f"saved {args.save}", file=sys.stderr)
    else:
        plt.show()


if __name__ == "__main__":
    main()
