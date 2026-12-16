# Copyright (C) 2026 the upQuake developers
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation; either version 2 of the License, or (at your option)
# any later version.  It is distributed WITHOUT ANY WARRANTY; see LICENSE.
"""Lives and the rocket launcher, and where rockets are aimed, for the same
subjects as demo_input.py: QuakeWorld recorders from their own commands,
NetQuake recorders, people's and bots'.

    python bots/tools/demo_launcher.py --data <Id1> --people <demos> --bots <bot demos>

QuakeWorld demos are split by the server's deathmatch mode, read from the
fullserverinfo the server sends on connecting: under deathmatch 1 a weapon
taken is gone for 30 seconds, under 3 it stays where it is. Bots play 1.

Lives: one runs from a respawn to a death, both within the demo, at least a
second long. A NetQuake message with no client data in it (a print, a
sound) carries no fresh health and demo_input.py marks it not alive; here
gaps under half a second, shorter than any death, are bridged. Owning the
launcher means having it with rockets for it. For each group: the median
life; the share of lives in which the player gets the launcher, and how
soon after the respawn (lives that start with it left out); how much of the
rest of the life they keep it; the share of all time alive spent in lives
in which they got it; and the share owned.

Rockets: each rocket fired with an opponent in sight 64 to 800 units off,
as in demo_input.py: the height above the opponent's feet the view was
aimed at, where it passes over them. The opponent counts as on the floor
when a point 2 units under its hull, at the centre or a corner, is solid.
Medians over rockets, not players.
"""
import argparse, hashlib, math, os, re, sys
from collections import defaultdict

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import demo_input as di  # noqa: E402

BRIDGE = 0.5            # s: a shorter gap in being alive is no death
FLOOR_PROBE = 2.0       # units under the hull
SOLID = -2


def deathmatch_mode(raw):
    m = re.search(rb'fullserverinfo "([^"]*)"', raw)
    if not m:
        return "?"
    fields = m.group(1).decode("latin-1").split("\\")
    return dict(zip(fields[1::2], fields[2::2])).get("deathmatch", "?")


def on_floor(bsp, origin):
    z = origin[2] - di.FEET - FLOOR_PROBE
    return any(di.point_contents(bsp, (origin[0] + dx, origin[1] + dy, z)) == SOLID
               for dx, dy in ((0, 0), (15, 15), (15, -15), (-15, 15), (-15, -15)))


def lives(tr):
    n = len(tr.t)
    alive = list(tr.alive)
    last = None
    for k in range(n):
        if alive[k]:
            if last is not None and last < k - 1 and tr.t[k] - tr.t[last] < BRIDGE:
                for m in range(last + 1, k):
                    alive[m] = True
            last = k
    out, i = [], 0
    while i < n:
        if not alive[i]:
            i += 1
            continue
        j = i
        while j < n and alive[j]:
            j += 1
        if i > 0 and j < n and tr.t[j - 1] - tr.t[i] >= 1.0:
            start, length = tr.t[i], tr.t[j - 1] - tr.t[i]
            got = next((tr.t[k] - start for k in range(i, j) if tr.owns_rl[k]), None)
            owned = sum(tr.t[k + 1] - tr.t[k] for k in range(i, j - 1) if tr.owns_rl[k])
            out.append((length, bool(tr.owns_rl[i]), got, owned))
        i = j
    return out


def rocket_heights(tr, bsp):
    import numpy as np
    out = []
    idx = np.searchsorted(tr.t, [s[0] for s in tr.shots], side="right") - 1
    for (st, w), i in zip(tr.shots, idx):
        if w != "rl" or i < 0 or i >= len(tr.t) or not tr.alive[i] or tr.target[i] is None:
            continue
        o, p = tr.origin[i], tr.target[i][1]
        eye_z = o[2] + di.EYE
        flat = math.hypot(p[0] - o[0], p[1] - o[1])
        if 64 < flat <= di.AIM_RANGE:
            aim_z = eye_z - flat * math.tan(math.radians(tr.pitch[i]))
            out.append((aim_z - (p[2] - di.FEET), on_floor(bsp, p)))
    return out


_load = None


def work(job):
    global _load
    label, path, member, kind, data_dir = job
    if _load is None:
        _load = di.dc.map_loader(data_dir)
    try:
        raw = di.read_bytes(path, member)
        if label.lower().endswith(".qwd"):
            tracks, group = di.qw_tracks(label, raw, _load), "qw dm" + deathmatch_mode(raw)
        else:
            tracks, group = di.nq_tracks(label, raw, _load, kind), "bots" if kind == "bot" else "nq"
    except Exception as exc:
        return label, None, [], [], f"{type(exc).__name__}: {exc}"
    all_lives, heights = [], []
    for tr in tracks:
        if tr.kind == "qw-net" or len(tr.owns_rl) != len(tr.t) or not len(tr.t):
            continue
        all_lives += lives(tr)
        heights += rocket_heights(tr, _load(tr.map))
    return label, group, all_lives, heights, ""


def q(values, f):
    v = sorted(values)
    return v[min(len(v) - 1, int(f * len(v)))] if v else float("nan")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--data", default=di.dc.DATA, help="the Id1 folder holding the PAK files")
    ap.add_argument("--people", default=di.dc.DEMOS, help="people's demos (.qwd and .dem, loose or in zips)")
    ap.add_argument("--bots", nargs="*", default=[], help="bots' demos, from -QuakeBotDemos")
    ap.add_argument("--jobs", type=int, default=max(1, (os.cpu_count() or 2) - 2))
    args = ap.parse_args()
    jobs = di.unique_jobs([args.people], "qw", args.data, (".qwd",))
    jobs += di.unique_jobs([args.people], "nq", args.data, (".dem",))
    if args.bots:
        jobs += di.unique_jobs(args.bots, "bot", args.data, (".dem",))
    by_lives, by_heights, problems = defaultdict(list), defaultdict(list), []
    import multiprocessing
    with multiprocessing.Pool(args.jobs) as pool:
        for label, group, ls, hs, err in pool.imap_unordered(work, jobs):
            if err:
                problems.append((label, err))
                continue
            by_lives[group] += ls
            by_heights[group] += hs

    print("lives:")
    print(f"  {'group':8} {'lives':>6} {'life med':>9} {'got it':>7} {'pickup med':>11} {'kept':>6} "
          f"{'in lives with it':>17} {'owned':>6}")
    for group in sorted(by_lives):
        ls = by_lives[group]
        if not ls:
            continue
        total = sum(x[0] for x in ls)
        with_it = [x for x in ls if x[2] is not None]
        pickups = [x[2] for x in with_it if not x[1]]
        kept = sum(x[3] for x in with_it) / max(1e-9, sum(x[0] - x[2] for x in with_it))
        print(f"  {group:8} {len(ls):6d} {q([x[0] for x in ls], .5):8.1f}s {len(with_it) / len(ls):7.2f} "
              f"{q(pickups, .5):10.1f}s {kept:6.2f} {sum(x[0] for x in with_it) / total:17.2f} "
              f"{sum(x[3] for x in ls) / total:6.2f}")

    print("\nrocket aim height above the opponent's feet, medians over rockets [p25, p75]:")
    print(f"  {'group':8} {'rockets':>8} {'in the air':>11} {'on the floor':>22} {'in the air':>22}")
    for group in sorted(by_heights):
        hs = by_heights[group]
        if not hs:
            continue
        floor = [h for h, f in hs if f]
        air = [h for h, f in hs if not f]
        print(f"  {group:8} {len(hs):8d} {len(air) / len(hs):11.2f} "
              f"{q(floor, .5):6.1f} [{q(floor, .25):6.1f},{q(floor, .75):6.1f}] "
              f"{q(air, .5):6.1f} [{q(air, .25):6.1f},{q(air, .75):6.1f}]")
    if problems:
        print("\nnot read:")
        for label, err in problems:
            print(f"  {label}: {err[:100]}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
