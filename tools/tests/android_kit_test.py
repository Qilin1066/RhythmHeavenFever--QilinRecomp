#!/usr/bin/env python3
"""Audit the downloadable Android kit and its cross-linked library (the CI's Android job)."""
import argparse
from pathlib import Path, PurePosixPath
import re
import subprocess
import xml.etree.ElementTree as ET
import zipfile

p = argparse.ArgumentParser(description=__doc__)
p.add_argument('kit', type=Path)
p.add_argument('--library', type=Path, required=True)
p.add_argument('--readelf', type=Path, required=True)
a = p.parse_args()
jni = 'Java_io_github_qilin1066_beatthebeat_GameActivity_'
with zipfile.ZipFile(a.kit) as z:
    names = z.namelist()
    tops = {PurePosixPath(n).parts[0] for n in names}
    assert len(tops) == 1, tops
    top = tops.pop() + '/'
    required = ['lib/libbeatthebeat_android_kit.a', 'include/guest.hpp', 'include/native.hpp', 'include/native_memory.hpp',
                'rhf/symbols.txt', 'rhf/splits.txt',
                'app/src/main/java/org/libsdl/app/SDLActivity.java', 'app/src/main/java/io/github/qilin1066/beatthebeat/GameActivity.java',
                'app/src/main/java/io/github/qilin1066/beatthebeat/TouchLayout.java',
                'app/src/main/java/io/github/qilin1066/beatthebeat/RestartActivity.java',
                'gradlew', 'gradlew.bat', 'gradle/wrapper/gradle-wrapper.jar', 'build-apk.py', 'VERSION',
                'README.txt', 'android_setup.py', 'dependencies.json', 'LICENSE.txt',
                'LICENSES/rhf-decomp/LICENSE.txt', 'LICENSES/romfont/LICENSE.txt', 'LICENSES/SDL3/LICENSE.txt']
    for n in required:
        assert len(z.read(top + n)) > 0, n
    for n in names:
        path = PurePosixPath(n)
        assert '..' not in path.parts and not path.is_absolute(), n
        assert path.suffix.lower() not in ('.dol', '.iso', '.wbfs', '.rvz', '.apk', '.bin'), n
        assert 'generated' not in path.parts and not path.name.startswith('lifted_') and path.name != 'pal_symbols.txt', n
    ns = '{http://schemas.android.com/apk/res/android}'
    manifest = ET.fromstring(z.read(top + 'app/src/main/AndroidManifest.xml'))
    vulkan = next(x for x in manifest.findall('uses-feature') if x.get(ns + 'name') == 'android.hardware.vulkan.version')
    assert int(vulkan.get(ns + 'version'), 0) == (1 << 22) | (3 << 12)
    assert vulkan.get(ns + 'required') == 'true'
    # OSRestart: recomp/runtime/restart.cpp calls GameActivity's restartGame() (an int), and
    # RestartActivity starts the game again from a process of its own, which outlives the game's.
    restart = next((x for x in manifest.iter('activity') if x.get(ns + 'name') == '.RestartActivity'), None)
    assert restart is not None, 'RestartActivity is not declared'
    assert restart.get(ns + 'process') == ':restart' and restart.get(ns + 'exported') == 'false', restart.attrib
    game = next(x for x in manifest.iter('activity') if x.get(ns + 'name') == '.GameActivity')
    assert game.get(ns + 'process') != restart.get(ns + 'process')
    activity = z.read(top + 'app/src/main/java/io/github/qilin1066/beatthebeat/GameActivity.java').decode()
    assert re.search(r'\bint restartGame\(\)', activity), 'GameActivity.restartGame() is missing'
    assert re.search(r'void surfaceCreated\([^)]*\) \{[^}]*?\bnativeSurfaceCreated\(\);', activity), 'a new surface is not told to the renderer'
    # A copy or a build goes on while the player is in another app: Android refuses the service without these.
    asked = {x.get(ns + 'name').rsplit('.', 1)[-1] for x in manifest.findall('uses-permission')}
    assert {'FOREGROUND_SERVICE', 'FOREGROUND_SERVICE_DATA_SYNC', 'POST_NOTIFICATIONS', 'WAKE_LOCK'} <= asked, asked
    service = next(x for x in manifest.iter('service') if x.get(ns + 'name') == '.WorkService')
    assert service.get(ns + 'foregroundServiceType') == 'dataSync' and service.get(ns + 'exported') == 'false', service.attrib
    gradle = z.read(top + 'app/build.gradle').decode()
    assert "getOrElse('arm64-v8a') }" in gradle and 'minSdk 33' in gradle  # arm64-v8a unless -PqilinAbi says
    assert "applicationId 'io.github.qilin1066.beatthebeat'" in gradle
symbols = subprocess.check_output([a.readelf, '--dyn-syms', '--wide', a.library], text=True)
for name in ('JNI_OnLoad', 'SDL_main', jni + 'nativeTouch', jni + 'nativeConfigure', jni + 'nativeResumed',
             jni + 'nativeUiState', jni + 'nativeSettings', jni + 'nativeSurfaceCreated'):
    assert re.search(r'\bGLOBAL\s+DEFAULT\s+(?!UND)\S+\s+' + name + r'\b', symbols), name
headers = subprocess.check_output([a.readelf, '--program-headers', '--wide', a.library], text=True)
for line in headers.splitlines():
    if line.lstrip().startswith('LOAD '):
        assert int(line.split()[-1], 16) >= 16384, line
print('Android kit: manifest, ARM64/API floor, JNI exports, 16 KB ELF alignment and no game payload: passed')
