# Copyright (C) 2026 the upQuake developers
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation; either version 2 of the License, or (at your option)
# any later version.  It is distributed WITHOUT ANY WARRANTY; see LICENSE.
"""Measure how recorded deathmatch players fight, people and bots alike.

    python bots/tools/demo_combat.py                    every NetQuake demo under demos/
    python bots/tools/demo_combat.py <demos>/match.zip  chosen archives or demos
    python bots/tools/demo_combat.py --json out.json    also write the per-player figures
    python bots/tools/demo_combat.py --compare <quake>/Id1/bots/demos
                                                        bots' demos against people's on the same maps

Each demo records one player's view, so every measure here is the recorder's.
A bot's demo comes from -QuakeBotDemos. A demo or archive can be named, or a
folder, which is searched for them. --people names where people's demos are
(QUAKE_DEMOS, or demos/), --data the Id1 folder with the PAK files (QUAKE_DATA,
or Id1). The last table ranks the measures by how far apart players are
against how much one player varies across their own demos, which says whether
a measure can tell one player's way of fighting from another's, or only one
setting for everyone can be taken from it.

Contact means a living opponent the server sent with the recorder's frame (so
in the potential visibility set) and a line of sight between them through
the world model's hull 0. Doors and lifts are not traced, so a closed door
counts as open. The line runs between eye heights, or eye to centre.

Shots are the recorder's own weapon sounds, the same ones QuakeC plays in
weapons.qc. The lightning gun plays its hit sound every 0.6 s while it fires,
so a shot there is 0.6 s of firing. Kills come from the obituaries QuakeC
prints in client.qc, matched on their wording, because a killer who has left
the game is no longer in the name list.

Maps are read from the original PAK0 and PAK1 under --data, ahead of the
rerelease's pak2, because the demos were recorded on the original geometry.
"""
import argparse, glob, importlib.util, json, math, os, re, statistics, struct, sys, zipfile
from collections import Counter, defaultdict

spec = importlib.util.spec_from_file_location(
    "qd", os.path.join(os.path.dirname(os.path.abspath(__file__)), "quake_demo.py"))
qd = importlib.util.module_from_spec(spec)
spec.loader.exec_module(qd)

DATA = os.environ.get("QUAKE_DATA", "Id1")
DEMOS = os.environ.get("QUAKE_DEMOS", "demos")

EYE = 22.0                  # view height above a player's origin
FEET = 24.0                 # origin above the bottom of the player hull
CONTENTS_SOLID = -2
MOVE_GAP = 0.25             # a longer gap between frames is a pause, not motion
REST_TURN = 20.0            # deg/s: slower, the view is at rest
RADIAL = 80.0               # u/s toward or away from the opponent that counts
LATERAL_DEADBAND = 120.0    # u/s sideways before a strafe has a direction
STILL = 40.0                # u/s
AIM_RANGE = 800.0           # rockets further out are lobbed, not aimed at a body part
HIGH_GROUND = 48.0          # this far above the opponent's origin is fighting from above

IT_QUAD, IT_PENT = 1 << 22, 1 << 20
IT_ARMOR1, IT_ARMOR2, IT_ARMOR3 = 8192, 16384, 32768

# weapons.qc: the sound each weapon plays on the CHAN_WEAPON channel.
SHOT_SOUNDS = {
    "weapons/ax1.wav": "axe", "weapons/guncock.wav": "sg", "weapons/shotgn2.wav": "ssg",
    "weapons/rocket1i.wav": "ng", "weapons/spike2.wav": "sng", "weapons/grenade.wav": "gl",
    "weapons/sgun1.wav": "rl", "weapons/lhit.wav": "lg",
}
# items.qc: the active weapon is sent as its item bit, in one byte, so the
# axe's bit (4096) arrives as 0. sv_main.c's SV_WriteClientdataToMessage.
WEAPON_BITS = {0: "axe", 1: "sg", 2: "ssg", 4: "ng", 8: "sng", 16: "gl", 32: "rl", 64: "lg"}

# client.qc's obituaries, on their wording. (victim, killer, weapon).
KILLS = [
    (re.compile(r"^(.+?) rides (.+)'s rocket$"), "rl"),
    (re.compile(r"^(.+?) was gibbed by (.+)'s rocket$"), "rl"),
    (re.compile(r"^(.+?) was blown to chunks by (.+)'s rocket$"), "rl"),
    (re.compile(r"^(.+?) is shish-kebabed by (.+)'s rocket$"), "rl"),
    (re.compile(r"^(.+?) was gibbed by (.+)'s grenade$"), "gl"),
    (re.compile(r"^(.+?) eats (.+)'s pineapple$"), "gl"),
    (re.compile(r"^(.+?) accepts (.+)'s shaft$"), "lg"),
    (re.compile(r"^(.+?) accepts (.+)'s discharge$"), "lg"),
    (re.compile(r"^(.+?) chewed on (.+)'s boomstick$"), "sg"),
    (re.compile(r"^(.+?) ate 2 loads of (.+)'s buckshot$"), "ssg"),
    (re.compile(r"^(.+?) was nailed by (.+)$"), "ng"),
    (re.compile(r"^(.+?) was punctured by (.+)$"), "sng"),
    (re.compile(r"^(.+?) was ax-murdered by (.+)$"), "axe"),
    (re.compile(r"^(.+?) was telefragged by (.+)$"), "tele"),
]
SELF_DEATHS = re.compile(
    r"^(.+?) (becomes bored with life|died|fell to his death|visits the Volcano God|"
    r"turned into hot slag|burst into flames|discharges into the water\.|suicides|"
    r"can't exist on slime alone|gulped a load of slime|sleeps with the fishes|sucks it down|"
    r"tries to put the pin back in|was squished|blew himself up|was spiked|was zapped|"
    r"checks his glasses|loses another friend|mows down a teammate)$")

# Respawn delays from id's items.qc, and the slack a timed pickup is allowed.
TIMED = {"ra": 20.0, "ya": 20.0, "quad": 60.0, "rl": 30.0}
TIMED_SLACK = 12.0


# --- the world model's hull 0, for line of sight ---------------------------------

class Bsp:
    def __init__(self, data):
        version = struct.unpack_from("<i", data, 0)[0]
        if version != 29:
            raise ValueError(f"BSP version {version}, not 29")
        lumps = [struct.unpack_from("<ii", data, 4 + 8 * i) for i in range(15)]
        ofs, size = lumps[1]
        self.planes = [struct.unpack_from("<4f", data, ofs + i * 20) for i in range(size // 20)]
        ofs, size = lumps[5]
        self.nodes = [struct.unpack_from("<ihh", data, ofs + i * 24) for i in range(size // 24)]
        ofs, size = lumps[10]
        self.contents = [struct.unpack_from("<i", data, ofs + i * 28)[0] for i in range(size // 28)]
        ofs, size = lumps[14]
        self.head = struct.unpack_from("<i", data, ofs + 36)[0]

    def blocked(self, a, b):
        stack = [(self.head, a, b)]
        while stack:
            num, p, q = stack.pop()
            if num < 0:
                if self.contents[-1 - num] == CONTENTS_SOLID:
                    return True
                continue
            plane, front, back = self.nodes[num]
            nx, ny, nz, dist = self.planes[plane]
            d1 = nx * p[0] + ny * p[1] + nz * p[2] - dist
            d2 = nx * q[0] + ny * q[1] + nz * q[2] - dist
            if d1 >= 0 and d2 >= 0:
                stack.append((front, p, q))
            elif d1 < 0 and d2 < 0:
                stack.append((back, p, q))
            else:
                f = d1 / (d1 - d2)
                m = (p[0] + (q[0] - p[0]) * f, p[1] + (q[1] - p[1]) * f, p[2] + (q[2] - p[2]) * f)
                near, far = (front, back) if d1 >= 0 else (back, front)
                stack.append((far, m, q))
                stack.append((near, p, m))
        return False

    def sees(self, eye, origin):
        target = (origin[0], origin[1], origin[2] + EYE)
        if not self.blocked(eye, target):
            return True
        return not self.blocked(eye, tuple(origin))


def map_loader(data_dir):
    paks = []
    for name in ("PAK0.PAK", "pak0.pak", "PAK1.PAK", "pak1.pak", "pak2.pak", "PAK2.PAK"):
        path = os.path.join(data_dir, name)
        if os.path.exists(path):
            paks.append(path)
    cache = {}

    def load(mapname):
        if mapname in cache:
            return cache[mapname]
        bsp = None
        for path in paks:
            entry = qd.pak_files(path).get(f"maps/{mapname}.bsp")
            if entry:
                bsp = Bsp(entry)
                break
        cache[mapname] = bsp
        return bsp
    return load


# --- players -------------------------------------------------------------------

CLAN = re.compile(r"^(?:\[[^\]]*\]\s*|[A-Z]{1,3}\d*[-._]|cpl-)", re.I)
# Handles whose decoration the rules above can't strip, keyed in lower case,
# to the name the archive's descriptions give the player.
ALIASES = {"cgib h0nus": "Honus", "dcdanold": "Danold", "r7z0mbie": "Zombie", "reptilepost": "Reptile",
           "tophy": "Tophy", "mikej": "MikeJ", "gollum": "Gollum", "krave": "Krave", "rix": "Rix"}


def canonical(name):
    """A player's handle without clan tags or decoration, for grouping demos."""
    text = qd.plain(name).strip()
    for _ in range(3):
        stripped = CLAN.sub("", text).strip()
        if stripped == text:
            break
        text = stripped
    text = re.sub(r"[-_ ]?afk$", "", text, flags=re.I)
    text = re.sub(r"[^A-Za-z0-9 ]", "", text).strip()
    return ALIASES.get(text.lower(), text)


def alive_player(d, state):
    model, frame = d.models_by_index(state[0]), state[1]
    if model == "progs/eyes.mdl":
        return True
    return model == "progs/player.mdl" and not 41 <= frame <= 102


def last_frame_before(samples, own, i, t):
    """The recorder's state before something that happened at time t. A print
    comes in a reliable packet of its own, after the frame that already shows
    what it reports, so step back past every frame stamped t or later."""
    j = i
    while j >= 0 and (not own[j][3] or samples[j][0] >= t):
        j -= 1
    return samples[j] if j >= 0 else None


def pitch_of(a, b):
    dz = b[2] - a[2]
    return -math.degrees(math.atan2(dz, math.hypot(b[0] - a[0], b[1] - a[1])))


def yaw_delta(a, b):
    return (b - a + 180.0) % 360.0 - 180.0


# --- one segment ---------------------------------------------------------------

def measure(detail, samples, bsp, mapname):
    names = detail.names
    me = detail.viewentity - 1
    me_name = qd.plain(names.get(me, ""))
    if not me_name.strip() or bsp is None:
        return None
    # A player can rename themselves mid-demo ("Unholy-afk"), and obituaries use
    # the name they had at the time.
    my_names = {me_name} | {qd.plain(p[1]) for _, _, k, p in detail.events
                            if k == "name" and p[0] == me and p[1].strip()}
    my_pants = detail.colors.get(me, 0) & 15
    teammates = {s for s, c in detail.colors.items()
                 if s != me and (c & 15) == my_pants and names.get(s, "").strip()}
    team_game = bool(teammates) and len([n for n in names.values() if n.strip()]) >= 3

    class View:
        models = detail.models
        def models_by_index(self, i):
            return self.models[i - 1] if 0 < i <= len(self.models) else ""
    view = View()

    alive_time = contact_time = 0.0
    closing = opening = 0.0
    radial_health = {"closing": [], "opening": []}
    still = air = air_contact = 0.0
    lateral_sum = speed_sum = 0.0
    reversals, last_side = 0, 0
    heights, turns, held = [], [], Counter()
    quad_close = quad_open = 0.0
    unseen = stationary = 0.0
    encounters = waiting = jumps = 0
    choice = Counter()
    last_target = None
    visible_at = [None] * len(samples)

    previous = None
    for i, sample in enumerate(samples):
        t, origin, angles, velocity, health, armor, weapon, onground, inwater = sample
        items, ammo, weaponframe, frame = detail.own[i]
        if not frame or health <= 0:
            previous = None
            continue
        eye = (origin[0], origin[1], origin[2] + EYE)
        nearest, nearest_d, target = None, 1e9, None
        for ent, state in detail.others[i].items():
            slot = ent - 1
            if team_game and slot in teammates:
                continue
            if not alive_player(view, state):
                continue
            o = state[3]
            dist = math.dist(origin, o)
            if dist < nearest_d and bsp.sees(eye, o):
                nearest, nearest_d, target = o, dist, ent
        visible_at[i] = (nearest, nearest_d) if nearest else None
        if previous is None or not 0 < t - previous[0] <= MOVE_GAP:
            unseen = stationary = 0.0
            last_side = 0
        if target != last_target:
            last_side = 0
        last_target = target
        if previous is not None:
            dt = t - previous[0]
            if 0 < dt <= MOVE_GAP:
                alive_time += dt
                speed = math.hypot(velocity[0], velocity[1])
                if speed < STILL:
                    still += dt
                if not onground and not inwater:
                    air += dt
                turn = math.hypot(yaw_delta(previous[2][1], angles[1]), angles[0] - previous[2][0]) / dt
                turns.append(turn)
                if nearest:
                    if unseen >= 1.0:
                        encounters += 1
                        waiting += stationary >= .4
                    unseen = stationary = 0.0
                    if items & 96 == 96 and ammo[2] and ammo[3] and weapon in (32, 64) and 180 <= nearest_d <= 480:
                        choice[weapon] += dt
                    if 200 <= velocity[2] <= 330 and previous[3][2] <= 40 and not previous[4]:
                        jumps += 1
                    contact_time += dt
                    held[WEAPON_BITS.get(weapon, "other")] += dt
                    heights.append(origin[2] - nearest[2])
                    if not onground and not inwater:
                        air_contact += dt
                    dx, dy = nearest[0] - origin[0], nearest[1] - origin[1]
                    norm = math.hypot(dx, dy) or 1.0
                    radial = (velocity[0] * dx + velocity[1] * dy) / norm
                    lateral = (velocity[0] * -dy + velocity[1] * dx) / norm
                    lateral_sum += abs(lateral) * dt
                    speed_sum += speed * dt
                    if radial > RADIAL:
                        closing += dt; radial_health["closing"].append(health + armor)
                        if items & IT_QUAD: quad_close += dt
                    elif radial < -RADIAL:
                        opening += dt; radial_health["opening"].append(health + armor)
                        if items & IT_QUAD: quad_open += dt
                    side = 1 if lateral > LATERAL_DEADBAND else -1 if lateral < -LATERAL_DEADBAND else 0
                    if side and last_side and side != last_side:
                        reversals += 1
                    if side:
                        last_side = side
                else:
                    last_side = 0
                    unseen += dt
                    stationary = stationary + dt if onground and speed < STILL else 0.0
        previous = (t, origin, angles, velocity, inwater)

    if alive_time < 120.0 or contact_time < 20.0:
        return None

    # Shots, kills and pickups from the event stream.
    shots, shot_range, blind, aim = Counter(), defaultdict(list), Counter(), []
    kills, deaths, suicides = Counter(), 0, 0
    pickups = defaultdict(list)
    health_pickups = []
    for index, t, kind, payload in detail.events:
        if kind == "sound":
            entity, channel, sound, point = payload
            weapon = SHOT_SOUNDS.get(sound)
            if not weapon or entity != detail.viewentity or channel != 1:
                continue
            i = min(index, len(samples) - 1)
            shots[weapon] += 1
            seen = visible_at[i]
            if seen:
                shot_range[weapon].append(seen[1])
                if weapon == "rl" and seen[1] <= AIM_RANGE:
                    origin, angles = samples[i][1], samples[i][2]
                    eye = (origin[0], origin[1], origin[2] + EYE)
                    target = seen[0]
                    flat = math.hypot(target[0] - eye[0], target[1] - eye[1])
                    aim_z = eye[2] - flat * math.tan(math.radians(angles[0]))
                    aim.append(aim_z - (target[2] - FEET))
            elif weapon in ("rl", "gl"):
                blind[weapon] += 1
        elif kind == "print":
            line = payload.strip()
            plain_line = qd.plain(line)
            for pattern, weapon in KILLS:
                m = pattern.match(plain_line)
                if m:
                    victim, killer = m.group(1), m.group(2)
                    if killer in my_names and victim not in my_names:
                        kills[weapon] += 1
                    elif victim in my_names:
                        deaths += 1
                    break
            else:
                m = SELF_DEATHS.match(plain_line)
                if m and m.group(1) in my_names:
                    deaths += 1; suicides += 1
            i = min(index, len(samples) - 1)
            before = last_frame_before(samples, detail.own, i, t)
            after_items = detail.own[i][0]
            if plain_line.startswith("You receive ") and plain_line.endswith(" health"):
                amount = int(re.sub(r"\D", "", plain_line) or 0)
                if amount == 100:
                    pickups["mega"].append(t)
                elif before is not None:
                    health_pickups.append(before[4])
            elif plain_line == "You got armor":
                kind_ = "ra" if after_items & IT_ARMOR3 else "ya" if after_items & IT_ARMOR2 else "ga"
                pickups[kind_].append(t)
            elif plain_line == "You got the Quad Damage":
                pickups["quad"].append(t)
            elif plain_line == "You got the Rocket Launcher":
                pickups["rl"].append(t)
            elif plain_line == "You got the Pentagram of Protection":
                pickups["pent"].append(t)

    minutes = alive_time / 60.0

    def median(values):
        return statistics.median(values) if values else None

    timed = {}
    for item, delay in TIMED.items():
        times = sorted(pickups.get(item, []))
        gaps = [b - a for a, b in zip(times, times[1:])]
        if len(gaps) >= 3:
            timed[item] = sum(1 for g in gaps if delay <= g <= delay + TIMED_SLACK) / len(gaps)

    turns.sort()
    rl_gl = shots["rl"] + shots["gl"]
    row = {
        "player": canonical(names.get(me, "")),
        "name": me_name,
        "map": mapname,
        "team": team_game,
        "alive_s": round(alive_time),
        "frags_per_min": sum(kills.values()) / minutes,
        "deaths_per_min": deaths / minutes,
        "contact_share": contact_time / alive_time,
        "contact_s": contact_time,
        "contact_jumps": jumps,
        "encounters": encounters, "waiting": waiting,
        "choice_rl_s": choice[32], "choice_lg_s": choice[64],
        "radial_s": closing + opening,
        "armor_returns": sum(len(pickups[k]) - 1 for k in ("ra", "ya") if pickups[k]),
        "armor_on_time": sum(20 <= b - a <= 32 for k in ("ra", "ya")
                             for a, b in zip(pickups[k], pickups[k][1:])),
        "closing": closing / (closing + opening) if closing + opening > 0 else None,
        "stack_closing": median(radial_health["closing"]),
        "stack_opening": median(radial_health["opening"]),
        "health_at_pickup": median(health_pickups),
        "health_pickups_80": (sum(1 for h in health_pickups if h >= 80) / len(health_pickups)) if len(health_pickups) >= 5 else None,
        "still_share": still / alive_time,
        "air_share": air / alive_time,
        "air_contact": air_contact / contact_time,
        "above_share": sum(1 for h in heights if h >= HIGH_GROUND) / len(heights) if heights else None,
        "lateral_share": lateral_sum / speed_sum if speed_sum > 0 else None,
        "strafe_reversals": reversals / contact_time,
        "turn_median": turns[len(turns) // 2] if turns else None,
        "turn_p90": turns[(9 * len(turns)) // 10] if turns else None,
        "view_rest": sum(1 for x in turns if x < REST_TURN) / len(turns) if turns else None,
        "aim_height": median(aim) if len(aim) >= 10 else None,
        "blind_rockets": sum(blind.values()) / rl_gl if rl_gl >= 20 else None,
        "range_rl": median(shot_range["rl"]) if len(shot_range["rl"]) >= 10 else None,
        "range_lg": median(shot_range["lg"]) if len(shot_range["lg"]) >= 10 else None,
        "range_ssg": median(shot_range["ssg"]) if len(shot_range["ssg"]) >= 10 else None,
        "range_sng": median(shot_range["sng"]) if len(shot_range["sng"]) >= 10 else None,
        "held_lg": held["lg"] / contact_time,
        "held_rl": held["rl"] / contact_time,
        "kills_rl": kills["rl"] / sum(kills.values()) if sum(kills.values()) >= 10 else None,
        "kills_lg": kills["lg"] / sum(kills.values()) if sum(kills.values()) >= 10 else None,
        "quad_closing": quad_close / (quad_close + quad_open) if quad_close + quad_open >= 5 else None,
        "armor_per_min": (len(pickups["ra"]) + len(pickups["ya"])) / minutes,
        "mega_per_min": len(pickups["mega"]) / minutes,
        "timed_ra": timed.get("ra"),
        "timed_ya": timed.get("ya"),
        "timed_quad": timed.get("quad"),
        "timed_rl": timed.get("rl"),
        "kills": sum(kills.values()),
        "deaths": deaths,
        "suicides": suicides,
        "shots": dict(shots),
    }
    return row


MEASURES = ["frags_per_min", "deaths_per_min", "contact_share", "closing", "stack_closing", "stack_opening",
            "health_at_pickup", "health_pickups_80", "still_share", "air_share", "air_contact", "above_share",
            "lateral_share", "strafe_reversals", "turn_median", "turn_p90", "view_rest", "aim_height",
            "blind_rockets", "range_rl", "range_lg", "range_ssg", "range_sng", "held_lg", "held_rl",
            "kills_rl", "kills_lg", "quad_closing", "armor_per_min", "mega_per_min",
            "timed_ra", "timed_ya", "timed_quad", "timed_rl"]


def files_in(path):
    """A demo or archive as named, or every one in a folder and those below it."""
    if not os.path.isdir(path):
        yield path
        return
    for root, dirs, files in os.walk(path):
        dirs.sort()
        for name in sorted(files):
            if name.lower().endswith((".zip", ".dem")):
                yield os.path.join(root, name)


def expand(paths):
    for path in paths:
        for match in (m for g in (sorted(glob.glob(path)) or [path]) for m in files_in(g)):
            if match.lower().endswith(".zip"):
                try:
                    zf = zipfile.ZipFile(match)
                except zipfile.BadZipFile:
                    print(f"  skipped {os.path.basename(match)}: not a readable zip", file=sys.stderr)
                    continue
                for member in zf.namelist():
                    if member.lower().endswith(".dem"):
                        yield os.path.basename(match), member, zf.read(member)
            elif match.lower().endswith(".dem"):
                yield os.path.basename(match), match, open(match, "rb").read()


def context_of(row):
    return (row["map"], row["team"])


def residuals(rows, m):
    """Each value less the mean of its map and mode, so that a player measured
    in a team game on DM3 is compared with others there and not with a duel on
    DM6. Contexts with a single recording say nothing about players and are
    left out."""
    by_context = defaultdict(list)
    for r in rows:
        if r.get(m) is not None:
            by_context[context_of(r)].append(r)
    out = []
    for group in by_context.values():
        if len(group) < 2:
            continue
        mean = statistics.mean(r[m] for r in group)
        out.extend((r["player"], r[m] - mean) for r in group)
    return out


def separation(rows):
    """How far apart players are, against how much each varies across their own
    demos, after each map and mode's mean is taken out. Between is the spread
    of player means; within is pooled from players with two or more demos. A
    ratio near 1 or below cannot tell players apart."""
    out = []
    for m in MEASURES:
        by_player = defaultdict(list)
        for player, value in residuals(rows, m):
            by_player[player].append(value)
        means = [statistics.mean(v) for v in by_player.values()]
        repeat = [v for v in by_player.values() if len(v) >= 2]
        if len(means) < 4 or not repeat:
            out.append((m, None, None, None, len(means), len(repeat)))
            continue
        between = statistics.pstdev(means)
        within_var = sum(sum((x - statistics.mean(v)) ** 2 for x in v) for v in repeat) / \
            max(1, sum(len(v) - 1 for v in repeat))
        within = math.sqrt(within_var)
        out.append((m, between, within, between / within if within > 0 else float("inf"), len(means), len(repeat)))
    return out


def fmt(value, width=7):
    if value is None:
        return " " * (width - 1) + "-"
    if isinstance(value, float):
        return f"{value:{width}.2f}" if abs(value) < 100 else f"{value:{width}.0f}"
    return f"{value:>{width}}"


def measure_all(paths, load_map, skipped):
    rows = []
    for archive, member, data in expand(paths):
        try:
            demo, segments = qd.read(member, data, quiet=True)
        except Exception as exc:
            skipped[f"unreadable: {str(exc)[:50]}"] += 1
            continue
        if demo.maxclients < 2:
            skipped["single-player or one-client recording"] += 1
            continue
        for index, ((level, mapname), samples) in enumerate(segments):
            detail = demo.details[index]
            bsp = load_map(mapname) if mapname else None
            row = measure(detail, samples, bsp, mapname)
            if row is None:
                skipped["under 2 minutes alive or 20 s of contact, or no map"] += 1
                continue
            row["demo"] = f"{archive}:{os.path.basename(member)}" + (f"#{index}" if len(segments) > 1 else "")
            rows.append(row)
    return rows


def quantile(values, f):
    values = sorted(values)
    return values[int(f * (len(values) - 1))] if values else None


def compare(people, bots):
    """Bots against people recorded on the same maps in the same mode, so a
    DM6 duel is judged against DM6 duels. A bot median outside people's
    p10-p90 is marked."""
    contexts = {context_of(r) for r in bots}
    matched = [r for r in people if context_of(r) in contexts]
    print(f"\nBots against people in the same maps and mode ({len(matched)} people's recordings, {len(bots)} bots'):")
    print(f"  {'measure':18s} {'people p10':>10s} {'median':>8s} {'p90':>8s} {'bots':>8s}")
    for m in MEASURES:
        mine = [r[m] for r in matched if r.get(m) is not None]
        theirs = [r[m] for r in bots if r.get(m) is not None]
        if not mine or not theirs:
            continue
        low, mid, high = quantile(mine, .1), quantile(mine, .5), quantile(mine, .9)
        bot = statistics.median(theirs)
        flag = "  below people" if bot < low else "  above people" if bot > high else ""
        print(f"  {m:18s} {fmt(low, 10)} {fmt(mid, 8)} {fmt(high, 8)} {fmt(bot, 8)}{flag}")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("demos", nargs="*", help="archives, demos or folders of them; default --people")
    ap.add_argument("--data", default=DATA, help="the Id1 folder holding the PAK files")
    ap.add_argument("--people", default=DEMOS, help="people's demos, for --compare and by default")
    ap.add_argument("--json", help="write per-demo rows and per-player means here")
    ap.add_argument("--compare", action="store_true",
                    help="treat the demos given as bots' and compare them with people's")
    args = ap.parse_args()
    load_map = map_loader(args.data)
    skipped = Counter()
    rows = measure_all(args.demos or [args.people], load_map, skipped)
    if args.compare:
        if not args.demos:
            ap.error("--compare needs the bots' demos")
        compare(measure_all([args.people], load_map, Counter()), rows)

    rows.sort(key=lambda r: (r["player"].lower(), r["demo"]))
    shown = ["frags_per_min", "deaths_per_min", "contact_share", "closing", "stack_opening", "health_at_pickup",
             "still_share", "air_share", "strafe_reversals", "turn_p90", "view_rest", "aim_height",
             "blind_rockets", "range_rl", "range_lg", "held_lg", "timed_ra"]
    short = ["fr/m", "de/m", "cont", "close", "stkOpn", "hpPick", "still", "air", "rev/s", "turn90",
             "rest", "aimZ", "blind", "rngRL", "rngLG", "LG", "tRA"]
    print(f"{'player':14s} {'demo':26s} {'map':5s} {'t':1s} {'alive':>5s} " + " ".join(f"{s:>7s}" for s in short))
    for r in rows:
        print(f"{r['player'][:14]:14s} {r['demo'][:26]:26s} {r['map'][:5]:5s} {'T' if r['team'] else 'F'} "
              f"{r['alive_s']:5d} " + " ".join(fmt(r[m]) for m in shown))
    contexts = Counter(context_of(r) for r in rows)
    print("\nRecordings per map and mode: " + ", ".join(
        f"{mp} {'team' if team else 'duel/FFA'} {n}" for (mp, team), n in contexts.most_common()))
    print("\nWhich measures tell players apart within a map and mode "
          "(between-player spread / one player's spread across demos):")
    print(f"  {'measure':18s} {'between':>8s} {'within':>8s} {'ratio':>6s} {'players':>7s} {'repeat':>6s}")
    for m, between, within, ratio, players, repeat in sorted(
            separation(rows), key=lambda x: -(x[3] if x[3] is not None else -1)):
        print(f"  {m:18s} {fmt(between, 8)} {fmt(within, 8)} {fmt(ratio, 6)} {players:7d} {repeat:6d}")
    if skipped:
        print("\nnot measured:")
        for why, count in skipped.most_common():
            print(f"  {count:4d}  {why}")
    if args.json:
        players = defaultdict(list)
        for r in rows:
            players[r["player"]].append(r)
        summary = {p: {m: (statistics.mean([r[m] for r in rs if r.get(m) is not None])
                           if any(r.get(m) is not None for r in rs) else None) for m in MEASURES}
                   for p, rs in players.items()}
        for p, rs in players.items():
            summary[p]["demos"] = [r["demo"] for r in rs]
            summary[p]["alive_s"] = sum(r["alive_s"] for r in rs)
        os.makedirs(os.path.dirname(os.path.abspath(args.json)), exist_ok=True)
        with open(args.json, "w", encoding="utf-8") as f:
            json.dump({"rows": rows, "players": summary}, f, indent=1)
        print(f"\nwrote {args.json}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
