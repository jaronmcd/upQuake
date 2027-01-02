# Training the bots

`train-bots` trains upQuake's bots for as many hours as you give it, and goes on
from there the next time. It's for Windows; on Linux run
`python3 WinQuake/tests/train_bots.py` with the same arguments and `--headless`.

## Run it

Build upQuake first (`.\WinQuake\make-win.cmd`). The first time, say where the
games are. They're remembered after that:

```powershell
.\WinQuake\train-bots.cmd 8 --data "C:\Games\Quake" --quake2 "C:\Games\Quake 2" --quake3 "C:\Games\Quake III Arena"
```

From then on, `8` being the hours:

```powershell
.\WinQuake\train-bots.cmd 8
```

Use a Quake folder without a `pak2.pak` or other changed levels. Routes belong to
one version of a level, and those for others are left out.

## Stopping early

Stop it whenever you like: close any of the Quake windows, press Ctrl+C in the
PowerShell window it was started from (not in a Quake window, which ignores it),
or make a file named `STOP` in the training folder. What's been learned is saved every minute, so at
most about a minute is lost, even in a crash. The next run goes on from there.

## What it does

- Four games play at once, as fast as they'll go, without drawing the levels.
  Each has 15 characters no other has, so 60 of the 64 are always playing.
- Matches are 20 minutes. A character is judged on three minutes at a time, and
  a change to its style is tried over four of those and kept if it does better.
- After four matches the games start afresh with new lineups of those who have
  played least. Changing opponents keeps them from learning to beat one group.
- Levels are played in turn, those with the fewest learned routes first.

It trains routes and four style settings: aggression, patience, range and taste
for rockets. Aim, tactics and choice of weapon don't change from playing. Each
level keeps its 1,024 most used routes for each game's movement, and most of the
stock levels have that many, so further training mostly develops the characters.

Some kept changes are luck: about 3% of those tried, by the simulation noted in
`QuakeBotCharacters.h`.

## The training folder

`upquake-training` in your user folder, unless `--home` names another:

| | |
| --- | --- |
| `report.txt` | Each round, then every character. Look for `PROBLEM` |
| `learned`, `profiles` | The routes and the characters, saved every minute |
| `history` | The characters as they were before each run |
| `logs` | A game's log, if it crashed or got stuck |

## Using what they learned

With upQuake closed, put them in your own game. Your bots are backed up first:

```powershell
.\WinQuake\train-bots.cmd --install
```

Put them in the repository for everyone, then build, try a match and commit:

```powershell
.\WinQuake\train-bots.cmd --share
```

That adds the routes to `WinQuake/bots/brain`, and to `QuakeBotLearnedStyles.inl`
the style of every character judged at least 200 times.
