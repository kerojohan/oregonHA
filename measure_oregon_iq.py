#!/usr/bin/env python3
import argparse
import json
import numpy as np

FS = 250000


def load_amp(path):
    raw = np.fromfile(path, dtype=np.uint8)
    raw = raw[: raw.size // 2 * 2]
    iq = raw.reshape(-1, 2).astype(np.float32) - 127.5
    return np.convolve(np.hypot(iq[:, 0], iq[:, 1]), np.ones(5) / 5, "same")


def extract_groups(a, threshold, min_pulses=100):
    on = a > threshold
    edges = np.flatnonzero(np.diff(np.r_[False, on, False].astype(np.int8)))
    runs = [(int(s), int(e)) for s, e in zip(edges[0::2], edges[1::2]) if e - s >= 20]
    merged = []
    for s, e in runs:
        if merged and s - merged[-1][1] <= 20:
            merged[-1] = (merged[-1][0], e)
        else:
            merged.append((s, e))
    groups = []
    cur = []
    last = None
    for s, e in merged:
        if last is None or s - last <= 5000:
            cur.append((s, e))
        else:
            if len(cur) >= min_pulses:
                groups.append(cur)
            cur = [(s, e)]
        last = e
    if len(cur) >= min_pulses:
        groups.append(cur)
    return groups


def choose_groups(a):
    thresholds = [3, 5, 7, 9, 11, 13, 15, 20, 30, 50, 70, 90, 110, 130, 140, 150, 160]
    best = []
    best_th = None
    for th in thresholds:
        groups = extract_groups(a, th)
        selected = [g for g in groups if 300 < (g[-1][1] - g[0][0]) * 1000 / FS < 360]
        if len(selected) > len(best):
            best = selected
            best_th = th
    return best, best_th


def measure(path):
    a = load_amp(path)
    groups, th = choose_groups(a)
    pulses = []
    gaps = []
    repeat_gaps = []
    starts = []
    durations = []
    counts = []
    for g in groups:
        starts.append(g[0][0] / FS)
        durations.append((g[-1][1] - g[0][0]) * 1000 / FS)
        counts.append(len(g))
        pulses.extend((e - s) * 1_000_000 / FS for s, e in g)
        gs = [(g[i + 1][0] - g[i][1]) * 1_000_000 / FS for i in range(len(g) - 1)]
        gaps.extend(gs)
        repeat_gaps.extend(x for x in gs if x > 5000)
    p = np.array(pulses)
    g = np.array(gaps)
    r = np.array(repeat_gaps)
    def med(x):
        return None if len(x) == 0 else float(np.median(x))
    return {
        "threshold": th,
        "groups": len(groups),
        "starts": [round(x, 3) for x in starts],
        "duration_ms": med(np.array(durations)),
        "pulse_count": med(np.array(counts)),
        "hs": med(p[p < 750]),
        "hl": med(p[(p >= 750) & (p < 1500)]),
        "ls": med(g[g < 750]),
        "ll": med(g[(g >= 750) & (g < 1500)]),
        "rg": med(r),
    }


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("path")
    args = ap.parse_args()
    print(json.dumps(measure(args.path), sort_keys=True))


if __name__ == "__main__":
    main()
