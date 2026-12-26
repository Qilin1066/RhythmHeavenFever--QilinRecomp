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
with tempfile.TemporaryDirectory() as tmp:
    app = root / 'tools/player-kit/android/app/src/main/java/io/github/qilin1066/beatthebeat'
    for name in ('TouchLayout', 'SaveArchive', 'VulkanSupport', 'DiscImage', 'LostSource'):
        subprocess.run([a.javac, '-encoding', 'UTF-8', '-d', tmp, str(app / (name + '.java')), *([str(app / 'WholeZip.java')] if name == 'SaveArchive' else []),
                        str(root / 'tools/tests/android' / (name + 'Test.java'))], check=True)
        subprocess.run([a.java, '-cp', tmp, 'io.github.qilin1066.beatthebeat.' + name + 'Test'], check=True)
