#!/usr/bin/env python3
"""Checks a frame log (MATINEE_FRAMELOG=1, frames.log) from an XR run.

Each submitted frame shows the video swapchain image released last. The
script tracks what was drawn into each image and reports:

  back      the shown picture is older than the one shown before it
  stale     an image was acquired without a picture drawn into it, or
            held past the next frame
  reverse   mpv drew an older picture than the one before (seeks aside)
  late      a display frame went by with no frame from the app
  slow      the app's own work took longer than a display frame
  cadence   how many display frames each picture stayed on screen

With the test clip (media/frames-1080p.mkv) pictures are told apart by the
frame number in their top rows; otherwise by a checksum.

  tools/framecheck.py frames.log [--from SECONDS] [--to SECONDS] [-v]
"""
import argparse
import collections
import sys


def parse(path):
    marks = {}  # draw number -> (code, checksum), from "D" lines
    frames = []
    for line in open(path, errors="replace"):
        if line.startswith("D "):
            parts = line.split()
            kv = dict(p.partition("=")[::2] for p in parts[2:])
            marks[int(parts[1])] = (int(kv.get("code", -1)), kv.get("sum", ""))
            continue
        if not line.startswith("F "):
            continue
        parts = line.split()
        d = {"n": int(parts[1])}
        for p in parts[2:]:
            k, _, v = p.partition("=")
            d[k] = v
        for k in ("t", "dp", "w", "cpu", "pos", "gw"):
            d[k] = float(d.get(k, 0))
        for k in ("sr", "vd", "img", "ds", "acq", "rel", "shown", "sub", "L", "drop"):
            d[k] = int(d.get(k, -1))
        frames.append(d)
    for d in frames:
        d["code"], d["sum"] = marks.get(d["ds"], (-1, "")) if d["vd"] == 1 else (-1, "")
    return frames


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("log")
    ap.add_argument("--from", dest="start", type=float, default=0)
    ap.add_argument("--to", dest="end", type=float, default=1e18)
    ap.add_argument("-v", action="store_true", help="print every problem frame")
    a = ap.parse_args()

    frames = [f for f in parse(a.log) if a.start <= f["t"] / 1000 <= a.end]
    if not frames:
        print("no frame lines")
        return 2
    drawn = [f for f in frames if f["vd"] == 1]
    coded = sum(1 for f in drawn if f["code"] >= 0)
    use_code = drawn and coded > 0.95 * len(drawn)
    key = (lambda f: f["code"]) if use_code else (lambda f: f["sum"])

    content = {}      # image -> (key, order drawn)
    order = 0
    last_drawn = None
    shown_prev = None  # (key, order)
    problems = collections.Counter()
    notes = []
    run_key, run_len = None, 0
    cadence = collections.Counter()
    skipped = 0
    seen = {}         # key -> order of first draw (checksum mode)

    def flag(kind, f, text):
        problems[kind] += 1
        if a.v or problems[kind] <= 10:
            notes.append("%-8s frame %d t=%.3f s: %s" % (kind, f["n"], f["t"] / 1000, text))

    prev_t = None
    held = 0
    for f in frames:
        if prev_t is not None and f["dp"] > 0:
            gap = (f["t"] - prev_t) / f["dp"]
            if gap > 1.5:
                flag("late", f, "%.0f display frames since the last one" % (gap - 1))
        prev_t = f["t"]
        if f["dp"] > 0 and f["cpu"] > f["dp"]:
            flag("slow", f, "work %.1f ms, period %.1f ms" % (f["cpu"], f["dp"]))
        # Every acquire is drawn; an image is held at most until the next
        # frame (one in flight).
        held += f["acq"] - f["rel"]
        if f["acq"] != f["vd"] or held not in (0, 1):
            flag("stale", f, "acquires %d, releases %d, drawn %d, held %d" % (f["acq"], f["rel"], f["vd"], held))
        if f["vd"] == 1 and use_code and f["code"] < 0:
            content.pop(f["img"], None)  # its checksum line never came (the last frames)
        elif f["vd"] == 1:
            k = key(f)
            if k not in seen:
                seen[k] = order
            if use_code and last_drawn is not None and k < last_drawn:
                flag("reverse", f, "drew %d after %d" % (k, last_drawn))
            if use_code and last_drawn is not None and k > last_drawn + 1:
                skipped += k - last_drawn - 1
            last_drawn = k if use_code else last_drawn
            content[f["img"]] = (k, seen[k])
            order += 1
        if f["sub"] != 1 or f["shown"] not in content:
            continue
        k, o = content[f["shown"]]
        if shown_prev is not None and k != shown_prev[0]:
            older = k < shown_prev[0] if use_code else o < shown_prev[1]
            if older:
                flag("back", f, "shows %s (image %d) after %s" % (k, f["shown"], shown_prev[0]))
        if k == run_key:
            run_len += 1
        else:
            if run_key is not None:
                cadence[run_len] += 1
            run_key, run_len = k, 1
        shown_prev = (k, o)

    dur = (frames[-1]["t"] - frames[0]["t"]) / 1000
    periods = collections.Counter(round(f["dp"], 2) for f in frames)
    rate = 1000 / max(periods, key=periods.get) if periods else 0
    cpu = sorted(f["cpu"] for f in frames)
    print("frames %d over %.1f s, display %.2f Hz, shouldRender off in %d" %
          (len(frames), dur, rate, sum(1 for f in frames if f["sr"] == 0)))
    print("pictures drawn %d (%s), skipped by mpv %d, mpv drops %d" %
          (len(drawn), "frame code" if use_code else "checksum", skipped,
           max(0, frames[-1]["drop"] - max(frames[0]["drop"], 0))))
    print("work per frame median %.2f ms, p99 %.2f ms, max %.2f ms" %
          (cpu[len(cpu) // 2], cpu[int(len(cpu) * 0.99)], cpu[-1]))
    gw = sorted(f["gw"] for f in frames if f["rel"] > 0)
    if gw:
        print("GPU wait before release median %.2f ms, max %.2f ms" % (gw[len(gw) // 2], gw[-1]))
    print("cadence (display frames per picture: count): " +
          ", ".join("%d: %d" % (k, v) for k, v in sorted(cadence.items())))
    for kind in ("back", "stale", "reverse", "late", "slow"):
        print("%-8s %d" % (kind, problems[kind]))
    for n in notes:
        print(n)
    return 1 if problems["back"] or problems["stale"] or problems["reverse"] else 0


if __name__ == "__main__":
    sys.exit(main())
