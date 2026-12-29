"""Linux lighting checks. Run from WinQuake after make glquake with registered Quake data."""

import argparse
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from smoke import content, run_script, stage


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--data", type=Path, required=True, help="Quake folder containing id1")
    args = parser.parse_args()
    packs = content(args.data.resolve()).get("id1", [])
    if not any(p.name.lower() == "pak1.pak" for p in packs):
        parser.error("E2M1 and DM3 need registered data with id1/pak1.pak")
    with tempfile.TemporaryDirectory(prefix="upquake-light-") as tmp:
        base = Path(tmp)
        test = base / "lighting"
        flags = subprocess.check_output(["sdl2-config", "--cflags"], text=True).split()
        subprocess.run(["cc", "-I.", *flags, "-DGLQUAKE", "-ffunction-sections", "-fdata-sections",
                        "tests/lighting.c", "mathlib.c", "-Wl,--gc-sections", "-lm", "-o", test], cwd=ROOT, check=True)
        subprocess.run([test], check=True)
        print("PASS panel timing, bounce color and model light blending")
        stage(base / "id1", packs)
        env = dict(os.environ, SDL_VIDEODRIVER="offscreen", SDL_AUDIODRIVER="dummy", MESA_DEBUG="1")
        cmd = [str(ROOT / "build/glquake"), "-basedir", tmp, "-userdir", str(base / "user"), "-window", "-width", "641", "-height",
               "361", "-noudp", "-nojoy", "-novsync", "+exec", "smoke.cfg"]
        wait = "wait\n" * 5
        script = (
            "map e2m1\nwait signon 30\nr_lightinfo 4096\n"
            f"r_glowlights 0\n{wait}r_glowlights 1\n{wait}"
            f"r_modelblend 0\n{wait}r_modelblend 1\n{wait}"
            "map dm3\nwait signon 30\ngod\nnoclip\n"
            f"sv_setpos 1660 400 -40 35 290\n+right\n{wait}-right\nfov 105\n{wait}"
            f"sv_setpos 1600 240 -260 15 0\n{wait}screenshot\n"
            f"sv_setpos 1660 400 -40 35 280\n{wait}screenshot\n"
            f"r_poolmist 0\nr_teleportlayers 0\n{wait}r_poolmist 2\nr_teleportlayers 2\n{wait}"
            f"sv_setpos 1290 -904 0 0 180\n{wait}r_teleportviews 0\n{wait}r_teleportviews 1\n{wait}"
            "wait\ntoggleconsole\nquit\n"
        )
        problem, log = run_script(cmd, base, base / "id1", env, script, 150)
        styles = re.findall(r"style (\d+), glowing wall", log)
        if problem or "Mesa: error" in log or not any(85 <= int(s) < 255 for s in styles):
            sys.exit(log + "\n" + (problem or "Check the OpenGL log and E2M1 panel styles"))
        captures = list((base / "user").glob("quake*/id1/quake*.tga"))
        if len(captures) != 2 or any(p.stat().st_size < 641 * 361 * 3 for p in captures):
            sys.exit(log + "\nExpected two complete DM3 captures")
        print("PASS E2M1 animated lights and DM3 waterline rendering")


if __name__ == "__main__":
    main()
