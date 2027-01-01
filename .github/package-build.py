"""Stage the modern engines and matching source as a downloadable archive."""

import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path, help="directory containing the built engines")
    parser.add_argument("output", type=Path, help="directory for the completed archive")
    parser.add_argument("--runtime", type=Path, help="verified Windows runtime files and sources")
    args = parser.parse_args()
    windows = os.name == "nt"
    macos = sys.platform == "darwin"
    if windows != (args.runtime is not None):
        parser.error("Pass --runtime for a Windows build")

    subprocess.run(["git", "diff", "--quiet", "HEAD", "--"], cwd=ROOT, check=True)
    commit = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip()
    if windows:
        name = "upQuake-windows-x86_64"
    elif macos:
        name = "upQuake-macos-arm64"
    else:
        name = "upQuake-linux-x86_64"
    archive_format = "zip" if windows else "gztar"
    suffix = ".exe" if windows else ""
    args.output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="upquake-", dir=args.output) as temporary:
        work = Path(temporary).resolve()
        package = work / name
        package.mkdir()
        executables = [
            shutil.copy2(args.build / (renderer + suffix), package)
            for renderer in ("quake", "glquake")
        ]
        extension = ".dll" if windows else ".dylib" if macos else ".so"
        libraries = [
            shutil.copy2(args.build / (library + extension), package)
            for library in ("q2game", "q3arena", "q3qagame", "q3cgame", "q3ui", "q3player")
        ]
        if macos:
            for executable in [*executables, *libraries]:
                subprocess.run(["lipo", executable, "-verify_arch", "arm64"], check=True)
        brain = package / "brain"
        brain.mkdir()
        files = subprocess.check_output(
            ["git", "ls-tree", "-r", "-z", "--name-only", commit, "--", "WinQuake/bots/brain"], cwd=ROOT,
        )
        for path in (Path(os.fsdecode(file)) for file in files.split(b"\0") if file):
            if path.suffix == ".qbnm":
                shutil.copy2(ROOT / path, brain)
        shutil.copy2(ROOT / "LICENSE", package)
        (package / "licenses").mkdir()
        shutil.copy2(ROOT / "WinQuake/thirdparty/JoltPhysics/LICENSE", package / "licenses/Jolt.txt")
        shutil.copy2(ROOT / "WinQuake/thirdparty/quake2/gnu.txt", package / "licenses/Quake II.txt")
        shutil.copy2(ROOT / "WinQuake/thirdparty/quake3/COPYING.txt", package / "licenses/Quake III.txt")
        shutil.copy2(ROOT / "WinQuake/thirdparty/quake3/notices.txt", package / "licenses/Quake III notices.txt")
        for source in ("stb_vorbis.c", "stb_image.h"):
            stb = (ROOT / "WinQuake/thirdparty/stb" / source).read_text(encoding="utf-8")
            stb_license = stb.rsplit("/*", 1)[1].rsplit("*/", 1)[0].strip()
            (package / "licenses" / source).with_suffix(".txt").write_text(stb_license + "\n", encoding="utf-8")

        if windows:
            for dll in (args.runtime / "bin").glob("*.dll"):
                shutil.copy2(dll, package)
            shutil.copytree(args.runtime / "licenses", package / "licenses/msys2")
            shutil.copytree(args.runtime / "sources", package / "sources")
            shutil.copy2(args.runtime / "packages.txt", package / "licenses/msys2")
            launch = r'.\glquake.exe -basedir "C:\Games\Quake"'
            requirements = "Keep the included Windows runtime DLLs beside the executables."
        else:
            launch = './glquake -basedir "/path/to/quake"'
            if macos:
                requirements = ("Built for macOS on Apple Silicon. Install the SDL2 runtime "
                                "with Homebrew.\n\n"
                                "    brew install sdl2-compat")
            else:
                requirements = ("Built on Ubuntu 24.04 x86-64. Install the SDL2 and OpenGL runtimes "
                                "from your distribution (libsdl2-2.0-0 and libgl1 on Ubuntu).")

        (package / "START HERE.txt").write_text(
            f"upQuake build {commit}\n\n"
            f"{requirements}\n\n"
            "Extract the download and open a terminal in the extracted folder.\n"
            "Replace the example path with the folder containing your Quake data,\n"
            "with either id1/pak0.pak or rerelease/id1/pak0.pak inside it.\n\n"
            f"    {launch}\n\n"
            "If both editions are installed, pass the rerelease folder to -basedir\n"
            "to play the 2021 edition. For Quake II's campaign or Quake III Arena, pass\n"
            "the folder that holds baseq2 or baseq3 to glquake. Without a path, or if\n"
            "there is no game there, a launcher opens to choose one. Your game folders\n"
            "are only read.\n"
            "README.md says where settings and saves are kept.\n\n"
            f"Keep the {extension} files beside glquake{suffix}: they play Quake II's campaign\n"
            "and Quake III Arena. Keep the brain folder beside the executables so bots\n"
            "can use the bundled routes.\n"
            f"Use quake{suffix} for the software renderer. The matching engine source\n"
            "and README.md are in source.tar.gz.\n",
            encoding="utf-8",
        )
        subprocess.run(
            ["git", "archive", "--format=tar.gz", "--prefix=upQuake-source/",
             "-o", str(package / "source.tar.gz"), commit],
            cwd=ROOT, check=True,
        )
        subprocess.run([sys.executable, str(ROOT / ".github/check-dedicated.py"), *executables],
                       check=True)
        archive = Path(shutil.make_archive(str(work / name), archive_format, work, name))
        destination = args.output / archive.name
        archive.replace(destination)
        print(destination)


if __name__ == "__main__":
    main()
