# The iPad (and iPhone): through the Mac download

The desktop downloads are described in `tools/player-kit/launcher/ADOPTING.md` and the README. This page is the iPad's side: what the Mac download carries for it, how the runtime differs there, and what is still untried. It follows Toy Commander QilinRecomp's port (its `docs/platforms.md`), with Billy Hatcher's and Metropolis Street Racer's as the other references; where this project differs, it says so.

**Nothing here has run on a real iPad yet.** CI builds it for a device and runs it in an iPad Simulator without a game (below). See "What only a real iPad can show".

## The route

An app can't build the game on the iPad itself (iOS runs no generated code), and a built game can't be shared. So the Mac download's app does it: once the game is built for the Mac, the launcher's **Play on iPad** (`tools/player-kit/launcher/ios_install.cpp`, the shared launcher, unchanged) compiles the same lifted C++ for iPadOS with Xcode, links it with the iOS kit the app carries, signs it with the player's own Apple ID (a free one works, for 7 days at a time: "Reinstall on iPad"), installs it over a cable and copies the player's extracted disc into the app's Documents. It needs full Xcode, the Apple ID added in Xcode, and the iPad connected, trusted and in Developer Mode; the launcher says what is missing. Windows and Linux players have no route: compiling for iOS needs Apple's SDK.

## The iOS kit: the contract with the Mac app

`Contents/Resources/ios-kit/` in the Mac app, made by `tools/player-kit/package-ios-kit.sh <version> <out> device` (called by `package-macos.sh`, or given to it built as `IOS_KIT`). Nothing in it is made from the game.

| Part | What it is |
|---|---|
| `lib/libbeatthebeat_ios_kit.a` | The runtime, arm64 devices (`iphoneos` SDK), iOS 16 or newer. Linked whole (`-force_load`): its native functions register from static initialisers. This is the launcher's `QILIN_KIT_LIB`. |
| `lib/libbeatthebeat_ios_libs.a` | What the runtime links, merged by Apple's `libtool` (`tools/player-kit/ios.cmake`): the DOL loader, Dear ImGui, SDL3 and MoltenVK's static library. The Xcode project finds it through `QILIN_IOS_KIT`. Two archives, as this project's desktop kits have (Toy Commander's kit has one). |
| `include/` | `guest.hpp` and `native.hpp`, which lifted code includes. |
| `build-flags.txt` | `sdk = iphoneos` and `cxxflags = -target arm64-apple-ios16.0 -O2 -DNDEBUG -std=c++23 -w -ffp-contract=off -fno-fast-math -DQILIN_APPROX_ESTIMATES -I$kit/include`: the desktop kits' lifted options. No `native` line. |
| `xcode/` | Toy Commander's project (`tools/player-kit/ios/`): `QilinGame.xcodeproj`, `Info.plist`, `Game.xcconfig` (this game's defaults, written by the packaging script), `QilinGame.xcconfig`, `app.c`, `Assets.xcassets` (the launcher's icon). |
| `README-ios.txt`, `VERSION` | The build's steps for the launcher's author; the release. |

`game.txt` needs no keys for it: the launcher takes `game`, `title`, `input=folder` and the steps from the Mac's. A folder input is copied as `Documents/<the folder's name>/...`, every file at its relative path.

**iOS 16.0** is the minimum. Apple's libc++ has floating-point `std::to_chars` and `std::format` only from iOS 16.3, so nothing compiled into the kit may use them (Billy Hatcher's kit stopped on this once); runtime code here never used `std::format` (macOS 10.15 lacks it too), and CI's kit build is the check.

**MoltenVK** is the Mac download's release (v1.4.2): its `MoltenVK-ios.tar`, pinned by SHA-256 in the workflow, the static library from `MoltenVK.xcframework/ios-arm64`, unchanged. CI's Simulator check takes the Simulator's library from `MoltenVK-all.tar`, pinned too. `LICENSES/MoltenVK/ABOUT.txt` in the app names both libraries.

## The game on iPadOS

The same runtime with `QILIN_IOS` defined (CMake: `-DCMAKE_SYSTEM_NAME=iOS`, `-DCMAKE_OSX_SYSROOT=iphoneos` or `iphonesimulator`, arm64; only `beatthebeat_ios_kit` is built there). Every difference is behind `#if defined(QILIN_IOS)`; the desktop builds are unchanged.

- **Start-up** (`run.cpp`, `ios.cpp`). SDL3's own `main` starts UIKit and calls the game's on the main thread. iOS gives that thread a 1 MB stack, so the start-up, the window and the menu run on a stack of the guest threads' size (8 MB) on the same thread (`run_on_big_stack`: a few instructions of arm64 assembly switch the stack pointer and back; nothing is thrown across it). Guest threads and the render thread already ask for 8 MB; the pipelines made ahead are made on such a thread too (MoltenVK translates shaders on the thread that asks).
- **The game's data.** No command line: the one folder in the app's `Documents` holding `sys/main.dol` (names starting with a dot and the data folder `qilin` are skipped). None, or more than one: a plain message saying what to do, with "Check again" and "Quit". `qilin_run`'s desktop start-up then runs with that folder as its argument.
- **The data folder and the log.** `Documents/qilin/beatthebeat` (settings, the NAND with the save, the pipeline cache), which the Files app shows (On My iPad, Beat the Beat) and backups include. Nobody sees an app's stderr, so the log is `qilin_run.log` there, the start before's kept as `qilin_run.old.log` (the launch environment's `QILIN_LOG=console` leaves it on stderr). A stop is shown in a message before the app ends, with where the log is. The crash handler (`report.cpp`) writes to the same log.
- **Vulkan.** MoltenVK is linked in (an app can't load a library of its own), and `gx_vulkan.cpp` takes its `vkGetInstanceProcAddr` directly (`moltenvk.cpp`) instead of SDL's; its function pointers are in its own namespace, so nothing clashes with MoltenVK's symbols (no volk in the game here, unlike Toy Commander). The window is a Metal one and its surface is made from SDL's Metal view's layer with `VK_EXT_metal_surface`. Portability enumeration is asked for only where offered, as on macOS. In the Simulator only, `MVK_CONFIG_USE_METAL_ARGUMENT_BUFFERS=0` (its Metal aborts in MoltenVK's argument buffers: Toy Commander's finding).
- **Display.** The whole screen, landscape only, status bar and home indicator hidden (a first swipe from an edge is the game's). The menu, the hint and the frame times keep to SDL's safe area. The menu's window, display and refresh-rate settings are hidden; the display's own refresh is used.
- **Lifecycle** (`host.cpp`). When the app is no longer in front (SDL's "will enter background": the home screen, Control Centre, another app) the game parks at the end of its frame as it does for the menu, its time stopped (`pause.cpp`: the menu, the background and a sound interruption each ask separately, and the game runs when none does); the GPU finishes what it was given (iOS allows no GPU work in the background) and the sound device is paused. It goes on when the app is active again, and the swapchain is made again.
- **The 4 GB of address space** the guest's memory reserves (plus its guard) is asked for as on the desktops. Recent iPads should allow it without the extended virtual addressing entitlement *(unconfirmed)*; if one refuses, the start says so in the log and the message, and that entitlement is the fix. The self test maps it in the Simulator.

### Input: a controller is needed

The game is played with A and B (and the d-pad in its menus). On the iPad:

- **A controller plays it**: MFi, Xbox and PlayStation pads through Apple's GameController framework, with the desktops' bindings and the menu's Controls page (SDL's HIDAPI is off there, so the app asks for no Bluetooth permission). A hardware keyboard works too, with the desktops' keys.
- **Touch is not a way to play.** A touch is SDL's mouse: it works the settings menu like a click, and in the game a tap presses A (bound by default on iPadOS only; the Controls page shows it as "Tap" and takes it off). There is no B, no d-pad and nothing drawn on the screen, so the game can't be played, or even its menus crossed, without a controller or keyboard. Back and Start together (or F1 or Esc on a keyboard) open the settings; touch alone can't. On-screen buttons would be new work, and for this game they would need their own latency measured.

### Sound latency: stated plainly

This is a rhythm game, and the iPad's sound path is longer than Windows'. Nothing here is measured on a device; the figures come from SDL's code and what the audio session reports, which the log prints at start (`qilin_run: audio: ... after the queue: ...`) and the menu's Sound section sums up.

| Stage | Time | Who decides |
|---|---|---|
| The runtime's queue, held at the setting (`[audio] latency_ms`) | 10 ms by default; never below the I/O buffer + 4 ms | The player |
| SDL's AudioQueue buffers | about 32 ms | SDL 3.4's `SDL_coreaudio.m`: with buffers shorter than 15 ms it keeps `ceil(15 / buffer ms) * 2` of them queued (8 of the 4 ms buffers asked for). The same on a Mac. |
| The audio session's hardware I/O buffer | 5 ms asked for (the system's default is about 20) | `ios_audio.m` asks (`setPreferredIOBufferDuration`), before SDL opens the device and again after, and after every change of output; the system grants what the hardware allows |
| The output's own latency | the speaker and wired headphones: a few ms; wireless headphones: 100 ms and more | The hardware (`AVAudioSession.outputLatency`) |

So about **40 to 50 ms** from the game making a sound to the speaker, where Windows' exclusive mode gets under 20. The game has no calibration setting, and the runtime adds none: a player hears the beat that much late against the picture. The 32 ms is the part worth removing, and only an output of the runtime's own can (an audio unit pulled from the same SDL stream, as `wasapi.cpp` is for Windows' exclusive mode). It isn't written: it needs a real iPad to hear whether it is right.

What the runtime does besides asking for the short buffer (`ios_audio.m` watches the session, `host.cpp`'s main loop acts):

- **Interruptions** (a call, an alarm, Siri). SDL pauses its queue when one begins and starts it again when it ends or the app is active again. The game is parked for exactly that time, so it never runs on in silence. The system doesn't always say an interruption ended; the app becoming active again ends it here too, as in SDL.
- **Route changes** (headphones in or out, a wireless speaker). The AudioQueue follows the new output by itself. The runtime asks for the short buffer again, logs the output, its sample rate, I/O buffer and latency, and sets the queue's floor from the new I/O buffer (a wireless output's is longer, and the queue must cover it or the sound breaks up).
- **The system's sound service restarting** (rare) is only logged: SDL's device doesn't come back from it, and the game has to be opened again.
- The session is SDL's default: the playback category (it sounds with the silent switch on), mixed with and ducking other apps' sound.

## CI

`.github/workflows/player-kit-macos.yml`, job `ios-kit` (`macos-15`): MoltenVK's iOS and all-platforms releases fetched and checked; the kit built for a device and for the Simulator (`-DQILIN_WERROR=ON`); then `tools/player-kit/check-ios-kit.sh`: each kit's layout and archives (arm64 only; `main` in the runtime's, MoltenVK and SDL in the libraries'), `link_check.cpp` (empty tables) compiled with `build-flags.txt` as the lifted code, and the app built by the kit's Xcode project, unsigned, for a device and for the Simulator, from a copy of `xcode/` in a folder with a space in its name; the app's program (the runtime linked whole), `Info.plist` and icon checked. The Simulator's app is installed on an iPad Simulator and started with `QILIN_IOS_SELFTEST=1` and no game: it must log the no-game-data message, map the guest's memory, make MoltenVK's device, open the sound, make the settings menu, present 60 frames as the menu does with the game parked, and end. The log is read from the app's container; a fatal signal or `exit()` in the self test logs a backtrace. The `package` job puts the device kit into the app, and `check-macos.sh` checks it there, in `files.txt` and in the licences' `ABOUT.txt`.

The self test runs no game code: there is no game in CI.

## What only a real iPad can show

- Signing with a player's team, installing, and the disc folder's copy (the launcher's side, shared with Toy Commander).
- The game running at all: the 4 GB reservation, the big stack under UIKit, the renderer on an Apple GPU through MoltenVK at speed, the pipeline cache, saves.
- **Sound**: that it plays cleanly at the 5 ms I/O buffer and the default 10 ms queue, what the log's figures are, and how late it really is against the picture (a slow-motion video of a tap game is enough to see it).
- **Controllers**: that MFi, Xbox and PlayStation pads are seen, the default bindings, rumble, Back + Start for the menu.
- Interruptions and route changes: a call or an alarm while playing, headphones in and out, wireless headphones.
- The background and foreground cycle, the safe area, the home indicator, the tap as A.
