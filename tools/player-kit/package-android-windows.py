#!/usr/bin/env python3
"""One Windows download: the Android kit, the matching recompiler (qilin.exe) and the setup window.

Mario Kart: Double Dash!! QilinRecomp's, for this project: the Android kit
(package-android.py's zip) unpacked, desktop-tools/ (qilin.exe, which
identifies the disc, ports the names and lifts main.dol on the PC), the
setup window (android-builder, built by its build.ps1) and its source.
"""
import argparse
from pathlib import Path
import shutil
import sys
import tempfile
import zipfile

sys.dont_write_bytecode = True  # no __pycache__ beside the sources
sys.path.insert(0, str(Path(__file__).resolve().parent / "android"))
from android_setup import extract_zip  # noqa: E402

BUILDER = "Set up Beat the Beat for Android.exe"


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("kit", type=Path, help="the Android kit's zip (package-android.py)")
    parser.add_argument("--tools", type=Path, required=True, help="the folder holding the Windows build of qilin.exe")
    parser.add_argument("--builder", type=Path, required=True, help="the setup window, built by android-builder/build.ps1")
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as temporary:
        root = Path(temporary)
        extract_zip(args.kit, root)
        folders = list(root.iterdir())
        if len(folders) != 1 or not folders[0].is_dir():
            raise RuntimeError("Expected one Android kit folder.")
        kit = folders[0]
        version = (kit / "VERSION").read_text().strip()
        desktop = kit / "desktop-tools"
        desktop.mkdir()
        shutil.copy2(args.tools / "qilin.exe", desktop / "qilin.exe")
        (desktop / "VERSION").write_text(version + "\n")
        shutil.copy2(args.builder, kit / BUILDER)
        source = Path(__file__).resolve().parent / "android-builder"
        shutil.copytree(source, kit / "builder-source")
        name = "Beat the Beat Android setup"
        args.output.parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix=".qilin-package-", dir=args.output.parent) as archive_dir:
            archive = Path(archive_dir) / "package.zip"
            with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED) as output:
                for path in sorted(kit.rglob("*")):
                    if path.is_file():
                        output.write(path, Path(name) / path.relative_to(kit))
            archive.replace(args.output)
    print(args.output)


if __name__ == "__main__":
    main()
