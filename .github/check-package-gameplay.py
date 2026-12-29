"""Play, save and reload a LibreQuake map using both engines in a release archive, and start
its glquake from a Quake II folder alone."""

import argparse
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import urllib.request
import zipfile


ROOT = Path(__file__).resolve().parents[1]
DATA_URL = "https://github.com/lavenderdotpet/LibreQuake/releases/download/v0.09-beta/lite.zip"
DATA_SHA256 = "428e736b2f01d953e09a08c60bee975bdc4a0ac2219e97fa095c8af41754da83"
MESA_URL = "https://github.com/mmozeiko/build-mesa/releases/download/26.3.1/mesa-llvmpipe-x64-26.3.1.7z"
MESA_SHA256 = "08145a3717e0c1be0d97b74b53070f14eb39cb2f7de22f84fe20d1a581299c12"


def download_verified(url, target, sha256):
    with urllib.request.urlopen(url, timeout=60) as response, target.open("wb") as output:
        shutil.copyfileobj(response, output)
    with target.open("rb") as source:
        if hashlib.file_digest(source, "sha256").hexdigest() != sha256:
            raise SystemExit(f"Checksum did not match for {target.name}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path, help="upQuake release archive")
    parser.add_argument("--software-opengl", action="store_true", help="use Mesa for OpenGL on a Windows runner")
    args = parser.parse_args()
    archive = args.archive
    if args.software_opengl and sys.platform != "win32":
        parser.error("--software-opengl is for Windows runners")
    with tempfile.TemporaryDirectory(prefix="upquake package smoke ") as temporary:
        work = Path(temporary)
        if archive.name.endswith(".zip"):
            with zipfile.ZipFile(archive) as package:
                package.extractall(work)
            build = work / archive.stem
        else:
            shutil.unpack_archive(archive, work, filter="data")
            build = work / archive.name.removesuffix(".tar.gz")

        # Quake II's game and Quake III's libraries must be there and load
        extension = {"win32": ".dll", "darwin": ".dylib"}.get(sys.platform, ".so")
        # (in processes of their own: Windows can't delete a library that's in use)
        for library, entry in (("q2game", "Q2Game_Open"), ("q3arena", "Q3Game_Open"),
                               ("q3qagame", "vmMain"), ("q3cgame", "vmMain"), ("q3ui", "vmMain"),
                               ("q3player", "Q3Player_Open")):
            subprocess.run([sys.executable, "-c", "import ctypes, sys; getattr(ctypes.CDLL(sys.argv[1]), sys.argv[2])",
                            str(build / (library + extension)), entry], check=True)

        download = work / "librequake.zip"
        download_verified(DATA_URL, download, DATA_SHA256)

        game = work / "game"
        id1 = game / "id1"
        id1.mkdir(parents=True)
        with zipfile.ZipFile(download) as data:
            for name in data.namelist():
                pack = Path(name).name.lower()
                if pack in ("pak0.pak", "pak1.pak"):
                    with data.open(name) as source, (id1 / pack).open("wb") as output:
                        shutil.copyfileobj(source, output)

        env = os.environ.copy()
        if sys.platform == "win32":
            windows = Path(os.environ["SystemRoot"])
            env["PATH"] = os.pathsep.join(map(str, (windows / "System32", windows)))
        if args.software_opengl:
            # Standard Windows runners lack a modern OpenGL driver. Change only the extracted test copy.
            driver = work / "mesa.7z"
            download_verified(MESA_URL, driver, MESA_SHA256)
            seven_zip = Path(os.environ["ProgramFiles"]) / "7-Zip" / "7z.exe"
            subprocess.run([str(seven_zip), "e", str(driver), "opengl32.dll",
                            f"-o{build}", "-y"], check=True)
            if not (build / "opengl32.dll").is_file():
                raise SystemExit("Mesa OpenGL driver is missing from the extracted test package")
        subprocess.run([sys.executable, str(ROOT / "WinQuake/smoke.py"),
                        "--data", str(game), "--build-dir", str(build),
                        "--base-map", "lq_e0m1", "--gameplay-only"], env=env, check=True)
        # There's no free Quake II data: a campaign of two small levels is made for this
        subprocess.run([sys.executable, str(ROOT / "WinQuake/tests/quake2_alone_smoke.py"),
                        "--build-dir", str(build), "--timeout", "180"], env=env, check=True)
        # Nor any free Quake III data: its engine and menus start from a baseq3 that's nearly empty
        subprocess.run([sys.executable, str(ROOT / "WinQuake/tests/quake3_native_smoke.py"),
                        "--build-dir", str(build), "--timeout", "180"], env=env, check=True)


if __name__ == "__main__":
    main()
