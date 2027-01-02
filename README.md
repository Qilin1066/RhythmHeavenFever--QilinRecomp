# RhythmHeavenFever--QilinRecomp

**Plays on Windows, macOS, Linux and iPad / iPhone (iOS)**, with an experimental Android build. The Mac download installs it on your iPad or iPhone.

A static recompilation of **Rhythm Heaven Fever** (Nintendo, Wii, 2012; *Beat the Beat: Rhythm Paradise* in Europe and Australia) into portable C++23 with a Vulkan 1.3 renderer, for 64-bit Windows, Linux and macOS on x86-64 or ARM64, and for the iPad through the Mac download. Any GPU with a Vulkan 1.3 driver is in scope, down to the Raspberry Pi 4 (Mesa 24.3+). Macs run it through MoltenVK (the download needs macOS 14.5 or later, for the Xcode 16 command line tools that build the game).

> **No game data is included, and none ever will be.** You need your own copy of the game: the North American release (*Rhythm Heaven Fever*, disc `SOME01`) or the Europe/Australia one (*Beat the Beat: Rhythm Paradise*, disc `SOMP01`), revision 0. The tools read `main.dol` and the disc files from a path you give them.
>
> This is an independent project, not affiliated with or endorsed by Nintendo. *Rhythm Paradise*, *Rhythm Heaven* and Wii are Nintendo's trademarks.

## Your disc

**Expanded disc inputs.** RVZ and WIA support bzip2 compression, and extracted images can use `files/` or `root/` alongside `sys/`. Other revisions of the two verified regions can reuse the corresponding build when their executable matches exactly. The Japanese release needs its own build.

WIA and RVZ images support bzip2 compression.

Extracted discs can store game assets in either `files/` or `root/` alongside `sys/`.

Other revisions of SOME01 or SOMP01 can use the corresponding build if their executable matches exactly.

**Two releases work: the North American disc and the Europe/Australia one.** Each is its own program (the same game, linked differently), and both are played and checked here. The Japanese release (*Minna no Rhythm Tengoku*, `SOMJ01`) and releases with a different executable still need their own build.

| Game | Release | Disc ID | Revision | `main.dol` SHA-256 |
|---|---|---|---|---|
| Rhythm Heaven Fever | North America (USA) | `SOME01` | 0 | `e6ebeb5c894369f65dbe24cef3081d1ecb8653d611dcf258673fad649e2367ff` |
| Beat the Beat: Rhythm Paradise | Europe, Australia | `SOMP01` | 0 | `2e0368359106a2eef773c70ef083e89aafe1e49603eefc7f16b9ed414cd098fe` |

Only these releases work: another region or revision is refused at once, with what it is.

- **One save for both:** both releases keep their save in the same place (`nand/title/00010000/534f4d50/data` in the data folder, below), so a save carries over from one to the other: the North American release reads a save the Europe/Australia one made, files, Flow and medals included.
- **The North American release plays as an American Wii does:** always 60 Hz (the settings menu's 60 Hz switch is the Europe/Australia release's alone), and in English, French or Spanish, an American Wii's languages (a language it doesn't offer, set for the other release, reads as English).
- **File types:** a disc image (`.rvz`, `.wia`, `.wbfs`, `.iso`, `.gcz` or `.ciso`), or the folder you extracted the disc into with Dolphin (the one holding `sys` and `files`). Nothing to install, and nothing is uploaded.
- **How they are read:** `.rvz` and `.wia` images keep the game's data unencrypted, and this download reads them itself; for the encrypted ones (`.wbfs`, `.iso`, `.gcz`, `.ciso`), which this project never decrypts, the launcher downloads Dolphin's disc tool once (Dolphin 2609 from dolphin-emu.org, checked against its SHA-256 and kept in `qilin/tools` in your data folder for every QilinRecomp game) and runs it in the background, Dolphin being free software under the [GPL, version 2 or later](https://github.com/dolphin-emu/dolphin/blob/master/COPYING) ([source](https://github.com/dolphin-emu/dolphin)) and no part of this download. That is on Windows. On Linux, which has no Dolphin download to fetch, those four need an installed Dolphin (Flatpak or your distribution's package). On a Mac, whose Dolphin comes without the disc tool, convert the image to `.rvz` once (Dolphin: right-click the game, Convert File), or extract the disc in Dolphin; both work on Linux too.
- **From your own console:** dump your disc with your Wii as in [Dolphin's guide to ripping games](https://dolphin-emu.org/docs/guides/ripping-games/) (Dolphin's Properties, Info tab, shows the disc's ID and revision).
- **Checking a dump:** the launcher checks it when you choose it, and so can you, in the download folder: `kit\qilin.exe identify <image or folder> --json --build "Rhythm Heaven Fever"` (`kit/qilin` on Linux and macOS). An image is checked by its disc header (ID and revision), the unpacked disc by `sys/main.dol`'s SHA-256 (above). The right disc says, for example, `This is Rhythm Heaven Fever (USA), disc SOME01 revision 0: the right disc.`; anything else says what it is and what is needed, for example `This is the game's release for Japan (SOMJ01), revision 0, an RVZ image. There is no build of this project for it. This download is for Rhythm Heaven Fever (USA), disc SOME01 revision 0 or Beat the Beat: Rhythm Paradise (Europe, Australia), disc SOMP01 revision 0.`

## Features

**Picture**

- **Higher resolution:** the game drawn at 1× to 8× the Wii's 640×528, or chosen from the screen's height (3× on a 1440-line screen).
- **Sharper textures:** anisotropic filtering up to 16×.
- **Anti-aliasing and upscaling:** SMAA, and AMD FSR 1 upscaling with adjustable sharpening where the picture is shown larger than it's drawn.
- **Texture packs:** replacement textures as PNG or DDS files at any size, with a dump of the game's own to start from.
- **Picture size and look:** whole multiples for the sharpest picture, fit or fill, and an optional CRT look with raster lines and phosphor stripes.

**Timing**

- **Adjustable audio latency:** Windows uses shared audio with a 55 ms queue by default to reduce dropouts. Other platforms default to 10 ms, subject to the device's minimum.
- **No repeated frames:** on a display within 0.5% of 59.94 Hz (or a whole multiple of it) the game runs at the display's own rate, so no frame is ever shown twice.
- **Even frame pacing:** switches a 75 or 144 Hz display to 60 or 120 Hz in full screen, or follows a G-Sync, FreeSync or VRR display; vsync off for the lowest latency.

**Play**

- **Controllers:** the keyboard or any SDL gamepad in place of the Wii Remote, every button rebound by pressing, with rumble at a strength of your choice.
- **Sound:** volume, a key or button for sound off, mono, balance, a night mode, a choice of playback device, and muting while the game isn't in front.
- **Colours:** brightness, contrast, gamma, saturation and an aid for colour-blind players.
- **Settings menu:** in the game (F1 or Esc), pausing it, for every option above.
- **Platforms:** Windows (with an installer too), Linux on x86-64 and ARM64 (Raspberry Pi 4 and 5 included), macOS on Apple silicon and Intel, and iPad or iPhone through the Mac download.

In F1, tick **Original** to compare the original picture with your current display settings. Untick it to restore your settings.

## Status

Finished: it plays with sound, saves, the keyboard or a gamepad, and a settings menu; small improvements may still come. A feature the port doesn't meet stops the run with a message (listed in `docs/runtime.md`).

| Part | State |
|---|---|
| DOL loader | ✅ the North American and Europe/Australia builds recognised by SHA-256 |
| Broadway decoder | ✅ all 222 instructions; 0 unexplained disagreements with GNU binutils over ~38 million swept words and all 512,944 of the game's |
| Function discovery and control flow | ✅ 8,171 functions, all 157 jump tables proven; 102 words still unknown to `qilin coverage` (data, `docs/dol-analysis.md`) |
| Names and libraries | ✅ 8,043 of the decomp's 8,103 functions matched; 74% of the code lifted (`docs/code-analysis.md`) |
| Lifter → C++ | ✅ 8,108 of 8,171 functions; the rest is privileged code and FPSCR access in replaced libraries |
| Differential test | ✅ 8,108 functions, 64,864 trials, 0 unexplained mismatches; clean under UBSan |
| OS, threads, disc, saves | ✅ |
| The SDK API the game calls | 🔨 243 of 255 replaced functions native; the other 12 stop if reached, none so far in play |
| GX on Vulkan 1.3 | ✅ every screen draws correctly (checked by eye) |
| Sound | ✅ stereo and Dolby Pro Logic II; about 7 ms of lag on Windows |
| Input | ✅ keyboard and any SDL gamepad |
| Settings menu | ✅ |
| Windows installer | ✅ |
| Downloads (Windows, Linux x86-64 and ARM64, macOS) | ✅ built and checked by CI |
| iPad and iPhone (Play on iPad, from the Mac download) | ✅ built by CI and started in an iPad Simulator (`docs/platforms.md`) |
| Android phones and tablets (experimental) | 🧪 each release has an APK |
| Lockstep test bot | ✅ plays through the first rhythm tests |

## Playing

[RecompLauncher](https://recomplauncher.com/) can also set up and launch the desktop releases. In its setup, choose your disc image (North American or Europe/Australia), or the folder you extracted it into (the one containing `sys` and `files`). Keep the image or folder for play and updates. RecompLauncher manages its own copy of the settings and saves, and can back up the saves from its managed install. On macOS, install Apple's Command Line Tools before setup (`xcode-select --install`).

A built game can't be shared: it is compiled from the game's own code. So the downloads carry everything else, and the first start builds the game on your computer from your own disc.

1. Have your disc ready: the North American release (disc `SOME01`) or the Europe/Australia one (`SOMP01`), revision 0, as a disc image (`.rvz`, `.wia`, `.wbfs`, `.iso`, `.gcz` or `.ciso`: nothing to install, "Your disc" above says how each is read), or extracted to a folder with Dolphin (right-click the game, Properties, Filesystem, right-click the disc, Extract Entire Disc). The Android setup takes the extracted folder.
2. From the [Releases page](https://github.com/Qilin1066/RhythmHeavenFever--QilinRecomp/releases), download the file for your computer:

   | Computer | Download |
   |---|---|
   | Windows 10 or 11, 64-bit | `RhythmHeavenFever--QilinRecomp-X.Y.Z-windows-x64.zip` |
   | Linux on x86-64 | `RhythmHeavenFever--QilinRecomp-X.Y.Z-linux-x86_64.tar.gz` |
   | Linux on ARM64 (Raspberry Pi 4 or 5 with the 64-bit Raspberry Pi OS) | `RhythmHeavenFever--QilinRecomp-X.Y.Z-linux-arm64.tar.gz` |
   | macOS 14.5 or newer, Apple silicon or Intel | `RhythmHeavenFever--QilinRecomp-X.Y.Z-macos.dmg` |
   | iPad or iPhone, iOS 16 or newer | through the Mac download: build the game on the Mac, then **Play on iPad** |
   | Android 13 or newer, ARM64, Vulkan 1.3 (experimental) | `RhythmHeavenFever--QilinRecomp-X.Y.Z-android.apk`, on the phone |

3. Unpack it and double-click **Play Beat the Beat** (on a Mac, drag **Beat the Beat.app** to Applications and open it; the first time, allow it in System Settings, Privacy & Security, Open Anyway).
4. Choose or drag in your disc image, the extracted folder, or the `sys/main.dol` inside that folder. It says at once if it is another game, region or revision, an unfinished copy, or an incomplete extraction.
5. The first start builds the game: a few minutes on a desktop PC, much longer on a Raspberry Pi. Then Play.

The download holds the recompiler (`qilin`), the prebuilt runtime, a C++ compiler (LLVM-MinGW on Windows, zig on Linux; a Mac uses Apple's command line tools, which the app offers to install) and the Rhythm Heaven Fever decompilation's function names. Building runs `qilin symbols` (the names matched to your `main.dol`) and `qilin lift`, then compiles and links the result; nothing made from the game leaves your computer. Saves and settings are in the data folder below, shared with any earlier build. Each download's `README.txt` has the details, and "Check for updates" fetches new releases. Graphics need a Vulkan 1.3 driver.

**On an iPad** (or iPhone, iOS 16 or newer): a Mac is needed, with Xcode (free, from the App Store). Once the Mac app has built the game, its **Play on iPad** builds it for the iPad too, signs it with your own Apple ID (a free one works; the game must then be reinstalled every 7 days, "Reinstall on iPad") and installs it over a cable with a copy of your extracted disc. Two things are worth knowing first. **It needs a controller** (MFi, Xbox or PlayStation; or a keyboard): there are no buttons on the screen, and a tap only presses A. **Its sound is later than on a computer**: about 40 to 50 ms from the game to the iPad's speaker or wired headphones, where Windows gets under 20; most of it is buffering in the sound library on Apple's systems that the game can't shorten yet, and the game has no setting to make up for it. Wireless headphones add a tenth of a second or more. `docs/platforms.md` has the details.

**On Android, on the phone itself** (experimental; Android 13 or newer, an ARM64 phone or tablet with a Vulkan 1.3 driver): no PC build is needed. Download `RhythmHeavenFever--QilinRecomp-X.Y.Z-android.apk` from the release and open it on the phone to install it (Android asks you to allow installs from your browser or file manager). The phone runs `qilin symbols` and `qilin lift` as the PC does. In the app, choose your disc's `.rvz` or `.wia` image, or your extracted disc's folder, the one holding `sys` and `files`; it is copied into the app (an image is unpacked there, which needs room for both for a while) and checked. Then tap **Build game**: the phone recompiles the game from your disc and compiles it with the compiler the app carries, which takes a while and needs several GB of free space. You can use other apps meanwhile, and a build that was stopped goes on where it was. Then tap **Play**. A `.wbfs`, `.iso`, `.gcz` or `.ciso` image isn't read on the phone: convert it to `.rvz` in Dolphin on a computer, or extract the whole disc there (right-click the game, *Properties*, the *Filesystem* tab, right-click the disc, *Extract Entire Disc*) and copy that folder to the phone. The APK is signed with the project's own key, the same in every release, so a newer release installs over it and keeps your saves. If you installed the earlier on-device preview APK (the `android-on-device-preview.1` release), uninstall it first: it was signed with another key, and Android won't install over it.

**On Android, the older way with a PC:** a Windows PC builds the app. This setup is no longer attached to the releases (the APK above replaces it); it is built on demand by the repository's *Legacy Android kit validation* workflow, as a 14-day Actions artifact. Unzip its `android-setup-windows-x64` download, open **Set up Beat the Beat for Android**, choose your extracted disc's folder and click **Create Android app**. The first time, it downloads Python, Java and the Android build tools from their official sources into `%LOCALAPPDATA%\qilin\beatthebeat-android-builder`. It then lifts the game from your disc on the PC and builds `BeatTheBeat-Android.apk`, a personal app signed with your PC's own Android key. Copy the APK and your extracted disc's folder to the phone, install the app, open it, choose the folder (it is copied into the app) and tap Play. On the screen, **A** (bottom right) and **B** (bottom left) are large, for a thumb each, with **A+B** above A for both at once; the arrows at the top left, and −, HOME and +, are for the game's menus. A touch reaches the game at the Wii Remote's next report, not a frame later. **Settings** at the top right, or Back, opens the settings menu, which takes taps. The start screen sets the size of the touch controls and how solid they are, and can switch them off; while a controller is used they step aside by themselves. Sound on a phone comes later than on a computer. Linux and macOS users can build the APK by hand from the `android-arm64` kit: its `README.txt` has the steps.

**If you used the installer before:** `install.cmd` (below) installed the game into `%LOCALAPPDATA%\Programs\Beat the Beat - Rhythm Paradise`, which the download leaves alone. To remove it, use Settings, Apps, Installed apps, "Beat the Beat: Rhythm Paradise (Qilin recompilation)", Uninstall (or `Uninstall.cmd` in that folder); saves and settings stay.

### Windows (installer, from the source)

1. Extract your disc to a folder (Dolphin: right-click the game, Properties, Filesystem, right-click "Disc", Extract Entire Disc). It must be the North American release, `SOME01`, or the Europe/Australia one, `SOMP01` (revision 0).
2. Double-click **`install.cmd`** and choose that folder.

It checks for CMake 3.25 and Visual Studio 2022 17.10's C++ tools (naming the `winget` command for any that is missing), checks the disc, and builds the game (several minutes, about 6 GB free). It installs for you alone, without administrator rights, under `%LOCALAPPDATA%\Programs`, with shortcuts and an entry in "Installed apps" that uninstalls it. Leave the disc folder where it is: the game reads it.

| Option (`install.cmd -Option`) | Effect |
|---|---|
| `-Disc FOLDER` | the extracted disc, without the folder picker |
| `-InstallDir FOLDER` | where to install |
| `-Portable` | the folder only: no shortcuts, nothing registered |
| `-NoDesktop`, `-NoShortcuts` | no desktop shortcut, or no shortcuts at all |
| `-Checked` | memory checks that name a fault in the game's code (about half the speed), for reporting a crash |
| `-KeepBuild` | keep the build folder |
| `-Jobs N` | build jobs |

### From the source (Windows, Linux and macOS)

Build the tools ([Building](#building)), then lift the game with the runtime and build `qilin_run`:

```sh
build/qilin extract path/to/disc.rvz --out path/to/extracted-disc   # an .rvz or .wia: no Dolphin needed
build/qilin symbols path/to/extracted-disc/sys/main.dol --decomp third_party/rhf/SOME01 -o pal_symbols.txt
build/qilin lift path/to/extracted-disc/sys/main.dol --out gen-rt --runtime --symbols pal_symbols.txt
cmake -S . -B build-rt -DQILIN_RUNTIME_GEN_DIR=$PWD/gen-rt -DQILIN_RUNTIME_CHECKED=OFF && cmake --build build-rt --target qilin_run
build-rt/qilin_run path/to/extracted-disc
build-rt/qilin_run --controllers        # lists the controllers SDL sees and shows their presses
```

`qilin_run` takes an extracted disc's folder (`sys/` and `files/`), as `qilin extract` writes it from an `.rvz` or `.wia` image, or Dolphin's Extract Entire Disc from any; not an image itself. Keep `pal_symbols.txt`, `gen-rt/` and the disc outside the repository. Leave out `-DQILIN_RUNTIME_CHECKED=OFF` to check every guest memory access, at about half the speed of the game's code.

### Controls

**F11** or **Alt+Enter** switches fullscreen. **F1** or **Esc** (a controller: Back and Start together) opens the settings menu. **F12** saves a screenshot (a PNG in `screenshots` in the data folder), unless a button of the game is bound to it (the menu's Game page has a button for it too). **F3** shows frame times, the display's refresh and the sound's lag. **F9** captures the next pictures for a bug report, with the log and the settings, in one `.tar` in `captures` in the data folder (below): send it with the report.

The Wii Remote is held upright. The menu's Controls page rebinds a button by pressing the new input; bindings are kept in `[controls]` of the settings file. A controller's `pad:A`, `pad:B`, `pad:X` and `pad:Y` are the buttons printed with those letters, so a Switch Pro Controller's A is the Wii Remote's A as an Xbox pad's is; a PlayStation pad's go by position (✕ A, ○ B, □ X, △ Y).

| Wii Remote | Controller (any SDL knows) | Keyboard |
|---|---|---|
| A | the button labelled A (on an Xbox, Switch or GameCube pad; PlayStation ✕), right shoulder | A, Right Shift, Right arrow or Space |
| B (the trigger) | the button labelled B (PlayStation ○), left shoulder, right trigger | B, Left Shift or Left arrow |
| 1, 2 | the buttons labelled X, Y (PlayStation □, △) | 1, 2 |
| +, − | Start, Back | Enter, Backspace or Tab |
| Home | Guide | H |
| D-pad | d-pad or left stick | I, J, K, L, or the Up and Down arrows |

If something goes wrong, [docs/troubleshooting.md](docs/troubleshooting.md) says what helps.

A controller takes the lowest free Wii Remote at its first press and keeps it until it is unplugged, so a second controller plays Wii Remote 2 (Dual Play); as on a console, that first press only connects the remote, and the next press is the game's; rumble reaches each remote's controller. The keyboard and mouse play Wii Remote 1 with the first controller, or Wii Remote 2 with `keyboard_remote = 2` (the Controls page: Dual Play with the keyboard and one controller, which then takes Wii Remote 1).

### Saves and settings

The data folder is `qilin/beatthebeat` in the per-user application data (`%LOCALAPPDATA%`, `~/Library/Application Support` or `~/.local/share`), or the folder `BEATTHEBEAT_SAVE_DIR` names (else `QILIN_SAVE_DIR`, the launcher's name for it; any folder name, made if missing): saves in `nand/` (or `QILIN_NAND`), the shader cache `pipelines.bin`, the log **`qilin_run.log`** (every run, its first line the build, `Beat the Beat: Rhythm Paradise QilinRecomp <version> (<OS> <arch>)`, which a crash's or a stop's report names again; copied to the console where there is one; the run before's is `qilin_run.old.log`; up to 64 MiB, after which only a stop or a crash is added to it), and the settings file **`beatthebeat.ini`**, written with comments on the first run (`QILIN_SETTINGS=<file>` uses another). A line that doesn't read (a mistake, a setting from another version) is said in the log and at the bottom of the window for the first seconds, and goes back to its default; the rest is kept, and the file as it was stays beside it as `beatthebeat.ini.bad`. If you edit the file while the game runs and then change a setting in the game, your edited copy is kept as `beatthebeat.ini.edited`.

The five latest previous copies of each save, and one a day for the week before them, are kept in `save-backups/` in the data folder, taken before the game writes or deletes it. To go back to one, open the settings menu (F1), Game, Save recovery, and choose **Restore and quit**: the copy is put back the next time the game starts, and the save it replaces is kept first. If the game (or the computer) stopped in the moment between the game deleting its old save and moving the new one into place, the new one is kept in `nand/tmp-left/` in the data folder and the log names it: copy it into `nand/title/00010000/534f4d50/data/` while the game is closed to have it back.

To take the save to another computer, choose **Copy the save out** on the same page, and **Bring a save in** there: it takes the folder that was copied out, or a Wii's own title folder with `Riq.dat` in it, and plays it from the next start.

| `[display]` | |
|---|---|
| `fullscreen` | `true` / `false` |
| `internal_scale` | 1–8× the console's 640×528, or `0` for automatic |
| `anisotropy` | 1, 2, 4, 8 or 16 |
| `texture_packs` | `true`: PNG files in `textures/load` in the data folder replace matching textures. Supports Qilin dump names and exact Dolphin `tex1_…` names for unindexed, C4 and C8 textures. |
| `dump_textures` | `true`: every texture drawn is saved to `textures/dump`, once, for making packs |
| `vsync` | `true` (no tearing) / `false` (lowest latency) |
| `variable_refresh` | `true` for a G-Sync, FreeSync or VRR display |
| `look` | `plain` or `crt` |
| `smaa` | `true`: SMAA anti-aliasing |
| `ease_off` | `true`: on a phone or tablet, SMAA and FSR rest while it is hot or saves its battery (`false` by default) |
| `brightness`, `contrast`, `gamma`, `saturation` | the picture's colours in percent; 100 is the game's own |
| `colour_aid` | `none`, or `protan`, `deutan`, `tritan` for eyes weak in red, green or blue; `colour_aid_strength` 0 to 100 |
| `fsr` | `true`: AMD FSR 1 upscaling where the picture is shown larger than it's drawn (not at whole multiples); `sharpness` 0 to 100 |
| `window_width`, `window_height`, `window_x`, `window_y`, `window_maximized` | the window as you last left it (`0` and `center`: the largest whole multiple that fits, in the middle) |
| `menu_scale` | the settings menu's and the frame times' size, 75 to 200 percent |
| `pause_unfocused` | `true`: the game stands still while another window has the focus |
| `pause_asleep` | `true` (as it comes): the settings menu opens when the computer has slept |
| `count_down` | 0 to 5: the seconds counted before the game goes on as the settings menu closes (0 as it comes: at once) |

`[audio]` holds `volume` (0 to 100), `muted`, `mono_output`, `balance` (-100 to 100), `night_mode`, `latency_ms` (55 ms on Windows by default, 10 ms elsewhere), `exclusive` (off by default, only available for the Windows default device), `raw` (Windows: past the sound driver's own effects), `mute_unfocused` and `device` (a playback device by name; empty for the system's default). `[controls]` holds `rumble`, `rumble_strength` (0 to 100), `phone_rumble` (Android: the phone's own motor), `trigger_point` (10 to 90: how far a trigger is pulled before it counts, in percent), `keyboard_remote` (1 or 2: the Wii Remote the keyboard and mouse play), `second_keyboard` (`true`: the number pad plays the other of Wii Remotes 1 and 2), `pause_on_disconnect` (`true`: the settings menu opens when a controller that plays is disconnected) and each button's inputs. `[console]` holds the Wii's own settings: `language`, `sixty_hz`, `widescreen`, `progressive`, `sound_mode`, `sensor_bar_above`, `dpd_sensitivity`.

### Replacing the disc's files

A file in the `mods` folder of the game's data folder plays in place of the disc's file with the same path (`mods/<the path in the disc's files folder>`, or the same in a folder of the mod's own: `mods/<mod>/<path>`). Of two for one file, the later in name order plays. The disc's own files aren't changed, and the log names each file used.

### Installing texture packs

1. Get a compatible PNG texture pack for your disc region. Dolphin-format PNG names require QilinRecomp v0.22.4 or newer.
2. In the desktop launcher, choose **Open texture packs folder**. Extract the pack into that folder, keeping its subfolders. With earlier launchers, open `textures/load` inside the game's data folder. The default Windows location is `%LOCALAPPDATA%\qilin\beatthebeat\textures\load`.
3. Start the game and make sure **Texture packs** is enabled under **F1 → Display**. The game loads replacements as it encounters their matching textures.

## Building

Everything is **C++23**. You need CMake 3.25 or later and one of:

| Compiler | Minimum | Notes |
|---|---|---|
| GCC | 14 | Debian 13 / Raspberry Pi OS (Trixie) and Ubuntu 24.04 (`g++-14`) have it |
| Clang | 19 | Older Clang can't use libstdc++'s `std::expected` |
| Apple Clang | Xcode 16 | |
| MSVC | Visual Studio 2022 17.10 | |

The recompiler and its tests have no other dependencies. `qilin_run` needs SDL3 (a system copy is used if there is one), Khronos' Vulkan headers, Dear ImGui and a few source files of SMAA and AMD FSR 1, which CMake fetches and checks against pinned SHA-256 hashes; no Vulkan SDK is needed. `-DQILIN_HEADLESS_ONLY=ON` builds it without them.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

Other options: `-DQILIN_WERROR=ON`, `-DQILIN_UBSAN=ON`, `-DQILIN_LTO=ON`, `-DQILIN_DEBUG_SYMBOLS=ON` (profiling), `-DQILIN_BUILD_SHADERS=ON` (regenerates the committed SPIR-V with glslang).

CI builds and tests on Linux x64 (GCC 14, Clang 19), Linux ARM64, macOS ARM64 and x64, and Windows x64, with warnings as errors, and runs the decoder sweep.

## Using it

Extract `main.dol` from your disc first (`docs/dol-analysis.md` says how).

```sh
build/qilin --version
build/qilin info     path/to/main.dol [--json info.json]   # SHA-256, supported build, entry point, sections, BSS
build/qilin profile  path/to/main.dol                      # instruction profile of the code
build/qilin insns    path/to/main.dol [-o listing.txt]     # every word of the code, decoded
build/qilin disasm   words.bin [--base 0x80004000]         # a file of big-endian words, decoded
build/qilin cfg      path/to/main.dol [--json cfg.json]    # function discovery and control flow, summary
build/qilin coverage path/to/main.dol [--list]             # every word: code, padding, dead or unknown (exit 3 if any unknown)
build/qilin suspects path/to/main.dol                      # functions with problems, for review
build/qilin hwaccess path/to/main.dol [--json out.json]    # direct hardware accesses in lifted code
build/qilin identify path/to/extracted-disc --json         # what the folder is (the launcher's check): exit 0, 3 or 2
build/qilin lift     path/to/main.dol --out gen            # lift to C++ (gen/ is gitignored: never commit it)
```

### Differential test

```sh
cmake -S . -B build-gen -DQILIN_GEN_DIR=$PWD/gen && cmake --build build-gen --target qilin_difftest
python3 tools/difftest/difftest.py --harness build-gen/qilin_difftest --dol path/to/main.dol --gen gen
python3 tools/difftest/difftest.py ... --only 801E9140         # replays exactly that function's trials from the full run
```

Proves that lifted code behaves as the original: every lifted function runs from random states both as C++ and under Unicorn's PowerPC 750CL model (`pip install unicorn`; paired singles against `tools/difftest/paired.py`), and registers, memory and how each stopped must match. One worker per CPU (`--jobs`), under 3 minutes on 16 cores. For UBSan, configure with `-DQILIN_UBSAN=ON` or use `tools/difftest/build_ubsan.py`. Details in `docs/recompiler-core.md`.

### Decoder check

```sh
python3 tools/check/verify_decoder.py --qilin build/qilin --dol path/to/main.dol   # every word of the game's code
python3 tools/check/verify_decoder.py --qilin build/qilin --sweep                  # the encoding space (CI runs this)
```

Proves the decoder against GNU objdump (`-M broadway,raw`): mnemonic and operands must match, and a word must be valid for both or neither. Reviewed differences are counted by class; anything else fails. Needs a PowerPC objdump: `apt install binutils-powerpc-linux-gnu`, or devkitPPC's `powerpc-eabi-objdump` with `OBJDUMP` set.

### Names and libraries

```sh
build/qilin symbols path/to/main.dol --decomp third_party/rhf/SOME01 -o pal_symbols.txt
python3 tools/analysis/port_symbols.py --qilin build/qilin --dol path/to/main.dol [--symbols-out pal_symbols.txt] [--list KIND]
```

Port the decomp's US function names to PAL addresses. `qilin symbols` is the C++ form the downloads run (no Python on a player's computer); `port_symbols.py` writes the same list and also prints each library's range and the pairs of one kind (`docs/code-analysis.md`). The output is derived from the game: don't commit it.

### Scripted runs and the test bot

| Variable | Effect |
|---|---|
| `QILIN_HEADLESS=1` | no window, sound or keyboard |
| `QILIN_HIDDEN=1` | renders in a hidden window, no sound |
| `QILIN_INPUT=A@5,B+A@12:0.3` | timed presses (seconds after start, optional duration) |
| `QILIN_RUN_SECONDS=N` | end after N seconds with counters and each thread's state (exit status 3) |
| `QILIN_AUDIO_DUMP=out.wav` | record what the console would play |
| `QILIN_FRAME_STATS=N` | numbers about every Nth frame (coverage, mean colour) |
| `QILIN_FRAME_DUMP=<folder>` | sampled frames as BMP files (`QILIN_FRAME_DUMP_FROM=<frame>` for a dense stretch) |
| `QILIN_PROFILE=1` | where the CPU time goes, and the renderer's memory use |
| `QILIN_SAMPLE=1` | sampling profiler (Windows) |
| `QILIN_DVD_TRACE=1` | log the disc's operations |
| `QILIN_LOG=console` | the log on stderr only: no `qilin_run.log` in the data folder (the bot sets it) |
| `QILIN_MENU_TOGGLE=5,8.5` | open or close the settings menu at those seconds after start (scripted runs of the pause and the overlay) |
| `QILIN_PRIORITY=normal` | Keep the game at normal priority (by default it goes ahead of other programs: on Windows the whole program, so that their threads don't hold up its window, disc and log; elsewhere the game's threads, as far as the system allows it) |
| `BEATTHEBEAT_SAVE_DIR=<folder>` | another data folder (saves, settings, cache, log), e.g. for a second copy of the game beside the first |

One copy of the game runs on a data folder at a time: a second one started on the same folder says so and ends (exit status 4), since the two would overwrite each other's saves and settings. Runs with `QILIN_HEADLESS`, `QILIN_HIDDEN` or `QILIN_BOT` aren't held to it, so scripts and bots still run side by side and beside a game being played.

Timed presses don't get past the timing calibration reliably, since the beat starts at a different moment each run. The lockstep bot does: it hears the beat in the game's audio, and the game's clock stops while it decides.

```sh
python3 tools/bot/beatthebeat.py --exe build-rt/qilin_run --disc DISC --out DIR [--seconds N] [--discover]
```

Keep `DIR` out of the repository: its pictures come from the game.

## Layout

| Path | What |
|---|---|
| `recomp/src/` | Recompiler: `dol`, `sha256`, `decoder`, `cfg`, `lifter`, `libraries` (lifted, replaced or dropped), `symbols` (the decomp's names ported), `identify` (the launcher's check), `hwaccess`, `main` (the `qilin` CLI) |
| `recomp/runtime/` | `guest.hpp` and `dispatch.cpp` for lifted code; the game's runtime: `run.cpp` (`qilin_run`), `machine`, `native`, `os.cpp`, `threads`, `interrupts`, `dvd`, `nand`, `vi.cpp`, `gx*` and `shaders/` (graphics), `audio.cpp` and `wasapi` (sound), `wpad.cpp` and `input`, `host`, `settings`, `menu`, `bot` |
| `recomp/tests/` | Unit tests on synthetic data, needing no game files |
| `tools/check/` | The decoder check against GNU objdump |
| `tools/difftest/` | The differential test |
| `tools/analysis/` | `port_symbols.py` and other analysis scripts |
| `tools/bot/` | The lockstep test bot |
| `tools/install/` | The Windows installer behind `install.cmd` |
| `tools/player-kit/` | The downloads: the launcher (`launcher/`, copied unchanged from Toy Commander's), the Android app and its Windows setup (`android/`, `android-builder/`, from Mario Kart: Double Dash!! QilinRecomp's), the packaging scripts and their checks |
| `third_party/rhf/` | The Rhythm Heaven Fever decomp's symbols and splits (CC0) |
| `docs/troubleshooting.md` | What the launcher and the game say when something is wrong, and what helps |
| `docs/` | Roadmap and design targets, prior art, analysis and status notes |

## Versions and changes

Releases are tagged `vX.Y.Z` on GitHub, and every release is recorded in [`CHANGELOG.md`](CHANGELOG.md). The version lives in one place, `project(... VERSION ...)` in `CMakeLists.txt`, and `qilin --version` prints it. A minor bump (0.**x**) marks a milestone and a patch bump (0.x.**y**) a fix. 1.0.0 will be the first build that plays the whole game.

## Licence

All rights reserved. No license is granted for this project's own code or documentation: nobody may use, copy, change or distribute it without the owner's explicit written permission ([LICENSE](LICENSE)). Previously released versions remain subject to the licenses under which they were distributed. Versions before 2026-11-21 were released under MIT, and those copies stay under MIT. `third_party/rhf/` keeps its CC0 1.0 licence, and the dependencies CMake fetches keep theirs: libchdr (BSD-3-Clause) with the LZMA SDK (public domain), miniz (Unlicense) and Zstandard (BSD), which read compressed disc images, SDL3 (zlib), Khronos' Vulkan headers (Apache-2.0), Dear ImGui (MIT), volk (MIT, the launcher's), the few source files of SMAA (MIT) and AMD FSR 1 (MIT) that the picture's passes are built from (pinned in `recomp/runtime/shaders/post/third_party.txt`; their compiled shaders are in `recomp/runtime/shaders/spirv`) and glslang when shaders are rebuilt. `third_party/romfont` (a font in the console's format, based on Droid Sans; Apache-2.0) keeps its own licence too. The downloads also bundle LLVM-MinGW (Windows), zig (Linux) or MoltenVK (macOS), each with its licences in the download's `LICENSES` folder.

The game itself is Nintendo's and is not covered by anything here: you need your own copy, and nothing built from it may be shared.

## Design targets

- **Efficiency and reliability come first.** A Raspberry Pi 4–class board is the reference, and the code fails loudly rather than misbehaving quietly.
- **Static recompilation, PowerPC → C++, compiled ahead of time.** No interpreter and no JIT. Hand-written C++ can override any lifted function.
- **Vulkan 1.3 only**, GX translated at API level, with a small baseline (1.3 core plus what the Pi 4's driver offers) so one render path runs everywhere. macOS runs through MoltenVK.
- **The SDK's hardware-facing libraries are replaced natively** (OS, GX, AX, DVD, VI, WPAD, NAND). The C/C++ runtime, the pure-software libraries and NintendoWare (NW4R) are lifted with the game.
- **Ground truth is Dolphin** running the original game, rhythm timing included. Names come from the CC0 Rhythm Heaven Fever decompilation.

See [`docs/`](docs/) for the roadmap and the analysis notes. Before changing anything, read [docs/shared-lessons.md](docs/shared-lessons.md): how faults are found, how improvements are judged, and what each fault taught, for all 18 sister ports.
