#!/usr/bin/env python3
"""Android builder checks without downloads, SDK licence acceptance or game data.

The Windows setup's backend (android_setup.py) and build-apk.py, run with
stand-ins for the recompiler, Gradle, ADB and the downloads (Mario Kart:
Double Dash!! QilinRecomp's test, for this project's steps: qilin symbols,
then qilin lift --runtime, from an extracted disc's folder).
"""
import contextlib
import hashlib
import importlib.util
import io
import json
import os
import shutil
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch
import zipfile

ROOT = Path(__file__).resolve().parents[2]
ANDROID = ROOT / "tools/player-kit/android"


def module(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    result = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(result)
    return result


setup = module("android_setup_tested", ANDROID / "android_setup.py")
build = module("build_apk_tested", ANDROID / "build-apk.py")


def response(data):
    stream = io.BytesIO(data)
    stream.headers = {"Content-Length": str(len(data))}
    return stream


class InstallerTests(unittest.TestCase):
    def test_verified_download_reuses_cache_and_replaces_corruption(self):
        data = b"official test tool"
        spec = dict(url="https://example.test/tool.zip", sha256=hashlib.sha256(data).hexdigest())
        with tempfile.TemporaryDirectory() as temporary:
            target = Path(temporary) / "tool.zip"
            with patch.object(setup.urllib.request, "urlopen", return_value=response(data)):
                setup.download(spec, target, lambda *a, **k: None)
            with patch.object(setup.urllib.request, "urlopen", side_effect=AssertionError("cache should be reused")):
                setup.download(spec, target)
            target.write_bytes(b"corrupt")
            with patch.object(setup.urllib.request, "urlopen", return_value=response(data)):
                setup.download(spec, target, lambda *a, **k: None)
            self.assertEqual(target.read_bytes(), data)

    def test_a_builder_owned_partial_tools_folder_is_replaced(self):
        # A Java folder left by a download cut short (or failed only its first, scanned start):
        # replaced, where before every retry asked the player to rename it.
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            archive = root / "jdk.zip"
            with zipfile.ZipFile(archive, "w") as z:
                z.writestr("jdk-17/bin/java", "new")
            (root / "jdk/bin").mkdir(parents=True); (root / "jdk/bin/old").write_text("partial")
            with patch.object(setup, "download", return_value=archive):
                setup.install_archive({}, "jdk.zip", root / "jdk", root, None)
            self.assertEqual((root / "jdk/bin/java").read_text(), "new")
            self.assertFalse((root / "jdk/bin/old").exists())
            # Outside the builder's folder: left alone, as before.
            outside = root / "elsewhere/jdk"; (outside / "bin").mkdir(parents=True); (root / "managed").mkdir()
            with patch.object(setup, "download", return_value=archive):
                with self.assertRaisesRegex(RuntimeError, "incomplete tools folder"):
                    setup.install_archive({}, "jdk.zip", outside, root / "managed", None)

    def test_a_failed_tool_names_its_own_reason(self):
        quiet = lambda *a, **k: None
        command = [sys.executable, "-u", "-c", "import sys; print('working'); sys.exit('this build folder belongs to a different disc')"]
        with self.assertRaisesRegex(RuntimeError, "^The build tool stopped: this build folder belongs to a different disc$"):
            setup.stream_command(command, os.environ.copy(), report=quiet)
        with self.assertRaisesRegex(RuntimeError, "^Installing on the phone stopped: "):
            setup.stream_command(command, os.environ.copy(), report=quiet, name="Installing on the phone")

    def test_older_builds_are_removed_once_one_is_built(self):
        with tempfile.TemporaryDirectory() as temporary:
            builds = Path(temporary) / "builds"
            for name in ("old", "current"):
                (builds / name).mkdir(parents=True); (builds / name / ".qilin-android-build.json").write_text("{}")
            (builds / "not ours").mkdir(); (builds / "not ours/keep.txt").write_text("keep")
            with patch.object(setup, "emit"):
                setup.prune_builds(builds / "current")
            self.assertEqual(sorted(p.name for p in builds.iterdir()), ["current", "not ours"])

    def test_archive_without_a_folder_is_a_clear_error(self):
        # A tool's zip holding only files (a damaged or changed download): a message the window
        # shows, not a StopIteration traceback.
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            archive = root / "flat.zip"
            with zipfile.ZipFile(archive, "w") as z:
                z.writestr("readme.txt", "no folder here")
            with patch.object(setup, "download", return_value=archive):
                with self.assertRaisesRegex(RuntimeError, "didn't hold the expected folder"):
                    setup.install_archive({}, "flat.zip", root / "tools" / "jdk", root, None)
            self.assertFalse((root / "tools" / "jdk").exists())

    def test_bad_checksum_does_not_install_or_leave_partial(self):
        with tempfile.TemporaryDirectory() as temporary:
            target = Path(temporary) / "tool.zip"
            with patch.object(setup.urllib.request, "urlopen", return_value=response(b"bad")):
                with self.assertRaisesRegex(RuntimeError, "could not be verified"):
                    setup.download(dict(url="https://example.test/tool.zip", sha256="0" * 64), target)
            self.assertFalse(target.exists())
            self.assertEqual(list(target.parent.iterdir()), [])

    def test_two_downloads_use_separate_partial_files(self):
        data = b"complete dependency"
        spec = dict(url="https://example.test/tool.zip", sha256=hashlib.sha256(data).hexdigest())
        with tempfile.TemporaryDirectory() as temporary:
            target = Path(temporary) / "tool.zip"

            def finish_other_download(*args, **kwargs):
                with patch.object(setup.urllib.request, "urlopen", return_value=response(data)):
                    setup.download(spec, target, lambda *a, **k: None)

            with patch.object(setup.urllib.request, "urlopen", return_value=response(data)):
                setup.download(spec, target, finish_other_download)
            self.assertEqual(target.read_bytes(), data)
            self.assertEqual(list(target.parent.iterdir()), [target])

    def test_download_with_invalid_length_still_reports_progress(self):
        data = b"complete dependency"
        spec = dict(url="https://example.test/tool.zip", sha256=hashlib.sha256(data).hexdigest())
        stream = response(data)
        stream.headers["Content-Length"] = "unknown"
        with tempfile.TemporaryDirectory() as temporary:
            target = Path(temporary) / "tool.zip"
            events = []
            with patch.object(setup.urllib.request, "urlopen", return_value=stream):
                setup.download(spec, target, lambda event, **fields: events.append((event, fields)))
            self.assertEqual(target.read_bytes(), data)
            self.assertEqual(events, [("download", dict(received=len(data), total=0))])

    def test_archives_cannot_escape_tools_directory(self):
        for name in ("../outside", "/outside", "C:/outside", "..\\outside"):
            with self.subTest(name=name), tempfile.TemporaryDirectory() as temporary:
                root = Path(temporary)
                with zipfile.ZipFile(root / "bad.zip", "w") as archive:
                    archive.writestr(name, b"bad")
                with self.assertRaisesRegex(RuntimeError, "unsafe|escapes"):
                    setup.extract_zip(root / "bad.zip", root / "tools")
                self.assertFalse((root / "outside").exists())

    def test_license_prompt_without_newline_requires_explicit_consent(self):
        with tempfile.TemporaryDirectory() as temporary:
            flag = Path(temporary) / "accepted"
            script = ("import sys;from pathlib import Path;"
                      "sys.stdout.write('SDK licence terms\\nAccept? (y/N): ');sys.stdout.flush();"
                      "answer=sys.stdin.readline().strip();"
                      "Path(sys.argv[1]).write_text(answer)")
            seen = []
            setup.stream_command([sys.executable, "-c", script, flag], os.environ.copy(),
                                 consent=lambda text: seen.append(text) or True, report=lambda *a, **k: None)
            self.assertIn("SDK licence terms", seen[0])
            self.assertEqual(flag.read_text(), "y")
            flag.unlink()
            with self.assertRaisesRegex(RuntimeError, "declined"):
                setup.stream_command([sys.executable, "-c", script, flag], os.environ.copy(),
                                     consent=lambda text: False, report=lambda *a, **k: None)
            self.assertFalse(flag.exists())

    def test_long_sdk_archive_paths_need_no_system_setting_change(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            name = "/".join(["long-library-name-" + "x" * 30] * 5) + "/sdk.jar"
            with zipfile.ZipFile(root / "sdk.zip", "w") as archive:
                archive.writestr(name, b"SDK library")
            try:
                setup.extract_zip(root / "sdk.zip", root / "tools")
                self.assertEqual((setup.file_path(root / "tools") / name).read_bytes(), b"SDK library")
            finally:
                # TemporaryDirectory needs the same extended path for cleanup.
                import shutil
                shutil.rmtree(setup.file_path(root / "tools"), ignore_errors=True)

    def test_incomplete_external_sdk_does_not_get_modified(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            with patch.dict(os.environ, {"ANDROID_HOME": str(root / "existing")}), patch.object(setup, "java17", return_value=False):
                _, sdk = setup.choose_paths(root / "managed")
                self.assertEqual(sdk, root / "managed/sdk")

    def test_complete_sdk_root_is_reused_when_android_home_is_partial(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            complete = root / "complete"
            with patch.dict(os.environ, {"ANDROID_HOME": str(root / "partial"), "ANDROID_SDK_ROOT": str(complete)}), \
                 patch.object(setup, "java17", return_value=False), \
                 patch.object(setup, "sdk_missing", side_effect=lambda sdk: [] if sdk == complete else ["SDK"]):
                _, sdk = setup.choose_paths(root / "managed")
                self.assertEqual(sdk, complete)

    def test_blank_version_files_do_not_match(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            kit, tools = root / "kit", root / "tools"
            kit.mkdir()
            tools.mkdir()
            (kit / "VERSION").write_text("  \n", encoding="utf-8")
            (tools / "VERSION").write_text("  \n", encoding="utf-8")
            with patch.object(setup, "KIT", kit):
                self.assertIn("desktop tools matching this kit's version", setup.check(root, tools)["missing"])

    def test_missing_device_list_does_not_select_startup_output(self):
        with tempfile.TemporaryDirectory() as temporary:
            result = subprocess.CompletedProcess([], 0, "*\nstartup-message\tdevice\n", "")
            with patch.object(setup.subprocess, "run", return_value=result), patch.object(setup, "stream_command") as install:
                with self.assertRaisesRegex(RuntimeError, "device list"):
                    setup.install_apk(Path(temporary), Path(temporary) / "personal.apk")
                install.assert_not_called()

    def test_no_random_phone_is_selected(self):
        with tempfile.TemporaryDirectory() as temporary:
            result = subprocess.CompletedProcess([], 0, "List of devices attached\na\tdevice\nb\tdevice\n", "")
            with patch.object(setup.subprocess, "run", return_value=result), patch.object(setup, "stream_command") as install:
                with self.assertRaisesRegex(RuntimeError, "one phone"):
                    setup.install_apk(Path(temporary), Path(temporary) / "personal.apk")
                install.assert_not_called()

    def test_phone_authorisation_is_reported(self):
        with tempfile.TemporaryDirectory() as temporary:
            result = subprocess.CompletedProcess([], 0, "List of devices attached\na\tunauthorized\n", "")
            with patch.object(setup.subprocess, "run", return_value=result):
                with self.assertRaisesRegex(RuntimeError, "authorisation|debugging prompt"):
                    setup.install_apk(Path(temporary), Path(temporary) / "personal.apk")

    def test_install_targets_the_single_authorised_phone(self):
        with tempfile.TemporaryDirectory() as temporary:
            result = subprocess.CompletedProcess(
                [], 0, "startup-message\tdevice\nList of devices attached\nphone-serial\tdevice\n", ""
            )
            with patch.object(setup.subprocess, "run", return_value=result), patch.object(setup, "stream_command") as install, contextlib.redirect_stdout(io.StringIO()):
                setup.install_apk(Path(temporary), Path(temporary) / "personal.apk")
                args = install.call_args.args[0]
                self.assertEqual(args[1:5], ["-s", "phone-serial", "install", "-r"])


class BuildTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.root = Path(self.temporary.name)
        self.kit, self.tools = self.root / "kit", self.root / "tools"
        self.kit.mkdir(); self.tools.mkdir()
        # An extracted disc's folder, as Dolphin makes it (synthetic: no game data).
        self.disc = self.root / "my disc & unicode-\u00e9"
        (self.disc / "sys").mkdir(parents=True); (self.disc / "files").mkdir()
        (self.disc / "sys/main.dol").write_bytes(b"synthetic DOL")
        self.work = self.root / "personal project & build"
        for folder in ("app/src", "gradle/wrapper", "lib", "include", "rhf"):
            (self.kit / folder).mkdir(parents=True)
        for name in ("VERSION", "build.gradle", "settings.gradle", "gradle.properties", "rhf/symbols.txt", "rhf/splits.txt",
                     "gradle/wrapper/gradle-wrapper.jar", "lib/libbeatthebeat_android_kit.a", "include/example.hpp"):
            (self.kit / name).write_text("fixture")
        for name in ("VERSION", "qilin"):
            (self.tools / (name + (".exe" if os.name == "nt" and name != "VERSION" else ""))).write_text("fixture")
        java = self.root / "Java 17/bin"; java.mkdir(parents=True)
        (java / ("java.exe" if os.name == "nt" else "java")).write_text("not executed")
        self.calls = []

    def tearDown(self):
        self.assertEqual(self.root.resolve().parent, Path(tempfile.gettempdir()).resolve())
        shutil.rmtree(build.file_path(self.root))
        self.temporary.cleanup()

    def fake_run(self, args, **kwargs):
        self.calls.append([str(a) for a in args])
        exe = Path(args[0]).stem
        if exe == "qilin" and args[1] == "extract":
            if getattr(self, "extract_code", 0):
                raise subprocess.CalledProcessError(self.extract_code, [str(a) for a in args])
            out = Path(args[args.index("--out") + 1]); (out / "sys").mkdir(parents=True); (out / "files").mkdir()
            (out / "sys/main.dol").write_bytes(b"synthetic DOL from an image")
        elif exe == "qilin" and args[1] == "symbols":
            self.assertEqual(Path(args[args.index("--decomp") + 1]).resolve(), (self.work / "rhf").resolve())
            Path(args[args.index("-o") + 1]).write_text("synthetic names")
        elif exe == "qilin" and args[1] == "lift":
            self.assertIn("--runtime", [str(a) for a in args])
            self.assertTrue(Path(args[args.index("--symbols") + 1]).is_file())
            out = Path(args[args.index("--out") + 1]); (out / "functions.hpp").write_text("fixture"); (out / "lifted_000.cpp").write_text("fixture")
        else:
            self.assertEqual(exe, "java")
            self.assertIn("org.gradle.wrapper.GradleWrapperMain", args)
            self.assertIn("assembleRelease", args)
            apk = self.work / "app/build/outputs/apk/release/app-release.apk"; apk.parent.mkdir(parents=True, exist_ok=True); apk.write_bytes(b"synthetic APK")

    def invoke(self, resume=False):
        args = ["build-apk.py", str(self.disc), "--tools", str(self.tools), "--work", str(self.work)] + (["--resume"] if resume else [])
        result = subprocess.CompletedProcess([], 0, getattr(self, "identified", '{"ok":true}'), "")
        with patch.object(build, "__file__", str(self.kit / "build-apk.py")), patch.object(sys, "argv", args), \
                patch.dict(os.environ, {"JAVA_HOME": str(self.root / "Java 17"), "ANDROID_HOME": str(self.root / "sdk")}), \
                patch.object(build.subprocess, "run", return_value=result), patch.object(build, "run", side_effect=self.fake_run), \
                contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
            build.main()

    def test_retry_reuses_completed_recompilation_and_safe_arguments(self):
        self.invoke()
        self.assertEqual([c[1] for c in self.calls[:2]], ["symbols", "lift"])
        self.assertEqual(len(self.calls), 3)
        self.assertEqual((self.work / "BeatTheBeat-Android.apk").read_bytes(), b"synthetic APK")
        self.calls.clear()
        self.invoke(resume=True)
        self.assertEqual(len(self.calls), 1)
        self.assertEqual(Path(self.calls[0][0]).stem, "java")
        self.assertEqual(Path(self.calls[0][self.calls[0].index("-classpath") + 1]).resolve(),
                         (self.work / "gradle/wrapper/gradle-wrapper.jar").resolve())

    def test_a_damaged_build_record_starts_over(self):
        # A record cut short (killed as it was written): every retry stopped at "Expecting value".
        self.invoke(); (self.work / ".qilin-android-build.json").write_text(""); self.calls.clear()
        self.invoke(resume=True)
        self.assertEqual([c[1] for c in self.calls[:2]], ["symbols", "lift"])
        self.assertEqual(json.loads((self.work / ".qilin-android-build.json").read_text(encoding="utf-8"))["schema"], 1)

    def test_the_disc_id_reaches_the_app(self):
        # The app then takes only that disc's folder (LauncherActivity, BuildConfig.DISC_ID).
        self.identified = '{"ok":true,"id":"SOMP01"}'
        self.invoke()
        self.assertIn("-PqilinDiscId=SOMP01", self.calls[-1])
        self.identified = '{"ok":true,"id":"-Pinjected=1"}'; self.calls.clear()
        self.invoke(resume=True)
        self.assertFalse(any(str(a).startswith("-PqilinDiscId") for a in self.calls[-1]))

    def test_empty_folder_from_the_folder_picker_is_accepted(self):
        self.work.mkdir(); self.invoke(resume=True)
        self.assertTrue((self.work / ".qilin-android-build.json").is_file())

    def test_partial_generation_is_repaired(self):
        self.invoke(); (self.work / "generated/functions.hpp").unlink(); self.calls.clear()
        self.invoke(resume=True)
        self.assertEqual(len(self.calls), 3)

    def test_deeply_extracted_kit_can_be_fingerprinted_and_copied(self):
        header = self.kit / "include" / ("long-folder-" * 12) / ("nested-" * 20) / "example.hpp"
        build.file_path(header.parent).mkdir(parents=True)
        build.file_path(header).write_text("synthetic deep header")
        self.invoke()
        self.assertTrue(build.file_path(self.work / header.relative_to(self.kit)).is_file())

    def test_unrelated_folder_is_never_overwritten(self):
        self.work.mkdir(); sentinel = self.work / "important.txt"; sentinel.write_text("keep")
        with self.assertRaises(SystemExit): self.invoke(resume=True)
        self.assertEqual(sentinel.read_text(), "keep")
        self.assertEqual(self.calls, [])

    def test_another_kit_cannot_reuse_a_build(self):
        self.invoke(); (self.kit / "include/example.hpp").write_text("a new runtime"); self.calls.clear()
        with self.assertRaises(SystemExit): self.invoke(resume=True)
        self.assertEqual(self.calls, [])

    def test_generated_cleanup_never_removes_an_outside_folder(self):
        outside = self.root / "outside"; outside.mkdir(); sentinel = outside / "keep"; sentinel.write_text("keep")
        with self.assertRaises(RuntimeError): build.remove_generated(outside, self.work)
        self.assertTrue(sentinel.is_file())

    def test_the_folder_above_data_is_accepted(self):
        parent = self.root / "extracted"; parent.mkdir(); self.disc.rename(parent / "DATA"); self.disc = parent
        self.invoke()
        lift = next(c for c in self.calls if c[1] == "lift")
        self.assertEqual(Path(lift[2]).resolve(), (parent / "DATA/sys/main.dol").resolve())

    def test_a_folder_without_the_disc_is_refused_before_anything_runs(self):
        (self.disc / "sys/main.dol").unlink()
        with self.assertRaises(SystemExit): self.invoke()
        self.assertEqual(self.calls, [])
        self.assertFalse(self.work.exists())

    def test_automatic_projects_separate_changed_games_and_kits(self):
        with patch.object(setup, "KIT", self.kit):
            # Use the real script with a synthetic kit's inputs.
            import shutil
            shutil.copy2(ANDROID / "build-apk.py", self.kit / "build-apk.py")
            first = setup.managed_work(self.root, self.disc, self.tools)
            self.assertEqual(first, setup.managed_work(self.root, self.disc, self.tools))
            (self.disc / "sys/main.dol").write_bytes(b"a different main.dol")
            self.assertNotEqual(first, setup.managed_work(self.root, self.disc, self.tools))
            changed = setup.managed_work(self.root, self.disc, self.tools)
            (self.kit / "include/example.hpp").write_text("changed runtime")
            self.assertNotEqual(changed, setup.managed_work(self.root, self.disc, self.tools))

    def create_app(self, install_error=None, wrong_disc=False, already_ready=False):
        import shutil
        shutil.copy2(ANDROID / "build-apk.py", self.kit / "build-apk.py")
        before = dict(ready=False, java=str(self.root / "Java 17"), sdk=str(self.root / "sdk"), missing=["Java 17"])
        after = dict(before, ready=True, missing=[])
        identified = subprocess.CompletedProcess([], 0, json.dumps(dict(ok=not wrong_disc, message="Wrong game")), "")
        def make_app(args, env):
            work = Path(args[args.index("--work") + 1]); work.mkdir(parents=True)
            (work / "BeatTheBeat-Android.apk").write_bytes(b"synthetic app")
        argv = ["android_setup.py", "create", "--root", str(self.root), "--disc", str(self.disc), "--tools", str(self.tools)]
        with patch.object(setup, "KIT", self.kit), patch.object(sys, "argv", argv), \
             patch.object(setup.subprocess, "run", return_value=identified), \
             patch.object(setup, "check", side_effect=[after] if already_ready else [before, after]), \
             patch.object(setup, "install", side_effect=install_error) as install, \
             patch.object(setup, "build_environment", return_value={}), \
             patch.object(setup, "stream_command", side_effect=make_app) as stream, \
             contextlib.redirect_stdout(io.StringIO()) as output:
            if install_error or wrong_disc:
                with self.assertRaises(RuntimeError): setup.main()
                stream.assert_not_called()
                if wrong_disc: install.assert_not_called()
            else:
                setup.main()
                if already_ready: install.assert_not_called()
                else: install.assert_called_once()
                events = [json.loads(line) for line in output.getvalue().splitlines()]
                self.assertTrue(any(event["type"] == "check" and event["ready"] for event in events))
                self.assertEqual(events[-1]["type"], "built")
                self.assertEqual(Path(events[-1]["apk"]).name, "BeatTheBeat-Android.apk")
                return events

    def test_create_sets_up_missing_tools_and_continues_without_another_click(self):
        self.create_app()

    def test_existing_tools_are_reused_and_reported_ready_for_usb_install(self):
        self.create_app(already_ready=True)

    def test_declining_setup_never_continues_into_a_build(self):
        self.create_app(install_error=RuntimeError("SDK licence declined"))

    def test_wrong_game_does_not_download_tools(self):
        self.create_app(wrong_disc=True)

    # An RVZ or WIA image needs no Dolphin: the desktop recompiler reads it into the project.
    def test_an_rvz_image_is_read_by_the_recompiler_and_kept_for_a_retry(self):
        image = self.root / "my disc & unicode-\u00e9.rvz"; image.write_bytes(b"synthetic RVZ"); self.disc = image
        self.invoke()
        self.assertEqual([c[1] for c in self.calls[:3]], ["extract", "symbols", "lift"])
        extract = self.calls[0]
        self.assertEqual(Path(extract[2]).resolve(), image.resolve())
        self.assertEqual(Path(extract[extract.index("--out") + 1]).resolve(), (self.work / "disc").resolve())
        lift = next(c for c in self.calls if c[1] == "lift")
        self.assertEqual(Path(lift[2]).resolve(), (self.work / "disc/sys/main.dol").resolve())
        self.calls.clear()
        self.invoke(resume=True)
        self.assertEqual(len(self.calls), 1)  # Gradle only: the disc and the recompilation are kept
        self.assertEqual(Path(self.calls[0][0]).stem, "java")

    def test_an_encrypted_image_says_what_to_do(self):
        image = self.root / "renamed.rvz"; image.write_bytes(b"synthetic ISO"); self.disc = image; self.extract_code = 4
        with self.assertRaises(RuntimeError) as raised: self.invoke()
        self.assertIn("Convert File", str(raised.exception))
        self.assertFalse((self.work / "disc").exists())

    def test_create_takes_an_image_and_names_the_folder_to_copy(self):
        image = self.root / "game.wia"; image.write_bytes(b"synthetic WIA"); self.disc = image
        events = self.create_app(already_ready=True)
        self.assertEqual(Path(events[-1]["disc"]).name, "disc")


if __name__ == "__main__":
    unittest.main()
