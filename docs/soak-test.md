# Soak test

[`soak_test.py`](../WinQuake/tests/soak_test.py) plays bot matches for hours to
see that upQuake lasts: that it doesn't crash, get stuck or keep using more
memory. It tests the game. To train the bots, see [Training the bots](bot-training.md).

One game plays Mash Up, the levels of Quake, Quake II and Quake III in turn,
with 15 bots, full graphics and sound. Rounds are two minutes, because changing
maps is the hardest on it. If it crashes or gets stuck, its log is kept and it's
started again.

## Run it

It needs a [built](../README.md) upQuake, Python 3 and all three games. In
PowerShell, from the repository's folder, for eight hours:

```powershell
python WinQuake\tests\soak_test.py 8 --data "C:\Games\Quake" --quake2 "C:\Games\Quake 2" --quake3 "C:\Games\Quake III Arena" --out C:\upquake-soak
```

`--out` must be a new folder each time. Before leaving it for the night, plug the
PC in and pause Windows Update. The script keeps the PC awake. On Linux, add
`--headless` to run without a window or sound.

To stop early, close the game's window, press Ctrl+C in PowerShell, or make a
file named `STOP` in the `--out` folder. The report covers what was played.

| Option | |
| --- | --- |
| `--fast` | As fast as it'll go: many more map changes, but it doesn't test drawing or sound |
| `--round-minutes 10` | Longer rounds |
| `--seed 1234` | The same order of maps as an earlier run, from its report |

## Read the result

The last line of `report.txt` is `PASSED`, or `FAILED` and why. The script's exit
status is 0 or 1 to match. It fails if:

- the game crashed or got stuck, which names the map it was on;
- memory was still growing, by over 5% from the third quarter of a run to the
  last, when every map had been loaded before;
- the game reported an error, passed over a map, or its bots failed;
- the game couldn't be started, or the test itself broke: see `error.txt`.

`Not tested` means memory couldn't be read, or the run was too short to judge it.
That takes nearly two
rounds of every map: about five and a half hours at two minutes each, or less
with `--fast`.

Also in the folder are `run1.log` and so on, each game's console log, and
`measures.csv`, with the map, memory, and an NVIDIA card's temperature, load and
memory for each minute. Frame rate isn't measured.

Your own settings, saves and bots are only read. The bots start from a copy of
yours, in `game`, and what they learn there isn't used for anything.

**Known, and not a fault:** the round clock runs while the bots work out a new
level. That's usually under 10 seconds, but about 26 on `q3:q3ctf2` and 19 on
`q3:q3dm8`, so those rounds start empty.
