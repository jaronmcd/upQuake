"""Check that each given Quake executable can start and stop a dedicated server."""

import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile


def main():
    executables = [Path(name).resolve() for name in sys.argv[1:]]
    if not executables:
        raise SystemExit("usage: check-dedicated.py executable [executable ...]")

    env = os.environ.copy()
    if os.name == "nt":
        windows = Path(os.environ["SystemRoot"])
        env["PATH"] = os.pathsep.join([str(windows / "System32"), str(windows)])

    with tempfile.TemporaryDirectory(prefix="upquake startup ") as directory:
        base = Path(directory)
        game = base / "id1"
        game.mkdir()
        # An empty WAD is sufficient for dedicated startup.
        header = "<4sii"
        (game / "gfx.wad").write_bytes(struct.pack(header, b"WAD2", 0, struct.calcsize(header)))
        (game / "quake.rc").write_text("quit\n", encoding="ascii")

        for executable in executables:
            result = subprocess.run(
                [str(executable), "-basedir", str(base), "-userdir", str(base / "user"), "-dedicated", "-noudp"],
                cwd=base, env=env, stdin=subprocess.DEVNULL,
                stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                text=True, errors="replace", timeout=30,
            )
            if result.returncode != 0 or "Quake Initialized" not in result.stdout:
                print(result.stdout, end="")
                raise SystemExit(f"{executable.name} failed the startup check (exit {result.returncode})")
            print(f"{executable.name} started and shut down successfully")


if __name__ == "__main__":
    main()
