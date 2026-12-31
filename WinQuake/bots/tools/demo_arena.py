# Copyright (C) 2026 the upQuake developers
# Licensed under GPL version 2 or later. See LICENSE.
"""Measure player movement in Quake II protocol 34 and Quake III 67/68 demos.

Read only the recorder's player state. Never load mods, run commands, or
interpolate across missing snapshots. Output is a per-recording JSON report.
"""
import argparse
from collections import Counter
from dataclasses import dataclass
import json
import math
from pathlib import Path
import re
import statistics
import struct


@dataclass
class Sample:
    ms: int
    client: int
    live: bool
    vx: float
    vy: float
    yaw: float
    health: int
    armor: int
    weapon: int
    ground: bool
    damage_event: int = 0
    followed: bool = False


def packets(path, arena):
    with path.open("rb") as stream:
        while header := stream.read(8 if arena else 4):
            seq, size = struct.unpack("<ii", header) if arena else (0, struct.unpack("<i", header)[0])
            if size == -1:
                return
            if size == 0 and not arena:
                continue
            if not 0 < size <= 65536:
                raise ValueError("invalid message length")
            data = stream.read(size)
            if len(data) != size:
                raise ValueError("short message")
            yield seq, data
    raise ValueError("missing end marker")


def quake2(path, info):
    # svc_frame, svc_playerinfo and the PS_* layout in Quake II cl_ents.c.
    # Only accept frames with a complete chain back to an undelta'd state.
    history = {}
    client = None
    for _, data in packets(path, False):
        if data[0] == 12:
            if client is not None:
                info["stopped_at_map_change"] = True
                break
            if struct.unpack_from("<i", data, 1)[0] != 34:
                raise ValueError("expected Quake II protocol 34")
            history.clear()
            client = struct.unpack_from("<h", data, data.index(0, 10)+1)[0]
        if client is None:
            continue
        if data[0] in (12, 13) and not history:
            bsp = re.search(rb'maps/([\w-]+)\.bsp\x00', data)
            if bsp:
                info["map"] = bsp[1].decode()
            key = b"\r" + struct.pack("<H", 1312+client)
            if key in data:
                name = data.split(key, 1)[1].split(b"\0")[0].split(b"\\")[0]
                info["player"] = bytes(x & 127 for x in name).decode("ascii")
        # A packet can carry a scoreboard, prints and configstrings ahead
        # of the frame. Skip whole strings, never search their contents for a tag.
        offset = 0
        while offset < len(data) and data[offset] in (4, 10, 11, 13, 15):
            offset = data.index(0, offset + {10: 2, 13: 3}.get(data[offset], 1)) + 1
        if data[offset:offset+1] != b"\x14":
            continue
        data = data[offset:]
        frame, base = struct.unpack_from("<ii", data, 1)
        pos = 11 + data[10]
        if data[pos] != 17:
            raise ValueError("expected playerinfo")
        if base > 0 and base not in history:
            info["missing_base"] += 1
            continue
        state = history[base].copy() if base > 0 else {}
        flags = struct.unpack_from("<H", data, pos+1)[0]
        pos += 3
        for bit, fmt in enumerate(("B","3h","3h","B","B","h","3h","3b","3H","3b")):
            if flags & (1 << bit):
                state[bit] = struct.unpack_from("<"+fmt, data, pos)
                pos += struct.calcsize("<"+fmt)
        for bit, length in ((12,1),(13,7),(10,4),(11,1),(14,1)):
            if flags & (1 << bit):
                if bit == 12:
                    state[bit] = data[pos]
                pos += length
        mask = struct.unpack_from("<I", data, pos)[0]
        pos += 4
        for i in range(32):
            if mask & (1 << i):
                state[32+i] = struct.unpack_from("<h", data, pos)[0]
                pos += 2
        if data[pos] != 18:
            raise ValueError("expected packet entities")
        history[frame] = state
        if len(history) > 64:
            del history[next(iter(history))]
        vx, vy, _ = state.get(2, (0,0,0))
        hp = state.get(33, 0)
        yield Sample(100*frame, client, hp > 0 and state.get(0,(0,))[0] == 0,
                     vx/8, vy/8, state.get(8,(0,0,0))[1]*360/65536, hp,
                     state.get(37,0), state.get(12,0), bool(state.get(4,(0,))[0] & 4))


# Wire codes 0..255 from thirdparty/quake3/qcommon/msg.c MSG_initHuffman
# and Huff_offsetTransmit. A high marker bit records the length of each code.
CODES = (
    6, 59, 200, 236, 417, 273, 144, 127, 53, 180, 233, 139, 147, 109, 313, 684,
    165, 600, 1008, 1016, 1501, 2035, 1579, 1827, 756, 1421, 1195, 1891, 1515, 323, 591, 468,
    119, 1235, 580, 1741, 1989, 2041, 1805, 1997, 660, 1452, 1075, 1044, 1649, 1776, 1012, 376,
    167, 451, 495, 919, 339, 433, 525, 865, 519, 753, 921, 1425, 1315, 700, 836, 1523,
    463, 208, 252, 132, 289, 337, 640, 624, 829, 1123, 1751, 1905, 925, 1707, 1479, 1843,
    812, 1181, 1387, 1899, 1491, 1393, 1507, 1587, 1239, 1739, 880, 680, 711, 773, 747, 472,
    755, 316, 939, 911, 663, 176, 321, 847, 92, 296, 701, 708, 408, 655, 268, 435,
    389, 396, 327, 377, 217, 192, 279, 281, 331, 481, 419, 371, 367, 232, 136, 229,
    95, 169, 204, 253, 271, 387, 257, 391, 359, 487, 343, 372, 971, 964, 641, 589,
    817, 1379, 896, 2007, 1067, 1349, 1131, 1085, 1835, 1273, 1251, 1605, 1323, 1073, 2027, 1465,
    788, 1529, 1331, 1068, 1757, 1473, 1821, 1489, 824, 1121, 1763, 1861, 1643, 1229, 1227, 1357,
    568, 1985, 1597, 1980, 1221, 1964, 2019, 1689, 2003, 1556, 1539, 1468, 1693, 1921, 1635, 1165,
    340, 771, 349, 96, 137, 1991, 1799, 440, 1009, 1580, 1093, 1027, 1309, 1477, 1869, 1053,
    512, 1977, 1245, 1409, 1293, 1209, 1485, 1940, 1469, 1428, 1933, 1368, 1981, 1217, 2013, 1272,
    721, 657, 1177, 1784, 1059, 1137, 1747, 1937, 201, 1585, 1287, 1633, 1571, 280, 1541, 1729,
    1495, 1264, 1733, 1792, 2001, 1960, 1565, 3328, 1029, 1880, 1785, 1448, 1721, 1677, 175, 100,
)
DECODE = {}
for symbol, code in enumerate(CODES):
    width = code.bit_length()-1
    for suffix in range(1 << (11-width)):
        DECODE[(suffix << width) | (code ^ (1 << width))] = symbol, width


class Bits:
    def __init__(self, data):
        self.end = len(data)*8
        self.data = data + bytes(3)
        self.pos = 0

    def peek(self):
        i = self.pos >> 3
        return (int.from_bytes(self.data[i:i+3], "little") >> (self.pos & 7)) & 2047

    def read(self, width=8):
        shift = width % 8
        value = self.peek() & ((1 << shift)-1)
        self.pos += shift
        while shift < width:
            symbol, size = DECODE[self.peek()]
            self.pos += size
            value |= symbol << shift
            shift += 8
        if self.pos > self.end:
            raise ValueError("short bitstream")
        return value

    def string(self):
        text = bytearray()
        while c := self.read():
            text.append(c)
        return text.decode("latin1")


# playerStateFields in Quake III msg.c. Floats have a compact integer form.
WIDTHS = (32,0,0,8,0,0,0,0,16,0,0,8,16,16,8,4,8,8,8,16,10,4,16,10,
          16,16,16,8,8,8,8,8,8,8,8,16,16,12,8,8,8,5,0,0,0,0,10,16)


def player_state(bits, old):
    state = old.copy()
    count = bits.read()
    if count > len(WIDTHS):
        raise ValueError("unexpected player state layout")
    for i in range(count):
        if not bits.read(1):
            continue
        if WIDTHS[i]:
            state[i] = bits.read(WIDTHS[i])
        elif bits.read(1):
            state[i] = struct.unpack("<f", struct.pack("<I", bits.read(32)))[0]
        else:
            state[i] = bits.read(13)-4096
    if bits.read(1) and bits.read(1):
        mask = bits.read(16)
        for i in range(16):
            if mask & (1 << i):
                state[48+i] = (bits.read(16)+32768)%65536-32768
    return state


def quake3(path, info):
    history, players = {}, {}
    for seq, data in packets(path, True):
        bits = Bits(data)
        bits.read(32)
        while True:
            op = bits.read()
            if op == 1:
                continue
            if op == 5:
                bits.read(32)
                bits.string()
                continue
            break
        if op == 2:
            if history:
                info["stopped_at_map_change"] = True
                break
            history.clear()
            players.clear()
            bits.read(32)
            while bits.read() == 3:
                idx, value = bits.read(16), bits.string()
                fields = re.split(r"\\", value.lstrip("\\"))
                config = dict(zip(fields[::2], fields[1::2]))
                if idx == 0:
                    info["map"] = config.get("mapname", "?")
                    info["mod"] = config.get("gamename", "?")
                if 544 <= idx < 608:
                    players[idx-544] = re.sub(r"\^.", "", config.get("n", "?"))
            continue
        if op != 7:
            continue
        ms, delta, flags = bits.read(32), bits.read(), bits.read()
        for _ in range(bits.read()):
            bits.read()
        if delta and seq-delta not in history:
            info["missing_base"] += 1
            continue
        state = player_state(bits, history[seq-delta] if delta else [0]*64)
        history[seq] = state
        if len(history) > 64:
            del history[next(iter(history))]
        if not all(math.isfinite(state[i]) for i in (4,5,6)):
            raise ValueError("invalid velocity or yaw")
        active = not (flags & 2 or state[34] or state[48] <= 0)
        if active and (not (state[19] & 4096) or "player" not in info):
            info["player"] = players.get(state[40], "?")
        yield Sample(ms, state[40], active, state[4], state[5], state[6],
                     state[48], state[51], state[41], state[20] != 1023, state[29], bool(state[19] & 4096))


def movement(samples, arena):
    """Count time only between live, consecutive states from one perspective."""
    live = moving = fast = air = yaw = distance = 0.
    weapons = Counter()
    pairs, heading_pairs = [], []
    run = []
    hits = 0

    def finish():
        # Match equal 400 ms windows on the same life. Omit the hit interval
        # and 200 ms on either side to reduce the influence of knockback.
        for i, (time, _, _, _, hit, _) in enumerate(run):
            if not hit:
                continue
            before, after = [], []
            for j in range(i-1, -1, -1):
                if time-run[j][0] >= 600 or run[j][4]:
                    break
                if time-run[j][0] >= 200:
                    before.append(run[j])
            for j in range(i+1, len(run)):
                if run[j][0]-time > 600 or run[j][4]:
                    break
                if run[j][0]-time > 200:
                    after.append(run[j])
            if min(sum(row[1] for row in side) for side in (before, after)) >= 350:
                pairs.append([(sum(r[2] for r in side)*1000/sum(r[1] for r in side),
                               sum(r[3]*r[1] for r in side)/sum(r[1] for r in side))
                              for side in (before, after)])
                # Direction is noisy when a player stops. Only compare
                # windows with at least 250 ms of clearly moving headings.
                travel = [[r for r in side if r[5] is not None] for side in (before, after)]
                if min(sum(r[1] for r in side) for side in travel) >= 250:
                    heading_pairs.append([sum(r[5] for r in side)*1000/sum(r[1] for r in side)
                                          for side in travel])
        run.clear()

    last = None
    for s in samples:
        a, last = last, s
        if not a or not a.live or not s.live or a.client != s.client or a.followed != s.followed or not 0 < s.ms-a.ms <= 150:
            finish()
            continue
        dt = s.ms-a.ms
        speed = math.hypot(s.vx, s.vy)
        turn = abs((s.yaw-a.yaw+180)%360-180)
        # A single point of health/armor decay isn't evidence of a hit.
        hit = s.damage_event != a.damage_event if arena else a.health+a.armor-s.health-s.armor >= 5
        hits += hit
        heading = None
        if speed >= 100 and math.hypot(a.vx, a.vy) >= 100:
            heading = abs(math.degrees(math.atan2(a.vx*s.vy-a.vy*s.vx, a.vx*s.vx+a.vy*s.vy)))
        run.append((s.ms, dt, turn, speed, hit, heading))
        live += dt
        moving += dt*(speed >= 100)
        fast += dt*(speed > 320)
        air += dt*(not s.ground)
        yaw += turn
        distance += speed*dt
        weapons[s.weapon] += dt
    finish()
    result = dict(live_s=round(live/1000, 2), hit_events=hits, paired_hits=len(pairs))
    if live:
        result.update(mean_speed=round(distance/live, 1), moving_pct=round(moving*100/live, 1),
                      over_320_pct=round(fast*100/live, 1), airborne_pct=round(air*100/live, 1),
                      yaw_deg_s=round(yaw*1000/live, 1))
        if arena:
            result["held_weapon_seconds"] = {k: round(v/1000, 2) for k,v in weapons.items()}
    if pairs:
        for metric, field in enumerate(("yaw_deg_s", "speed")):
            result["median_"+field+"_before_after"] = [
                round(statistics.median(p[side][metric] for p in pairs), 1) for side in (0,1)]
            result["median_paired_"+field+"_change"] = round(statistics.median(
                p[1][metric]-p[0][metric] for p in pairs), 1)
    result["heading_pairs"] = len(heading_pairs)
    if heading_pairs:
        result["median_paired_heading_deg_s_change"] = round(statistics.median(
            after-before for before, after in heading_pairs), 1)
    return result


def analyze(path):
    suffix = path.suffix.lower()
    if suffix not in (".dm2", ".dm_67", ".dm_68"):
        raise ValueError("unsupported recording type")
    arena = suffix != ".dm2"
    info = dict(file=path.name, game=3 if arena else 2, missing_base=0)
    samples = list((quake3 if arena else quake2)(path, info))
    # Tournaments can cut to a follow camera on death or at intermission.
    # Exclude those intervals without joining the two sides of a cut.
    if any(s.live and not s.followed for s in samples):
        info["follow_frames_omitted"] = sum(s.live and s.followed for s in samples)
        for s in samples:
            if s.followed:
                s.live = False
    subjects = {(s.client, s.followed) for s in samples if s.live}
    info["snapshots"] = len(samples)
    if len(subjects) != 1:
        info["excluded"] = "multiple perspectives" if subjects else "no live player"
        return info
    info["view"] = "follow" if next(iter(subjects))[1] else "direct"
    info.update(movement(samples, arena))
    if info["live_s"] < 120:
        info["excluded"] = "less than two minutes"
    elif info["view"] == "follow":
        info["excluded"] = "spectator follow"
    elif info["missing_base"]:
        info["excluded"] = "missing delta baseline"
    return info


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("recordings", type=Path, nargs="+")
    args = parser.parse_args()
    reports = []
    for path in args.recordings:
        try:
            reports.append(analyze(path))
        except (ValueError, IndexError, struct.error, OSError, KeyError) as exc:
            reports.append(dict(file=path.name, excluded=str(exc) or "invalid packet"))
    print(json.dumps(reports, indent=2, allow_nan=False))


if __name__ == "__main__":
    main()
