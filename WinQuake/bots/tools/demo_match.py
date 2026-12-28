# Copyright (C) 2026 the upQuake developers
# Licensed under GPL version 2 or later. See LICENSE.
"""Record an offline botmatch and compare each POV against same-map human NetQuake demos."""
import argparse
import json
import re
from pathlib import Path
import shutil
import statistics
import struct
import subprocess
import tempfile
import time

import numpy as np

import demo_input as di

METRICS = ("turn_med_contact", "turn_p90_contact", "sub_dur_med_contact",
           "turn_corrected_contact", "turn_back_contact", "react_turn_med",
           "shot_err_rl", "shot_err_lg", "rl_height", "blind_share",
           "jumps_per_min_contact", "strafe_toward_rl", "strafe_toward_lg",
           "toward_after_in", "toward_after_out", "shots_per_min")


def clock(path, offset, last):
    """Follow complete demo blocks only. The server starts frame messages with svc_time."""
    with path.open("rb") as stream:
        if not offset:
            if not stream.readline(32).endswith(b"\n"):
                return offset, last
            offset = stream.tell()
        stream.seek(offset)
        while True:
            header = stream.read(16)
            if len(header) != 16:
                return offset, last
            size = struct.unpack_from("<i", header)[0]
            if not 0 <= size <= 1048576:
                raise ValueError("Invalid demo block size")
            payload = stream.read(size)
            if len(payload) != size:
                return offset, last
            if size >= 5 and payload[0] == 7:
                last = struct.unpack_from("<f", payload, 1)[0]
            offset = stream.tell()


def record(args, output, *, pool=None, previous=None, fast=False):
    with tempfile.TemporaryDirectory(prefix="botmatch-") as tmp:
        demos = Path(tmp) / "demos"
        demos.mkdir()
        # Give the server an isolated id1. No personal config, careers or route memory.
        data = Path(tmp) / "id1"
        data.mkdir()
        for name in ("pak0.pak", "pak1.pak"):
            pak = next((p for p in args.data.iterdir() if p.name.lower() == name), None)
            if not pak:
                raise FileNotFoundError(name)
            shutil.copyfile(pak, data / name)
        user = Path(tmp) / "user"
        profiles = user / "quake" / "id1" / "bots" / "BotProfiles"
        if previous is not None:
            shutil.copytree(previous, profiles)
        training = pool is not None
        cmd = [str(args.engine.resolve()), "-basedir", tmp, "-userdir", str(user), "-dedicated", str(args.bots + 1),
               "-noudp", "-nocdaudio", "-QuakeBotDemos=" + str(demos), "+sys_ticrate", ".0001" if fast else ".004", "+host_maxfps", "0",
               "+host_framerate", ".05", "+sv_botmemory", "0", "+sv_botprofiles", "2" if training else "0",
               "+skill", str(args.skill), "+botmatch", str(args.bots), args.map]
        if training:
            cmd.insert(1, f"-QuakeBotCharacterPool={pool}-{pool + args.bots - 1}")
        with (output / "server.log").open("w") as log, subprocess.Popen(
                cmd, stdin=subprocess.PIPE, stdout=log, stderr=subprocess.STDOUT, cwd=tmp) as proc:
            try:
                deadline = time.monotonic() + args.seconds * 2 + 60
                offset = elapsed = 0
                path = None
                while elapsed < args.seconds:
                    if proc.poll() is not None or time.monotonic() > deadline:
                        raise RuntimeError("Match stopped or timed out. Check server.log")
                    time.sleep(.02 if fast else .25)
                    path = path or next(demos.glob("*.dem"), None)
                    if path:
                        offset, elapsed = clock(path, offset, elapsed)
                proc.communicate(b"quit\n", timeout=15)
                if proc.returncode:
                    raise RuntimeError("Server failed. Check server.log")
            finally:
                if proc.poll() is None:
                    proc.kill()
        if len(list(demos.glob("*.dem"))) != args.bots:
            raise RuntimeError("Missing bot recordings. Check server.log")
        if training:
            if len(list(profiles.glob("*.json"))) != args.bots or list(profiles.glob("*.bad")):
                raise RuntimeError("Profile save or load failed. Check server.log")
            shutil.move(str(profiles), output / "profiles")
        shutil.move(str(demos), output / "demos")
    return output / "demos"


def compare(humans, bots):
    report = {}
    for metric in METRICS:
        people = [r[metric] for r in humans if r.get(metric) is not None]
        players = [r[metric] for r in bots if r.get(metric) is not None]
        if people and players:
            low, mid, high = np.percentile(people, (10, 50, 90))
            value = statistics.median(players)
            report[metric] = dict(human_n=len(people), bot_n=len(players), p10=float(low),
                                  human=float(mid), p90=float(high), bot=value,
                                  status="low" if value < low else "high" if value > high else "inside")
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine", type=Path, default=Path("WinQuake/build/quake"))
    parser.add_argument("--data", type=Path, required=True)
    parser.add_argument("--reference", type=Path, required=True, help="demo_input.py --only nq --json output")
    parser.add_argument("--output", type=Path, required=True, help="new directory")
    parser.add_argument("--recorded", type=Path, help="reuse existing bot POV demos")
    parser.add_argument("--map", default="dm4")
    parser.add_argument("--seconds", type=int, default=240)
    parser.add_argument("--bots", type=int, choices=range(2, 16), default=4)
    parser.add_argument("--skill", type=int, choices=range(4), default=3)
    args = parser.parse_args()
    if not re.fullmatch("[a-z0-9_]+", args.map):
        parser.error("Use a simple lowercase map name")
    humans = [r for r in json.loads(args.reference.read_text()) if r["kind"] == "nq"
              and r["map"] == args.map and r.get("team") is False and r["contact_s"] >= 20]
    if not humans:
        parser.error("No matching non-team human recordings. Rebuild the reference or choose another map.")
    if args.seconds < 150:
        parser.error("Allow at least 150 game seconds for the 120 seconds alive filter.")
    output = args.output.resolve()
    if output.exists():
        parser.error("Choose a new output directory to keep previous matches intact.")
    output.mkdir(parents=True)
    demos = args.recorded or record(args, output)
    bots = []
    for job in di.unique_jobs([str(demos)], "bot", str(args.data), (".dem",)):
        name, rows, error = di.work(job)
        if error:
            raise RuntimeError(f"{name} {error}")
        bots.extend(r for r in rows if r["map"] == args.map and r["contact_s"] >= 20)
    if not bots:
        parser.error("No qualifying bot POVs. Check the log and try a longer match.")
    report = compare(humans, bots)
    result = dict(map=args.map, human_segments=len(humans), bot_segments=len(bots),
                  metrics=report, players=bots,
                  match=None if args.recorded else dict(engine=str(args.engine), bots=args.bots,
                                                       skill=args.skill, seconds=args.seconds))
    (output / "report.json").write_text(json.dumps(result, indent=2, allow_nan=False))
    print(f"{args.map}  {len(humans)} human and {len(bots)} bot segments")
    for key, row in report.items():
        print(f"{key:25} humans {row['human']:7.3f}  bots {row['bot']:7.3f}  n={row['bot_n']}  {row['status']}")


if __name__ == "__main__":
    main()
