#!/usr/bin/env python3
"""Run the Android app's plain Java classes (TouchLayout, SaveArchive, VulkanSupport, DiscImage) on a desktop JVM."""
import argparse
from pathlib import Path
import subprocess
import tempfile

p = argparse.ArgumentParser(description=__doc__)
p.add_argument('--javac', default='javac')
p.add_argument('--java', default='java')
a = p.parse_args()
root = Path(__file__).resolve().parents[2]
# (Path.of is Android 14's: compiled against that platform it passes, and then isn't there on Android 13.)
for file in (root/'tools/player-kit/android/app/src/main/java').rglob('*.java'):
    if 'Path.of(' in file.read_text(encoding='utf-8'): raise SystemExit(f"{file}: Path.of isn't there on Android 13, File.toPath is")
with tempfile.TemporaryDirectory() as tmp:
    app = root / 'tools/player-kit/android/app/src/main/java/io/github/qilin1066/beatthebeat'
    for name in ('TouchLayout', 'SaveArchive', 'VulkanSupport', 'DiscImage', 'LostSource', 'ObjectCache', 'ObjectKeys', 'CompileRoom', 'PlayFocus'):
        also = [str(app / (more + '.java')) for more in {'SaveArchive': ('WholeZip',), 'ObjectKeys': ('ObjectCache',)}.get(name, ())]
        subprocess.run([a.javac, '-encoding', 'UTF-8', '-d', tmp, str(app / (name + '.java')), *also,
                        str(root / 'tools/tests/android' / (name + 'Test.java'))], check=True)
        subprocess.run([a.java, '-cp', tmp, 'io.github.qilin1066.beatthebeat.' + name + 'Test'], check=True)
