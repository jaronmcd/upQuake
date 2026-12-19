# Copyright (C) 2026 the upQuake developers
# Licensed under GPL version 2 or later. See LICENSE.
"""Run four independent groups of four characters, evolving careers in private copies."""
import argparse
from concurrent.futures import ProcessPoolExecutor
import json
from pathlib import Path
import re
import shutil
import statistics

import demo_match as match


def navigation(log):
    rows = re.findall(r"arrived (\d+), stuck (\d+), failed plans (\d+), confined (\d+)", log)
    if len(rows) != 4:
        raise RuntimeError("Expected four end-of-match bot status lines")
    counts = dict(zip(("arrivals", "stuck", "failed", "confined"),
                      (sum(map(int, column)) for column in zip(*rows))))
    # Older engines have no learning counters. Keep them comparable without
    # reporting missing observations as zero.
    habits = re.findall(r"intercepts (\d+), contests (\d+), heard shots (\d+)", log)
    if habits:
        if len(habits) != len(rows):
            raise RuntimeError("Incomplete bot learning counters")
        counts.update(zip(("intercepts", "contests", "heard_shots"),
                          (sum(map(int, column)) for column in zip(*habits))))
    return counts


def outcomes(log):
    """Count server-confirmed outcomes even for short or quiet POVs."""
    totals = dict(rocket_kills=0, lava_deaths=0, self_or_world_deaths=0)
    for line in log.splitlines():
        if any(pattern.fullmatch(line) for pattern, weapon in match.di.dc.KILLS if weapon == "rl"):
            totals["rocket_kills"] += 1
        death = match.di.dc.SELF_DEATHS.fullmatch(line)
        if death:
            totals["self_or_world_deaths"] += 1
            cause = death.group(2)
            if cause in ("visits the Volcano God", "turned into hot slag", "burst into flames"):
                totals["lava_deaths"] += 1
    return totals


def careers(directory, number):
    result = {}
    for path in directory.glob("*.json"):
        profile = json.loads(path.read_text())
        career = profile["career"]
        evo = career["evolution"]
        if career["matches"] != number or evo["periods"] < number:
            raise RuntimeError(f"{path} lost career progress or did not finish a learning period")
        result[profile["name"]] = {key: evo[key] for key in ("periods", "accepted", "style", "trialKnob")}
    return result


def train(args, group):
    root = args.output / f"group-{group}"
    root.mkdir()
    prior = None
    reference = json.loads(args.reference.read_text())
    reports = []
    for i in range(args.rounds):
        args.map = args.maps[(i + group) % len(args.maps)]
        output = root / f"{i+1:03d}-{args.map}"
        output.mkdir()
        demos = match.record(args, output, pool=group*4, previous=prior, fast=True)
        prior = output / "profiles"
        people = [r for r in reference if r["kind"] == "nq" and r["map"] == args.map
                  and r.get("team") is False and r["contact_s"] >= 20]
        players = []
        for job in match.di.unique_jobs([str(demos)], "bot", str(args.data), (".dem",)):
            name, rows, error = match.di.work(job)
            if error:
                raise RuntimeError(f"{name} {error}")
            players.extend(r for r in rows if r["map"] == args.map and r["contact_s"] >= 20)
        log = (output / "server.log").read_text(errors="replace")
        report = dict(map=args.map, group=group, round=i+1, profiles=careers(prior, i+1),
                      navigation=navigation(log), outcomes=outcomes(log),
                      humans=len(people), bots=len(players), metrics=match.compare(people, players))
        (output / "report.json").write_text(json.dumps(report, indent=2, allow_nan=False))
        reports.append(report)
        if (i+1) % 5 == 0:
            print(f"Group {group} completed {i+1} of {args.rounds}", flush=True)
    return reports


def summarize(rounds):
    by_map = {}
    for level in sorted({r["map"] for r in rounds}):
        games = [r for r in rounds if r["map"] == level]
        counts = {k: sum(r["navigation"][k] for r in games) for k in games[0]["navigation"]}
        events = {k: sum(r["outcomes"][k] for r in games) for k in games[0]["outcomes"]}
        metrics = {}
        for name in match.METRICS:
            values = [r["metrics"][name] for r in games if name in r["metrics"]]
            if values:
                metrics[name] = dict(matches=len(values), human=values[0]["human"],
                                     median=statistics.median(v["bot"] for v in values),
                                     inside=sum(v["status"] == "inside" for v in values))
        by_map[level] = dict(matches=len(games), navigation=counts, outcomes=events, metrics=metrics,
                             reference_segments=games[0]["humans"], bot_segments=sum(r["bots"] for r in games))
    return by_map


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--engine", type=Path, default=Path("WinQuake/build/quake"))
    p.add_argument("--data", type=Path, required=True)
    p.add_argument("--reference", type=Path, required=True, help="demo_input.py --only nq JSON")
    p.add_argument("--output", type=Path, required=True)
    p.add_argument("--rounds", type=int, default=50, help="matches per group")
    p.add_argument("--seconds", type=int, default=210)
    p.add_argument("--jobs", type=int, choices=range(1, 5), default=4)
    p.add_argument("--maps", nargs="+", default=["dm2", "dm4", "dm6"])
    p.set_defaults(bots=4, skill=3)
    args = p.parse_args()
    if args.rounds < 1 or args.seconds < 190 or any(not re.fullmatch("[a-z0-9_]+", m) for m in args.maps):
        p.error("Use positive rounds, at least 190 seconds, and simple map names")
    if args.output.exists():
        p.error("Use a new output directory")
    args.output.mkdir(parents=True)
    with ProcessPoolExecutor(args.jobs) as workers:
        results = list(workers.map(train, [args]*4, range(4)))
    rounds = [row for group in results for row in group]
    export = args.output / "profiles"
    export.mkdir()
    for group in results:
        last = group[-1]
        folder = args.output / f"group-{last['group']}" / f"{last['round']:03d}-{last['map']}" / "profiles"
        for path in folder.glob("*.json"):
            shutil.copyfile(path, export / path.name)
    if len(careers(export, args.rounds)) != 16:
        raise RuntimeError("Expected 16 distinct character profiles")
    summary = dict(matches=len(rounds), seconds=args.seconds, maps=summarize(rounds),
                   profiles={name: profile for group in results for name, profile in group[-1]["profiles"].items()})
    (args.output / "summary.json").write_text(json.dumps(summary, indent=2))
    print(len(rounds), "matches completed")


if __name__ == "__main__":
    main()
