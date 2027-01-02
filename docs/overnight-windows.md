# Overnight run on the Windows PC

One 12-hour session on the Windows machine (i9, GTX 1080) does two jobs:

1. **Training, up to a quarter of the time.** Several games at once, as fast as they'll go,
   teach the bots routes through the levels of Quake, Quake II and Quake III, for all
   three kinds of movement.
2. **Mash Up, the rest of the night.** One game with full graphics plays Quake,
   Quake II and Quake III maps in turn with 15 mixed bots and 20-minute matches.
   The bots' characters develop here.
   If it crashes or stops changing maps, its log is kept and it's started again.

[`WinQuake/tests/overnight.py`](../WinQuake/tests/overnight.py) runs all of it.
It has run a whole night on Windows. After changing anything, do the ten-minute trial below first.

Training is work for the processor. The 1080 is used only in the Mash Up part.

## Before you start

- The branch is `engine-unification`. It needs commit `c58c87f` or later, and
  this file and the script with it.
- [MSYS2](https://www.msys2.org/), to build, and Python 3 from
  [python.org](https://www.python.org/downloads/windows/), to run the script.
- Quake, Quake II and Quake III Arena, with their `id1`, `baseq2` and `baseq3`.

Once, in MSYS2's **UCRT64** shell:

```sh
pacman -S make mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-SDL2
```

Then in PowerShell, from the repository's folder:

```powershell
git switch engine-unification
git pull
.\WinQuake\make-win.cmd
```

That makes `WinQuake\build\win\glquake.exe`. If MSYS2 isn't in `C:\msys64`, set
`$env:MSYS2_ROOT` to its folder first.

Before leaving it for the night:

- Plug it in, and pause Windows Update so it doesn't restart. The script keeps
  the PC awake while it runs.
- Close other programs. Game windows will open and may take the mouse, so the
  PC can't be used for anything else meanwhile.

## 1. The trial, about ten minutes

Put your own folders in these, and keep the PowerShell window for the next step:

```powershell
$games = "--data", "C:\Games\Quake", "--quake2", "C:\Games\Quake 2", "--quake3", "C:\Games\Quake III Arena"
python WinQuake\tests\overnight.py @games --out C:\upquake-trial --trial
```

It trains on three levels and then plays four-minute Mash Up matches. It worked if:

- the report has no line with `PROBLEM`;
- the training pass says it found more routes;
- Mash Up played several rounds on different maps, and looked and ran right.

If it didn't, stop here and send back `C:\upquake-trial`.

## 2. The night

```powershell
python WinQuake\tests\overnight.py @games --out C:\upquake-night
```

`--out` must be a new folder each time.

**Stopping early loses nothing much.** What the bots have learned is copied to
`learned` (routes) and `profiles` (characters) in that folder every minute. Press
Ctrl+C, or make a file named `STOP` in the folder, and it saves and ends its games.

Add `--fast` to play the matches as fast as they'll go, without drawing the
levels. That's many more matches in a night, but nothing to watch, and it doesn't
test the graphics. `--round-minutes` sets a match's length. Bots' characters are
judged on three minutes of play at a time, so shorter rounds teach them nothing.

It trains with eight games at once, or half the processor's threads if that's
fewer. On the Linux machine (i9-13900H) a short pass over all 44 arenas took
about 8 minutes that way, and 14 games did hardly more in all than 8. To try
another number, add `--jobs 12`. Training ends when a pass finds under 1% more
routes, or when there's no time for another.

Your own settings, saves and bots in `%APPDATA%\upQuake` are only read: training
starts from a copy of what your bots know and also uses the routes that ship
with upQuake.

## 3. In the morning

Read `C:\upquake-night\report.txt`.

| Look for | Good | Needs a look |
| --- | --- | --- |
| Mash Up runs | One, ending with `the time is up` | More than one, or any `PROBLEM` |
| Memory | Halfway and at the end about the same | Still growing at the end |
| `the game said` | Nothing | Any line: a map was passed over, or the bots failed |
| Training passes | Each finds fewer new routes | `PROBLEM`, or arenas no bots had joined |

On Linux, memory levelled out at about 580 to 600 MB after every map had been
played. The Windows figure may differ; whether it levels out is what matters.

`measures.csv` has the map, memory, and the 1080's temperature and load for each
minute. The script doesn't measure frame rate, so note anything that looked slow.

**Known, and not a fault:** the round clock runs while the bots work out a new
arena. That's usually under 10 seconds, but about 26 on `q3:q3ctf2` and 19 on
`q3:q3dm8`, so those rounds start empty.

## 4. What to bring back

Zip `C:\upquake-night` without its `train` folder. What matters in it:

- `report.txt`, `measures.csv` and every `.log`;
- `soak\quake\id1\bots\BotNavigationMemory`: all the routes learned, by training
  and through the night;
- `before`: what the bots knew at the start, to compare.

Add the Windows version and the NVIDIA driver's version.

## Using what they learned

**Characters:** with the game closed, copy `profiles` from the night's folder to
`%APPDATA%\upQuake\quake\id1\bots\BotProfiles`. The next night starts from those.

**Routes, on this PC, now:** with the game closed, make a copy of
`%APPDATA%\upQuake\quake\id1\bots\BotNavigationMemory`, then copy the night's
`BotNavigationMemory` files over the ones there. They started from yours, so
nothing is lost unless you've played since the night began.

**For everyone:** add them to the routes that come with upQuake, then build,
try a bot match and commit `WinQuake/bots/brain`:

```powershell
python WinQuake\bots\tools\teach_brain.py C:\upquake-night
```

It combines the training and soak routes with the bundled routes, so nights
from several machines add up. Each level keeps up to 1,024 of the most used
routes per player ruleset. Routes are checked against the level, movement
settings and Quake's `progs.dat` before loading.

Nobody has checked yet that routes learned on Windows load on Linux. The game
walks each route again before trusting it, and logs
`Bot memory <map>: loaded N/M successful routes`, which will show it.

To give everyone a character's style too, put its `style` from `profiles` (in
thousandths there) in `WinQuake/bots/QuakeBotLearnedStyles.inl` and build.

**What this teaches is routes.** The Mash Up part also develops each bot's four
style settings, in a `BotProfiles` folder beside the routes. Aim, tactics and
choice of weapon don't change from playing; those are work on the code.
