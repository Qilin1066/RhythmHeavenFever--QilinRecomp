#!/usr/bin/env python3
"""Compile the Android app's Java against the SDK's android.jar, with SDL's Java beside it.

The app's Java is otherwise only compiled by CI's APK job (Gradle, the NDK and a game build):
a change to it could go untried on a PC that has a JDK and the SDK. BuildConfig, which the
Android plugin generates, is written here with its standard fields and the app's own."""
import argparse
from pathlib import Path
import subprocess
import sys
import tempfile

p = argparse.ArgumentParser(description=__doc__)
p.add_argument('--javac', default='javac')
p.add_argument('--android-jar', type=Path, required=True, help='platforms/android-NN/android.jar')
p.add_argument('--sdl', type=Path, required=True, help="SDL3's source folder (its android-project has SDL's Java)")
a = p.parse_args()
root = Path(__file__).resolve().parents[2]
app = root / 'tools/player-kit/android/app/src/main/java'
sdl = a.sdl / 'android-project/app/src/main/java'
for need in (a.android_jar, app, sdl):
    if not need.exists():
        sys.exit(f'missing: {need}')
with tempfile.TemporaryDirectory() as tmp:
    config = Path(tmp) / 'src/io/github/qilin1066/beatthebeat/BuildConfig.java'
    config.parent.mkdir(parents=True)
    config.write_text('package io.github.qilin1066.beatthebeat;\n'
                      'public final class BuildConfig {\n'
                      '    public static final boolean DEBUG = false;\n'
                      '    public static final String APPLICATION_ID = "io.github.qilin1066.beatthebeat";\n'
                      '    public static final String BUILD_TYPE = "release";\n'
                      '    public static final int VERSION_CODE = 1;\n'
                      '    public static final String VERSION_NAME = "development";\n'
                      '    public static final String DISC_ID = "SOME01";\n'
                      '}\n', encoding='utf-8')
    # The resources in files (R.raw.<name>), from the folder: one that is missing there fails here.
    raw = app.parent / 'res/raw'
    names = config.with_name('R.java')
    names.write_text('package io.github.qilin1066.beatthebeat;\npublic final class R { public static final class raw { '
                     + ' '.join(f'public static final int {f.stem} = {n};' for n, f in enumerate(sorted(raw.glob('*.txt')), 1)) + ' } }\n', encoding='utf-8')
    sources = sorted(str(f) for f in [*app.rglob('*.java'), *sdl.rglob('*.java'), config, names])
    listing = Path(tmp) / 'sources.txt'
    listing.write_text('\n'.join('"' + s.replace('\\', '/') + '"' for s in sources) + '\n', encoding='utf-8')
    out = Path(tmp) / 'classes'
    result = subprocess.run([a.javac, '-encoding', 'UTF-8', '--release', '17', '-nowarn', '-classpath', str(a.android_jar),
                             '-d', str(out), '@' + str(listing)])
    if result.returncode != 0:
        sys.exit(result.returncode)
    print(f'Android app Java: {len(sources)} files compiled')
