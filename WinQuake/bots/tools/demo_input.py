# Copyright (C) 2026 the upQuake developers
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation; either version 2 of the License, or (at your option)
# any later version.  It is distributed WITHOUT ANY WARRANTY; see LICENSE.
"""How players press their keys, turn, react and aim: measured from the
commands in QuakeWorld demos, and the same view measures from any NetQuake
demo, people's or the bots'.

    python bots/tools/demo_input.py --data <Id1> --people <demos>
    python bots/tools/demo_input.py --data <Id1> --people <demos> --bots <Id1>/bots/demos
    python bots/tools/demo_input.py ... --json out.json

A subject is one player on one level of one demo:
  qw-own    a QuakeWorld recorder's own commands, as sent at the client's
            frame rate: angles, moves, buttons and impulses.
  qw-net    another player in a QuakeWorld demo: the last command the server
            ran for them, with each packet (angles and moves, no buttons).
  nq        a NetQuake demo's recorder: view angles and velocity at the
            demo's rate (20 a second from a dedicated server, or every
            frame from a bot recorded with -QuakeBotDemoRate=0).

Contact means a living opponent in the packet (so in the potential
visibility set) with a line of sight between them through the world
model's hull 0, as in demo_combat.py. Shots are the weapon sounds QuakeC
plays on the weapon channel. Takeoffs are read from the vertical velocity,
so they work for every subject: QuakeWorld's jump sets it to 270.

The measures, per subject:
  keys      the share of time in each of the nine combinations of the
            forward and side keys, in contact and out; how long a side key
            is held in contact (qw only, as only QuakeWorld sends moves)
  moveangle where the body moves against where the view looks, on the
            ground at speed: a keyboard gives eight directions, which shows
            as the share within 7.5 degrees of a multiple of 45 (a third if
            even)
  strafe    share of grounded strafing time moving toward the nearest visible
            enemy inside each weapon’s preferred range, and seconds sampled. Also how often a
            side change carries the player inward, by prior direction
  jumps     takeoffs a minute in contact and out, the share of time in the
            air, and of takeoffs straight off a landing (a bunny hop)
  view      turning speed, its rest share, and the view's sub-movements:
            runs of yaw speed over 30 deg/s one way, their size, peak speed
            and length; pitch held
  reaction  after an opponent comes into sight (after a second out of it)
            more than 25 degrees off the view: the time to start turning
            toward them, to bring the view within 10 degrees, to fire
  shots     each shot with an opponent in sight: how far off their bearing
            the view was, by weapon; for rockets, the height above the feet
            aimed at
  fire      the recorder's attack presses: how long each is held, by weapon
            (qw-own only)
  switches  weapon impulses a minute, in contact and out (qw-own only)
"""
import argparse, importlib.util, json, math, os, statistics, sys, zipfile
from collections import Counter, defaultdict

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))


def load_module(name, file):
    spec = importlib.util.spec_from_file_location(name, os.path.join(HERE, file))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


qw = load_module("qw_demo", "qw_demo.py")
qd = load_module("quake_demo", "quake_demo.py")
dc = load_module("demo_combat", "demo_combat.py")

EYE = 22.0
FEET = 24.0
MOVE_GAP = 0.1              # a longer gap between samples breaks a run of motion
TURN_THRESHOLD = 30.0       # deg/s: a sub-movement is a run faster than this, one way
REST_TURN = 20.0            # deg/s: slower, the view is at rest
LOST = 1.0                  # out of sight this long, a sighting is a new one
REACT_MIN_ERROR = 25.0      # deg off the view for a sighting to need a turn
REACT_TURN = 60.0           # deg/s toward the opponent: the turn has started
REACT_ON = 10.0             # deg: the view is on the opponent
REACT_WINDOW = 1.5          # s: longer and the reaction isn't measured
AIM_RANGE = 800.0           # rockets further out are lobbed
STEADY_SPEED = 200.0        # u/s on the ground for the direction of motion to be steady
KEY_DEADBAND = 100          # |move| at least this is a key held
GRID = 0.025                # s: every view is resampled to 40 a second

SHOT_SOUNDS = dc.SHOT_SOUNDS
# QuakeWorld's STAT_ACTIVEWEAPON and NetQuake's weapon byte are the item bit.
WEAPON_BITS = {0: "axe", 4096: "axe", 1: "sg", 2: "ssg", 4: "ng", 8: "sng", 16: "gl", 32: "rl", 64: "lg"}
IMPULSE_WEAPONS = {1: "axe", 2: "sg", 3: "ssg", 4: "ng", 5: "sng", 6: "gl", 7: "rl", 8: "lg"}


def wrap(a):
    return (a + 180.0) % 360.0 - 180.0


def point_contents(bsp, p):
    """The world's contents at a point: -3 water, -4 slime, -5 lava."""
    num = bsp.head
    while num >= 0:
        plane, front, back = bsp.nodes[num]
        nx, ny, nz, dist = bsp.planes[plane]
        num = front if nx * p[0] + ny * p[1] + nz * p[2] - dist >= 0 else back
    return bsp.contents[-1 - num]


def bearing(src, dst):
    dx, dy = dst[0] - src[0], dst[1] - src[1]
    return math.degrees(math.atan2(dy, dx))


def pitch_to(src, dst):
    dz = dst[2] - src[2]
    return -math.degrees(math.atan2(dz, math.hypot(dst[0] - src[0], dst[1] - src[1])))


class Track:
    """One subject's samples, oldest first. `target[i]` is the nearest
    opponent in sight at sample i as (id, origin), or None."""

    def __init__(self, kind, label, player, mapname):
        self.kind, self.label, self.player, self.map = kind, label, player, mapname
        self.t, self.yaw, self.pitch = [], [], []
        self.fwd, self.side, self.buttons, self.impulse = [], [], [], []
        self.origin, self.vel, self.alive, self.ground, self.liquid = [], [], [], [], []
        self.weapon = []
        self.owns_rl = []           # the rocket launcher, with rockets for it
        self.target = []
        self.shots = []             # (time, weapon)

    def finish(self):
        self.t = np.asarray(self.t, float)
        self.yaw = np.asarray(self.yaw, float)
        self.pitch = np.asarray(self.pitch, float)
        self.origin = np.asarray(self.origin, float).reshape(-1, 3)
        self.vel = np.asarray(self.vel, float).reshape(-1, 3)
        self.alive = np.asarray(self.alive, bool)
        self.ground = np.asarray(self.ground, bool)
        self.liquid = np.asarray(self.liquid, bool) if len(self.liquid) == len(self.t) else np.zeros(len(self.t), bool)
        self.has_keys = len(self.fwd) == len(self.t) and len(self.t) > 0
        if self.has_keys:
            self.fwd = np.asarray(self.fwd, float)
            self.side = np.asarray(self.side, float)
        self.has_buttons = len(self.buttons) == len(self.t) and len(self.t) > 0
        if self.has_buttons:
            self.buttons = np.asarray(self.buttons, int)
            self.impulse = np.asarray(self.impulse, int)
        self.contact = np.array([x is not None for x in self.target], bool)
        return self


# --- QuakeWorld ------------------------------------------------------------------

def qw_tracks(label, data, load_map):
    d = qw.read(data)
    tracks = []
    starts = [t for t, k, p in d.events if k == "serverdata"]
    for level, (mapname, _name, recorder, spectating) in enumerate(d.levels):
        t0 = starts[level] if level < len(starts) else 0.0
        t1 = starts[level + 1] if level + 1 < len(starts) else float("inf")
        ends = [t for t, k, p in d.events if k in ("intermission", "finale") and t0 <= t < t1]
        if ends:
            t1 = min(t1, ends[0])
        packets = [pk for pk in d.packets if pk.level == level and pk.time < t1]
        if len(packets) < 200 or not mapname:
            continue
        bsp = load_map(mapname)
        if bsp is None:
            continue
        teamplay = d.serverinfo.get("teamplay", "0") not in ("", "0")
        names = {s: qw.plain(d.name(s)) for s in range(qw.MAX_CLIENTS)}
        team = {s: qw.info_value(d.userinfo.get(s, ""), "team") for s in range(qw.MAX_CLIENTS)}
        spectators = {s for s in range(qw.MAX_CLIENTS) if d.is_spectator(s)}
        slots = sorted({s for pk in packets for s in pk.players} - spectators)

        def opponents(a, b):
            if a == b:
                return False
            return not (teamplay and team[a] and team[a] == team[b])

        def living(st):
            return not st.dead and not (st.flags & qw.PF_GIB)

        # Sight between each pair in each packet, worked out once.
        sight = []
        for pk in packets:
            seen = {}
            present = [s for s in pk.players if s in slots and living(pk.players[s])]
            for i, a in enumerate(present):
                for b in present[i + 1:]:
                    if not opponents(a, b):
                        continue
                    oa, ob = pk.players[a].origin, pk.players[b].origin
                    if math.dist(oa, ob) > 3000:
                        continue
                    eye = (oa[0], oa[1], oa[2] + EYE)
                    if bsp.sees(eye, ob):
                        seen.setdefault(a, []).append(b)
                        seen.setdefault(b, []).append(a)
            sight.append(seen)

        def nearest_target(pi, slot):
            pk = packets[pi]
            best, best_d = None, 1e9
            me = pk.players.get(slot)
            if me is None:
                return None
            for b in sight[pi].get(slot, ()):
                o = pk.players[b].origin
                dist = math.dist(me.origin, o)
                if dist < best_d:
                    best, best_d = (b, o), dist
            return best

        # Shots by slot, from the weapon sounds.
        shots = defaultdict(list)
        for t, k, p in d.events:
            if k == "sound" and t0 <= t < t1:
                ent, channel, sound, point = p
                weapon = SHOT_SOUNDS.get(sound)
                if weapon and channel == 1 and 1 <= ent <= qw.MAX_CLIENTS:
                    shots[ent - 1].append((t, weapon))

        times = np.array([pk.time for pk in packets])
        for slot in slots:
            own = slot == recorder and not spectating
            tr = Track("qw-own" if own else "qw-net", label, dc.canonical(names.get(slot, "")) or f"slot{slot}", mapname)
            tr.name = names.get(slot, "")
            tr.shots = shots.get(slot, [])
            if own:
                cmds = [c for c in d.cmds if c.level == level and t0 <= c.time < t1]
                idx = np.searchsorted(times, [c.time for c in cmds], side="right") - 1
                for c, pi in zip(cmds, idx):
                    if pi < 0:
                        continue
                    st = packets[pi].players.get(slot)
                    if st is None:
                        continue
                    tr.t.append(c.time)
                    tr.pitch.append(c.angles[0]); tr.yaw.append(c.angles[1])
                    tr.fwd.append(c.forward); tr.side.append(c.side)
                    tr.buttons.append(c.buttons); tr.impulse.append(c.impulse)
                    tr.origin.append(st.origin); tr.vel.append(st.velocity)
                    alive = living(st) and packets[pi].stats[qw.STAT_HEALTH] > 0
                    tr.alive.append(alive)
                    tr.ground.append(st.velocity[2] == 0)
                    tr.liquid.append(point_contents(bsp, st.origin) in (-3, -4, -5))
                    tr.weapon.append(WEAPON_BITS.get(packets[pi].stats[qw.STAT_ACTIVEWEAPON], "other"))
                    tr.owns_rl.append(bool(packets[pi].stats[qw.STAT_ITEMS] & 32) and packets[pi].stats[qw.STAT_ROCKETS] > 0)
                    tr.target.append(nearest_target(pi, slot) if alive else None)
            else:
                last = None
                for pi, pk in enumerate(packets):
                    st = pk.players.get(slot)
                    if st is None or st.cmd is None:
                        continue
                    when = pk.sent - st.msec * 0.001
                    angles, fwd, side, up, msec = st.cmd[:5]
                    key = (angles, fwd, side, msec)
                    # The same command again, when the packets outpace them.
                    if last is not None and key == last[1] and abs(when - last[0]) < 0.03:
                        continue
                    if tr.t and when <= tr.t[-1]:
                        continue
                    last = (when, key)
                    tr.t.append(when)
                    tr.pitch.append(angles[0]); tr.yaw.append(angles[1])
                    tr.fwd.append(fwd); tr.side.append(side)
                    tr.origin.append(st.origin); tr.vel.append(st.velocity)
                    alive = living(st)
                    tr.alive.append(alive)
                    tr.ground.append(st.velocity[2] == 0)
                    tr.liquid.append(point_contents(bsp, st.origin) in (-3, -4, -5))
                    tr.weapon.append("")
                    tr.target.append(nearest_target(pi, slot) if alive else None)
            if len(tr.t) >= 200:
                tracks.append(tr.finish())
    return tracks


# --- NetQuake ----------------------------------------------------------------------

def nq_tracks(label, data, load_map, kind="nq"):
    demo, segments = qd.read(label, data, quiet=True)
    if demo.maxclients < 2:
        return []
    tracks = []
    for index, ((level, mapname), samples) in enumerate(segments):
        detail = demo.details[index]
        bsp = load_map(mapname) if mapname else None
        if bsp is None or len(samples) < 200:
            continue
        me = detail.viewentity - 1
        names = detail.names
        my_pants = detail.colors.get(me, 0) & 15
        teammates = {s for s, c in detail.colors.items()
                     if s != me and (c & 15) == my_pants and names.get(s, "").strip()}
        team_game = kind != "bot" and bool(teammates) and len([n for n in names.values() if n.strip()]) >= 3

        class View:
            models = detail.models
            def models_by_index(self, i):
                return self.models[i - 1] if 0 < i <= len(self.models) else ""
        view = View()
        tr = Track(kind, label, dc.canonical(names.get(me, "")) or "recorder", mapname)
        tr.team = team_game
        tr.name = qd.plain(names.get(me, ""))
        for i, s in enumerate(samples):
            t, origin, angles, velocity, health, armor, weapon, onground, inwater = s
            items, ammo, weaponframe, frame = detail.own[i]
            alive = health > 0 and frame
            tr.t.append(t)
            tr.pitch.append(angles[0]); tr.yaw.append(angles[1])
            tr.origin.append(origin); tr.vel.append(velocity)
            tr.alive.append(bool(alive))
            tr.ground.append(bool(onground))
            tr.liquid.append(bool(inwater))
            tr.weapon.append(WEAPON_BITS.get(weapon, "other"))
            tr.owns_rl.append(bool(items & 32) and ammo[2] > 0)
            target = None
            if alive:
                eye = (origin[0], origin[1], origin[2] + EYE)
                best_d = 1e9
                for ent, state in detail.others[i].items():
                    if team_game and ent - 1 in teammates:
                        continue
                    if not dc.alive_player(view, state):
                        continue
                    o = state[3]
                    dist = math.dist(origin, o)
                    if dist < best_d and dist < 3000 and bsp.sees(eye, o):
                        target, best_d = (ent - 1, tuple(o)), dist
            tr.target.append(target)
        for si, t, k, p in detail.events:
            if k == "sound":
                ent, channel, sound, point = p
                weapon = SHOT_SOUNDS.get(sound)
                if weapon and ent == detail.viewentity and channel == 1:
                    tr.shots.append((t, weapon))
        tracks.append(tr.finish())
    return tracks


# --- the measures ----------------------------------------------------------------

def q(values, f):
    if not len(values):
        return None
    v = np.sort(np.asarray(values, float))
    return float(v[int(f * (len(v) - 1))])


def runs(mask):
    """(start, end) index pairs of each run of True, end exclusive."""
    m = np.concatenate(([False], np.asarray(mask, bool), [False]))
    edges = np.flatnonzero(m[1:] != m[:-1])
    return list(zip(edges[0::2], edges[1::2]))


# Horizontal ranges from QuakeBotCombatMovement::GetRange at ordinary aggression.
STRAFE_RANGES = {"sg": (160, 360), "rl": (320, 720), "lg": (180, 480)}


def strafe_stats(tr, dt, mask, steady):
    """Project velocity onto the enemy bearing, independent of where the player aims."""
    ids = np.flatnonzero(mask) + 1
    if not len(ids):
        return {}
    delta = np.asarray([tr.target[i][1] for i in ids])[:, :2] - tr.origin[ids, :2]
    distance = np.linalg.norm(delta, axis=1)
    velocity = tr.vel[ids, :2]
    lateral = velocity[:, 0] * delta[:, 1] - velocity[:, 1] * delta[:, 0]
    strafing = np.abs(lateral) > dc.LATERAL_DEADBAND * distance
    toward = (velocity * delta).sum(axis=1) > 0
    weights = dt[ids - 1]
    result = {}

    # Sample 150 ms either side of a reversal, beyond the braking frames.
    # Break on a gap or a different nearest opponent. A cumulative clock
    # stays sorted even when the recording resets its timestamps.
    target = np.asarray([tr.target[i][0] for i in ids])
    segment = np.cumsum(np.r_[True, (np.diff(ids) != 1) | (np.diff(target) != 0)])
    clock = np.cumsum(weights)
    moving = strafing & tr.ground[ids] & (distance >= 160) & (distance < 800)
    side = np.flatnonzero(moving)
    left, right = side[:-1], side[1:]
    turns = (lateral[left] * lateral[right] < 0) & (clock[right] - clock[left] <= .2)
    left, right = left[turns], right[turns]
    before = np.searchsorted(clock, clock[left] - .15, side="right") - 1
    after = np.searchsorted(clock, clock[right] + .15)
    valid = (before >= 0) & (after < len(ids))
    before, after = before[valid], after[valid]
    left, right = left[valid], right[valid]
    valid = ((segment[before] == segment[after]) & moving[before] & moving[after]
             & (lateral[before] * lateral[left] > 0) & (lateral[after] * lateral[right] > 0))
    for prior, name in ((True, "in"), (False, "out")):
        sample = toward[after[valid & (toward[before] == prior)]]
        if len(sample):
            result[f"turns_from_{name}"] = len(sample)
            result[f"toward_after_{name}"] = float(sample.mean())

    if tr.kind == "qw-net":  # other clients lack active weapon stats
        return result
    weapons = np.asarray(tr.weapon)[ids]
    strafing &= steady[ids - 1]
    for weapon, (near, far) in STRAFE_RANGES.items():
        use = strafing & (weapons == weapon) & (distance >= near) & (distance < far)
        seconds = float(weights[use].sum())
        if seconds:
            result[f"strafe_s_{weapon}"] = seconds
            result[f"strafe_toward_{weapon}"] = float(weights[use & toward].sum()) / seconds
    return result


def measure(tr):
    n = len(tr.t)
    dt = np.diff(tr.t)
    ok = (dt > 0) & (dt <= MOVE_GAP) & tr.alive[1:] & tr.alive[:-1]
    # A teleport or respawn moves the view by a setangle: not a turn.
    step = np.linalg.norm(np.diff(tr.origin, axis=0)[:, :2], axis=1)
    ok &= step < 120
    dyaw = wrap(np.diff(tr.yaw))
    dpitch = np.diff(tr.pitch)
    ok &= (np.abs(dyaw) < 120) & (np.abs(dpitch) < 60)
    alive_time = float(np.sum(dt[ok]))
    if alive_time < 120:
        return None
    contact = tr.contact[1:] & ok
    contact_time = float(np.sum(dt[contact]))
    free = ok & ~tr.contact[1:]
    free_time = float(np.sum(dt[free]))
    omega = np.zeros(n - 1)
    omega[ok] = dyaw[ok] / dt[ok]
    speed = np.zeros(n - 1)
    speed[ok] = np.hypot(dyaw[ok], dpitch[ok]) / dt[ok]
    row = {"kind": tr.kind, "player": tr.player, "map": tr.map, "demo": tr.label,
           "alive_s": round(alive_time), "contact_s": round(contact_time),
           "rate": float(np.sum(ok) / alive_time)}

    if hasattr(tr, "team"):
        row["team"] = tr.team

    # View: resampled to one rate for every source, so a client drawing more
    # frames than its mouse reports (QuakeWorld's commands alternate moving
    # and still frames) reads as the turn it is, and 20 a second as near it.
    gt, gyaw, gpitch, gcon, gseg = [], [], [], [], []
    for a, b in runs(ok):
        lo, hi = a, b            # samples a..b, b inclusive: ok[k] joins k and k+1
        if tr.t[hi] - tr.t[lo] < 4 * GRID:
            continue
        grid = np.arange(tr.t[lo], tr.t[hi], GRID)
        uy = np.degrees(np.unwrap(np.radians(tr.yaw[lo:hi + 1])))
        gt.append(grid)
        gyaw.append(np.interp(grid, tr.t[lo:hi + 1], uy))
        gpitch.append(np.interp(grid, tr.t[lo:hi + 1], wrap(tr.pitch[lo:hi + 1])))
        near = np.clip(np.searchsorted(tr.t, grid), lo, hi)
        gcon.append(near)
        gseg.append(np.full(len(grid), len(gseg)))
    if not gt:
        return None
    gt, gyaw, gpitch = np.concatenate(gt), np.concatenate(gyaw), np.concatenate(gpitch)
    gnear, gseg = np.concatenate(gcon), np.concatenate(gseg)
    gcontact = tr.contact[gnear]
    gok = gseg[1:] == gseg[:-1]
    gomega = np.where(gok, np.diff(gyaw) / GRID, 0.0)
    gspeed = np.where(gok, np.hypot(np.diff(gyaw), np.diff(gpitch)) / GRID, 0.0)
    gc = gok & gcontact[1:]
    gf = gok & ~gcontact[1:]

    def view_stats(mask, tag):
        if mask.sum() * GRID < 10:
            return
        s = gspeed[mask]
        row[f"turn_med_{tag}"] = q(s, .5)
        row[f"turn_p90_{tag}"] = q(s, .9)
        row[f"rest_{tag}"] = float(np.mean(s < REST_TURN))
    view_stats(gok, "all")
    view_stats(gc, "contact")
    view_stats(gf, "free")

    # Sub-movements: runs one way faster than the threshold.
    fast = gok & (np.abs(gomega) >= TURN_THRESHOLD)
    sign = np.sign(gomega)
    subs = []
    m = len(gomega)
    i = 0
    while i < m:
        if not fast[i]:
            i += 1
            continue
        j, s0 = i, sign[i]
        while j + 1 < m and fast[j + 1] and sign[j + 1] == s0:
            j += 1
        amp = float(gyaw[j + 1] - gyaw[i])
        dur = (j + 1 - i) * GRID
        peak = float(np.max(np.abs(gomega[i:j + 1])))
        # What came next: a correction is the next run starting within 0.15 s.
        subs.append((abs(amp), dur, peak, bool(gcontact[i + 1]), float(gt[i]), float(np.sign(amp))))
        i = j + 1
    contact_grid = gc.sum() * GRID
    free_grid = gf.sum() * GRID
    for tag, pick, span in (("all", lambda s: True, gok.sum() * GRID), ("contact", lambda s: s[3], contact_grid),
                            ("free", lambda s: not s[3], free_grid)):
        chosen = [s for s in subs if pick(s)]
        if len(chosen) < 20 or span <= 0:
            continue
        amps = [s[0] for s in chosen]
        row[f"subs_per_s_{tag}"] = len(chosen) / span
        row[f"sub_amp_med_{tag}"] = q(amps, .5)
        row[f"sub_amp_p90_{tag}"] = q(amps, .9)
        row[f"sub_small_{tag}"] = sum(1 for a in amps if a < 15) / len(amps)
        row[f"sub_big_{tag}"] = sum(1 for a in amps if a > 60) / len(amps)
        row[f"sub_dur_med_{tag}"] = q([s[1] for s in chosen], .5)
        big = [s for s in chosen if s[0] >= 10]
        if len(big) >= 20:
            la = np.log([s[0] for s in big]); lp = np.log([s[2] for s in big])
            slope, icpt = np.polyfit(la, lp, 1)
            row[f"main_seq_slope_{tag}"] = float(slope)
            row[f"main_seq_peak_at_30_{tag}"] = float(math.exp(icpt + slope * math.log(30)))
            ld = np.log([s[1] for s in big])
            dslope, dicpt = np.polyfit(la, ld, 1)
            row[f"dur_at_30_{tag}"] = float(math.exp(dicpt + dslope * math.log(30)))
        # After a turn of 20 degrees or more: how often another run follows
        # within 0.15 s, and whether it goes back (an overshoot corrected)
        # or on (an undershoot).
        follow = back = 0
        bigturns = [k for k, s in enumerate(subs) if pick(s) and s[0] >= 20]
        for k in bigturns:
            end = subs[k][4] + subs[k][1]
            if k + 1 < len(subs) and subs[k + 1][4] - end <= 0.15 and subs[k + 1][0] >= 1.0:
                follow += 1
                if subs[k + 1][5] != subs[k][5]:
                    back += 1
        if len(bigturns) >= 20:
            row[f"turn_corrected_{tag}"] = follow / len(bigturns)
            row[f"turn_back_{tag}"] = back / max(1, follow)
    row["_subs"] = [s[:4] for s in subs]

    # Pitch.
    if len(gpitch):
        row["pitch_med"] = float(np.median(gpitch))
        row["pitch_p10"] = q(gpitch, .1)
        row["pitch_p90"] = q(gpitch, .9)
        row["pitch_abs_med"] = float(np.median(np.abs(gpitch)))
        row["pitch_zero"] = float(np.mean(np.abs(gpitch) < 0.5))
        pf = gpitch[1:][gf]
        if len(pf) > 100:
            row["pitch_med_free"] = float(np.median(pf))
        pc = gpitch[1:][gc]
        if len(pc) > 100:
            row["pitch_med_contact"] = float(np.median(pc))

    # Where the body moves against where the view looks.
    hv = np.hypot(tr.vel[1:, 0], tr.vel[1:, 1])
    steady = ok & tr.ground[1:] & (hv >= STEADY_SPEED)
    row.update(strafe_stats(tr, dt, contact, steady))
    if steady.sum() > 200:
        ang = wrap(np.degrees(np.arctan2(tr.vel[1:, 1], tr.vel[1:, 0]))[steady] - tr.yaw[1:][steady])
        a = np.abs(ang)
        row["moveangle_ahead"] = float(np.mean(a <= 22.5))
        row["moveangle_diag"] = float(np.mean((a > 22.5) & (a <= 67.5)))
        row["moveangle_side"] = float(np.mean((a > 67.5) & (a <= 112.5)))
        row["moveangle_back"] = float(np.mean(a > 112.5))
        row["_moveangle"] = np.histogram(ang, bins=48, range=(-180, 180))[0].tolist()

    # Keys.
    if tr.has_keys:
        f = np.sign(np.where(np.abs(tr.fwd[1:]) >= KEY_DEADBAND, tr.fwd[1:], 0))
        s = np.sign(np.where(np.abs(tr.side[1:]) >= KEY_DEADBAND, tr.side[1:], 0))
        values = np.concatenate((np.abs(tr.fwd[1:][ok]), np.abs(tr.side[1:][ok])))
        common = Counter(values.astype(int).tolist())
        top = sum(n for v, n in common.most_common(4))
        row["keys_digital"] = top / max(1, len(values))
        for tag, mask in (("contact", contact), ("free", free)):
            w = dt[mask]
            if w.sum() < 10:
                continue
            for fv, fn in ((1, "fwd"), (0, "nofwd"), (-1, "back")):
                for sv, sn in ((1, "right"), (0, "noside"), (-1, "left")):
                    sel = (f[mask] == fv) & (s[mask] == sv)
                    row[f"key_{fn}_{sn}_{tag}"] = float(w[sel].sum() / w.sum())
            sideways = (s[mask] != 0)
            row[f"key_side_{tag}"] = float(w[sideways].sum() / w.sum())
            row[f"key_diag_{tag}"] = float(w[sideways & (f[mask] != 0)].sum() / w.sum())
            row[f"key_none_{tag}"] = float(w[(s[mask] == 0) & (f[mask] == 0)].sum() / w.sum())
        # Side-key holds in contact: each run of one side key.
        holds, gaps, reversals = [], [], 0
        cs = np.where(contact, s, 9)
        k = 0
        while k < len(cs):
            if cs[k] in (1, -1):
                j = k
                while j + 1 < len(cs) and cs[j + 1] == cs[k] and ok[j + 1]:
                    j += 1
                holds.append(float(np.sum(dt[k:j + 1])))
                if j + 1 < len(cs) and cs[j + 1] == -cs[k]:
                    reversals += 1
                k = j + 1
            else:
                k += 1
        if len(holds) >= 20:
            row["side_hold_med"] = q(holds, .5)
            row["side_hold_p10"] = q(holds, .1)
            row["side_hold_p90"] = q(holds, .9)
            row["side_direct_reversal"] = reversals / len(holds)
            row["_holds"] = holds

    # Takeoffs, air, bunny hops.
    vz = tr.vel[:, 2]
    takeoffs = []
    for i in range(1, n):
        if not (ok[i - 1]):
            continue
        if vz[i] >= 200 and vz[i - 1] <= 40 and vz[i] - vz[i - 1] >= 180 and not tr.liquid[i - 1]:
            # Ground time before it: back to the landing.
            g = 0.0
            j = i - 1
            while j > 0 and tr.ground[j] and ok[j - 1]:
                g += tr.t[j] - tr.t[j - 1]
                j -= 1
            launched = vz[i] > 330
            takeoffs.append((tr.t[i], bool(tr.contact[i]), g, launched))
    jumps = [x for x in takeoffs if not x[3]]
    row["jumps_per_min_contact"] = sum(1 for x in jumps if x[1]) / (contact_time / 60) if contact_time > 20 else None
    row["jumps_per_min_free"] = sum(1 for x in jumps if not x[1]) / (free_time / 60) if free_time > 20 else None
    row["launches_per_min"] = sum(1 for x in takeoffs if x[3]) / (alive_time / 60)
    # High launches include enemy knockback. Require a rocket sound from
    # the recorder near takeoff before using one as a rocket jump proxy.
    if tr.kind in ("nq", "bot"):
        rockets = [t for t, weapon in tr.shots if weapon == "rl"]
        row["rocket_launches"] = sum(1 for t, _, _, launched in takeoffs if launched
                                     and any(abs(t - shot) <= .15 for shot in rockets))
        row["jump_count"] = len(jumps)
        row["quick_jumps"] = sum(1 for _, _, ground, _ in jumps if ground <= .05)
    if len(jumps) >= 10:
        row["bunny_share"] = sum(1 for x in jumps if x[2] <= 0.05) / len(jumps)
        row["jump_ground_med"] = q([x[2] for x in jumps], .5)
    air = ok & ~tr.ground[1:] & ~tr.liquid[1:]
    row["air_share"] = float(dt[air].sum() / alive_time)
    if contact_time > 20:
        row["air_share_contact"] = float(dt[air & contact].sum() / contact_time)
    # Air control: side key with the view turning the same way while airborne.
    if tr.has_keys:
        sk = np.sign(np.where(np.abs(tr.side[1:]) >= KEY_DEADBAND, tr.side[1:], 0))
        airborne = air & (np.abs(omega) >= 20)
        if airborne.sum() > 100:
            # Quake's yaw grows to the left and +side is to the right.
            agree = np.mean(np.sign(omega[airborne]) == -sk[airborne])
            row["air_strafe_agree"] = float(agree)
            row["air_side_key"] = float(np.mean(sk[air & ok] != 0))

    # Reactions to a sighting, on the resampled view: the opponent comes into
    # sight after a second out of it, more than 25 degrees off a view that
    # was nearly still (so the turn that follows answers the sighting).
    reacts = []
    last_seen = -1e9
    m = len(gt)
    i = 1
    while i < m:
        if gcontact[i] and gseg[i] == gseg[i - 1]:
            if gt[i] - last_seen >= LOST and not gcontact[i - 1]:
                t0 = gt[i]
                k0 = gnear[i]
                opp = tr.target[k0][1]
                err0 = wrap(bearing(tr.origin[k0], opp) - gyaw[i])
                before = (gseg[max(0, i - 6):i] == gseg[i])
                still = np.all(np.abs(gomega[max(0, i - 6):i - 1][before[:-1]]) < 45.0) if i >= 2 else False
                if abs(err0) >= REACT_MIN_ERROR and still:
                    t_turn = t_on = None
                    k = i
                    while k + 1 < m and gt[k + 1] - t0 <= REACT_WINDOW and gseg[k + 1] == gseg[i]:
                        k += 1
                        kn = gnear[k]
                        tgt = tr.target[kn]
                        if tgt is None:
                            if gt[k] - last_seen > 0.3:
                                break
                            continue
                        last_seen = gt[k]
                        err = wrap(bearing(tr.origin[kn], tgt[1]) - gyaw[k])
                        if t_turn is None and np.sign(gomega[k - 1]) == np.sign(err0) and abs(gomega[k - 1]) >= REACT_TURN:
                            t_turn = gt[k - 1] - t0
                        if abs(err) <= REACT_ON:
                            t_on = gt[k] - t0
                            break
                    t_fire = None
                    for st, w in tr.shots:
                        if t0 <= st <= t0 + REACT_WINDOW:
                            t_fire = st - t0
                            break
                    reacts.append((abs(err0), t_turn, t_on, t_fire))
            last_seen = gt[i]
        elif gcontact[i]:
            last_seen = gt[i]
        i += 1
    turned = [r[1] for r in reacts if r[1] is not None]
    on = [r[2] for r in reacts if r[2] is not None]
    fired = [r[3] for r in reacts if r[3] is not None]
    row["sightings"] = len(reacts)
    if len(turned) >= 5:
        row["react_turn_med"] = q(turned, .5)
        row["react_turn_p10"] = q(turned, .1)
    if len(on) >= 5:
        row["react_on_med"] = q(on, .5)
    if reacts:
        row["react_on_share"] = len(on) / len(reacts)
    if len(fired) >= 5:
        row["react_fire_med"] = q(fired, .5)
    row["_reacts"] = reacts

    # Weapon changes while alive, whatever made them (a key, a pickup).
    changes = 0
    for k in range(1, n):
        if tr.alive[k] and tr.alive[k - 1] and tr.weapon[k] and tr.weapon[k - 1] and tr.weapon[k] != tr.weapon[k - 1]:
            changes += 1
    if any(tr.weapon):
        row["weapon_changes_per_min"] = changes / (alive_time / 60)

    # Shots with an opponent in sight: how far off the view was.
    by_weapon = defaultdict(list)
    heights = []
    idx = np.searchsorted(tr.t, [s[0] for s in tr.shots], side="right") - 1
    blind = 0
    for (st, w), i in zip(tr.shots, idx):
        if i < 0 or i >= n or not tr.alive[i]:
            continue
        tgt = tr.target[i]
        if tgt is None:
            if w in ("rl", "gl"):
                blind += 1
            continue
        o = tr.origin[i]
        err = wrap(bearing(o, tgt[1]) - tr.yaw[i])
        by_weapon[w].append(abs(err))
        if w == "rl":
            eye = (o[0], o[1], o[2] + EYE)
            flat = math.hypot(tgt[1][0] - eye[0], tgt[1][1] - eye[1])
            if 64 < flat <= AIM_RANGE:
                aim_z = eye[2] - flat * math.tan(math.radians(tr.pitch[i]))
                heights.append(aim_z - (tgt[1][2] - FEET))
    for w, errs in by_weapon.items():
        if len(errs) >= 15:
            row[f"shot_err_{w}"] = q(errs, .5)
            row[f"shot_err_p90_{w}"] = q(errs, .9)
    if len(heights) >= 15:
        row["rl_height"] = q(heights, .5)
    rl = sum(1 for s in tr.shots if s[1] in ("rl", "gl"))
    if rl >= 20:
        row["blind_share"] = blind / rl
    # Rates count only shots inside sampled time: another player is sampled
    # only while in the recorder's view, but heard further.
    sampled = [s_ for s_, i in zip(tr.shots, idx) if 0 <= i < n - 1 and ok[i]]
    row["rockets_per_min"] = sum(1 for s_ in sampled if s_[1] == "rl") / (alive_time / 60)
    row["shots_per_min"] = len(sampled) / (alive_time / 60)
    # The rocket launcher in hand: how much of the time, and the rockets a
    # minute then, with an opponent in sight and without. A player who has
    # it fires it as often as one who hasn't can't, so the rate by itself
    # says as much about the map's pickups as about the player.
    if any(tr.weapon) and len(tr.weapon) == n:
        held = np.array([w == "rl" for w in tr.weapon[1:]], bool) & ok
        held_time = float(np.sum(dt[held]))
        row["rl_held_share"] = held_time / alive_time
        if len(tr.owns_rl) == n:
            owned = np.asarray(tr.owns_rl[1:], bool) & ok
            owned_time = float(np.sum(dt[owned]))
            row["rl_owned_share"] = owned_time / alive_time
            if owned_time >= 60:
                # In hand when it could be, out of a fight and in one.
                row["rl_held_owned_free"] = float(np.sum(dt[held & owned & ~tr.contact[1:]])) / max(1e-9, float(np.sum(dt[owned & ~tr.contact[1:]])))
                row["rl_held_owned_contact"] = float(np.sum(dt[held & owned & tr.contact[1:]])) / max(1e-9, float(np.sum(dt[owned & tr.contact[1:]])))
        if held_time >= 60:
            in_hand = [s_ for s_, i in zip(tr.shots, idx) if s_[1] == "rl" and 0 <= i < n - 1 and held[i]]
            seen = held & tr.contact[1:]
            seen_time, unseen_time = float(np.sum(dt[seen])), float(np.sum(dt[held & ~tr.contact[1:]]))
            row["rl_rate_held"] = len(in_hand) / (held_time / 60)
            if seen_time >= 20:
                row["rl_rate_seen"] = sum(1 for s_, i in zip(tr.shots, idx)
                                          if s_[1] == "rl" and 0 <= i < n - 1 and seen[i]) / (seen_time / 60)
            if unseen_time >= 20:
                row["rl_rate_unseen"] = sum(1 for s_, i in zip(tr.shots, idx)
                                            if s_[1] == "rl" and 0 <= i < n - 1 and held[i] and not tr.contact[i + 1]) / (unseen_time / 60)

    # The fire button and weapon switches, from a recorder's own commands.
    if tr.has_buttons:
        att = (tr.buttons & 1).astype(bool)
        presses = []
        for a, b in runs(att):
            if a == 0 or not tr.alive[a]:
                continue
            dur = float(tr.t[min(b, n - 1)] - tr.t[a])
            presses.append((dur, tr.weapon[a], bool(tr.contact[a])))
        for w in ("rl", "lg", "ssg", "sng", "gl", "sg", "ng"):
            durs = [p[0] for p in presses if p[1] == w]
            if len(durs) >= 15:
                row[f"press_med_{w}"] = q(durs, .5)
                row[f"press_p90_{w}"] = q(durs, .9)
        if presses:
            row["presses_per_min"] = len(presses) / (alive_time / 60)
            row["press_free_share"] = sum(1 for p in presses if not p[2]) / len(presses)
        held = att[1:] & ok
        if contact_time > 20:
            row["fire_held_contact"] = float(dt[held & contact].sum() / contact_time)
        row["fire_held_free"] = float(dt[held & free].sum() / max(free_time, 1))
        jump_btn = ((tr.buttons & 2) > 0)
        jp = [float(tr.t[min(b, n - 1)] - tr.t[a]) for a, b in runs(jump_btn) if a > 0]
        if len(jp) >= 10:
            row["jump_press_med"] = q(jp, .5)
        sw = [(tr.t[i], int(tr.impulse[i]), bool(tr.contact[i])) for i in range(n)
              if tr.impulse[i] in IMPULSE_WEAPONS or tr.impulse[i] in (10, 12)]
        # A held key repeats an impulse no more than the client's frames.
        distinct = []
        for s_ in sw:
            if not distinct or s_[1] != distinct[-1][1] or s_[0] - distinct[-1][0] > 0.2:
                distinct.append(s_)
        # Many bind a weapon's impulse to its fire key, so an impulse is not
        # a switch: weapon_changes_per_min counts those.
        row["impulses_per_min"] = len(distinct) / (alive_time / 60)
        row["impulse_targets"] = dict(Counter(IMPULSE_WEAPONS.get(s_[1], "cycle") for s_ in distinct))
    return row


# --- running it --------------------------------------------------------------------

def demo_files(paths, exts):
    for path in paths:
        if os.path.isdir(path):
            for root, dirs, files in os.walk(path):
                dirs.sort()
                for name in sorted(files):
                    if name.lower().endswith(exts + (".zip",)):
                        yield from demo_files([os.path.join(root, name)], exts)
        elif path.lower().endswith(".zip"):
            try:
                with zipfile.ZipFile(path) as zf:
                    for member in zf.namelist():
                        if member.lower().endswith(exts):
                            yield f"{os.path.basename(path)}|{member}", path, member
            except zipfile.BadZipFile:
                continue
        elif path.lower().endswith(exts):
            yield os.path.basename(path), path, None


def read_bytes(path, member):
    if member is None:
        with open(path, "rb") as f:
            return f.read()
    with zipfile.ZipFile(path) as zf:
        return zf.read(member)


_load_map = None


def work(job):
    """One demo's rows (a process of the pool)."""
    global _load_map
    label, path, member, kind, data_dir = job
    if _load_map is None:
        _load_map = dc.map_loader(data_dir)
    try:
        data = read_bytes(path, member)
        if label.lower().endswith(".qwd"):
            tracks = qw_tracks(label, data, _load_map)
        else:
            tracks = nq_tracks(label, data, _load_map, kind)
    except Exception as exc:
        return label, [], f"{type(exc).__name__}: {exc}"
    rows = []
    for tr in tracks:
        try:
            row = measure(tr)
        except Exception as exc:
            return label, rows, f"measure {tr.player}: {type(exc).__name__}: {exc}"
        if row:
            rows.append(row)
    return label, rows, ""


def unique_jobs(paths, kind, data_dir, exts):
    import hashlib
    seen, jobs = set(), []
    for label, path, member in demo_files(paths, exts):
        try:
            data = read_bytes(path, member)
        except Exception:
            continue
        digest = hashlib.sha1(data).hexdigest()
        if digest in seen:
            continue                       # the same demo loose and in its zip
        seen.add(digest)
        jobs.append((label, path, member, kind, data_dir))
    return jobs


SUMMARY = [
    ("view", ["turn_med_free", "turn_med_contact", "turn_p90_contact", "rest_free", "rest_contact",
              "subs_per_s_free", "subs_per_s_contact", "sub_amp_med_free", "sub_amp_med_contact",
              "sub_small_free", "sub_big_free", "sub_small_contact", "sub_big_contact",
              "sub_dur_med_contact", "main_seq_slope_all", "main_seq_peak_at_30_all", "dur_at_30_all",
              "turn_corrected_all", "turn_back_all", "turn_corrected_contact", "turn_back_contact",
              "pitch_med", "pitch_abs_med", "pitch_zero", "pitch_p10", "pitch_p90", "pitch_med_free",
              "pitch_med_contact"]),
    ("move", ["moveangle_ahead", "moveangle_diag", "moveangle_side", "moveangle_back",
              "keys_digital", "key_side_contact", "key_diag_contact", "key_none_contact",
              "key_nofwd_right_contact", "key_fwd_right_contact", "key_back_right_contact", "key_fwd_noside_contact",
              "key_back_noside_contact", "key_side_free", "key_diag_free", "key_fwd_noside_free", "key_none_free",
              "side_hold_med", "side_hold_p10", "side_hold_p90", "side_direct_reversal"]),
    ("strafe", [f"strafe_{metric}_{w}" for w in STRAFE_RANGES for metric in ("s", "toward")]),
    ("reversals", ["turns_from_in", "toward_after_in", "turns_from_out", "toward_after_out"]),
    ("jump", ["jumps_per_min_contact", "jumps_per_min_free", "launches_per_min", "bunny_share", "jump_ground_med",
              "air_share", "air_share_contact", "air_strafe_agree", "air_side_key", "jump_press_med"]),
    ("react", ["sightings", "react_turn_med", "react_turn_p10", "react_on_med", "react_on_share", "react_fire_med"]),
    ("shots", ["shots_per_min", "rockets_per_min", "rl_owned_share", "rl_held_share", "rl_held_owned_free",
               "rl_held_owned_contact", "rl_rate_held", "rl_rate_seen", "rl_rate_unseen",
               "blind_share", "shot_err_rl", "shot_err_p90_rl", "shot_err_lg",
               "shot_err_p90_lg", "shot_err_ssg", "shot_err_sng", "shot_err_gl", "rl_height"]),
    ("fire", ["presses_per_min", "press_med_rl", "press_p90_rl", "press_med_lg", "press_med_ssg", "press_med_sng",
              "press_med_gl", "fire_held_contact", "fire_held_free", "press_free_share",
              "impulses_per_min", "weapon_changes_per_min"]),
]


def summarize(groups, out):
    """Per measure, each group's median over its subjects and p10..p90."""
    names = list(groups)
    head = f"  {'measure':26s}" + "".join(f" {n[:22]:>24s}" for n in names)
    for section, measures in SUMMARY:
        print(f"\n{section}:", file=out)
        print(head, file=out)
        for m in measures:
            cells = []
            for n in names:
                vals = [r[m] for r in groups[n] if r.get(m) is not None]
                if not vals:
                    cells.append(f" {'-':>24s}")
                    continue
                cells.append(f" {q(vals, .5):8.3g} [{q(vals, .1):6.3g},{q(vals, .9):6.3g}]".rjust(25)[:25])
            print(f"  {m:26s}" + "".join(cells), file=out)
    counts = {n: (len(rs), sum(r["alive_s"] for r in rs) / 3600) for n, rs in groups.items()}
    print("\nsubjects (hours alive): " + ", ".join(f"{n} {c} ({h:.1f} h)" for n, (c, h) in counts.items()), file=out)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--data", default=dc.DATA, help="the Id1 folder holding the PAK files")
    ap.add_argument("--people", default=dc.DEMOS, help="people's demos (.qwd and .dem, loose or in zips)")
    ap.add_argument("--bots", nargs="*", default=[], help="bots' demos, from -QuakeBotDemos")
    ap.add_argument("--json", help="write every subject's row here")
    ap.add_argument("--jobs", type=int, default=max(1, (os.cpu_count() or 2) - 2))
    ap.add_argument("--only", choices=("qw", "nq", "bots"), help="read only these")
    args = ap.parse_args()
    jobs = []
    if args.only in (None, "qw"):
        jobs += unique_jobs([args.people], "qw", args.data, (".qwd",))
    if args.only in (None, "nq"):
        jobs += unique_jobs([args.people], "nq", args.data, (".dem",))
    if args.bots and args.only in (None, "bots"):
        jobs += unique_jobs(args.bots, "bot", args.data, (".dem",))
    rows, problems = [], []
    if args.jobs > 1:
        import multiprocessing
        with multiprocessing.Pool(args.jobs) as pool:
            results = pool.imap_unordered(work, jobs)
            for label, rs, err in results:
                rows.extend(rs)
                if err:
                    problems.append((label, err))
    else:
        for job in jobs:
            label, rs, err = work(job)
            rows.extend(rs)
            if err:
                problems.append((label, err))
    groups = {}
    for kind, title in (("qw-own", "people, own commands"), ("qw-net", "people, as sent to others"),
                        ("nq", "people, NetQuake"), ("bot", "bots")):
        rs = [r for r in rows if r["kind"] == kind]
        if rs:
            groups[title] = rs
    summarize(groups, sys.stdout)
    if problems:
        print("\nnot read:")
        for label, err in problems:
            print(f"  {label}: {err[:100]}")
    if args.json:
        os.makedirs(os.path.dirname(os.path.abspath(args.json)) or ".", exist_ok=True)
        with open(args.json, "w", encoding="utf-8") as f:
            json.dump(rows, f)
        print(f"\nwrote {args.json}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
