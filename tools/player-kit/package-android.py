#!/usr/bin/env python3
"""Package the cross-built Android runtime and app shell; no game data or generated code.

Lays out <PACKAGE>-<version>-android-arm64/ (Mario Kart: Double Dash!!
QilinRecomp's kit, for this runtime) in a zip: tools/player-kit/android (the
app's Gradle project, build-apk.py, the Windows setup's backend), the runtime
archive (lib/), the headers the lifted code includes (include/), the decomp's
symbols and splits that qilin symbols ports (rhf/, CC0), SDL's Java activity
and Gradle wrapper, the licences and VERSION.
"""
import argparse
from pathlib import Path
import re
import shutil
import tempfile
import zipfile

PACKAGE = "RhythmHeavenFever--QilinRecomp"


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("build", type=Path, help="the Android build folder (QILIN_PLAYER_KIT=ON)")
    p.add_argument("--sdl", type=Path, required=True, help="SDL3's source (the build's _deps/sdl3-src)")
    p.add_argument("--licenses", type=Path, required=True, help="the LICENSES folder (licenses.sh's)")
    p.add_argument("--output", type=Path, required=True)
    p.add_argument("--version", help="the kit's version (default: CMakeLists.txt's)")
    a = p.parse_args()
    root = Path(__file__).resolve().parents[2]
    version = a.version or re.search(r"project\(BeatTheBeatQilinRecomp VERSION ([0-9.]+)",
                                     (root / "CMakeLists.txt").read_text(encoding="utf-8"))[1]
    with tempfile.TemporaryDirectory() as temporary:
        kit = Path(temporary) / f"{PACKAGE}-{version}-android-arm64"
        shutil.copytree(root / "tools/player-kit/android", kit, ignore=shutil.ignore_patterns(
            "__pycache__", ".gradle", "build", "generated", "local.properties", "*.apk", "*.aab", "*.keystore", "*.jks"))
        (kit / "lib").mkdir()
        shutil.copy2(a.build / "android-kit/lib/libbeatthebeat_android_kit.a", kit / "lib")
        (kit / "include").mkdir()
        for name in ("guest.hpp", "native.hpp", "native_memory.hpp"):
            shutil.copy2(root / "recomp/runtime" / name, kit / "include")
        (kit / "rhf").mkdir()
        for name in ("symbols.txt", "splits.txt"):
            shutil.copy2(root / "third_party/rhf/SOME01" / name, kit / "rhf")
        shutil.copytree(a.sdl / "android-project/app/src/main/java/org", kit / "app/src/main/java/org")
        for name in ("gradlew", "gradlew.bat", "gradle"):
            src, dst = a.sdl / "android-project" / name, kit / name
            shutil.copytree(src, dst) if src.is_dir() else shutil.copy2(src, dst)
        properties = kit / "gradle/wrapper/gradle-wrapper.properties"
        properties.write_text("distributionBase=GRADLE_USER_HOME\ndistributionPath=wrapper/dists\n"
                              "distributionUrl=https\\://services.gradle.org/distributions/gradle-8.12-bin.zip\n"
                              "distributionSha256Sum=7a00d51fb93147819aab76024feece20b6b84e420694101f276be952e08bef03\n"
                              "zipStoreBase=GRADLE_USER_HOME\nzipStorePath=wrapper/dists\n")
        shutil.copytree(a.licenses, kit / "LICENSES")
        shutil.copy2(root / "LICENSE", kit / "LICENSE.txt")
        (kit / "VERSION").write_text(version + "\n")
        a.output.parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix=".qilin-package-", dir=a.output.parent) as archive_dir:
            archive = Path(archive_dir) / "package.zip"
            with zipfile.ZipFile(archive, "w", compression=zipfile.ZIP_DEFLATED) as z:
                for path in sorted(kit.rglob("*")):
                    if path.is_file():
                        z.write(path, path.relative_to(kit.parent))
            archive.replace(a.output)
    print(a.output)


if __name__ == "__main__":
    main()
