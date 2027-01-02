#!/usr/bin/env python3
# Copyright (C) 2026 the upQuake developers
# Licensed under GPL version 2 or later. See LICENSE.
"""Adds what bots learned to bots/brain, the routes that come with upQuake.

Give it a training folder (tests/train_bots.py), a folder of .qbnm files, or one file. Routes for the
same level and movement are combined; QuakeBotNavMemory.cpp has the format."""

import argparse
import hashlib
import math
from pathlib import Path
import re
import struct
import sys
import tempfile

BRAIN = Path(__file__).resolve().parents[1] / "brain"
MAGIC, VERSION, MOST = 0x4D4E4251, 2, 1024
ROUTE = struct.Struct("<12f2I")     # from, to, bounds, times walked, kind
LEGACY_ROUTE = struct.Struct("<12fI")
NEAR = .001                         # closer than this, the game calls two routes one


def valid_route(route):
    if not all(math.isfinite(value) and abs(value) <= 1048576 for value in route[:12]):
        return False
    distance = math.dist(route[:3], route[3:6])
    if not (1 <= distance <= 8192 and route[12] > 0 and route[13] in (0, 1)):
        return False
    for axis, offset in enumerate((0, 0, 24)):
        low, high = route[6 + axis], route[9 + axis]
        if not (0 <= high - low <= 8192 and low <= route[axis] + offset <= high
                and low - 24 <= route[3 + axis] + offset <= high + 24):
            return False
    return True


def read(path):
    data = path.read_bytes()
    if len(data) < 97 or hashlib.sha1(data[:-20]).digest() != data[-20:]:
        raise ValueError(f"{path}: damaged")
    magic, version, length, count = struct.unpack_from("<4I", data)
    start = 16 + length + 60
    layout = LEGACY_ROUTE if version == 1 else ROUTE
    if (magic != MAGIC or version not in (1, VERSION) or not 1 <= length <= 64
            or count > MOST or len(data) != start + count * layout.size + 20):
        raise ValueError(f"{path}: not a file of routes this knows")
    level = data[16:16 + length]
    if not re.fullmatch(rb"[A-Za-z0-9_:-]+", level):
        raise ValueError(f"{path}: invalid level name")
    stem = "map-" + level.decode("ascii").lower().replace(":", "@")
    if path.stem not in (stem, stem + "@player2", stem + "@player3"):
        raise ValueError(f"{path}: filename does not match level {level.decode('ascii')}")
    bsp, graph, movement = (data[16 + length + i * 20:36 + length + i * 20] for i in range(3))
    routes = list(layout.iter_unpack(data[start:-20]))
    if version == 1:
        routes = [(*route, 0) for route in routes]
    if not all(map(valid_route, routes)):
        raise ValueError(f"{path}: invalid route")
    return level, bsp, graph, movement, routes


def write(path, level, bsp, graph, movement, routes):
    data = struct.pack("<4I", MAGIC, VERSION, len(level), len(routes)) + level + bsp + graph + movement
    data += b"".join(ROUTE.pack(*route) for route in routes)
    data += hashlib.sha1(data).digest()
    if path.exists() and path.read_bytes() == data:
        return
    with tempfile.TemporaryDirectory(dir=path.parent) as folder:
        temporary = Path(folder) / path.name
        temporary.write_bytes(data)
        temporary.replace(path)


def combine(*sets):
    """Each route once, as walked most, and the most walked first"""
    kept, near = [], {}
    for route in sorted((route for routes in sets for route in routes), key=lambda route: -route[12]):
        at = round(route[0])
        if any(all(abs(a - b) <= NEAR for a, b in zip(route[:6], other[:6]))
                for place in (at - 1, at, at + 1) for other in near.get(place, ())):
            continue
        near.setdefault(at, []).append(route)
        kept.append(route)
        if len(kept) == MOST:
            break
    return kept


def source_files(source):
    if source.is_file() and source.suffix == ".qbnm":
        return [source]
    # Keep training results even if the soak was interrupted or written elsewhere.
    for directories in (("soak/quake/id1/bots/BotNavigationMemory", "learned"), (".",)):
        files = [file for directory in directories for file in sorted((source / directory).glob("*.qbnm"))]
        if files:
            return files
    raise ValueError(f"{source}: no routes there")


def teach(source, brain):
    files = source_files(source)
    by_name = {}
    for path in files:
        by_name.setdefault(path.name, []).append(read(path))
    before = after = 0
    updates = []
    for name, snapshots in by_name.items():
        destination = brain / name
        if destination.exists():
            old = read(destination)
            before += len(old[4])
            snapshots.insert(0, old)
        level, bsp, graph, movement, _ = snapshots[0]
        compatible = [routes for other_level, other_bsp, _, other_movement, routes in snapshots
                      if (other_level.lower(), other_bsp, other_movement) == (level.lower(), bsp, movement)]
        if len(compatible) != len(snapshots):
            print(f"{name}: skipped routes for another version of the level or movement")
        if len(compatible) == 1 and destination.exists():
            after += len(compatible[0])
            continue
        routes = combine(*compatible)
        after += len(routes)
        updates.append((destination, level, bsp, graph, movement, routes))
    brain.mkdir(parents=True, exist_ok=True)
    for update in updates:
        write(*update)
    print(f"{len(files)} files from {source}: {before} routes before, {after} now")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("learned", type=Path, nargs="?", help="a training folder, a folder of .qbnm files, or one file")
    parser.add_argument("--brain", type=Path, default=BRAIN)
    parser.add_argument("--check", action="store_true", help="only see that every file there is sound")
    args = parser.parse_args()
    if args.check:
        files = sorted(args.brain.glob("*.qbnm"))
        total = 0
        for path in files:
            routes = read(path)[4]
            if len(combine(routes)) != len(routes):
                sys.exit(f"{path}: has a route twice")
            total += len(routes)
        if not files:
            sys.exit(f"{args.brain}: no routes there")
        print(f"brain: {total} routes in {len(files)} files")
        return
    if not args.learned:
        parser.error("name the folder to learn from")
    teach(args.learned, args.brain)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError) as error:
        sys.exit(str(error))
