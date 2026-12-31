Beat the Beat for Android - setup guide
=======================================

START HERE: ON YOUR WINDOWS PC
Requires a 64-bit Intel/AMD Windows PC, an internet connection, several GB
of free storage, and your own copy of the game, revision 0: Rhythm Heaven
Fever (the North American disc SOME01) or Beat the Beat: Rhythm Paradise
(the Europe/Australia disc SOMP01), extracted into a folder with
Dolphin (right-click the game, Properties, Filesystem, right-click the disc,
Extract Entire Disc), or its .rvz or .wia image as it is. Dolphin makes an
.rvz from a .wbfs, .iso, .gcz or .ciso, which isn't read here.
Your phone needs Android 13+, ARM64 and a Vulkan 1.3 GPU driver.
This is an experimental Android build; physical-device testing is needed.

1. Download the release's android-setup-windows-x64.zip and extract the
   WHOLE ZIP. Open Set up Beat the Beat for Android.exe on your Windows PC.
2. Choose your extracted disc's folder: the one holding sys and files (or
   the folder above it holding DATA), or your .rvz or .wia image.
3. Click Create Android app. Missing tools are installed automatically:
   this first setup downloads Python, Java and the Android build tools from
   their official sources; allow time for it to finish.
4. When the app is ready, click Save Android app. Save
   BeatTheBeat-Android.apk somewhere easy to find, then copy it AND your
   extracted disc's folder (or its image) to your phone.
5. On the phone, tap BeatTheBeat-Android.apk to install it. Allow
   installation from your file manager if Android asks.
6. Open Beat the Beat on the phone, tap Choose game folder and select the
   same folder used on your PC (Choose a disc image, for an image). Wait for
   the copy to finish, then tap Play.

The PC creates the Android app; the phone installs and plays it.
Your game and the finished app stay local. No game data is uploaded.

OPTIONAL: INSTALL BY USB
After creating the app, connect one phone, enable USB debugging in its
Developer options and accept the phone's authorisation prompt. Click Install
by USB in the Windows window. Then copy your extracted disc's folder to the
phone, open Beat the Beat and choose it as above. Save Android app is the
simpler file-copy option.

IF YOU STOP OR SOMETHING FAILS
Your game selection is remembered. Click Create Android app again to retry;
completed work is reused. A new disc folder or kit version gets its own
build folder automatically. Options & build details contains logs, manual
Install dependencies, a custom build-folder option and the build-job limit.
Use one build job on a low-memory PC.
If reporting a problem, include the log and say which step stopped.

PLAYING ON YOUR PHONE
Use the touch controls or connect a controller. Tap A (bottom right) and B
(bottom left) in time with the music, a thumb each; where the game wants
both at once, press both, or tap A+B above A. A touch reaches the game at
the Wii Remote's next report (5 ms at most), not a frame later. The arrows
at the top left move through the game's menus; -, HOME and + are the
remote's. Tap Settings in the game for the settings menu, which takes taps
too. Switch off "Use touch controls" on the start screen to play with a
controller; Settings stays either way.
Sound on a phone comes later than on a PC: wired headphones or the speaker
keep it lowest; wireless headphones add a tenth of a second or more.

MANUAL BUILD: WINDOWS, LINUX OR MACOS
Advanced users can download android-arm64.zip instead of the Windows setup.
1. Unpack the matching desktop release. Its kit/ folder supplies qilin
   (kit/qilin.exe on Windows). Use the same version for both kits.
2. Install Python 3.10+, JDK 17 and Android SDK tools: Platform 35,
   Build Tools 35.0.0, NDK 29.0.14206865 and CMake 3.31.6, from their
   official sources. Set ANDROID_HOME and JAVA_HOME. Gradle 8.12 downloads
   on the first build. A separate NDK r29 can be supplied with --ndk.
3. From the folder containing build-apk.py:
   python build-apk.py "/path/to/extracted-disc" --tools "/path/to/desktop/kit" --work "/path/to/android-build"
   Choose a new/empty build folder. To retry, add --resume with the same
   disc, kit and folder. --jobs 1 reduces memory use.
4. Your finished app is android-build/BeatTheBeat-Android.apk. Install it
   on your phone, choose the same extracted disc in the app and tap Play.

BUILDS, UPDATES AND PRIVACY
Build folders and verified tools live under
%LOCALAPPDATA%/qilin/beatthebeat-android-builder. The app is a
non-debuggable personal build signed with your PC's local Android key
(normally %USERPROFILE%/.android/debug.keystore). Keep that key for future
app updates. No shared key is supplied in the download.
Generated code and personal APKs contain your game's code: keep them private.
Public downloads contain only the runtime, setup app, tools and notices.

DOWNLOADED TOOLS
The Windows setup downloads its tools from their official sources, at the
pinned URLs and SHA-256 digests in dependencies.json: Python from
python.org, Java (Eclipse Temurin OpenJDK 17) from Adoptium, and the
Android build tools from Android's own servers. They are downloaded on your
PC and are not included in the ZIP. Android SDK Manager verifies the SDK
packages it installs. Gradle's download also has its pinned checksum.

REPORTING RESULTS
Use Save troubleshooting log on the start screen. Report the phone/tablet
model, Android version, chipset/GPU, driver version if known, kit version,
and what worked or failed. Test starting the game, the rhythm games' timing
(A, B and A+B), sound, the menus with the arrows, controller input, touching
the settings menu, background/resume, saving, and reopening the app.
The disc copy is in the app's external files folder; saves, settings and
logs are private app files. Uninstalling clears them. Back them up first.

Source: https://github.com/Qilin1066/RhythmHeavenFever--QilinRecomp
The release's matching source archive/tag includes the runtime and build
scripts; dependency versions and licences are in CMakeLists.txt and
LICENSES/. See LICENSE.txt for this project's terms; third-party components
retain their own licence terms.
