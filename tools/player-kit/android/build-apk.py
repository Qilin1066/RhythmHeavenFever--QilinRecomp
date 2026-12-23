#!/usr/bin/env python3
"""Build a personal APK from the Android kit, the desktop recompiler and the player's extracted disc.

The steps are the desktop launcher's (tools/player-kit/games.sh): qilin
identify checks the disc, qilin symbols ports the decomp's names (kit rhf/) to
its main.dol, and qilin lift --runtime turns main.dol into C++ (generated/).
Gradle then compiles that with the kit's runtime into the app. Nothing made
from the disc leaves this computer.
"""
import argparse
import json
import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

BUILD_TITLE = "Rhythm Heaven Fever"  # identify.cpp's downloads' name: either release
APK_NAME = "BeatTheBeat-Android.apk"
# Disc images the desktop recompiler reads itself (qilin extract): their game partition is kept
# decrypted, so no Dolphin is needed. An ISO or WBFS is encrypted: Dolphin extracts that one.
IMAGES = (".rvz", ".wia")


def is_image(path):
    return Path(path).suffix.lower() in IMAGES and Path(path).is_file()


def run(args, **kwargs):
    print("Running:", Path(str(args[0])).name, args[1] if len(args) > 1 else "", flush=True)
    subprocess.run([str(a) for a in args], check=True, **kwargs)


def file_path(path):
    value = str(Path(path).absolute())
    if os.name == "nt" and not value.startswith("\\\\?\\"):
        value = "\\\\?\\UNC\\" + value[2:] if value.startswith("\\\\") else "\\\\?\\" + value
    return Path(value)


def disc_folder(path):
    """The extracted disc: the folder holding sys, or its DATA folder (Dolphin's partition) if that does."""
    path = Path(path)
    if not (path / "sys").is_dir() and (path / "DATA" / "sys").is_dir():
        return path / "DATA"
    return path


def fingerprint(kit, disc, tools):
    """What a build folder belongs to: the kit, the disc (an image: the file itself) and the tools."""
    kit = file_path(kit)
    h = hashlib.sha256()
    for name in ("app", "gradle", "lib", "include", "rhf"):
        for path in sorted((kit / name).rglob("*")):
            if path.is_file():
                h.update(path.relative_to(kit).as_posix().encode("utf-8"))
                h.update(path.read_bytes())
    for name in ("VERSION", "build.gradle", "settings.gradle", "gradle.properties"):
        h.update((kit / name).read_bytes())
    stat = (disc if is_image(disc) else disc / "sys" / "main.dol").stat()
    return dict(schema=1, kit=h.hexdigest(), disc=str(disc), size=stat.st_size,
                modified=stat.st_mtime_ns, tools=str(tools))


def write_atomically(path, text):
    """A file that appears only whole: a run killed (or a disk full) mid-write leaves the old one."""
    temporary = path.with_name(path.name + ".new")
    temporary.write_text(text, encoding="utf-8")
    temporary.replace(path)


def generated_hash(folder):
    h = hashlib.sha256()
    for path in sorted(folder.rglob("*")):
        if path.is_file():
            h.update(path.relative_to(folder).as_posix().encode("utf-8"))
            h.update(path.read_bytes())
    return h.hexdigest()


def remove_generated(folder, work):
    # Only this builder's generated directory, never a junction out of it.
    if (folder.name != "generated" or folder.parent.resolve() != work.resolve() or
            folder.is_symlink() or (hasattr(folder, "is_junction") and folder.is_junction()) or
            not folder.resolve().is_relative_to(work.resolve())):
        raise RuntimeError("Refusing to remove a generated folder outside this build.")
    shutil.rmtree(folder)


def extract_image(qilin, image, work):
    """The image's disc as a folder in the project (work/disc), read once: again only when the image changes."""
    folder, marker = work / "disc", work / ".qilin-disc.json"
    stat = image.stat()
    wanted = json.dumps(dict(image=str(image), size=stat.st_size, modified=stat.st_mtime_ns), sort_keys=True)
    if (folder / "sys" / "main.dol").is_file() and marker.is_file() and marker.read_text(encoding="utf-8") == wanted:
        return folder
    if folder.exists():
        # Only this builder's own folder, never a link out of the project.
        if (folder.is_symlink() or (hasattr(folder, "is_junction") and folder.is_junction()) or
                folder.resolve().parent != work.resolve()):
            raise RuntimeError("Refusing to replace a disc folder outside this build.")
        shutil.rmtree(file_path(folder))
    # Claimed first: the folder appears only whole (the recompiler renames it into place).
    write_atomically(marker, wanted)
    print("Reading your disc image (no upload)...", flush=True)
    try:
        run([qilin, "extract", image, "--out", folder])
    except subprocess.CalledProcessError as error:
        if error.returncode == 4:
            raise RuntimeError("This disc image keeps its game encrypted (an ISO or WBFS renamed?), which only Dolphin reads: "
                               "convert it to RVZ in Dolphin (right-click the game, Convert File), or extract it there "
                               "(Properties, Filesystem, Extract Entire Disc), and choose that.") from None
        raise RuntimeError("Your disc image could not be read (qilin extract exit code " + str(error.returncode) +
                           "). Make it again from your disc, or extract it with Dolphin.") from None
    if not (folder / "sys" / "main.dol").is_file():
        raise RuntimeError("Your disc image was read, but it gave no sys/main.dol.")
    return folder


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("disc", type=Path, help="your SOME01 or SOMP01 revision 0 disc: the extracted folder holding sys and files, "
                                           "or its RVZ or WIA image")
    p.add_argument("--tools", required=True, type=Path, help="kit/ from the matching desktop download (qilin)")
    p.add_argument("--work", required=True, type=Path, help="a new, writable folder for the Android project")
    p.add_argument("--jobs", type=int, default=2, help="parallel compiles (default 2)")
    p.add_argument("--resume", action="store_true", help="resume only a build created by this version of the script")
    p.add_argument("--ndk", type=Path, help="optional standalone NDK r29 folder (otherwise SDK Manager's NDK)")
    a = p.parse_args()
    kit = Path(__file__).resolve().parent
    tools, work = a.tools.resolve(), a.work.resolve()
    image = a.disc.resolve() if is_image(a.disc) else None
    disc = image or disc_folder(a.disc.resolve())
    dol = disc / "sys" / "main.dol"
    if not image and not dol.is_file():
        p.error("choose your extracted disc (the folder holding sys and files) or its RVZ or WIA image")
    if a.jobs < 1:
        p.error("--jobs must be at least 1")
    if work.is_relative_to(kit):
        p.error("choose a build folder outside the downloaded kit")
    qilin = tools / ("qilin.exe" if os.name == "nt" else "qilin")
    if not qilin.is_file():
        p.error("--tools must contain qilin from the desktop kit")
    if not (tools / "VERSION").is_file() or not (kit / "VERSION").is_file():
        p.error("use the complete Android and desktop kits, including their VERSION files")
    if (tools / "VERSION").read_text(encoding="utf-8").strip() != (kit / "VERSION").read_text(encoding="utf-8").strip():
        p.error("the desktop and Android kits must have the same version")
    # Check the supported disc before porting or lifting anything.
    identified = subprocess.run([str(qilin), "identify", str(disc), "--json", "--build", BUILD_TITLE],
                                capture_output=True, text=True, encoding="utf-8", errors="replace")
    try:
        result = json.loads(identified.stdout)
    except ValueError:
        p.error("The disc-checking tool could not read the folder. " + identified.stderr.strip()[-500:])
    if not isinstance(result, dict):
        p.error("The disc-checking tool gave no answer. " + identified.stderr.strip()[-500:])
    if identified.returncode != 0 or not result.get("ok"):
        p.error(result.get("message", "this is not the supported disc"))
    env = os.environ.copy()
    env["CMAKE_BUILD_PARALLEL_LEVEL"] = str(a.jobs)
    java_home = env.get("JAVA_HOME")
    sdk = env.get("ANDROID_HOME") or env.get("ANDROID_SDK_ROOT")
    if not java_home or not sdk:
        raise RuntimeError("Open Set up Beat the Beat for Android.exe to prepare this PC, or follow the manual setup in README.txt.")
    java = Path(java_home) / "bin" / ("java.exe" if os.name == "nt" else "java")
    if not java.is_file():
        raise RuntimeError("Java was not found. Click Install dependencies in the desktop builder.")
    identity = fingerprint(kit, disc, tools)
    marker = work / ".qilin-android-build.json"
    if work.exists() and any(work.iterdir()):
        if not a.resume or not marker.is_file():
            p.error("choose a new build folder, or use --resume with a folder created by this builder")
        try:
            recorded = json.loads(marker.read_text(encoding="utf-8"))
        except ValueError:
            # Cut short (the run was killed as it wrote it, or the disk was full): every retry
            # stopped at "Expecting value". Whose build this was isn't known, so nothing made from
            # the disc in it is reused: it is all made again from this disc.
            print("This build folder's record is damaged: recompiling from the start...", flush=True)
            for name in ("generated", ".qilin-generated.json", ".qilin-disc.json"):
                stale = work / name
                if stale.is_dir() and not stale.is_symlink():
                    shutil.rmtree(file_path(stale))
                elif stale.exists() or stale.is_symlink():
                    stale.unlink()
            recorded = identity
            write_atomically(marker, json.dumps(identity, sort_keys=True))
        if recorded != identity:
            p.error("this build folder belongs to a different disc or kit; choose a new folder")
    else:
        work.mkdir(parents=True, exist_ok=True)
        write_atomically(marker, json.dumps(identity, sort_keys=True))
    # Retry repairs a cancelled copy, without overwriting another kit's build.
    for name in ("app", "gradle", "lib", "include", "rhf", "VERSION", "build.gradle",
                 "settings.gradle", "gradle.properties"):
        src, dst = kit / name, work / name
        if not dst.resolve().is_relative_to(work):
            raise RuntimeError("A project folder points outside this build. Choose a new build folder.")
        shutil.copytree(file_path(src), file_path(dst), dirs_exist_ok=True) if src.is_dir() else shutil.copy2(src, dst)
    if image:
        disc = extract_image(qilin, image, work)
        dol = disc / "sys" / "main.dol"
    generated = work / "generated"
    complete = work / ".qilin-generated.json"
    valid = (generated.is_dir() and complete.is_file() and
             complete.read_text(encoding="utf-8") == generated_hash(generated))
    if not valid:
        print("Reading and recompiling your disc (no upload)...", flush=True)
        symbols = work / "pal_symbols.txt"
        run([qilin, "symbols", dol, "--decomp", work / "rhf", "-o", symbols])
        with tempfile.TemporaryDirectory(prefix=".qilin-generated-", dir=work) as temporary:
            stage = Path(temporary)
            run([qilin, "lift", dol, "--out", stage, "--runtime", "--symbols", symbols])
            if not list(stage.glob("*.cpp")):
                raise RuntimeError("The game could not be prepared. Click Create Android app to retry.")
            digest = generated_hash(stage)
            if generated.exists():
                remove_generated(generated, work)
            # TemporaryDirectory removes its old, now absent name on exit.
            stage.rename(generated)
            write_atomically(complete, digest)
    else:
        print("Reusing the completed recompilation; resuming the Android build...", flush=True)
    version = (work / "VERSION").read_text(encoding="utf-8").strip()
    # The release's version code, as the release APK has it (build-android-apk.sh):
    # a newer personal APK installs over an older one, and Android refuses the reverse.
    parts = version.split(".")
    if all(part.isdigit() for part in parts) and 2 <= len(parts) <= 3:
        major, minor, patch = (int(part) for part in (parts + ["0"])[:3])
        version_code = major * 1000000 + minor * 1000 + patch if minor < 1000 and patch < 1000 else 1
    else:
        version_code = 1  # a development build
    # Java directly also works with the portable Python distribution and paths
    # containing spaces, ampersands or non-ASCII characters: no shell/.bat.
    command = [java, "-Dfile.encoding=UTF-8", "-Dorg.gradle.appname=gradlew", "-classpath",
               work / "gradle/wrapper/gradle-wrapper.jar", "org.gradle.wrapper.GradleWrapperMain",
               "--no-daemon", "--max-workers", str(a.jobs), "-PqilinJobs=" + str(a.jobs),
               "-PqilinVersion=" + version, "-PqilinVersionCode=" + str(version_code)]
    # The disc the code is from: the app then takes only that disc's folder on the phone (the other
    # release's main.dol under this one's code doesn't start).
    disc_id = result.get("id")
    if isinstance(disc_id, str) and re.fullmatch(r"[A-Z0-9]{6}", disc_id):
        command.append("-PqilinDiscId=" + disc_id)
    if a.ndk:
        command.append("-PqilinNdk=" + str(a.ndk.resolve()))
    run(command + ["assembleRelease"], cwd=work, env=env)
    apk = work / "app/build/outputs/apk/release/app-release.apk"
    if not apk.is_file():
        raise RuntimeError("Gradle returned successfully but did not produce the APK")
    destination = work / APK_NAME
    temporary = destination.with_suffix(".apk.new")
    shutil.copy2(apk, temporary)
    temporary.replace(destination)
    print(f"\nYour Android app: {destination}\nCopy this file to your phone and tap it to install.\n"
          f"Copy the disc's folder ({disc}) to the phone too, open Beat the Beat, choose that folder, then tap Play.")
    print("Keep the APK and generated sources private: they contain code from your disc.")


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, subprocess.CalledProcessError, RuntimeError) as e:
        sys.exit(str(e))
