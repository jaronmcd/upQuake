# Copyright (C) 2026 the upQuake developers
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation; either version 2 of the License, or (at your option)
# any later version.  It is distributed WITHOUT ANY WARRANTY; see LICENSE.
"""Read a NetQuake protocol-15 Quake demo and report how its player moved.

    python bots/tools/quake_demo.py --pak <quake>/Id1/PAK0.PAK --list
    python bots/tools/quake_demo.py --pak <quake>/Id1/PAK0.PAK demo1.dem demo2.dem
    python bots/tools/quake_demo.py <demos>/match.dem --csv match.csv
    python bots/tools/quake_demo.py <demos>/archive.zip

A demo records one player's view. The table gives how widely he ranged over
the map: the cells (128 units square) he went through for each thousand units
he walked, the share of his time in his five most-visited cells, and his
speed. --csv writes his path, a row a sample, its frame counted at 72 a
second. A bot's demo (-QuakeBotDemos) reads as a person's does. Demos, and
the zips they come in (read here without unpacking), are the player's own
input, like the rest of his Quake data: don't add them to the repository.

Two limits to know before comparing people with bots. id's three demos in
PAK0 are single-player, so they describe clearing a level rather than going
round a deathmatch map for items. And a demo samples at the server's rate:
20 a second from a dedicated server, about 13 from a listen server, where the
bots decide 72 times a second. That's harmless for cells per thousand units,
as a sample moves far less than a cell, but it misses brief returns to a cell.

Once the level ends (intermission or finale) the player no longer plays, so
nothing after it is a sample, until the next level's serverinfo.

Field layouts are transcribed from id's WinQuake source: cl_parse.c
(CL_ParseServerMessage, CL_ParseUpdate, CL_ParseBaseline, CL_ParseClientdata,
CL_ParseServerInfo), cl_tent.c (CL_ParseTEnt, CL_ParseBeam), view.c
(V_ParseDamage), r_part.c (R_ParseParticleEffect) and protocol.h. The stream
carries no per-message length, so one wrong field size desyncs the rest of the
demo while still producing plausible-looking numbers. The reader therefore
requires every message to be consumed to the exact byte, and refuses a
protocol it does not recognise rather than guessing.
"""

import argparse
import glob
import math
import os
import struct
import sys
import zipfile
from collections import Counter

PROTOCOL = 15
CELL = 128.0

U_MOREBITS, U_ORIGIN1, U_ORIGIN2, U_ORIGIN3 = 1, 2, 4, 8
U_ANGLE2, U_NOLERP, U_FRAME, U_SIGNAL = 16, 32, 64, 128
U_ANGLE1, U_ANGLE3, U_MODEL, U_COLORMAP = 256, 512, 1024, 2048
U_SKIN, U_EFFECTS, U_LONGENTITY = 4096, 8192, 16384

SU_VIEWHEIGHT, SU_IDEALPITCH = 1, 2
SU_PUNCH1, SU_VELOCITY1 = 4, 32
SU_ITEMS, SU_ONGROUND, SU_INWATER = 512, 1024, 2048
SU_WEAPONFRAME, SU_ARMOR, SU_WEAPON = 4096, 8192, 16384

SND_VOLUME, SND_ATTENUATION, SND_LOOPING = 1, 2, 4

# Quake's console font below 32, as the community's readable-text tables give
# it: brackets, gold digits and dots. A byte of 128 or more is the same glyph in
# the other colour, which is how players wrote their names in gold.
LOW_GLYPHS = ("\0####.####\n# >..[]0123456789.<=>")


def plain(text):
    """A Quake string as readable text, for names written in Quake's gold."""
    out = []
    for c in text:
        code = ord(c) & 127
        out.append(LOW_GLYPHS[code] if code < 32 else chr(code))
    return "".join(out).replace("\0", "").replace("#", "")


class Reader:
    def __init__(self, data):
        self.d, self.p = data, 0

    def left(self):
        return len(self.d) - self.p

    def byte(self):
        v = self.d[self.p]; self.p += 1; return v

    def char(self):
        v = struct.unpack_from("<b", self.d, self.p)[0]; self.p += 1; return v

    def short(self):
        v = struct.unpack_from("<h", self.d, self.p)[0]; self.p += 2; return v

    def long(self):
        v = struct.unpack_from("<i", self.d, self.p)[0]; self.p += 4; return v

    def float(self):
        v = struct.unpack_from("<f", self.d, self.p)[0]; self.p += 4; return v

    def coord(self):
        return self.short() / 8.0

    def angle(self):
        return self.char() * (360.0 / 256.0)

    def string(self):
        start = self.p
        while self.p < len(self.d) and self.d[self.p] != 0:
            self.p += 1
        s = self.d[start:self.p].decode("latin-1")
        self.p += 1
        return s


class Demo:
    def __init__(self):
        self.baselines = {}
        self.origins = {}
        self.viewentity = 0
        self.time = 0.0
        self.velocity = [0.0, 0.0, 0.0]
        self.onground = False
        self.inwater = False
        self.health = 0
        self.armor = 0
        self.weapon = 0
        self.level = ""
        self.map = ""
        self.worldmodel = ""
        self.maxclients = 0
        self.restarted = False
        self.intermission = False     # the level is over: nobody plays until the next
        # What the combat measures need beyond the recorder's own movement.
        # None of it changes the samples, whose nine fields other tools unpack.
        self.models = []              # precache, index 1 first
        self.sounds = []
        self.names = {}               # client slot -> name as sent
        self.frags = {}
        self.colors = {}              # client slot -> shirt << 4 | pants
        self.items = 0
        self.ammo = (0, 0, 0, 0)      # shells, nails, rockets, cells
        self.weaponframe = 0
        self.states = {}              # entity -> (model, frame, effects, origin, angles)
        self.updated = set()          # entities sent in the current message
        self.frame = False            # the message carried the recorder's client data
        self.events = []              # (time, kind, payload) since the last take_events
        self.print_line = ""

    def emit(self, kind, payload):
        self.events.append((self.time, kind, payload))

    def take_events(self):
        events, self.events = self.events, []
        return events

    def baseline(self, r, entity):
        model, frame, colormap, skin = r.byte(), r.byte(), r.byte(), r.byte()
        origin, angles = [0.0] * 3, [0.0] * 3
        for i in range(3):
            origin[i] = r.coord()
            angles[i] = r.angle()
        if entity >= 0:
            self.baselines[entity] = (model, frame, colormap, skin, origin, angles)
            self.origins.setdefault(entity, list(origin))

    def update(self, r, bits):
        if bits & U_MOREBITS:
            bits |= r.byte() << 8
        num = r.short() if bits & U_LONGENTITY else r.byte()
        base = self.baselines.get(num)
        # A field the update leaves out takes its baseline value, as
        # CL_ParseUpdate does, not the value from the previous update.
        model = r.byte() if bits & U_MODEL else (base[0] if base else 0)
        frame = r.byte() if bits & U_FRAME else (base[1] if base else 0)
        if bits & U_COLORMAP: r.byte()
        if bits & U_SKIN: r.byte()
        effects = r.byte() if bits & U_EFFECTS else 0
        # One axis at a time, origin then angle. Getting this interleaving
        # wrong desyncs every message after it.
        origin = list(self.origins.get(num) or (base[4] if base else [0.0] * 3))
        angles = list(base[5]) if base else [0.0] * 3
        for axis, obit, abit in ((0, U_ORIGIN1, U_ANGLE1),
                                 (1, U_ORIGIN2, U_ANGLE2),
                                 (2, U_ORIGIN3, U_ANGLE3)):
            if bits & obit:
                origin[axis] = r.coord()
            elif base:
                origin[axis] = base[4][axis]
            if bits & abit:
                angles[axis] = r.angle()
        self.origins[num] = origin
        self.states[num] = (model, frame, effects, origin, angles)
        self.updated.add(num)

    def clientdata(self, r, bits):
        if bits & SU_VIEWHEIGHT: r.char()
        if bits & SU_IDEALPITCH: r.char()
        for i in range(3):
            if bits & (SU_PUNCH1 << i): r.char()
            if bits & (SU_VELOCITY1 << i):
                self.velocity[i] = r.char() * 16
            else:
                self.velocity[i] = 0
        self.items = r.long()         # always sent, despite SU_ITEMS
        self.onground = bool(bits & SU_ONGROUND)
        self.inwater = bool(bits & SU_INWATER)
        self.weaponframe = r.byte() if bits & SU_WEAPONFRAME else 0
        self.armor = r.byte() if bits & SU_ARMOR else 0
        if bits & SU_WEAPON: r.byte()
        self.health = r.short()
        r.byte()                      # ammo
        self.ammo = tuple(r.byte() for _ in range(4))
        self.weapon = r.byte()        # active weapon
        self.frame = True

    def serverinfo(self, r):
        # id's CL_ParseServerInfo calls CL_ClearState. A deathmatch demo can
        # span map changes and reconnects, and without this the previous
        # level's baselines and entity origins carry into the next one, whose
        # cell coordinates then collide with it.
        self.baselines.clear()
        self.origins.clear()
        self.states.clear()
        self.names.clear()
        self.frags.clear()
        self.colors.clear()
        self.viewentity = 0
        self.time = 0.0
        self.restarted = True
        self.intermission = False
        protocol = r.long()
        if protocol != PROTOCOL:
            raise ValueError(f"protocol {protocol}, not NetQuake {PROTOCOL}")
        self.maxclients = r.byte()
        r.byte()                      # gametype
        self.level = r.string()
        # The pretty level name is not the map. The first model precached is
        # the world, "maps/dm3.bsp", which is what a navigation graph is keyed
        # by, so capture it and skip the rest.
        first = True
        self.models = []
        while True:
            model = r.string()
            if not model:
                break
            self.models.append(model)
            if first:
                self.worldmodel = model
                self.map = os.path.splitext(os.path.basename(model))[0].lower()
                first = False
        self.sounds = []
        while True:
            sound = r.string()
            if not sound:
                break
            self.sounds.append(sound)

    def model_name(self, index):
        return self.models[index - 1] if 0 < index <= len(self.models) else ""

    def sound_name(self, index):
        return self.sounds[index - 1] if 0 < index <= len(self.sounds) else ""

    def printed(self, text):
        # QuakeC builds one obituary from several bprints, so a line is
        # only complete at its newline.
        self.print_line += text
        while "\n" in self.print_line:
            line, self.print_line = self.print_line.split("\n", 1)
            if line.strip():
                self.emit("print", line)

    def tent(self, r):
        t = r.byte()
        if t in (0, 1, 2, 3, 4, 7, 8, 10, 11, 14):
            point = [r.coord() for _ in range(3)]         # a point effect
            if t == 3:                                    # TE_EXPLOSION: a rocket or grenade
                self.emit("explosion", point)
        elif t in (5, 6, 9, 13):
            r.short()                                     # a beam: entity, then two points
            for _ in range(6): r.coord()
        elif t == 12:                                     # TE_EXPLOSION2
            for _ in range(3): r.coord()
            r.byte(); r.byte()
        elif t == 15:                                     # TE_RAILTRAIL
            for _ in range(6): r.coord()
        else:
            raise ValueError(f"unknown temp entity {t}")

    def message(self, payload):
        r = Reader(payload)
        self.updated = set()
        self.frame = False
        while r.left() > 0:
            cmd = r.byte()
            if cmd & 128:
                self.update(r, cmd & 127)
                continue
            if cmd in (1, 27, 28, 33):
                pass                                      # nop, killedmonster, foundsecret, sellscreen
            elif cmd == 30: self.intermission = True      # intermission
            elif cmd == 2:
                return False                              # disconnect
            elif cmd == 3: r.byte(); r.long()             # updatestat
            elif cmd == 4: r.long()                       # version
            elif cmd == 5: self.viewentity = r.short()    # setview
            elif cmd == 6:                                # sound
                mask = r.byte()
                if mask & SND_VOLUME: r.byte()
                if mask & SND_ATTENUATION: r.byte()
                if mask & SND_LOOPING: r.long()
                channel = r.short()
                sound = r.byte()
                point = [r.coord() for _ in range(3)]
                self.emit("sound", (channel >> 3, channel & 7, self.sound_name(sound), point))
            elif cmd == 7: self.time = r.float()          # time
            elif cmd == 8: self.printed(r.string())       # print
            elif cmd == 26: self.emit("centerprint", r.string())
            elif cmd == 9: r.string()                     # stufftext
            elif cmd in (31, 34):                         # finale, cutscene
                r.string()
                self.intermission = True
            elif cmd == 10:
                for _ in range(3): r.angle()              # setangle
            elif cmd == 11: self.serverinfo(r)
            elif cmd == 12: r.byte(); r.string()          # lightstyle
            elif cmd == 13:                               # updatename
                slot, name = r.byte(), r.string()
                self.names[slot] = name
                self.emit("name", (slot, name))
            elif cmd == 14:                               # updatefrags
                slot, frags = r.byte(), r.short()
                self.frags[slot] = frags
                self.emit("frags", (slot, frags))
            elif cmd == 15: self.clientdata(r, r.short())
            elif cmd == 16: r.short()                     # stopsound
            elif cmd == 17:                               # updatecolors
                slot, colors = r.byte(), r.byte()
                self.colors[slot] = colors
            elif cmd == 18:                               # particle
                for _ in range(3): r.coord()
                for _ in range(3): r.char()
                r.byte(); r.byte()
            elif cmd == 19:                               # damage
                armor, blood = r.byte(), r.byte()
                point = [r.coord() for _ in range(3)]
                self.emit("damage", (armor, blood, point))
            elif cmd == 20: self.baseline(r, -1)          # spawnstatic
            elif cmd == 22: self.baseline(r, r.short())   # spawnbaseline
            elif cmd == 23: self.tent(r)
            elif cmd in (24, 25): r.byte()                # setpause, signonnum
            elif cmd == 29:                               # spawnstaticsound
                for _ in range(3): r.coord()
                r.byte(); r.byte(); r.byte()
            elif cmd == 32: r.byte(); r.byte()            # cdtrack
            else:
                raise ValueError(f"unknown server message {cmd}")
        if r.left() != 0:
            raise ValueError(f"message overran by {-r.left()} bytes")
        return True


# A single sample cannot cover this much ground by running: a larger step is a
# respawn, a teleport or a level change, and must not be counted as walking.
TELEPORT_STEP = 200.0
# Shorter than this is not enough play to characterise how someone moves.
MIN_SEGMENT_SECONDS = 20.0


class Detail:
    """What one segment carries beyond the recorder's samples, aligned with
    them by index. `others[i]` holds the other players the server sent with
    sample i: they were in the recorder's potential visibility set, which is
    not the same as being in view. `own[i]` is (items, ammo, weaponframe,
    frame), where frame says the message carried the recorder's client data.
    Each event is (sample index, time, kind, payload); its index is the
    sample of the message it arrived in, or the next one."""

    def __init__(self):
        self.others, self.own, self.events = [], [], []
        self.names, self.frags, self.colors, self.models, self.sounds = {}, {}, {}, [], []
        self.viewentity, self.maxclients = 0, 0

    def close(self, d):
        self.names, self.frags, self.colors = dict(d.names), dict(d.frags), dict(d.colors)
        self.models, self.sounds = list(d.models), list(d.sounds)
        self.viewentity, self.maxclients = d.viewentity, d.maxclients


def read(path, data, quiet=False):
    """Return (demo, segments). Each segment is one continuous stretch on one
    level: a demo that changes map yields one per map, because their
    coordinates share no frame of reference. `demo.details[i]` is segment i's
    Detail."""
    d = Demo()
    d.details = []
    p = data.index(b"\n") + 1                             # the CD track line
    messages, samples, segments = 0, [], []
    detail = Detail()
    level_at_start = ("", "")
    while p + 16 <= len(data):
        size = struct.unpack_from("<i", data, p)[0]; p += 4
        angles = struct.unpack_from("<3f", data, p); p += 12
        if size < 0 or p + size > len(data):
            raise ValueError(f"message {messages} claims {size} bytes, {len(data) - p} left")
        payload = data[p:p + size]; p += size
        messages += 1
        d.restarted = False
        # A serverinfo inside this message closes the segment before it, so
        # the previous segment keeps that level's names and precache lists.
        before = Detail(); before.close(d)
        alive = d.message(payload)
        if d.restarted and samples:
            detail.names, detail.frags, detail.colors = before.names, before.frags, before.colors
            detail.models, detail.sounds = before.models, before.sounds
            detail.viewentity, detail.maxclients = before.viewentity, before.maxclients
            segments.append((level_at_start, samples)); d.details.append(detail)
            samples, detail = [], Detail()
        if d.restarted:
            level_at_start = (d.level, d.map)   # set by the serverinfo just parsed
        for time, kind, payload_ in d.take_events():
            detail.events.append((len(samples), time, kind, payload_))
        if not alive:
            break
        origin = d.origins.get(d.viewentity)
        if origin and not d.intermission:
            samples.append((d.time, list(origin), list(angles), list(d.velocity),
                            d.health, d.armor, d.weapon, d.onground, d.inwater))
            detail.others.append({e: d.states[e] for e in d.updated
                                  if 0 < e <= d.maxclients and e != d.viewentity and e in d.states})
            detail.own.append((d.items, d.ammo, d.weaponframe, d.frame))
    if samples:
        detail.close(d)
        segments.append((level_at_start if level_at_start[0] else (d.level, d.map), samples))
        d.details.append(detail)
    # The level name arrives with the serverinfo that opens a segment, so the
    # first segment's name is the one captured before any restart.
    if not quiet:
        print(f"{os.path.basename(path)}: {messages} messages, {p} of {len(data)} bytes consumed, "
              f"maxclients {d.maxclients}, {len(segments)} segment(s)")
    return d, segments


def pak_files(path):
    data = open(path, "rb").read()
    magic, ofs, length = struct.unpack_from("<4sii", data, 0)
    if magic != b"PACK":
        raise ValueError(f"{path} is not a Quake PAK")
    out = {}
    for i in range(length // 64):
        raw = data[ofs + i * 64: ofs + (i + 1) * 64]
        name = raw[:56].split(b"\0")[0].decode("ascii", "replace")
        pos, size = struct.unpack_from("<ii", raw, 56)
        out[name.lower()] = data[pos:pos + size]
    return out


def shape(samples):
    """How widely the player ranged: cells per thousand units walked, and the rest of the table."""
    cells, seen, gaps, walked = Counter(), {}, [], 0.0
    previous, current, jumps = None, None, 0
    for time, origin, angles, velocity, health, *rest in samples:
        cell = (int(origin[0] // CELL), int(origin[1] // CELL))
        cells[cell] += 1
        if previous is not None:
            step = math.dist(previous[:2], origin[:2])
            # A respawn or teleport is not travel. Counting it inflated one
            # deathmatch demo to 459,000 units walked.
            if step <= TELEPORT_STEP:
                walked += step
            else:
                jumps += 1
        previous = origin
        if cell != current:
            if cell in seen:
                gaps.append(time - seen[cell])
            seen[cell] = time
            current = cell
    total = sum(cells.values())
    gaps.sort()
    duration = samples[-1][0] - samples[0][0] if len(samples) > 1 else 0.0
    return {
        "cells": len(cells),
        "walked": walked,
        "cells_per_1k": len(cells) / (walked / 1000.0) if walked > 0 else 0.0,
        "topfive_percent": sum(n for _, n in cells.most_common(5)) * 100.0 / total if total else 0.0,
        "quick_returns": sum(1 for g in gaps if g <= 10.0),
        "median_return_gap": gaps[len(gaps) // 2] if gaps else 0.0,
        "mean_speed": walked / duration if duration > 0 else 0.0,
        "seconds": duration,
        "jumps": jumps,
    }


def write_csv(path, samples):
    """The player's path, a row a sample, its frame counted at 72 a second."""
    with open(path, "w", encoding="utf-8", newline="") as f:
        f.write("frame,bot,alive,x,y,z,speed,walked,goalx,goaly,goalz,source,arrivals,activity\n")
        walked, previous = 0.0, None
        for time, origin, angles, velocity, health, *rest in samples:
            if previous is not None:
                walked += math.dist(previous[:2], origin[:2])
            previous = origin
            speed = math.hypot(velocity[0], velocity[1])
            # On the bots' 72 frames a second, so a path reads alike
            # whatever rate its demo was recorded at.
            f.write(f"{round(time * 72)},1,1,{origin[0]:.1f},{origin[1]:.1f},{origin[2]:.1f},"
                    f"{speed:.1f},{walked:.1f},0,0,0,human,0,demo\n")


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("demos", nargs="*", help="demo files, or names inside --pak")
    ap.add_argument("--pak", help="read the demos out of this PAK rather than the filesystem")
    ap.add_argument("--list", action="store_true", help="list the demos in --pak")
    ap.add_argument("--csv", help="write the path of the last demo given")
    ap.add_argument("--quiet", action="store_true", help="only the table")
    args = ap.parse_args()

    # The demo archives in the wild are zips, often holding several demos and
    # a readme. Expand them here rather than unpacking downloads onto disk.
    def expand(names):
        for name in names:
            for match in (sorted(glob.glob(name)) or [name]):
                if match.lower().endswith(".zip"):
                    try:
                        with zipfile.ZipFile(match) as zf:
                            for member in zf.namelist():
                                if member.lower().endswith((".dem", ".qwd")):
                                    yield f"{match}|{member}", zf.read(member)
                    except zipfile.BadZipFile:
                        yield match, None
                else:
                    yield match, None

    inside = pak_files(args.pak) if args.pak else {}
    if args.list:
        for name in sorted(n for n in inside if n.endswith(".dem")):
            print(f"{name}  {len(inside[name])} bytes")
        return 0
    if not args.demos:
        ap.error("name at least one demo, or pass --list")

    print(f"{'demo':22s} {'map':8s} {'level':18s} {'mc':>3s} {'secs':>5s} {'cells':>5s} {'walked':>7s} "
          f"{'c/1k':>5s} {'top5':>5s} {'u/s':>4s}")
    rows = []
    skipped = Counter()
    for name, packed in expand(args.demos):
        shown = name.split("|")[-1]
        if name.lower().endswith(".qwd") or shown.lower().endswith(".qwd"):
            skipped["QuakeWorld (.qwd), a different protocol"] += 1
            continue
        data = packed
        if data is None:
            data = inside.get(os.path.basename(name).lower()) if inside else None
        if data is None:
            try:
                data = open(name, "rb").read()
            except OSError as exc:
                skipped[f"unreadable: {type(exc).__name__}"] += 1
                continue
        try:
            demo, segments = read(name, data, quiet=True)
        except Exception as exc:
            skipped[str(exc)[:54]] += 1
            continue
        for index, (where, samples) in enumerate(segments):
            level, mapname = where if isinstance(where, tuple) else (where, "")
            if len(samples) < 2:
                continue
            s = shape(samples)
            if s["seconds"] < MIN_SEGMENT_SECONDS or s["walked"] < 500:
                continue
            s["level"] = level
            s["map"] = mapname
            s["maxclients"] = demo.maxclients
            s["file"] = os.path.basename(shown)
            s["segment"] = index
            rows.append(s)
            label = s["file"][:22] + (f"#{index}" if len(segments) > 1 else "")
            print(f"{label[:22]:22s} {mapname[:8]:8s} {level[:18]:18s} {demo.maxclients:3d} {s['seconds']:5.0f} "
                  f"{s['cells']:5d} {s['walked']:7.0f} {s['cells_per_1k']:5.1f} "
                  f"{s['topfive_percent']:4.0f}% {s['mean_speed']:4.0f}")
            if args.csv:
                write_csv(args.csv, samples)
    if args.csv and rows:
        print(f"  wrote {args.csv}")
    if skipped:
        print("\nnot measured:")
        for why, count in skipped.most_common():
            print(f"  {count:4d}  {why}")
    if len(rows) > 1:
        import statistics as stats
        deathmatch = [r for r in rows if r["maxclients"] > 1]
        solo = [r for r in rows if r["maxclients"] <= 1]
        for label, group in (("deathmatch", deathmatch), ("single player", solo)):
            if not group:
                continue
            spread = sorted(r["cells_per_1k"] for r in group)
            speed = sorted(r["mean_speed"] for r in group)
            print(f"\n{label}: {len(group)} segment(s)  "
                  f"cells/1k median {stats.median(spread):.1f} "
                  f"[p10 {spread[len(spread)//10]:.1f} .. p90 {spread[(9*len(spread))//10]:.1f}]  "
                  f"speed median {stats.median(speed):.0f} u/s")
    return 0


if __name__ == "__main__":
    sys.exit(main())
