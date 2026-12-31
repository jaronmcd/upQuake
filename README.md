# upQuake

An unofficial update to id Software's 1999 GPL release of Quake for x86-64
Linux, x86-64 Windows, and Apple Silicon Macs. It adds bounce lighting, dynamic
shadows, ragdolls, rippling liquids, positional sound, and offline deathmatch
bots. Bring your own original or 2021 rerelease game data.

[Watch the upQuake graphics showcase on YouTube (3:51)](https://youtu.be/_67xUyskfdM)

upQuake is not made or endorsed by id Software, ZeniMax or Bethesda.
Quake is their trademark.

## Quick start

Download your platform's archive from the **Artifacts** section of its GitHub
Actions build and extract it. On Ubuntu, install the SDL2 and OpenGL runtimes
(`libsdl2-2.0-0` and `libgl1`). On macOS, run `brew install sdl2-compat`. On
Windows, keep the included DLLs beside the executables.

Use `glquake` for enhanced or classic OpenGL rendering, or `quake` for software
rendering. On macOS, enhanced mode uses baked lighting with shadows for up to
two map lights and one flash. Compute-based texel lighting needs OpenGL 4.3
with cube-map arrays.

Open a terminal in the extracted folder. On Linux or macOS, run this with the
path to your Quake installation.

```sh
./glquake -basedir "/path/to/Quake"
```

On Windows, run this in PowerShell or Command Prompt.

```powershell
.\glquake.exe -basedir "C:\Games\Quake"
```

The path should contain `id1/pak0.pak` or `rerelease/id1/pak0.pak`. If both
are present, upQuake starts with the original game data. Point `-basedir` at
`Quake/rerelease` to choose the 2021 edition. If there is no Quake there, a
launcher opens. Add the folder a game is installed in by typing its path or
dropping it on the window. The launcher also finds Quake II and Quake III
Arena. `glquake` plays Quake II's campaign, with or without Quake installed: see
[Quake II's campaign](docs/console.md#quake-iis-campaign). It plays Quake III
Arena by its own rules too: see
[Quake III Arena by itself](docs/console.md#quake-iii-arena-by-itself). With Quake installed,
**Multiplayer > Bot Match** lists Quake II's and
[Quake III's arenas](docs/console.md#quake-iiis-arenas) too. You play each with
its own game's movement, weapons and status bar, or every arena as one game if
you change **Gameplay** there. Or type `botmatch 4 q2:q2dm1` in the console. See
[Quake II's gameplay](docs/console.md#quake-iis-gameplay) and
[Quake III's](docs/console.md#quake-iiis-gameplay).
Set **Gameplay** in **Single Player** to play Quake's own levels, or Quake II's,
as another game's player. Quake's mission packs can be played as Quake II too.

## Settings and saves

upQuake only reads your game folders. Settings, saves, demos, screenshots and
bot profiles go in a folder of your own, apart for each mod and for the 2021
edition (`quake/id1`, `quake/hipnotic`, `quake-rerelease/id1`).

| System | Folder |
| --- | --- |
| Linux | `~/.local/share/upQuake`, or `$XDG_DATA_HOME/upQuake` |
| macOS | `~/Library/Application Support/upQuake` |
| Windows | `%APPDATA%\upQuake` |

Use `-userdir "/path/to/folder"` to choose another. The first time a game
starts, upQuake copies the `config.cfg`, saves, console history, bot profiles
and learned bot routes it finds in the game's own folder, and leaves the
originals alone. If some can't be copied, the next start tries those again.
Two installations of the same edition share one folder, so
give one of them its own `-userdir` if you want to keep them apart.

## Playing

- Choose installed campaigns in **Single Player**. For offline deathmatch,
  open **Multiplayer → Bot Match**. Use the **Game folder** row for maps from
  another pack.
- Press **Y** during play or demos, in any of the games, to compare id's
  original look with the enhanced one. In **Options → Enhanced video**, try **Balanced** to reduce the cost
  of lighting and ragdolls.
  Adjust **Water Quality** there to tune liquid rendering independently.
  Use **Options → Video Options** for window size, fullscreen, and vsync.
- Move with WASD or the left stick. **Options → Customize controls** edits
  bindings. Press Y or Tab there to switch input devices. If Start has been
  rebound, hold Back and press Start to open the menu.
- Put Ogg Vorbis soundtrack files in the active game folder's `music/`
  directory, starting with `track02.ogg`.

See [Console commands](docs/console.md) for shortcuts and settings.

## Troubleshooting

If startup fails with `couldn't load gfx.wad`, check the `-basedir` path and
the game data files. Run with `-window` if fullscreen is causing problems.
When opening a GitHub issue, include the build or commit, OS, GPU, renderer,
game edition and pack, and steps to reproduce it. Add `-condebug` to the
launch command to write `qconsole.log` in the folder that holds the game's
[settings and saves](#settings-and-saves).

## Building from source

Run the build commands from the repository root. The Ubuntu 24.04 commands
use the same dependencies and compilers as CI.

```sh
sudo apt-get update
sudo apt-get install gcc-14 g++-14 libsdl2-dev libgl-dev libglu1-mesa-dev make
make -C WinQuake -j"$(nproc)" CC=gcc-14 CXX=g++-14
```

On Apple Silicon Macs, install Apple's Command Line Tools with
`xcode-select --install` and install [Homebrew](https://brew.sh/).

```sh
brew install sdl2-compat
make -C WinQuake -j"$(sysctl -n hw.logicalcpu)"
```

On Windows, install [MSYS2](https://www.msys2.org/) and run these commands in
its UCRT64 shell.

```sh
pacman -S make mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-SDL2
make -C WinQuake -j"$(nproc)"
```

From a Windows prompt, you can also build with `WinQuake\make-win.cmd`.
Set `MSYS2_ROOT` first if MSYS2 is installed outside `C:\msys64`.

Use the [Quick start](#quick-start) launch command from `WinQuake/build/` on
Linux or macOS, or `WinQuake\build\win\` on Windows.

## Testing and packaging

The smoke suite tests map loading, saving, reloading, and settings in both
renderers. It covers the base game plus Scourge of Armagon and Dissolution of
Eternity when installed, using original and rerelease data when available.

```sh
python3 WinQuake/smoke.py --data "/path/to/Quake"
```

Run from the repository root. On Windows use `python` and your Windows game
path. To test a download, add `--build-dir` with the extracted folder's path.
The suite opens a window on macOS and Windows and runs headlessly on Linux.

Run `make -C WinQuake check` for the map format tests, which need no game
data or SDL. With Quake data, check that both engines refuse maps they can't
play without ending the current game.

```sh
python3 WinQuake/tests/map_rejection_smoke.py --data "/path/to/Quake"
```

With Quake II data as well, check that both games' gameplay runs in `glquake`,
alone and with bots, and Quake II's in whichever of Quake's mission packs are there.

```sh
python3 WinQuake/tests/gameplay_smoke.py --data "/path/to/Quake" --quake2 "/path/to/Quake II"
```

Check that Quake II's and III's players and bots, and Quake II's monsters, move, flinch and fall on their rigs in arenas
and in the campaign, and that nothing in the game changes with ragdolls off. `--quake3` is
optional, and adds Quake III's maps, player and bots.

```sh
python3 WinQuake/tests/ragdoll_smoke.py --data "/path/to/Quake" --quake2 "/path/to/Quake II" --quake3 "/path/to/Quake III Arena"
```

With Quake III Arena's too, check its gameplay in all three games' arenas and
Quake's campaign: every kind of pickup, saves, bots, a server's choice, and a map of each game in turn.

```sh
python3 WinQuake/tests/quake3_player_smoke.py --data "/path/to/Quake" --quake2 "/path/to/Quake II" --quake3 "/path/to/Quake III Arena"
```

Check Quake II's campaign: a fight, level changes, saves, damaged saves and a
restart. `--maps` also plays and saves a little of all 39 levels, and `--walk`
goes through every exit of every level. With
`--quake3 "/path/to/Quake III Arena"` it checks Quake III's player there too.

```sh
python3 WinQuake/tests/native_smoke.py --data "/path/to/Quake" --quake2 "/path/to/Quake II" --maps --walk
```

Check Quake III Arena by itself. Without data it starts from an almost empty
folder. With your copy it plays matches of each kind to their end, and checks the
enhanced lighting, pulsing lamps, ragdolls and hit reactions there.

```sh
python3 WinQuake/tests/quake3_native_smoke.py --quake3 "/path/to/Quake III Arena"
```

Check that `glquake` starts from Quake II's folder alone. This needs no game
data. Add `--quake2` to try your own copy too.

```sh
python3 WinQuake/tests/quake2_alone_smoke.py
```

On Linux, after building `glquake`, run the lighting checks with registered
Quake data. They test panel timing and bounce color, check animated lights
in E2M1 and render above and below the water in DM3.

```sh
python3 WinQuake/tests/lighting_smoke.py --data "/path/to/Quake"
```

With all three games' files, check that a gun's flash lights each game's maps
and bounces off their walls, that what stands in it casts a shadow, and that
two deliberately damaged maps still run:

```sh
python3 WinQuake/tests/flash_smoke.py --data "/path/to/Quake" --quake2 "/path/to/Quake II" --quake3 "/path/to/Quake III Arena"
```

`lamp_smoke.py` takes the same options. It checks that a bot standing in the
light of a Quake II or III map's lamps or sun casts a shadow, that the shadow
falls on a player or an item under the bot, that Quake III's items,
players, rockets and grenades cast their own, and that nothing gets brighter:

```sh
python3 WinQuake/tests/lamp_smoke.py --data "/path/to/Quake" --quake2 "/path/to/Quake II" --quake3 "/path/to/Quake III Arena"
```

`environment_smoke.py` checks fog, sun shafts, caustics, liquid surfaces, mirrors,
portals and lightning's light on Quake III maps, and the glow round lamps on all three
games' maps. On both Quake II and Quake III maps it checks pool mist and how
lamps, weapon flashes and lightning illuminate water. `--only` runs the views
with that text in their names.

```sh
python3 WinQuake/tests/environment_smoke.py --data "/path/to/Quake" --quake2 "/path/to/Quake II" --quake3 "/path/to/Quake III Arena"
```

`weapon_effects_smoke.py` fires weapons from all three games at walls and
into water, and counts the shells they leave. It checks that railguns leave larger marks and splashes than
machineguns and that Quad Damage enlarges marks in each game. It also checks that
switching back to the original effects restores the appearance of each shot.
Use `--only shots` to run just the visual comparisons.

```sh
python3 WinQuake/tests/weapon_effects_smoke.py --data "/path/to/Quake" --quake2 "/path/to/Quake II" --quake3 "/path/to/Quake III Arena"
```

To see whether a change alters any map's light, capture the same views before
and after it and compare them pixel by pixel. `times` in place of `capture`
measures frame times, load times and memory. `--quake2` and `--quake3` are
optional.

```sh
python3 WinQuake/tests/lighting_baseline.py capture before --data "/path/to/Quake" --quake2 "/path/to/Quake II" --quake3 "/path/to/Quake III Arena"
python3 WinQuake/tests/lighting_baseline.py capture after --data "/path/to/Quake" --quake2 "/path/to/Quake II" --quake3 "/path/to/Quake III Arena"
python3 WinQuake/tests/lighting_baseline.py compare before after
```

GitHub Actions checks dedicated startup and shutdown on all three platforms
using a generated fixture. A `v` tag such as `v0.1.0` or a manual workflow run
builds archives with both engines and matching source, then tests save and
reload from the extracted binaries using LibreQuake. See
[Contributing](CONTRIBUTING.md) for the PR and release process.
[Linux workflow](.github/workflows/linux.yml) · [macOS workflow](.github/workflows/macos.yml) · [Windows workflow](.github/workflows/windows.yml)

Run the OpenGL benchmark with `python3 WinQuake/benchmark.py --data "/path/to/Quake"`.
For rerelease data, point `--data` at `Quake/rerelease` so `id1` is directly
inside it.

## Credits

- [id Software](https://github.com/id-Software/Quake), for Quake and its
  source code.
- [id Software](https://github.com/id-Software/Quake-2), for Quake II's game
  code (GPL version 2 or later, `WinQuake/thirdparty/quake2/gnu.txt`).
- [id Software](https://github.com/id-Software/Quake-III-Arena), for Quake III
  Arena's source code (GPL version 2 or later,
  `WinQuake/thirdparty/quake3/COPYING.txt`). Parts of it are zlib's, RSA Data
  Security's and Stichting Mathematisch Centrum's: see
  `WinQuake/thirdparty/quake3/notices.txt`.
- [Jolt Physics](https://github.com/jrouwe/JoltPhysics), by Jorrit Rouwé (MIT
  licence, `WinQuake/thirdparty/JoltPhysics/LICENSE`).
- [stb_vorbis and stb_image](https://github.com/nothings/stb), by Sean Barrett
  (public domain or MIT licence).

## Licence

GNU General Public License, version 2 or (at your option) any later version:
see [LICENSE](LICENSE). id's original notes on the source are in
[readme.txt](readme.txt). QuakeWorld (`QW/`) and its QuakeC (`qw-qc/`) are kept
for reference. The original DOS and Windows project files require their
historical SDKs and tools.
