# Changelog

All notable changes to this project are recorded here, newest first. Past entries are never rewritten.

The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and versions follow [Semantic Versioning](https://semver.org/spec/v2.0.0.html):

- **0.x.y** while the recompiler is being built. A **minor** bump (0.**x**) is a milestone, for example a new lifter slice or the runtime booting. A **patch** bump (0.x.**y**) is a fix.
- **1.0.0** will be the first build that plays the game end to end at original spec.

Each release is a git tag (`vX.Y.Z`) with a matching GitHub release. The version is set once, in `project(... VERSION ...)` in `CMakeLists.txt`, and `qilin --version` prints it.

## [Unreleased]

- The sound has a page of its own in the settings menu. It shows the delay as it is now, and counts the gaps since the start (F3 does too).
- "Test your timing" (Sound page) plays a beat and says how far from it your presses are. It shows when headphones or a television make the sound late.
- The settings menu can count down a few seconds before the game goes on ("Count down before the game goes on", Display page), so that a song paused in the middle can be picked up in time. Off until you set it.
- A gap in the sound no longer clicks: what was playing dies away over a few thousandths of a second, and what comes after joins it without a step (#13). The same goes for the Wii Remote's own speaker.
- The sound follows a device whose clock runs fast or slow (Bluetooth headphones, docks), so that a short sound delay stays as set and doesn't run dry (#13).
- Two gaps close together are answered with more sound held ahead at once, not after the next few (#13).
- Windows: "Leave out the sound driver's own effects" (Sound page) plays past a laptop's sound "enhancements", which can crackle as the charger comes or goes, and add delay (#13).
- Sound effects that this version can't play no longer end the game: the sound goes on without them, and the log says so once.
- The right, middle and side buttons of the mouse can be given to the Wii Remote's buttons.
- Keys or buttons of your choice change the volume in the game ("Louder", "Quieter" on the Controls page).
- The game says once when a wireless controller's battery runs low.
- "Triggers press at" (Controls page) sets how far a trigger is pulled before it counts.
- "Choose again who plays which" (Controls page) hands out the Wii Remotes anew, without unplugging a controller. A controller with player lights shows which one it has.
- Two players on one keyboard: the number pad can play the other Wii Remote (Controls page).
- A controller that went away and comes back (batteries changed, its cable put in again) plays the same Wii Remote as before. If the menu opened for it and you touched nothing, the game goes on by itself.
- With more than one controller, the game says which Wii Remote each one plays as it joins. A controller that goes away while it plays is named too.
- A controller's B leaves the settings menu.
- One control can be put back to its default, without the others, and a screenshot can have a key or button of its own (Controls page).
- "Start the game again" (Game page), for the settings that need a new start; restoring a previous save can do the same.
- Phones: a quick tap is no longer lost now and then. A thumb that lands just beside a button, or rolls a little off it, still counts for it, without pressing twice at its edge, and a second thumb on a button the first still holds is a press of its own.
- Phones: "Tap anywhere" (start screen) makes the whole screen play: B on the left half, A on the right. Off until you choose it.
- Displays of 540 Hz and more keep the game's frames even, as those up to 500 Hz do.
- The display's line in the menu is in your language.
- "Restore and quit" (Game page, Previous saves) works. The button did nothing.
- A controller's Back and Start together open the menu without pressing + or - in the game.
- The save can go to another computer: "Copy the save out" puts it in a folder you choose, and "Bring a save in" takes one from there at the next start. The one you had is kept (Game page).
- A `mods` folder in the game's data folder: files of your own in it play in place of the disc's, which stays as it is.
- Texture packs can have DDS pictures beside PNG, and the Display page says how many pictures it found and how many the game has drawn.
- A touch screen can play without a controller: the Wii Remote's buttons on the picture (Controls page; on an iPad they are there from the start).
- "Which one is it?" (Controls page) rumbles one controller, to tell two of a kind apart.
- The frame times (F3) can show the frame rate alone, in any corner, and they and the settings menu can have a key or button of their own.
- The game says when the sound device you chose isn't there and another plays, when there is none, when the sound is off as the game starts, when it keeps breaking off, and when the graphics card is what slows the game down, with the setting that helps.
- The log and "Copy details" say for the battery and the charger apart whether crackling was made in the game, by the sound's driver or after both (#13).

- This update builds the whole game once more, as at the first start; your saves and settings stay as they are. Later updates compile again only what has changed.
- Windows: saves in a data folder with a very long name work. Every save but the first was refused there.
- Android: saves put back from a file are no longer replaced by those of a game that is still closing, and uninstalling the app offers to keep its data.
- Micro Row's game shows. The last picture of its practice stayed in front of it (#16).
- Copies of the picture that the game draws with again land where the console puts them: into a part of a texture (they were stretched over all of it), as a part or a smaller level of one (an old picture showed there).
- A texture loaded again to a place where a copy of the picture was made shows. The copy stayed in its place.
- A copy of nothing, or from outside the picture, to a texture or to the screen, no longer ends the game.
- With Miis of your own in the game's data, it no longer ends as it starts: their models are recorded as the console does it.
- Drawing with something missing no longer ends the game: a texture or a palette that isn't loaded or lies outside memory, an indirect stage that is off, vertices from outside memory, a display list cut short or with a register of no use here. The draw goes on, and the log says it once.
- Phones, Macs and other graphics devices without logic operations draw them by blending. They ended the game.
- Settings that a power cut or a full disk left empty or cut short come back from their last good copy. They all went back to the defaults.
- Windows: if your sound is still at the settings that versions up to 0.22.6 began with (exclusive, 10 ms), it moves to today's once: shared, 55 ms, which crackles far less. Only new players had them until now. The game says so at that start, and you can choose the old ones again in the settings menu. A settings file you made read-only is left alone (#13).
- The sound goes on while a frame waits for the graphics card or the display. It stood still for each such wait, and a short sound delay crackled (#13).
- When the game is built, a part of its code that chooses between cases in a way the builder doesn't know is found by its table instead of ending the game later, as the medals did (#15).
- Android: a touch puts the game in front again while another window keeps the focus (a handheld's floating panel, a chat bubble, a split screen). It stood still for as long as that window was up. The paused picture now says why, on computers too, and takes no other message away.
- Android: back from another app, however short the time away, the game draws to the window's new surface at once, and gives textures it isn't using back when the phone runs short of memory.
- Windows: the game no longer freezes for good under the open settings menu where a graphics driver has something to ask the window while the screen changes.
- The log has the graphics driver's own reason for a lost device, where the driver gives one.
- Music no longer stops when the computer or phone stands still for a few hundredths of a second just as it starts: a file being loaded, a busy PC (#13).
- A block of sound the system refused, or took only in part, is offered again. It was lost, a gap in the sound (#13).
- The log says more, for your reports: about sound that falls short while the charger or the sound device changes (#13), and when a texture is read where a copy of the picture lies (#16).
- At a volume under 100 % quiet sound is rounded to the nearest step. It was always cut off downwards, a slight distortion.
- A screenshot that finds no graphics memory is left out with a message. It ended the game.
- The button or key that closes the settings menu is no longer a press in the game.
- Very short rumbles are felt, and one from before a controller was connected no longer comes out when it is.
- Android: changing the phone's language or text size while the game is in the background no longer ends the game.
- PNG texture packs and dumps work in long Windows paths.
- A key or button of your choice turns the sound off and on in the game (Controls page); the volume stays as it is.
- Sound: one channel for both ears (mono), the balance between left and right, and a night mode for playing quietly. None of them makes the sound later.
- Colours (Display page): brightness, contrast, gamma, saturation, and an aid for colour-blind players. Left alone, the picture is exactly the game's.
- "Light", "Balanced" and "Best" set the picture in one press, "Least delay" the shortest sound delay.
- "Test the controllers" (Controls page) shows what each controller sends, and its battery. Every button can be tried: the controllers leave the menu alone meanwhile, and B held for a second ends the test.
- The frame times (F3) show the graphics card's time for a frame, and what holds the frame rate back when it is low.
- Android: the buttons on the screen can be moved ("Move the buttons" on the start screen), "Feel each press" ticks at each press, and the phone itself can rumble while no controller plays (Controls page).
- Android, iPad: SMAA and FSR can rest while the device is hot or saves its battery (Display page, off until you turn it on).
- The window closes at once when you quit; what is left to save is saved behind it.
- The settings menu no longer draws all the time while nothing in it changes: less work for the graphics card, less heat.
- The graphics driver's large cache is no longer written to the disk while you play, only in the menu and when you quit, and has the menu's and the anti-aliasing's work in it too.
- SMAA and FSR give their graphics memory back when you turn them off.
- PNG textures load faster, and screenshots and saved textures are smaller files.
- docs/troubleshooting.md: what the launcher and the game say when something is wrong, and what helps.
- Setting the game up in Recomp Launcher, or with `--setup`, says before the disc is unpacked, not minutes later, that Vulkan 1.3 or room on the drive is missing. A folder with too long a path is named as the reason when a build fails.
- Recomp Launcher no longer asks for another disc when the drive is too full to unpack the one you chose, or when Dolphin's disc tool couldn't be downloaded: it says so.
- Linux: started by a program that is an AppImage, the launcher no longer takes that program's libraries for a missing graphics driver.
- Linux: the game is compiled for one C library version (2.35) instead of your system's own. It keeps starting after Bazzite, Silverblue or SteamOS go back to an earlier image, and inside a Flatpak's or Steam's container.
- Linux on ARM64: the game is compiled for every ARM64 processor, not for the one yours is known as. Where the system doesn't offer all that processor's instructions (some Snapdragons), the game ended with "illegal instruction".
- Linux and Steam Deck: the downloads read Nintendo's Switch 2 controllers by USB cable (they need the system's libusb, and leave to open the controller, which the `steam-devices` rules give).
- The launcher says where the unpacked disc and the compiled files go as you choose your disc, and lets you pick another folder there.
- Reports leave out your account name in Windows' short form (`ALICES~1`), where the home folder is reached by a link, and where the name has accents, too.
- When the game froze and Windows closed it, the launcher says so.
- "This download is incomplete" is said only when a file is gone. A file that an antivirus holds for a moment is waited for.
- The launcher starts faster from FAT and exFAT drives (many USB sticks and cards): the game's files are no longer read whole each time.
- Files that Finder or Explorer leave in the download's folder no longer have the game built again.
- Sound: when the system changes to another playback device (a Bluetooth headset connecting), the game no longer stands still until that one is open.
- Steam Deck: in game mode the full screen box in the menu is the desktop's setting only, F11 leaves the game over the whole screen, and the screen's refresh rate is left to game mode.
- The first press of Enter, or of a controller's A, does what the menu's highlighted button says, in its questions too, and a key held since the game answers nothing. It did nothing where a mouse or the program itself had opened the question. The same goes for the launcher.
- Launcher 48: moving the files folder, or unpacked discs, to another place no longer loses the rest of a file the drive couldn't read to its end. Such a file stays where it is, and the launcher names it.
- The screen changing its mode just as the game starts (full screen, a monitor waking up) no longer ends the start with an error about the graphics card.

## [0.24.0] - 2026-12-27

- The game no longer stops with an error on the game selection screen when a medal appears (issue #15).
- The settings menu and the hint at the start call Back and Start by the names on your controller: View and Menu, or Create and Options, instead of an Xbox 360 controller's.
- Android: the app speaks German, French, Spanish and Italian as well as English: your phone's language, or the one chosen for the app in Android's settings.
- The settings menu, its notices and its questions speak German, French, Spanish and Italian as well as English: your system's language, or the one you choose under "The menu's language" on the Game page. If a wording reads wrong in your language, tell us and it is corrected.
- Long texts and buttons in the settings menu stay inside the window, on small screens too.
- Phones and tablets: the settings menu leaves out what only a computer has (full screen, the choice of display, refresh rates of monitors, other windows).
- A save that can't be written (a full drive, a folder that can't be written to) is told on the screen, with the reason and what to do.
- The first time you start the game, its language is your system's, if your disc has it. It was always English. A language you have chosen stays.
- Android: a new installation pauses the game while another app is in front: in split screen, under the notifications, on a call's screen. It goes on when you are back. "Pause when another app is in front" in the menu turns this on or off.
- Steam Deck: in game mode the game starts full screen. Its small window was enlarged and blurred.
- When the game stops with an error, the launcher offers "Save crash report": one file with the logs and your newest F9 capture, to send with a report. Nothing is sent by itself.
- The first time you play, the picture no longer catches where a menu or a game draws something for the first time: the shaders known for them are made as the game starts, on every system.
- Sound: on a Bluetooth headset whose microphone is in use, and other devices of a low sample rate, music and voices no longer have a harsh hiss or ringing over them. Every other device sounds exactly as before.
- An extracted disc whose sys/boot.bin another program (a virus scanner, a cloud folder) holds is named as that. The file was called missing or damaged.
- When the disc's main.dol can't be read, the launcher says why: another program may have it open, or it isn't yours to read.
- The launcher's download line and building time are wholly in German, French, Spanish and Italian. The time left was in English.
- The launcher calls a disc image damaged only when it is. A full drive or a folder that can't be written to is named for what it is.
- Windows: a download or update in the launcher that breaks off goes on where it stopped. It began again from the start.
- The launcher finishes an update that was cut off (a power cut, say) the next time you start it, and its leftover folder of over 1 GB is removed. A "Play ..." file to start is always there.
- The launcher's Update button finishes. 0.23.0 and 0.23.1 still stay at "Unpacking and installing..." when updating to this version, though it is in place by then: end the launcher (on Windows with Task Manager, or restart the computer) and start it again.
- The launcher waits longer for an antivirus that is still reading the game it has just built, and tries once more when one is in the way, where the build used to fail.
- The launcher says so when its folder is on a drive that was taken out during a build, or when the drive with the temporary files is the full one.
- Linux, Steam Deck, Mac and Android: on a device busy with other programs the game's work goes first, as it already did on Windows. On Android the system is also told how much time the game's pictures need, so that it gives them fast enough processor cores.
- Building leaves less on the disk: the recompiled code goes once the game is built (not on a Mac), and on Linux no second copy of it stays in your home folder.
- "Room on the disk" in the launcher also shows the download itself and what updates that didn't finish left beside it, which can be removed there.
- The launcher's line on which file to choose is in German, French, Spanish and Italian too.
- Windows: the game starts a little sooner.
- When the graphics driver stops or restarts while you play (a driver update, an overheating card, a PC woken from sleep), the game pauses, starts drawing again on the restarted driver and goes on where it was, with the settings menu still open if it was. While no graphics card is there the window waits and can be closed. Before, the game ended there and the song was lost.
- Windows: when another program has several saves in use, the message names them. Of more than three it names two and says how many more there are. A save in a very deep folder is waited for too.
- Windows: a disc in a very deep folder (paths of more than 260 characters) can be built and played. The launcher finds its files there, on a network drive too.
- Windows: a file with half a character in its name (rare) no longer ends the program when it lies beside a disc.
- Linux: building the game takes less time and much less room. The game is built again once after this update.
- Android: a phone that goes off or restarts just after the game was built or copied no longer leaves half a game that counts as ready. The app sees that it isn't whole and offers to build it.
- Android: "Remove the game" on the start screen takes the disc's copy and the built game off the phone and leaves your saves. To have it again, choose your disc again.
- Android: when memory is short and Android ends a part of the build, that part is started again, up to twice, instead of the whole build stopping. After that the app says that memory ran out.
- Android: a copy or a build that was cut off is told of when you next open the app, with what to do.
- Android: the buttons on the screen are large enough to hit in split screen, on a phone held upright and on small phones. In a narrow window -, HOME and + are at the top left, above the arrows.
- Android: Play pressed right after leaving the game waits until it has ended. The new game could be closed together with the last one.
- Android: plain messages, with what to do, when the game has to be built first, when an SD card or USB drive is taken out during a copy, and when the phone doesn't give the app its storage. In that case the app asked for the game again; it now says that your game is still there.
- Android: a saves file that was cut off while it was copied is always refused, and your saves stay as they are. One cut exactly between two files was taken for whole, and only the saves before the cut came back.
- Android: after later updates of the app only what they changed is compiled again, not all of the game. The compiled files (hundreds of MB) stay on the phone for this while it has 2 GB free, and go when a new copy of the game needs the room.
- Android: up to six of the game's files are compiled at once, as far as the phone's memory allows. Many phones compiled only one or two at a time.
- The download has the full licence texts of the Vulkan headers.
- The screen may turn off, as in other programs, once the game has been paused and untouched for a minute: its menu is open or it waits behind another window. The game kept it lit, on a phone until the battery was empty. The game and its sound wait where they were.
- Android: the phone's screen is asked for the rate of the game's pictures. A 90 Hz screen can then show each for the same time, and one at 120 Hz needn't refresh twice for each.
- Two screen updates in a row with nothing drawn between them no longer end the game.
- Mac: for a `.wbfs`, `.iso`, `.gcz` or `.ciso` image the launcher says what works: convert it to `.rvz` in Dolphin, or extract the disc there. It downloaded Dolphin for its disc tool, which the Mac version doesn't have, and then blamed the internet connection.

## [0.23.1] - 2026-12-25

- Windows: a save that another program (a virus scanner, a cloud folder, a backup) has open is no longer taken for lost or damaged. The game waits up to two seconds for it. If it stays in use, a message on the screen says so, and the save isn't written over or deleted until the game has read it.
- A change of the display's refresh (a laptop's panel switching rate on the charger) no longer leaves the game's clock steered for the display before (#13).
- Android: when the game is closed it gets up to five seconds to finish what it is writing. After one second a save or the settings still being written could be cut off.
- Linux: the launcher builds the game properly where it was started from another program's AppImage or in a shell with a developer's compiler settings (NixOS, say), and says plainly when the system's security rules (SELinux, AppArmor) refuse a program. On Bazzite and Silverblue its advice on Vulkan drivers names the right command.
- RecompLauncher shows a plain disc image (.iso) that matches Redump's record of the North American or Europe/Australia disc as verified.

## [0.23.0] - 2026-12-25

- Android: importing saves puts back as many of your saves as it can when it fails half-way, and a folder where a save belongs is left alone.
- Saves: a full disk no longer stops the copies of older saves being kept: the oldest make room.
- Starting the game again (a reset, a change of settings) also works from a long path on a network folder.
- Graphics: a window surface or swapchain the driver refuses for a moment is asked for again for up to ten seconds, and a full graphics memory at the moment a frame is handed over for up to three; the game ended. When no picture has reached the window for two seconds, the swapchain is made again, and the log says so.
- Graphics: with two graphics cards in one computer, the second has a file of its own for the pipelines its driver compiled; each change of card threw the other's away, and the stutter of the first start came back.
- Graphics: a graphics card chosen in the settings that can't be used says why in the menu, and two cards of the same name can be told apart. A software renderer that is only slow is no longer given up on.
- Saves: a crash waits up to two seconds for a save or a settings file being written. A save or settings file marked read-only (by a backup program, say) is written, and keeps the mark if it can't be.
- Saves: besides the five latest previous copies of each save, the last one of each of the seven days before them is kept.
- On Windows, signing out or shutting down ends the game properly too when it runs without a console window, its saves finished first. A program told to ignore a closed terminal (`nohup`) goes on running on Linux and macOS.
- After the computer has slept, the game goes on where it was on Linux too, whose clock stands still during sleep.
- Sound: a device that comes back or takes its time (a Bluetooth headset waking up) is opened on a thread of its own; the picture stood still meanwhile.
- Menu: **Menu size** (75 to 200 percent, the frame times too), **Picture back to the defaults**, **Try the rumble** and **Take a screenshot**.
- Android: Back opens and closes the settings menu, the buttons on the screen step aside while a controller is used, and the start screen sets their size and how solid they are drawn.
- System: nine more of the console's library functions (the balance board's and the Motion Plus's calibration, and the remote's battery light) answer as with nothing connected; each stopped the game.
- Recompiler: single-precision multiplies and multiply-adds round their second factor to 25 bits as the console does; one whose factor wasn't a single stopped the game.
- Downloads: the Mac app says itself that it needs macOS 14.5, as the README does. The READMEs say what to do about Windows 11's Smart App Control and a USB stick formatted as FAT.
- Building: a source archive whose download fails is asked for again after a pause, and the packaging checks that the kit holds every header the game's code includes.
- Graphics: AMD FSR 1's sharpening no longer reads past the picture's edge, which drew a dark or coloured line along it on some graphics drivers.
- Graphics: with no graphics card named in the settings, a real card is always chosen before a software renderer; the log lists every card with its driver's version. If the best card's driver doesn't start, the next card is tried. The message for a missing or old Vulkan 1.3 driver says what to update.
- Graphics: a graphics driver that stops answering is said in the log after 5 s, and after 30 s the game ends with what to try, instead of a still picture for good.
- Graphics: with the graphics card's memory full, SMAA, FSR or a texture pack's picture is left out, the internal resolution goes down, and textures go to the computer's memory; the game ended. The menu says what was left out.
- Graphics: a picture drawn larger than it is shown (a high internal resolution in a small window) is averaged down, so thin lines no longer flicker.
- Graphics: a window surface lost while the display is off or a remote session begins is waited for up to half a minute; the game ended after about a second.
- Graphics: the driver's pipeline cache carries a checksum: one damaged on the disk is left out instead of being given to the driver, which could crash at every start.
- Graphics: images share larger blocks of graphics memory, so long sessions with texture packs no longer run into the driver's limit of allocations.
- When memory or a thread is refused for a moment, the game tries again for up to two seconds before it gives up, and says what to close.
- After the computer has slept, the game goes on where it was instead of rushing to catch up the hours.
- On Windows a crash shows a message that says where the log is, instead of the window vanishing (the launcher has its own). The report in the log names the module and the place in it, on Windows, Linux and macOS.
- Closing the console window, Ctrl+C, or the computer shutting down ends the game properly, its saves finished first.
- When a start doesn't get as far as the game's first picture, the next one leaves out other programs' Vulkan overlays and recorders (Steam, OBS, RivaTuner, Overwolf, ReShade and others), and the log says so. `QILIN_VULKAN_LAYERS=on` keeps them, `off` always leaves them out.
- The window opens where you left it, at the size you left it, if a display still shows that place.
- F12 saves a screenshot to `screenshots` in the data folder (not if you have bound F12 to a button of the game).
- New settings: open the menu when the computer has slept (on); pause while another window has the focus and open the menu when a playing controller is disconnected (both off).
- Controllers: the paddles, the Share or Capture button and a PlayStation pad's touchpad can be bound. On Linux, a controller the system lists but doesn't let the game open is named, with what to do.
- Sound: two devices of the same name are listed apart ("Headset", "Headset (2)") and either can be chosen. A sound system that hangs no longer holds up the start.
- The menu can open the data folder and copy the details a bug report needs. The hint about F1 is shown at the first start only.
- Settings: the file isn't written again when nothing changed, and a copy you edited while the game ran is kept as `beatthebeat.ini.edited` instead of being lost.
- The log begins with the computer, and the settings that differ from the defaults (device names left out).
- Disc images: a damaged GCZ, WIA, RVZ or CISO header, or a damaged file table, is refused at once with the reason instead of asking for gigabytes of memory.
- Recompiler: a switch whose table address is in the second register of its load is recognised.
- Android: **Export saves** and **Import saves** on the start screen keep the saves, their history and the settings in one zip, for a new phone or a reinstall. The files an import replaces are kept.
- The Windows installer script compiles no more files at once than the free memory holds.
- Sound (#13): when the sound keeps running dry (three times in ten seconds: a laptop whose charger or power plan changes how promptly the system wakes programs, or a latency set too low), 10 ms more is held ahead, up to 40 ms over the setting, and taken back after a quiet minute. Sound coming back after a gap fades in over 10 ms instead of clicking a second time.
- The log says what tells crackling's causes apart (#13): the charger plugged in or out (Windows, Linux), a new sound device, format or display refresh, each with how the sound went for the 30 s after it; how often the device found too little sound, how far apart the game's sound and the device's reads came; and the whole run's sum as the game closes. Send `qilin_run.log` after hearing it.
- The mouse cursor hides after three seconds without the mouse over the game's window, and comes back when it moves, clicks or scrolls, or leaves the window.
- Saves: the flash's other calls that go to the disk (NANDCreate, NANDDelete with its save-history copy, NANDMove, NANDGetStatus, NANDGetType, NANDCheck's free space, a directory made, and the close's flush) no longer hold up every other thread of the game either: the caller sleeps while the commit thread does the work. The asynchronous requests (NANDReadAsync, NANDWriteAsync, NANDOpenAsync and the private open, create, delete, status, type and directory forms, the closes and the safe open) now do their work on the commit thread too, and their callback comes when it is done, with the same result as before. Before, the work was done at the call on the game's thread, and only the callback came later. Callbacks come in the order the requests were made, quick ones included, and each request sees the one before it done.
- Loading: a synchronous disc read asleep (see the next-but-one entry) is cancelled by another thread's DVDCancel, DVDCancelAsync, DVDCancelAllAsync or DVDClose, as on the console: the block reads CANCELED, the read answers CANCELED (-3) and the game's buffer is left as it was. The cancel's callback hears (0, block). The read went on and ended as done.
- Loading: when the disc's reader thread can't be made (the system out of threads or memory), the disc's reads are made at once on the game's thread, and the log says so once. The reader was marked as started before its thread was made, so every later asynchronous read waited for good and the game hung at its next load.
- Loading and saves: a synchronous disc read (DVDReadPrio) and the flash's synchronous open, read, write and close no longer hold up every other thread of the game while the host's disk works. The calling thread sleeps as the SDK puts it to sleep (OSSleepThread on a queue of its own) and the others run, the music's and the retrace's interrupts with them; the disk work runs on the reader or commit thread, and an interrupt wakes the caller when it is done, by its priority. A read's bytes reach the game's buffer at that interrupt, as the console's DMA puts them there, not while the host reads. Another thread's flash call meanwhile waits for the one under way first. Interrupt and alarm handlers, the scheduler off and the deterministic build still do the work at once. `qilin_blocking_test` is new; `qilin_dvd_test` and `qilin_nand_test` check the sleeping forms.
- Texture packs: the load folder is indexed on the packs' worker instead of the game's thread, at the start and at each Reload (a pack of thousands of files on a slow disk held up the frame for the walk); the dump folder is made there too. A Reload keeps the names in use until the folder has been read again.
- Start-up: when the renderer's start fails after it began making pipelines ahead (the copy pipeline, the swapchain), it stops that thread and waits for it before the program returns; the program ended with it still working on the device.
- Saves: the game's save is put in place on the disk (the copy written synced, then renamed over the old save) on a thread of its own, and the game hears it is done when it is, as on the console. That work ran on the game's thread at the safe close, tens of milliseconds and more on a hard disk, holding up the music and the picture after each save. A later save call waits for it, and so does quitting.
- Renderer: the pipelines saved every 5 seconds (so the next start makes them ahead) are written on the file thread, not the game's, and a pipeline the game makes meanwhile no longer waits for that write.
- Renderer: a display list that loads a vertex descriptor, vertex format or matrix index through one of the command processor's register aliases (0x58 for 0x50, 0x7B for 0x73, as the console decodes them) is drawn; it stopped the game as an undecoded register.
- Captures and settings: an F9 capture's archive (megabytes, flushed to the disc) is written on a thread of its own instead of the main thread, whose input and menu waited for it. Closing the settings menu writes the settings on the settings' writer thread, as F3 and F11 already did. A failure is still said on screen, and the writes are waited for when the program ends or stops.
- Captures: an F9 capture's pictures are made into PNGs on the file thread with the archive, no longer on the main thread: each of the four took about 16 ms there at 1920x1080, between the frames being captured. The archive is the same, byte for byte. The pictures kept for it are held to 96 MB; past that the rest are made into PNGs as they are taken, as before, and the log says so once.
- Graphics: the pipelines made since the last save (every 5 s) are written as the program ends (the window closed, the menu's quit, the game's own end or reset) and, on Android and iPadOS, as the app goes to the background; they were lost, and compiled again with a stutter at the next start. The two saves take turns.
- Loading: the disc's files stay open while reads follow one another (the eight used last, all closed once the disc has been idle for 2 s), instead of each read opening its file again, and the files after it for a read past its end. The reader thread reads the asynchronous requests in the drive's order (by priority, the request under way first), so a request that goes ahead on the drive also has its bytes read first. `QILIN_DVD_TRACE=1` adds each read's wait and read time and the files opened.
- Graphics: an indirect texture matrix's scale (GXSetIndTexMtx) is read in all six of its bits. The top bit was dropped, so a scale of 2^15 or more drew as about 2^-17 (no offset) and the largest scales wrapped. `qilin_gx_fifo_test` checks the decode.
- Graphics: range fog (GXSetFogRangeAdj) thickens toward the screen's sides as on the console: the table's factors (256 and up) multiply the fog's distance, where they divided it and thinned the fog there. GXSetFog with an orthographic type of no function (8) is no fog, as the registers say, and the two fog functions the SDK doesn't name (1, 3) draw as linear: each of these stopped the game.
- Input (#4): the press that connects a Wii Remote (a second controller's first press, or a press that reconnects a remote the game disconnected) only wakes the remote, as on a console, instead of also being given to the game in the same moment, on a remote it was still setting up. (Dual Play's empty game card itself, with player two not yet there or joining late, was the wait fixed in 0.22.1 for Extra Games: the card asks both Wii Remotes for their state and waits for both answers, and the missing one's never came. `qilin_wpad_test` now checks the card's steps.) Join, then press: the next press is the game's. Remotes connected when the game starts are unchanged. Scripted runs (`QILIN_INPUT=2:A@20,2:A@21`) and the bot follow the same rule.
- Android: a new test, `qilin_android_java_test`, compiles the app's Java against the Android SDK wherever a JDK and the SDK are installed.

- Graphics: display lists recorded with GX calls inside them (TEV, textures and palettes, vertex formats, matrices, lighting, texgens, viewport and scissor, blending and depth, fog, copy settings, EFB copies) are recorded as the GPU's register loads and set that state when the list is called, instead of stopping the game; the state outside the list stays as it was, as with the SDK. Lists that load palettes, fog, fog range, copy and field registers, or trigger an EFB copy, are drawn instead of stopping. Fog takes the registers' precision. A PAL game's display copy stretched by `GXSetDispCopyYScale` fills its frame's lines.
- System: `VISetTimeToDimming` (the screen-dimming delay the game sets) and `VIResetDimmingCount` no longer stop the game. A new disc-free tool, `tools/analysis/unregistered_natives.py`, lists the replaced SDK functions that have no native code yet, and with a decompiled SDK beside it, which of them no SDK code calls (so only the game can).
- System: `OSRestart`'s reset code reaches the new start (`OSGetResetCode`); `AIGetDMABytesLeft` counts the playing buffer down as the hardware does; `OSFatal` shows the game's message as it stops; `DCZeroRange`, `GXFlush`, `GXAbortFrame`, `GXResetWriteGatherPipe` and the draw-done and draw-sync callbacks no longer stop the game.

- Graphics: display lists that load GPU registers (CP vertex formats and arrays, XF matrices, lights, lighting, viewport, projection and texgens, indexed XF loads, BP TEV, indirect, blend, depth, alpha test, scissor and texture registers, BP's write mask) are drawn instead of stopping the game; indexed NBT3 normals read their binormal and tangent from the right place; GX_VA_NRM and GX_VA_NBT no longer turn each other's normal off; matrix index bytes keep their low six bits; an unclamped last TEV stage wraps to 8 bits; the bump alphas go through the raster swap table; a spotlight no longer lights what is behind it; colour texture coordinates skip the post-transform.
- Recompiler: a loop walking a pointer through the GX FIFO keeps its stores on the GPU. Discs: Japanese discs' Shift-JIS file names extract (as %XX) and are found by the game; NKit images are named as such, with the way back to a full ISO for a Wii disc; disc paths with `//` start again at the root, as the console's lookup does.
- Sound: PCM8 voices with a gain other than AX's play signed; an ADPCM end address on a frame header ends or loops there instead of playing on through memory; a pitch ratio near 2^32 no longer runs the play position backwards.
- Saves: a full disk while a save is kept in the history says the flash is full (not "no access"), and deleting a save works on a full disk; creating a file in a missing folder answers NOEXISTS; a failed read no longer drops what was written at the close; a save in a linked folder can be written; NANDCheck leaves room for the copy written beside a save.
- System: VIGetTvFormat answers the mode the game set; the power and reset callbacks start as the SDK's defaults; an interrupt clears the reservation of an interrupted `lwarx`/`stwcx.` pair; PADRead checks its buffer.

- Recompiler: every store form the game can aim at the GX FIFO goes to the GPU: update forms (`stwu`, `stfsu`...), byte-reversed `sthbrx`/`stwbrx`, `stfd`, `stmw` and `stswi`; `stswx`, `stwcx.` and `dcbz` there are refused by name instead of writing the hardware page as memory. The runtime takes every store into the gather pipe's 32-byte block. Cache operations no longer hide a jump table, an always-taken `bc` ends a block, and a call between `mtctr` and `bctr` stops a jump table being resolved.
- Graphics: palettes are taken when GXLoadTlut loads them (a palette rewritten afterwards no longer changes what is drawn, and the texture cache follows the palette's contents); Z8/Z16/Z24X8 textures, depth copies (Z4 to Z24X8) and Z textures (GXSetZTexture) draw instead of stopping; fog uses the raw depth; TEV combiners round as the hardware does.
- Sound: the Wii Remote speaker's sounds are heard, through the game's sound output at the speaker volume (`QILIN_REMOTE_SPEAKER=0` turns them off), with mute and play followed; Windows exclusive sound can be turned off or moved to another device without a restart.
- Discs: asynchronous reads deliver their data at the drive's interrupt and read the file off the game's thread; a cancelled read leaves its buffer alone; a queued read reports WAITING. GameCube CISO images are read without Dolphin; damaged WIA/RVZ headers are named at once; extraction works into Unicode or very deep folders on Windows, in parallel, and a failed write gives the system's reason.
- Crash and stop reports: a report that gets stuck ends the program after 10 s instead of hanging; stop and crash reports list every game thread; floating-point and illegal-instruction faults are named. A stack set up without its end marker no longer reads as overflowed.
- Settings and menu: Nintendo-layout pads choose with A; navigation comes back after setting a control while a pedal or stick rests pressed; a Back+Start binding is warned about; full screen set by the system is remembered; Alt with the keypad's Enter switches full screen; the log named is the one in use; a setting under the wrong section names its section; paths and Windows arguments with odd characters no longer end the program.
- Android: the HOME Menu's Reset starts the game again (iPad: it says to open it again); a PC-built app refuses the other region's disc; choosing the same disc again doesn't rebuild. The Android builder says why a build failed and removes old builds. The installer no longer seems to hang after build steps, and uninstalling from Installed apps shows its messages. The launcher doesn't re-read a whole disc image each time it is chosen.
- The HOME Menu's Reset starts the game again instead of closing it (through the launcher, or the program starting itself again). A controller left rumbling stops whenever the game ends or stops. A game that stops on a desktop without the launcher says so in a box naming the log.
- Saves: a crash, power cut or full disk while the game saves no longer leaves half a save: the last good save stays until the new one is complete. The Mii library's safe writes work. Disc reads follow the console's request priorities. The old `BeatTheBeat-QilinComp` data folder moves into the new one even when the launcher made it first.
- Input: one sample per Wii Remote report, so a press landing mid-report or a tap arriving after its hold is no longer doubled; a disconnect can't be undone by a press before its callback; the settings menu's rumble switch stops a running motor; a trigger held as the menu opens no longer swallows the next press. `QILIN_INPUT` and the bot can play Wii Remotes 2-4 (late joins, as in Dual Play).
- Sound: the device, a latency across 30 ms and exclusive mode apply as the settings menu closes; a broken effect return saturates instead of clicking; damaged DSP command lists and voice chains stop with a message instead of crashing.
- Graphics: vertices with an all-ones position index are dropped as the console drops them; a texture coordinate shared by maps of different sizes is scaled as the console scales it; destination alpha under blending, depth before the alpha test (`GXSetZCompLoc`), two-row texture matrices, `GX_TG_SRTG` from colour 1 and over-long display lists behave as on the console.
- Window and menu: the window fits a smaller display and moves between displays in full screen; the menu shows which Wii Remote each controller plays, refuses the Windows key as a binding and says when a sound setting applies.
- Crash and stop reports name the guest thread, deadlocks, what each waiting thread waits for and the guest address of a fault; two threads crashing at once give one report.
- Recompiler: GX FIFO stores through bases that `rlwinm`/`add` only read are found; `mftb` with a TBR other than 268/269 is refused; a jump table reached past its `mtctr` by another branch isn't resolved. A new disc-free test checks the floating-point and quantisation helpers against the differential test's model.
- Launcher: `BEATTHEBEAT_SAVE_DIR` is honoured (game.txt `save_env`); macOS "Not now" on the Apple compiler panel no longer leaves the launcher stuck; the Android builder and install.ps1 take RVZ/WIA images without Dolphin; updates check free space first; "Play the previous build" is offered only for the disc it was built from; crashed Windows build tools no longer hang a build; builds respect container memory and CPU limits; crash reports name the launcher and system and hide the Linux/macOS home folder.
- Sound: after the queue ran dry once (a stall, a busy moment) it is filled back to its depth at once; SDL's resampler keeps a few samples back, so the queue never read empty and the sound stayed crackly for up to 11 s. With the default 55 ms latency the shared output no longer asks the driver for a 2.7 ms buffer (#13). A lost output is opened again at once instead of after 2 s, and the device named in the settings is taken when it is plugged in after the start.
- Sound: a streamed track's ring buffer no longer clicks at each turn; the envelope is applied before the low-pass filter, as the DSP does. Windows exclusive mode: a moment without a buffer is waited out instead of dropping the device, a hung driver can't keep the sound off, and Windows' volume and a new default output are followed within a second at any period.
- Graphics: copies of the picture used as textures are kept when only their neighbourhood in memory is written (they fell back to stale bytes: flicker, #9); formats without alpha no longer leak alpha into blending, clears and copies; logic ops, the scissor box offset, fog range adjustment (drawn without it), the colour-only TEV channels and normals with binormals and tangents no longer stop the game; the internal resolution is capped to what the GPU can make; Dolphin packs' one-picture-for-every-palette names (`_$_`) are loaded.
- Controllers: a quick mouse click reaches the game, as quick key and button taps do; holding Alt+Enter or F11 no longer presses + (pausing a song); a controller reporting 0% battery is taken as unknown, not as nearly empty (a false low-battery warning, possibly the Dual Play stall in #4); Android taps between two reports are kept.
- The settings menu: "Restore and quit" and "Back to the defaults" ask first; B or Esc closes its questions; LB/RB (or Ctrl+Page Up/Down) change page; the language shown is the one the game uses; F3 judges a 50 Hz game against 50 Hz; anisotropic filtering says when the GPU allows less.
- The game's clock stands still for every thread while the menu pauses it (a disc read finishing during a pause no longer comes due late); late periodic interrupts run in the order they fell due and keep their phase; the console's date and time are today's, not a day in January 2000; `VIGetNextField` no longer stops the game.
- Saves and discs: a host error looking at a save (no permission, a network drive) is no longer taken for "no save yet" (which started a new one); a failed disc read is reported to the game as the console does; `qilin identify` and the launcher name archives, unfinished downloads, split WBFS parts and cut-short RVZ/WIA images, and read a disc image whatever its extension; extraction checks free space first, refuses a cut-short GameCube image, and unpacks each compressed group once; GCZ blocks are checked against their checksums.
- Graphics: each of the game's frame buffers is kept apart and the one the game shows is the one drawn (a buffer still being drawn no longer shows), and `VISetBlack` blanks the screen; display copies have the console's copy filter (deflicker, which can be turned off in the menu) and gamma, and copies to textures are cut to their format's colour depth and clamped at the picture's edges; indirect textures' 5-, 4- and 3-bit formats and bump alpha, bump-map (emboss) texture coordinates, binormals and tangents as texgen sources, specular lighting and fog range adjustment are drawn; RGB565 and RGBA6 vertex colours reach full white.
- Wii Remotes: a remote that joins late (Dual Play's second player, #4) is reported to the game as a core remote; the speaker volume and the HOME Menu's rumble switch are kept in the settings (a new "Wii Remote speaker volume" slider).
- Saves and settings: a full disk is reported to the game as "not enough space", not a broken NAND; a settings file that can't be repaired is no longer overwritten later; a setting written twice is reported; settings backups work on drives without hard links (exFAT, FAT) and while a virus scanner holds the file.
- Fixes: the OS font's glyphs past the first row are cut from the right place; Dolphin `_arb` texture pack files load; a too-large pack picture (over 8192) is refused instead of ending the game; the bot's frame wait no longer winds the game's clock back; an uncaught exception's message is in the crash report on Windows; the CPU profile no longer loses a thread's time after long bursts.
- `qilin` refuses options a command doesn't take or given twice, and `--help` after a command prints the usage; `qilin_run --help`/`--version` work and a disc image given instead of a folder says to extract it; crash reports name the kind of fault and, off Windows, the faulting instruction.
- Rhythm: a press of a button another input already holds (A held on one key, tapped on another) now reaches the game as a press; a held trigger no longer counts as many presses. After a stall the sound comes back to its set latency at once (it stayed up to twice as late for tens of seconds), and F3 shows the device's buffer with the queue.
- Graphics: the screen goes on being shown while it is blanked or unchanged (the game could pile up its drawing and couldn't be paused); fog turned off with an empty range no longer stops the game; a TEV stage reading a texture with no coordinate is textured; the last TEV stage's result is drawn whatever register it writes; the 1/2, 3/8, 1/4 and 1/8 konst fractions are exact; texture copies keep the game's own filter when deflicker is off; integer scaling follows a 50 Hz picture's 528 lines; a palette index past its table no longer stops the game; a minimised window no longer stalls every frame; changing the internal resolution can't overrun the new images.
- Wii Remotes: the settings menu's rumble switch and speaker volume take effect at once, and the HOME Menu's save no longer writes the old values over them; a speaker or pointer request with no remote completes through its callback. The pointer and speaker settings say they don't do anything yet.
- Saves and settings: saves work on exFAT and FAT drives (no hard links) and in a save folder that is a link; a settings file that is a link is written through; why a settings file can't be read is said; a stop on a game thread still writes a settings change made just before.
- Recompiler: nop padding between functions is padding, not a function; switch tables are proven with their bound check scheduled anywhere on the way to the jump, a compare that rewrites the tested condition field no longer proves a wrong bound, and byte or nibble switches (clrlslwi) are found; `ps_sum0/1` round the lane they copy, and a tiny negative psq_st keeps its sign.
- Launcher and Android: an update replaces the RecompLauncher manifest too; Dolphin's disc tool goes with the launcher when it closes; "no room" is said rather than a folder error hiding it; a folder the launcher can't use is no longer reported as "already open"; Android builds check the free space first, a disc copy cut short by its provider is refused, and a PC-built APK carries the release's version code.
- Crash reports: an ARM64 trap is reported; a game whose launcher closed no longer dies on its next log line; a damaged stack is walked without faulting again.
- Display and sound settings: Vsync takes effect at once (the display lock and refresh mode followed only a full-screen toggle); with Original ticked the window, refresh, sound and device settings stay at hand; full screen opens on the chosen monitor; a field-0 jittered viewport reads back as the console keeps it and is drawn without the half line; a flipped (negative-height) viewport is drawn; a sound device that hangs opening in exclusive mode falls back to shared after 3 s instead of freezing the game.
- Saves: closing the window lets the game finish the save in hand first; a new save the game hadn't yet moved home is never deleted at the next start, even if it can't be moved aside.
- Launcher: the disc is no longer read in full again at the end of each build and at the next start; the progress bar doesn't jump back after the recompile; a failed rebuild offers to play the previous build; the "game stopped" screen has a Show run.log button. `qilin lift --symbols` without `--runtime` and `qilin identify` with `--build` twice are refused. Unmodelled GX states (clip off, coplanar, cylindrical wrap, field mode, frame-to-field copies, depth scale) are logged once.
- Android: the game can be added from its `.rvz` or `.wia` disc image as well as from an extracted folder; the app unpacks the image itself.
- Android: the build uses several of the phone's cores, as its free memory allows, and a build that was stopped, or that Android ended, goes on where it was instead of starting over. A Stop button ends a copy or a build.
- Android: a copy or a build goes on while you are in another app, with its progress and its end in a notification.
- Android: space that Android can free by itself counts as free, a folder kept online is waited for until it is listed whole, and a copy that was cut off no longer keeps its gigabytes.
- Android: when the game stopped because of an error or too little memory, the start screen says so. It also names the phone's Vulkan version when it is too old, and its buttons no longer lie under the system's bars.
- The launcher is new (40): the big files can go to another folder or drive, split disc images are joined, the window speaks German, French, Spanish and Italian, and a stopped download goes on where it was. The first start after this update compiles the game once in full.
- The Linux download is built without debug information, and its README has a part on the Steam Deck.
- Building from source: a download that fails is tried again three times, with a pause, before the build stops.

## [0.22.8] - 2026-12-21

- Stream compressed Wii disc assets and expand the launcher’s disc inputs.
- Refill audio promptly after playback-buffer changes and deliver held button taps when a Wii Remote joins.
- Redact local profile paths in crash reports and GPU captures.

## [0.22.7] - 2026-12-20

- Windows audio now defaults to shared output with a 55 ms queue to reduce crackling and dropouts. If you already have saved audio settings and hear glitches, open **F1 > Display > Sound**, set **Sound latency** to **55 ms**, turn off **Exclusive sound**, and restart the game.

## [0.22.6] - 2026-12-18

- Add a launcher button to open the texture packs folder. Players can extract compatible PNG packs there.

## [0.22.4] - 2026-12-18

- Load Dolphin base PNGs for unindexed, C4 and C8 textures directly from `textures/load` (#10). Qilin replacements take priority and existing dump names stay the same.
- Fix a shutdown hang on Linux after an asynchronous settings save. The writer completes the final queued save before exit.

## [0.22.3] - 2026-12-18

- Fix a GCC build failure in the settings input parser.

## [0.22.2] - 2026-12-18

- Launcher: choosing or dropping the disc's `sys` folder or its `sys/main.dol` is taken for the disc's folder (`input_inside` in `kit/game.txt`); it was refused with "That's a file, not a folder".
- Controllers: a button pressed and let go quickly (both in one pass of SDL's events, or within one 5 ms Wii Remote report) is a press, as a key's already was; before, such a tap never reached the game, and rhythm games need them. The triggers and the stick as the d-pad press past half way and let go only below about a third, so one resting near half no longer chatters (each chatter was a press of B by default).
- The Wii Remote's battery (the HOME Menu's bars, the low-battery warning) is the controller's as it reports it while it runs on its battery, where it always read full and a wireless pad's batteries ran out unwarned.
- F3 and F11 save the settings on a thread of their own: the file's flush (about 10 ms on an SSD, more on a hard disc) held up input in the middle of a song. A failure still says so in the window, and closing the game waits for a save just asked for.
- Sound: an output given up (its device unplugged, a Bluetooth headset gone, a device that stopped taking sound) is released once the game's thread is done with it, where each one was kept for the rest of the run; the new output starts filling afresh even at the address an old one had.
- A controller that was rumbling as the game closed (or stopped with an error) stops: SDL ends a rumble's duration itself, which a closed program never got to, and PlayStation and Switch pads went on buzzing.
- Save backups made with the computer's clock set back are labelled with the time they were made, not a date to come (their names still sort after the copies before them).
- The renderer's upload buffers, grown for a burst (a scene's textures uploaded at once, 21 MB here in the first minutes of play), go back to their usual size after 10 s of needing far less, instead of keeping that memory, shared with the CPU on small boards, for the rest of the run.
- Windows: each of the game's threads that ends lets go of its timer (one handle was left per ended thread). `QILIN_PRIORITY` takes `normal` in any case and says when its value is something else; it and `QILIN_MENU_TOGGLE` are in the README's table. `QILIN_FRAME_STATS` and `QILIN_FRAME_DUMP_FROM` say when they aren't a whole number, where "60x" or "-1" silently did nothing or something else.
- The bot (`tools/bot`): `--exe build-rt/qilin_run`, as its usage writes it, runs on Windows (a relative path with `/` or without `.exe` wasn't found), and a missing program is said in a line instead of a traceback.
- CI compiles every Python script in the repository, most of which have no test that runs them.
- The settings menu's "Quit the game" asks first (Keep playing / Quit): it is one step of the d-pad from Close, and a slip ended the game, a song half played and anything unsaved with it.
- README: building from the source starts with `qilin extract` for an `.rvz` or `.wia` image (no Dolphin needed), and gives main.dol's path inside the extracted folder.
- Launcher (from Toy Commander's, which had moved on: this copy was its version of before 7095d05, unchanged): a disc being prepared (hashed, Dolphin's disc tool downloaded, the image unpacked: minutes for a Wii disc) has a Stop button, and closing the window no longer waits for Dolphin to finish; an unpacking folder a crashed launcher left in `discs` goes at the next unpacking a day on, and one that can't be removed is said in `discs/cleanup.log`; a downloaded Dolphin missing its disc tool (an antivirus took it) is fetched again instead of blocking every image; a full drive while unpacking it on Windows is said; a disc dropped while the launcher is busy is taken once it can be, and one refused on a built game keeps its Play button; downloads and update checks that stall for 60 s end (Linux, macOS) instead of hanging; an update that can't be swapped in on Windows puts the old program back; an update installs in a folder outside Windows' ANSI code page; a server other than GitHub refusing a download isn't blamed on GitHub's rate limit; a working folder past Windows' path limit is said; what couldn't be tidied away is written to `tidy.log` and `update-cleanup.log`; crash reports take the newest F9 capture by number, not by text.

- Disc images: a GCZ image whose last block was compressed whole, padding and all, is read (the padding dropped) instead of refused as damaged.
- `qilin identify` and the launcher say when a disc image is unfinished: an empty file, one holding only zeros where the disc header goes, or a WBFS or CISO image that ends before its disc header, is named as cut short ("Copy the disc image again") instead of "isn't a Wii or GameCube disc image"; a file another program holds or that can't be read says so.
- `qilin extract`: a folder given with a trailing separator (`out/`) works (it failed with "Access is denied"); an empty image says it is empty; a failure no longer ends its message with "..", and an empty folder given to extract into is put back if the extraction can't be moved there.
- `qilin`: `--help` (or `-h`) prints the usage on standard output and exits 0; `info`, `insns`, `cfg`, `hwaccess` and `symbols` refuse an output file that is the input main.dol (which was overwritten with the listing); `lift --out` naming a file says the folder can't be made instead of an internal error; `--only` with `--range` is refused; `identify --build` and `extract --out` with nothing after them say what they need; the usage names identify's disc image as well as its folder.
- Settings file: sections, setting names and the words they take are read in any case (`[Display]`, `VSync = True`, `scaling = Integer`), where a capital letter sent the line, or the whole section, back to its default; `key: Space` (a space after the colon) is the Space key, where it made an input that pressed nothing; and a key written `key:space` is the same key as `key:Space`, so binding it elsewhere in the menu moves it instead of leaving it on two controls.
- Settings file: one saved as UTF-16 (Notepad's "Unicode") or with old Mac line ends (CR alone) is read as written, where every line was refused ("a NUL character") or the whole file read as one comment, and the player's settings were reset.
- A settings change that can't be saved (a read-only or full data folder) says so in the window, not only in the log; so does a first start whose settings file can't be written.
- `BEATTHEBEAT_SAVE_DIR`, `QILIN_SAVE_DIR` and `QILIN_SETTINGS` given as a relative path are taken from the folder the game starts in, once, so saves and settings no longer move with the working folder.
- On/off variables (`QILIN_BOT`, `QILIN_HIDDEN`, `QILIN_HEADLESS`, `QILIN_PROFILE`, `QILIN_SAMPLE`, ...) read `false`, `off` and `no` as off: before, anything but `0` was on, and `QILIN_BOT=false` left in a shell profile started the bot, which hung the game waiting on its input. Another word is said once and taken as off. `QILIN_RUN_SECONDS` and `QILIN_MENU_TOGGLE` refuse junk ("10abc", negative or huge values) with a message.
- A disc file shorter than the disc's table says (an extraction cut short) stops at once naming the file and its size, instead of retrying for 6 seconds and blaming the drive; an asynchronous read with a command block that wraps past memory is refused, as the synchronous one is.
- Saves: a save the game wrote to `/tmp` but hadn't moved home when the run ended, after it had deleted the old one, is kept aside in `tmp-left` in the data folder (and named in the log) instead of being deleted at the next start; on Windows a save's last step waits up to a second for a virus scanner or indexer holding the file, instead of telling the game the save failed.
- Windows: `abort()` and the C runtime's fatal errors (an invalid argument, a pure virtual call) write a crash report to the log like any other crash, instead of ending the game without a word.
- A disc folder the game can't look at (no permission, a network drive that stopped answering) is said as such, instead of being reported as a crash.
- Windows installer (`install.cmd`): works from a folder whose name has `[ ]` (each build step failed); a disc extracted to a drive's root (`E:\`) starts (the game was given `E:"`); `-InstallDir` may be relative; `-Checked` with `-Unchecked` is refused before the build, not after it; the key list it prints matches the game's (Space, Tab, the arrows); desktop folders outside the ANSI code page keep their shortcuts' names.
- Uninstalling: the window stays open to show the result (deleting `Uninstall.cmd` while it ran closed it), and a portable or second copy no longer removes the main install's entry from Windows' Installed apps.
- README: step 4 says a disc image can be chosen (it said one was refused); the PC-assisted Android setup is no longer a release download (the APK replaces it) and the table no longer names it; the licence section names the disc-image decompressors (libchdr, the LZMA SDK, miniz, Zstandard) and the ROM font.
- A settings file with a mistake that can't be repaired on disk (read-only, held by an editor) no longer leaves another `.bad` copy beside it at every start; a misspelt section (`[dispaly]`) says how many settings under it went back to their defaults.
- Setting a control in the menu: a key kept for the program (F1, F3, F9, F11) or one with no name says so and waits for another, where the countdown ended with "Nothing was pressed".
- F9: a capture that can't be written says why (the folder's error, or a full drive), and with no data folder says so instead of writing into whatever folder the game was started from.
- Windows exclusive sound (`[audio] exclusive`): when Windows' default output changes (a headset plugged in), the sound follows it, as in shared mode, instead of staying on the old device.
- Android: the screen stays on while the disc is copied or the game built (a phone that slept could stop the work); a failed build with no message shows what failed instead of an empty dialog; a failure after leaving the screen no longer ends the app; a log that can't be saved says so under its own title. The APK's version code is read in base 10 (`0.8.09` failed the build). The PC setup says a damaged tool download plainly (it showed a traceback), and reads the disc check's output with any bytes in it.
- The bot (`tools/bot`): exits 1 when the run stalled or the runtime ended early (it always exited 0); a malformed `--env` says it needs KEY=VALUE; a runtime that ends mid-run is stopped and its log closed.
- `.gitignore`: `.gcz` images, and the bot's and runtime's dumps from the game (`*.ppm`, `*.wav`, `*.bmp`), are never committed. CI runs the Android setup's tests on Windows too, where players run it.
- README: a save the game hadn't finished moving into place is in `nand/tmp-left` (how to put it back).
- Windows: a disc image or folder whose name holds a lone UTF-16 surrogate (possible on NTFS) no longer closes `qilin` and the game with no message before they start: the name is read, and said not to be found.
- `QILIN_PROFILE`/`QILIN_SAMPLE` on Windows: threads that ended are let go (their handles stayed open, they counted as idle for the rest of the run, and a new thread given an ended one's ID was never sampled).
- Building the player kit with MSVC stops at configure with what to use instead (LLVM-MinGW or MinGW), where it built everything and then failed at the last step.
- Controllers: a trigger or stick resting past half when the controller connects no longer holds B or a direction down for good once that controller plays; a controller taking a player's place during a rumble rumbles at once.
- Android and iPad: a controller no longer keeps rumbling while the app is in the background.
- Texture packs: a picture larger than the GPU's textures go (an 8K or 16K replacement on a phone's or a Pi's GPU) is skipped, with a message, instead of stopping the game.
- `qilin identify` no longer calls a bzip2-compressed WIA (as wit makes) the right disc, read directly, only for the extraction to refuse it: it says to convert it to RVZ.
- `qilin extract`: running out of memory (or another error) while unpacking says so and cleans up, instead of closing with no message and the partial folder left; on Windows `qilin` takes paths over 260 characters (deep staging folders) where the system allows them.
- Keyboard: a key pressed and let go quickly (between two of the Wii Remote's 5 ms reports, or before the game read the keyboard) is no longer lost: it presses its button for the next report.

## [0.22.1] - 2026-12-18

- Restore Shrimp Shuffle's beach and ocean. The renderer now preserves the EFB's color when the game clears only alpha and depth during its texture copy (#9).
- Extra Games can start with one controller connected. The game waits for a Wii Remote status callback on both channels, including the empty second channel.

## [0.22.0] - 2026-12-17

- **The North American release plays** (Rhythm Heaven Fever, `SOME01` revision 0; #8): read from a USA disc, lifted whole (6,190 functions, none outside a library) and played here from start-up through the title, the file select and the first-run timing calibration, and from a save into rhythm games (Board Meeting, played to its grading twice; See-Saw, Screwbot Factory and Double Date, chosen from the game map), at 59.94 Hz with the sound and the picture on the same clock. Its `main.dol` is pinned by SHA-256 (`e6ebeb5c894369f65dbe24cef3081d1ecb8653d611dcf258673fad649e2367ff`), as the Europe/Australia one's is. Every value that belongs to one build (the runtime plan's library ranges, the native `memcpy`/`strlen` family's addresses, the start-up's stack and small-data bases and `__start`'s return addresses, the MEM1 arena, the console's region and languages, the save's folder) moved out of `run.cpp`, `os.cpp`, `main.cpp` and `libraries.cpp` into one description per build (`recomp/src/builds.cpp`), chosen by `main.dol`; the Europe/Australia build's are exactly the old values. The USA build's came from the decompilation and were each checked on the disc before pinning. It runs as an NTSC console (always 60 Hz, an American Wii's languages: English, French, Spanish), and keeps its save in the same folder as the Europe/Australia release: it reads a save that release made (its file, Flow, medals and the next game). `tools/difftest` takes the stack and small-data bases from the DOL's own code, and `lowmem.py` compares a dump against its build's arena.
- The USA disc's first file load no longer fails with "Can't Alloc Heap": the MEM1 arena ends at the disc's file table, as on a console, for any table (the runtime's few hundred bytes of guest scratch sit in its place). Before, a table under 64 KB (the USA disc's is 15,200 bytes, the Europe/Australia one's over 64 KB) took `OSInit`'s fallback end, 800 KB lower.
- `qilin identify`, the launcher, RecompLauncher, the installer (`install.cmd`) and the Android app take either disc: the downloads' build is now named "Rhythm Heaven Fever" and takes both releases (one release's title still names it alone); another region (Japan's `SOMJ01`, ...) or revision is refused at once, naming both supported discs. The README's "Your disc" table and the players' READMEs list both, the USA disc first.
- Disc images work: `.wbfs`, `.iso`, `.rvz`, `.wia`, `.gcz` and `.ciso`, read on your computer (nothing is uploaded, and this project still decrypts nothing itself): `.rvz` and `.wia` by the download, the others by Dolphin's disc tool, which it downloads once, as Wii Sports QilinRecomp does; before, only a folder extracted with Dolphin worked.
- Disc images need nothing installed. `qilin extract` reads `.rvz` and `.wia` images itself, into the same folder Dolphin's Extract Entire Disc makes (checked byte for byte on Wii Sports: 121 files). For `.wbfs`, `.iso`, `.gcz` and `.ciso`, whose game data is encrypted (this project still decrypts nothing), the launcher downloads Dolphin's disc tool once, Dolphin 2609 from dolphin-emu.org checked against its SHA-256 and kept in `qilin/tools` for every QilinRecomp game, and runs it in the background. A Dolphin you show it or have installed is still used (offline, and on Linux, which has no Dolphin download to fetch); it is also found in a Dolphin folder unzipped into Downloads, the Desktop or Documents, and in winget's packages. The first screen no longer warns about Dolphin, and `qilin identify` says how each format is read. In RecompLauncher a new optional Dolphin row passes an installed Dolphin (`--dolphin=`), for an offline computer or Linux: before, a disc image there failed whenever Dolphin wasn't in one of a few fixed places, with advice to drag Dolphin onto a window RecompLauncher doesn't show.
- `qilin identify` reads a disc image's header (ISO, WBFS, CISO, WIA and RVZ) and names what it is: the right disc, another revision, another region or another game, with its disc ID, revision and format; a folder holding an image says to choose the image or extract it. The launcher's font no longer falls back to a clipped one when started from Git Bash (Windows' folder is asked of Windows).
- The launcher says plainly which discs work and what they need: an unsupported disc image or file is named with its game, disc ID, region, revision and format before anything is unpacked or built, a wrong file type says which types this download reads, and the identify answer for an unchanged file is kept, so a restart doesn't check the disc again.
- The README has a "Your disc" section near the top: the exact release, disc ID and revision, the file types and what each needs, how to dump your own disc, and how a dump is checked.
- Fix Shrimp Shuffle flickering (black frames with vsync on, 180 frames a second with it off): the picture now goes to the window when the game asks for it to be shown (`VIFlush`), not at every copy out of the frame buffer. The minigame copies twice more in each frame only to clear it around a texture it draws, and those copies were shown (#9).
- Android: after each rotation, resize or return to the app the swapchain is no longer rebuilt three more times (each with a wait for the GPU, a visible hitch): with the identity pre-transform Android calls every frame suboptimal, which is what is wanted.
- Android: show the game the right way up and filling a landscape screen, instead of sideways or squeezed into a portrait picture.
- Android: say at once when the chosen folder holds another game, region or revision, instead of after copying the whole disc onto the phone, and say before copying when the phone hasn't room for it.
- The Windows installer (`install.cmd`) works with a disc folder whose name has `[ ]`, an accent or a `%` (such as `Rhythm Heaven Fever [SOMP01]`), and no longer needs Python installed.
- The players' READMEs name the controller's buttons by the letters printed on them (A is the button labelled A on a Switch or GameCube-style pad too), the Raspberry Pi advice names the settings menu's own options instead of presets it doesn't have, and the README gives the Mac download's real minimum, macOS 14.5.
- The launcher: a build that fails because the drive filled up says so, naming the drive and its free space (it said only "failed (exit code 1)", with "No space left on device" in build.log), and its text wraps only between words (a file type such as `.wbfs` was split as "(." and "wbfs").
- Windows: the data folder's `.lock` file is no longer left behind after the game closes. It is deleted when it is let go, by the game or by Windows however the game ends, as in Billy Hatcher; a player took the one left there for a sign the game hadn't closed properly.
- Choosing the folder Dolphin's Extract Entire Disc was given (the one holding `DATA`) works: the launcher uses the `DATA` folder in it, rather than asking for it.
- Android: every release now has an APK (`-android.apk`) that builds the game on the phone from your own extracted disc, with no PC needed. It's signed with the same key every release, so updates install over it; the earlier on-device preview APK must be uninstalled first. CI builds the APK and runs its on-device toolchain (the recompiler on a tiny program, then zig's compiler and linker with the game's runtime) in an Android emulator before each release. The PC-assisted Android setup stays, as the older way.

## [0.21.6] - 2026-12-16

- Fix A and B swapped on Nintendo controllers (Switch Pro Controller, Joy-Cons; X and Y too, and a GameCube controller's B and X): `pad:A`, `pad:B`, `pad:X` and `pad:Y` are now the buttons labelled so, not an Xbox pad's positions. Xbox and PlayStation pads are unchanged. A Nintendo controller's bindings changed by hand to swap them back need setting again (the Controls page's Back to the defaults) (#7).
- Fix a controller's buttons, sticks and triggers (and a click) doing nothing when pressed to set a control in the settings menu: the menu took their events before they were read (#7).
- The settings menu now takes controller and keyboard input every time it is opened, not only the first time.
- Fix Shrimp Shuffle stopping on layouts with an unused indirect texture stage (#6).
- Add Dual Play with one controller (#4): `keyboard_remote = 2` lets the keyboard and mouse play Wii Remote 2 while the controllers take Wii Remote 1, 3 and 4 (each controller takes a Wii Remote with its first press). Switching the keyboard to Wii Remote 2 while a controller holds it no longer leaves both on the same remote, and the launcher now passes the save folder and the disc to the game.
- Keep saves and logs where they belong: a relative `XDG_DATA_HOME` no longer puts saves and settings under the folder the game was started from, the previous run's log (possibly a crash report) is kept when it can't be renamed to `qilin_run.old.log`, and cancelling a restore prepared at startup cleans up after itself.
- Fix the game's speed steering on displays above about 166 Hz.
- Decode fonts, masks and shadows (I4, I8, IA4 and IA8 textures) faster.
- Explain what is wrong with the game files: an unsupported `main.dol` names the build that is supported, a folder without `sys/main.dol` is explained, and an incomplete disc extraction is reported clearly (a missing file told apart from a drive that stopped answering).
- The build's version and platform are now the first line of every log and crash report.

## [0.21.5] - 2026-12-15

- Use the open Western replacement font for system glyph widths and textures.
- Report missing or duplicate native SDK registrations in the runtime coverage tool.
- Fix compiler warnings in the capture and Windows launcher tests.

## [0.21.3] - 2026-12-14

- Fix Windows launchers reporting a complete player kit as incomplete
- Fix a compiler error in the desktop launcher build
- Keep Nintendo save restores verifiable and retryable
- Handle long Windows launcher input and tool paths
- Fix Windows launcher reopening player kit files
- Keep Nintendo save restores from replaying after a committed replacement
- Keep the active Android game intact until its replacement is ready
- Recover Android on-device builds and serialize game imports
- Preserve pending F9 reports on exit and track accepted presents
- Finish F9 reports with the readable frames collected
- Keep settings navigation in focus and consume picture preview presses
- Route Escape to active settings widgets and reset menu state between visits
- Track settings shortcuts in event order and honor binding deadlines
- Keep settings menus usable after resizing, reopening and controller changes
- Fix Vulkan settings menu initialization and format recovery
- Cancel queued texture dumps when their destination changes
- Make texture pack scans resilient and select duplicates consistently
- Preserve PNGs through failed replacement and report blocked texture dumps
- Preserve captures when optional logs or output paths are unusable
- Cancel queued Nintendo restores and clean interrupted staging
- Preserve queued and active restore points during save rotation
- Resume claimed save restores without losing newer selections
- Protect save snapshots from staging and publishing collisions
- Keep update backups private and preserve files if rollback fails
- Make update verification cancellable and retain unpack errors

## [0.21.2] - 2026-12-14

### Fixed

- Fixed Windows launchers reporting a complete player kit as incomplete when opening the icon object or another file with an extended-length path. [Issue #5](https://github.com/Qilin1066/RhythmHeavenFever--QilinRecomp/issues/5)

## [0.21.1] - 2026-12-13

## [0.21.0] - 2026-12-12

### Added

- **RecompLauncher support** for desktop releases. RecompLauncher can build the game from the player’s extracted Europe/Australia Wii disc, launch it directly, expose fullscreen and volume settings, and back up saves. The macOS release also ships a ZIP for RecompLauncher. Keep the extracted disc folder for play and updates.

- **An experimental Android build** (Android 13 or newer, ARM64, Vulkan 1.3), ported from Mario Kart: Double Dash!! QilinRecomp's: a Windows setup (`Set up Beat the Beat for Android.exe`, in the `android-setup-windows-x64` download) downloads the Android build tools, lifts the game from the player's own extracted disc on the PC and builds a personal APK, `BeatTheBeat-Android.apk`; the `android-arm64` kit's `build-apk.py` does the same by hand on Windows, Linux or macOS. The app copies the extracted disc in from a chosen folder, checks it is `SOMP01` revision 0, and starts the game with its saves, settings and log in the app's own files. Touch controls made for this game: large A and B buttons for a thumb each, an A+B button, the d-pad, −, HOME and +, all as the Wii Remote's buttons, which the game reads at the remote's next report (no frame's delay). A Settings button opens the settings menu, which takes taps; the start screen can switch the touch controls off for a controller. The game pauses in the background and its picture comes back on return. CI cross-builds the runtime with the NDK (warnings as errors), audits the kit and assembles a check APK with stand-in code; nothing has been played on an Android device yet. New tests: `qilin_touch_test` (the touch state the game reads), the overlay's layout and fingers on a JVM (`qilin_android_touch_layout_test`, where a JDK is installed), and the setup's backend (`tools/tests/android_builder_test.py`).

### Changed

- **Faster texture decoding**, with Punch-Out!! QilinRecomp's decoders (its `texture.cpp`), adapted to this runtime and giving exactly the old decoders' bytes (a test compares them on random texels in every format, at sizes of whole and part tiles): RGB565 and RGB5A3 eight texels at a time (SSE2; elsewhere a whole tile at a time), C4 and C8 through the TLUT's colours made once, and CMPR a row of four texels at a time from each block's four colours. Measured by themselves on the development PC (MSVC, medians of 31 alternated runs, old against new), 256x256: RGB565 290 to 30 µs, RGB5A3 600-1,000 to 50 µs, C4 750 to 63 µs, C8 710 to 86 µs, CMPR 182 to 73 µs; 64x64: 8-11 times faster, CMPR 2.5 times. The other formats decode as before.

## [0.20.0] - 2026-12-10

### Added

- **A save history with recovery in the settings menu**, as Wii Sports/Play's and Punch-Out!!'s (their `save_history.cpp`, for this runtime's NAND, with their test): the five latest previous copies of each save, taken before the game writes or deletes it, in `save-backups/` in the data folder. The menu's Game page lists them under Save recovery; Restore and quit puts the chosen one back at the next start, the save it replaces kept first. A save that can't be copied first isn't changed (the game hears ACCESS), so a full disk can't take the last good save.
- **The log file stops at 64 MiB**, as Billy Hatcher's, Mario Kart's, Punch-Out!!'s and Wii Sports/Play's: a game left running with a message repeating can't fill the disk. Past the cap the lines go on to the console only, after a notice in the file; a stop's or a crash's report is still written to the file. The size is looked at every 100 ms (stderr is the file itself here, written from everywhere), so the file can run a little past 64 MiB. A new test, `qilin_crash_report_test_log`, writes 80 MiB and a crash report.
- SMAA anti-aliasing and AMD FSR 1 upscaling with its sharpening (`[display] smaa`, `fsr`, `sharpness`; the menu's Picture section), as Billy Hatcher QilinRecomp has them. FSR runs where the picture is shown larger than it's drawn, not at whole multiples.
- A playback device by name (`[audio] device`, the menu's Sound section; from the next start), falling back to the system's default when it isn't there or won't open, and opened again on the default when it's unplugged.
- Mute while the game isn't in front (`[audio] mute_unfocused`) and the rumble's strength (`[controls] rumble_strength`).
- The data folder can be chosen: `BEATTHEBEAT_SAVE_DIR`, else `QILIN_SAVE_DIR` (the launcher's name for it), as the sister projects' `<GAME>_SAVE_DIR`. One copy of the game to a data folder (Punch-Out's lock): a second copy started on the same folder says so in a message and ends with exit status 4 instead of overwriting the first one's saves, settings and log. Headless, hidden-window and bot runs aren't held to it.
- `QILIN_SAMPLE`'s sampling profiler counts each thread's CPU time (a thread blocked in a wait is idle, not a hot spot) and reports each busy thread's share and its own hottest functions.

### Changed

- Cheaper draws, from Grabbed by the Ghoulies QilinRecomp's renderer work (its 0.51.0 and later), adapted to this renderer:
  - A draw's uniform block, TEV specialisation and pipeline are taken from the draw before when the state they are made from is byte for byte the same (`translate_draw`, `DrawStateCache` in `gx_vulkan.cpp`: the TEV block from the stage count to the fog colour, the manual texture-coordinate scales and the depth range): 68-77% of draws in 45-90 s scripted runs from the strap screen, 86% in a 240 s lockstep-bot run. `QILIN_CHECK_STATE_CACHE=1` translates every such draw again and reports any difference: none in 3.6 million checked draws (scripted runs and the lockstep bot). The run report gives the share.
  - The draws' descriptor sets take the uniform block at a dynamic offset, so a set names only the uniform ring's buffer and the textures, and the render thread writes one per set of textures a frame (a flat open-addressing table, emptied at each frame's start), not one per batch: 112,000 sets written in a 45 s scripted run where 740,000 were, the peak of a frame's sets 359 → 50. A batch whose uniform block is the batch before's shares its place in the ring (a frame's uniforms at most 196 → 106 KB), and an unchanged set and offset aren't bound again. `QILIN_PROFILE=1` prints the count.
  - The GX pipe's vertex bytes are written in place into the draw, sized at its start, not pushed back a byte at a time.
  - In the same 45 s scripted run, three runs each against the build before on a GTX 1080 Ti, the game's thread and the render thread used the same share of a core within the runs' spread (0.9 µs a draw either way): these remove driver calls and memory traffic, but no gain in time could be measured on this PC.
- The process runs at above-normal priority on Windows (`QILIN_PRIORITY=normal` keeps it normal), as Grabbed by the Ghoulies QilinRecomp's: the threads outside MMCSS's "Games" class (the window's, the disc's, the log's) no longer wait behind a busy machine's other programs.
- Launcher 16 (`tools/player-kit/launcher/`): the same launcher folder as every sister project, the union of their copies (Toy Commander's several games per download, Wii Play's Dolphin disc images, Road Rage's image extraction, shader preparation, disc library scan and crash report, Metropolis Street Racer's bounded file reads and safer program swaps, and the shared JSON, version and command parser tests). Each game-specific feature is a `game.txt` key, off by default, so nothing changes for this game's players beyond the shared fixes; ADOPTING.md lists the keys.
- Native paths for the PAL SDK's `memcpy`, `__fill_mem`, `strlen`, `memcmp` and `strncmp`, from Wii Sports and Wii Play's shared runtime. The paths preserve the SDK's register results and the runtime's timer poll count.
- The GX decoder interleaves full RGBA8 tiles in vector rows on x86-64 and AArch64. Partial tiles still decode only their visible texels.
- Indirect calls (`bctrl`, `bctr`, `blrl`) find their target through a 4096-slot cache before searching the function table, as in the Qilin recomps: in the bot's first game `rt::call` went from 1.4-2.1% of the game's CPU to 0.65-0.95%.
- The lifted code's floating-point helpers, loads and stores are forced inline (MSVC had left them as calls in large functions), their rare NI-flush and NaN paths out of line; `psq_l`/`psq_st`'s integer types scale and clamp without C runtime calls, with the same results (checked on 42 million values). The reverb callback's thread used 14% less CPU in the bot's first game.

### Fixed

- A click held while the window loses the focus no longer stays down.
- Function discovery finds a callback whose address is built in a loop from a register set before it (CodeWarrior hoists the `lis` out of the loop), from Wii Sports + Wii Play QilinRecomp. Takes effect when the game is lifted again.
- The lockstep test bot counts beats between countdown zeros even when the tutorial hides a digit.
- `QILIN_NAND` and `QILIN_SETTINGS` naming a folder or file outside Windows' ANSI code page (a Japanese name on an English Windows) are read whole: before, the name lost those letters, and the saves were looked for in a folder that isn't theirs.
- A save the game writes is on the disk before the game is told it's done (synced at the close, as Punch-Out's): a power cut or a crash of the PC right after saving no longer loses it.
- The settings file and the pipeline cache are replaced durably: the rename that puts the new file in place is written through to the disk (Windows) or its folder synced (elsewhere), so a power cut just after a save can't bring the old one back.
- Exclusive sound: a device that refuses to start no longer leaves its converter behind and the thread's "Pro Audio" priority set.
- Exclusive sound: a device that stops asking for sound without being removed (a hung driver, a Bluetooth or USB output gone quiet) is opened again after 2 s, instead of the game's sound being dropped from then on.
- Sound: a device that stops taking sound without being removed (shared mode) is opened again after 2 s, instead of the game's sound being dropped for the rest of the run.
- More of the sister projects' shared fixes (the GameCube/Wii family's `improve/runtime`, `improve/audio` and `improve/display`, rounds 1 and 2):
  - Saves: NANDMove reaches the disk before the game hears it, and is tried again when the save is held for a moment, as is any replacement of a save or the settings; saves are synced to the drive itself on macOS and iOS; a write that failed is still an error at the close; NAND refuses a seek outside the file, lands a write straight after a read where the read ended (and a read after a write where the write ended), says through NANDCheck that a save the disk can't hold doesn't fit, and empties `/tmp` at every start, as a console does. The save history keeps a read-only save, removes copies cut short at the start (or left under the next backup's name), no longer refuses a save over an old copy it can't remove, says why a failed rename failed, and a held save no longer holds the start for 26 s. A failed move from the old data folder's name plays from there and is tried again at the next start.
  - DVD: cancels end as the SDK orders them, call their callback at once when nothing is in flight and with interrupts off, and give back the drive's time a cancelled read had left; a read past a file's end gets what follows the file on the disc.
  - Renderer and textures: CMPR's in-between colours are 5/8 and 3/8 of the way and its transparent fourth the average's colour, as the console decodes (no dark fringe on cut-outs); a fractional maximum LOD keeps the mip level above it; an EFB copy is read only as a format of its texel size; the texture cache is bounded in count and size; a texture's LOD bias stays within the GPU's limit; a clear finishes before the copy or blit over it; a draw whose viewport the device can't take is skipped; a display list ending part way through a draw's command stops instead of reading past it, and an indexed attribute's bound can't wrap past 4 GB; the swapchain keeps within the surface's limits and a surface lost as it is made is made again; a display offering no 8-bit UNORM format takes a 10- or 16-bit one; presents are fenced where the driver can; pipelines that can't be saved are said once and not retried; texture packs refuse a picture too large by its PNG header.
  - Sound and controls: a volume change or the background mute fades over 10 ms; the queue's floor follows the device's buffer after SDL moves the stream, and the refill after running dry reads no further than its silence; `WPADEnableMotor(FALSE)` stops a running rumble, and a disconnected remote doesn't rumble; a controller plugged in while the menu is closed works the menu; a `gamecontrollerdb.txt` next to the program gives SDL layouts.
  - Menu, settings and the rest: keys are shown as the keyboard's layout labels them, and the comma, the keypad's comma and keys whose name has a `#` can be bound; the language is one a PAL Wii has, Dutch among them; the menu follows the display's scale and the window's pixel format, gives Close and Quit a line of their own in a narrow window, and lets two monitors of one model each be chosen; a click let go in the menu doesn't stay held; `fctiwz` of a negative value that truncates to zero sets the high word's low bit; the recompiler looks further back for a switch's bound check (from Wii Sports QilinRecomp); captures are never left half made nor replaced within the same second, and `QILIN_AUDIO_DUMP` takes any file name; the log names the build first and the run before's log is kept even while another program holds it; Windows builds carry the game's manifest (UTF-8, long paths); the iOS kit builds again.

## [0.19.2] - 2026-12-08

### Fixed

- Keep compiler cache entries separate when source paths, compiler arguments, or environment overrides differ.
- Preserve complete launcher records during concurrent writes. Keep both streams when child output and errors share a log.
- Validate update names and sizes, honor cancellation before unpacking, and preserve files when a new launcher name is already in use.

## [0.19.1] - 2026-12-07

- Cache and shader-key writes use the settings writer's checked, synced, unique temporary replacement. Each remains dirty until its own save succeeds, so a failed write retries without another shader. Invalid driver cache sizes are rejected, and rejected cached blobs fall back to an empty cache.

### Changed

- Updated the project code and documentation notices to all rights reserved.

## [0.19.0] - 2026-12-04

Fixes carried over from the sister QilinRecomp projects after a comparison of all twelve (each entry names where it came from).

### Added
- **F9 captures the next frames for a bug report**: the next four pictures shown as PNG (with the settings menu open, the paused one; with the game showing no new picture for a second, the picture as it is, marked as stuck), the log so far (`qilin_run.log`), the settings and what the program knows of the machine (the graphics device, the internal resolution, frame times), in one `.tar` in `captures` in the data folder; where it went is shown on screen for 6 s and logged. The renderer reads the pictures back with their frames, as `QILIN_FRAME_DUMP` does (never a stall); the paused or stuck picture is read back on its own while the render thread waits for work. F9 can no longer be bound to a control. From Mario Kart: Double Dash!!'s and Ridge Racer 7's (their `capture.cpp`, copied, with its test, `qilin_capture_test`), as Toy Commander's port has it.
- **Texture packs**, as Ridge Racer 7 has them (its `texture_packs.*` class), with the textures named as Billy Hatcher QilinRecomp names its GX textures: PNG files named `<hash>_<format>_<width>x<height>.png` (`_<TLUT hash>` before `.png` for C4, C8 and C14X2) in `textures/load` in the data folder, or in folders in it, are drawn in their textures' place, at any size, mipmapped where the original is; `dump_textures` saves every texture drawn, so named, to `textures/dump`, once, for making packs. The hash is of the texture's bytes (every level), format, size and levels, and its TLUT's colours: the same on every system and in every version. PNG files are read and written on a thread of their own, so a frame never waits for them (the original shows until its replacement is ready); Reload in the menu reads the folder again; a texture that keeps changing isn't dumped frame by frame; a bad file is said in the log and never stops the game; render-to-texture copies are left alone. `beatthebeat.ini`'s `texture_packs` (on) and `dump_textures` (off), on the menu's Display page. On an iPad the folder is in the app's Documents, where the Files app reaches it (`docs/runtime.md`).
- **iPad and iPhone (iOS 16 or newer), through the Mac download**, as Toy Commander QilinRecomp's, Billy Hatcher's and Metropolis Street Racer's: the Mac app carries the runtime built for iPadOS (`Contents/Resources/ios-kit`: `tools/player-kit/package-ios-kit.sh`, `ios.cmake`, Toy Commander's Xcode project in `ios/`), from which the launcher's "Play on iPad" builds the game with the player's own Apple ID and installs it with a copy of the extracted disc. The runtime there (`QILIN_IOS`; the desktop builds are unchanged): SDL3 for UIKit with the start-up on an 8 MB stack of its own, MoltenVK linked in and a Metal layer's surface, the extracted disc found in the app's Documents, the data folder and `qilin_run.log` there (the Files app shows them), stops shown in a message, the game parked while the app isn't in front, the menu in the safe area with the window and refresh settings hidden. **Input: a controller is needed** (MFi, Xbox, PlayStation, or a keyboard); a tap on the screen presses A and nothing else, and there are no on-screen buttons. **Sound, said plainly since this is a rhythm game:** the runtime asks the audio session for a 5 ms I/O buffer (before and after SDL opens the device, and after every change of output), parks the game while the system interrupts the sound (a call, an alarm, Siri) so it never runs on in silence, and sets the queue's floor again when the output changes; but SDL's AudioQueue keeps about 32 ms of buffers of its own, so the sound reaches the speaker about 40 to 50 ms after the game makes it (worked out from SDL's code and the session's figures), where Windows' exclusive mode gets under 20. The log and the menu's Sound section say what the device gives. An output of the runtime's own (an audio unit, as `wasapi.cpp` is for Windows) would remove the 32 ms and isn't written. CI (`player-kit-macos.yml`, job `ios-kit`) builds the kit for a device and the Simulator, links an app from each and runs the Simulator's in a self test with no game: the guest's 4 GB mapped, MoltenVK's device, the sound, the settings menu, 60 frames. `docs/platforms.md` has the design and the latency table. Begun by an earlier session and finished here.
- **A volume setting**: `[audio] volume` (0 to 100, 100 by default) and a Volume slider on the menu's Display page, under Sound, as Mario Kart, Billy Hatcher and Ridge Racer 7 have one; the game had none, and with exclusive sound Windows' per-program volume doesn't apply. It scales the samples as they are queued, so it is the same for a shared and an exclusive device; at 100 nothing changes.
- **A watchdog's lines in the log**, as Mario Kart, Billy Hatcher and Punch-Out have: when the game has ended no frame for 10 s while not paused (stuck, or a long load), when the main loop (input, the menu) has been stopped for 5 s, and when each goes again. It only watches and writes; with the menu's "Write a report to the log" it says when a freeze began.
- **Crash reports** (`recomp/runtime/report.*`, Punch-Out's and Mario Kart's `report.cpp` for this runtime; there was no handler at all): an access violation, an illegal instruction, a used-up stack or an exception nothing caught (`std::terminate`) now leaves `qilin_run: crashed: ...` in the log, with the host thread it happened on (the main thread, the render thread) and, on a thread that runs the game's code, the guest's registers and call stack as last synced; the exit status is 70. Every thread that runs guest code keeps room for the handler after a stack overflow (`SetThreadStackGuarantee` on Windows, an alternate signal stack elsewhere), since lifted calls nest as deeply as the guest's. Three new tests (`qilin_crash_report_test_fault`, `_overflow`, `_exception`) run the handler and read its report.

### Changed
- **The game writes its log, `qilin_run.log` in the data folder, on every run** (with the run before's kept as `qilin_run.old.log`), on Linux and macOS too and with a console or the launcher's pipe as well: the lines are written to the file first and copied to the console as they come (Toy Commander's, Punch-Out's and Ridge Racer 7's game log; the name stays the one the menu, the docs and the iPad already give). It was written only by a Windows game with no console, so a game started from the launcher or a terminal left nothing in the data folder, and nothing for a report to take. `QILIN_LOG=console` keeps it on stderr only, as on the iPad; the test bot sets it, so scripted runs leave the player's log alone.
- **The players' launcher is launcher 6** (copied from Toy Commander's): Play on iPad builds an app that asks for entitlements again without them when a free team can't sign them, and says what that may cost; this game's iPad app asks for none, so nothing changes for it.
- **CI** (Billy Hatcher's and Punch-Out's workflow lines): every job has a time limit (a hung test or download held a runner for up to six hours); a newer push to a branch or pull request cancels the run before it, in CI and in the three download workflows (never on `main` or a version tag); CI's token is read-only (`permissions: contents: read`); and a first step fails the run if a file that `.gitignore` names is tracked, so game data, lifted code or build output can't slip into the repository.
- **The unit tests run under AddressSanitizer and UndefinedBehaviorSanitizer in CI** (Mario Kart's option and job): `-DQILIN_SANITIZE=address,undefined` builds everything with them (GCC, Clang), and a new CI job runs `qilin_tests`, `qilin_nand_io_test` and the `identify` test that way. On `main` and on version tags each run has a concurrency group of its own, so a run that is waiting is never dropped for a newer one.
- **`.gitattributes`** (Billy Hatcher's): line endings no longer depend on each machine's Git settings. Shell scripts are checked out with LF everywhere (`tools/player-kit/*.sh` came out with CR LF in a Windows checkout and failed when run from it under WSL or copied to a Linux computer), and `install.cmd` with CR LF, in a source archive from GitHub too (it was stored and served with LF, which `cmd.exe` can misread at labels).

### Fixed
- **An EFB copy sampled under a texture coordinate scale the game set by hand is scaled right at internal resolutions above 1x** (`GXSetTexCoordScaleManually`; `gx_vulkan.cpp`): the shader divides the coordinates by the image's size, and a copy's image is the internal resolution times larger than the texture the game thinks it made, so the scale now grows with it, as it already did for a texture pack's replacement; it is taken against the copy's size in the game's pixels, as Mario Kart's and Billy Hatcher's renderers do by dividing by the game's texture size. At 1x nothing changes. This game's own code turns the manual scale only off (the HOME Button Menu and the Mii library each call it with `GX_FALSE`), so nothing it draws today was wrong; the fix is for correctness.
- **A mistake in the settings file no longer stops the game** (Mario Kart's 0.1.6; it ended the start with a message only a console showed): a line that doesn't read, such as a setting from another version or a value out of range, is said in the log and under the hint at the bottom of the window for 20 s, and its setting stays at the default; every other line is kept, the file as it was is copied to `beatthebeat.ini.bad`, and a clean file is written in its place. A section that isn't one is said once, not once for each of its keys. A refused value leaves nothing behind: before, a number out of range stored the low end of its range, `anisotropy = 3` stored the 3, and a control's list with a mistake in it kept the inputs before the mistake.
- **A settings file saved with a byte-order mark** (as some Windows editors write UTF-8) reads; it failed at line 1, so the game didn't start (Punch-Out's line).
- **A display or graphics device whose name has a `#`, or begins or ends with white space, survives the settings file**: such a name is written in double quotes (a quote inside as two), and read back whole; it was cut at the `#` (Mario Kart's).
- **A settings file that is there but can't be read is left alone**: the game says so and plays with the defaults, and nothing is saved over it. Before, the defaults were used without a word and the next save replaced the file.
- **The settings are saved through a file flushed to the disc** before it replaces the old one, with every step checked (a full disc or a power cut could leave an empty file); a first start in a folder that can't be written plays with the defaults.
- **Rumble stops by itself, and stops in the menu** (Punch-Out's and Ghoulies' lease): the controller's rumble is asked for 300 ms at a time and renewed by the main loop while the game holds it on. It was asked for once, for 60 s: a stalled or stopped game left the controller buzzing for up to a minute, and rumble the game held for longer than a minute went quiet. The rumble is also off while the settings menu is open (the game is paused there, and held it on for as long as the menu stayed).
- **macOS: the game starts with MoltenVK alone** (Toy Commander's, Punch-Out's and Mario Kart's fix): `VK_KHR_portability_enumeration` is the Vulkan loader's extension, and it was asked for always. The macOS download's app carries MoltenVK's library and no loader; where that doesn't offer the extension, creating the Vulkan instance failed. It is now asked for only where it is offered.
- **The picture survives a lost surface, a stuck display and a swapchain that stays suboptimal** (Mario Kart's 3825915, re-made for this renderer): `VK_ERROR_SURFACE_LOST_KHR` (the display driver restarted, the window moved to a display another adapter drives) makes a new surface instead of stopping the game, giving up after five in a row (not on macOS, where the surface can only be made on the main thread); `vkAcquireNextImageKHR` waits a quarter of a second at most, where it waited for ever, and once it has timed out the following frames only ask, so a compositor that stops handing out images (a covered window, a display asleep) costs one short wait while the game and its sound go on; a swapchain the driver keeps calling suboptimal is rebuilt three times and then used as it is, where every frame rebuilt it with a wait for the GPU; and the swapchain is also rebuilt when the window comes back from minimised, moves to another display, or its display's mode changes.
- **A Vulkan failure is said by name**, with what to do about the two commonest (the driver stopped or reset the GPU; out of memory): it was `failed (-4)`. As Mario Kart's and Punch-Out's `check()`. The message goes to the log like the rest (stderr is the log file when the game has no console).
- **A disc read that fails from a file that is there is tried again for a few seconds** (Mario Kart's drive: after 0.1 s, then twice as long each time, 6.3 s in all), and only then stops the game, saying why. One failed read stopped it at once, so a disc folder on a network or USB drive that stopped answering for a moment ended the game. A file that isn't there still stops at once.
- **The log of the run before is kept** as `qilin_run.old.log` beside `qilin_run.log` (Mario Kart's and Punch-Out's): starting the game again to see whether a crash repeats no longer destroys the only record of it. The menu's Game page says where it is.
- **A window whose surface doesn't offer opaque composition still gets a swapchain**: the first composition mode the surface does offer is used (as Ghoulies' renderer picks one); opaque was asked for without looking, and creating the swapchain failed where it isn't offered.
- **A guard after the guest's 4 GB** (`map_guest_memory`, Mario Kart's): the reservation is 64 KB longer and the extra is never committed, so a lifted load or store of several bytes at the very top of the guest's address space faults there instead of reading or writing whatever the host mapped next. It matters in the unchecked build, which is what players run.

## [0.18.1] - 2026-11-29

### Added

- The launcher supports controller navigation. Use the D-pad or left stick to move and A/Cross to select Play, build options, or updates.

### Fixed
- **Folders with any name on Windows**: `qilin` and the game read their arguments as UTF-8 from the UTF-16 command line (`recomp/runtime/command_line.hpp` and `path.hpp`, Toy Commander's), not in the ANSI code page, so an extracted disc in a folder named in Japanese, or with accents outside the system's code page, is identified, lifted and started. Every argument that names a file becomes a path through UTF-8 (`-o`, `--json`, `--out`, `--symbols`, `--decomp`, the input), and paths are no longer turned into ANSI strings and back (`path.string()`): the settings, pipeline cache and log files, the data folder (`LOCALAPPDATA` read as UTF-16) and the messages naming them. A new test, `qilin_identify_unicode`, runs `qilin identify` as the launcher does on a folder with a Japanese and accented name.
- **Guest threads get an 8 MB stack on every system** (`kGuestStackBytes`, `start_guest_thread` in `recomp/runtime/machine.*`): lifted calls nest as deeply as the guest's, and `std::thread` took the system's default, 512 KB for a secondary thread on macOS (1 MB with MSVC). It is what the Windows player kit links (`--stack`) and Linux's default. The first guest thread no longer runs on the main thread without a window either, so the linker's and the shell's stack limits don't matter.

## [0.18.0] - 2026-11-28

### Added
- **Downloads for players** on the Releases page, as the other QilinRecomp projects have them: Windows (`-windows-x64.zip`), Linux on x86-64 and on ARM64 for the Raspberry Pi 4 and 5 (`-linux-x86_64.tar.gz`, `-linux-arm64.tar.gz`) and macOS, universal (`-macos.dmg`). Unpack, double-click **Play Beat the Beat** and choose the extracted disc's folder; the first start builds the game from it with the bundled compiler (LLVM-MinGW, zig; Apple's command line tools on a Mac), then Play. No CMake, Visual Studio or Python is needed. The launcher is Toy Commander's (`tools/player-kit/launcher`, launcher 4, copied unchanged); `kit/game.txt` tells it about this game. Built by `.github/workflows/player-kit*.yml` and attached to a `vX.Y.Z` tag's release. The installer stays; the README says how to remove its copy.
- **`qilin symbols`**: `tools/analysis/port_symbols.py`'s name porting in C++, so a player's computer needs no Python. It writes the same list (checked line for line on the supported `main.dol`), with difflib's alignment ported exactly. The download carries the decomp's `symbols.txt` and `splits.txt` (CC0); the list itself is made on the player's computer from their own disc. `port_symbols.py` stays for its library table and `--list`.
- **`qilin identify`**, the launcher's check of the chosen folder (one JSON object, exit 0, 3 or 2): the supported build by `main.dol`'s SHA-256, and a plain sentence for another game, the game's other regions, another revision, a disc image or `main.dol` chosen instead of the folder, the `sys` folder chosen by itself, Dolphin's partition folder, and an extraction missing `files` or `sys/fst.bin`.
- The player kit (`-DQILIN_PLAYER_KIT=ON`): the runtime as `libbeatthebeat_kit.a` (linked whole, as its native functions register themselves) and `libbeatthebeat_libs.a` (SDL3, Dear ImGui, the DOL loader), with `build-flags.txt` and a link check against stand-ins for the lifted code; `-DQILIN_LAUNCHER=ON` builds the launcher and that check without a kit. volk (MIT) is fetched for the launcher.

### Changed
- **The repository is now Qilin1066/RhythmHeavenFever--QilinRecomp** (renamed by the owner after the game's North American title, as the sister projects were to GBTGhoulies--QilinRecomp, ApbArcade--QilinRecomp and PunchOutWii--QilinRecomp; GitHub redirects the old names). Links and docs follow. What players see keeps the PAL game's name, and the data folder, the settings file and the installer's entry in Windows are unchanged.
- **Licence: GPL-3.0** (`LICENSE`), as in all the QilinRecomp projects, in place of MIT: anyone may use, share, change and sell it, but whatever they distribute that is built from it must come with its full source under the same licence. Earlier versions stay under MIT.
- README rewritten to the layout shared by the QilinRecomp projects: what works and how to build and play it, without the development history.

### Fixed
- The installer checks `main.dol` with .NET's SHA-256 rather than `Get-FileHash`, which is missing when Windows PowerShell inherits a PowerShell 7 module path (started from pwsh, for example).
- **Every controller works the F1 menu**, not only the first one SDL lists (which can be a virtual pad or a wheel's base): Dear ImGui's SDL3 backend is set to read them all, as APB's menu now does.

## [0.17.1] - 2026-11-25

### Fixed
- NANDRead returns NAND_RESULT_UNKNOWN for a host I/O failure rather than clearing the error and reporting a successful short read. Ordinary EOF still returns the bytes read. Successful short reads mark only returned bytes as changed; hard failures conservatively invalidate the requested buffer.

### Tests
- Added game-free NAND stream tests for full reads, short reads at EOF, zero-length reads and injected host read errors.

## [0.17.0] - 2026-11-21

Played by the owner through the first four rhythm games into the first remix. Less lag and stutter, the settings menu as the other Qilin recomps', and the first remix's black screen fixed.

### Fixed
- **The first remix stayed black and silent** (every time). The game's file manager frees a file slot when a disc read completes, but an archive keeps the slot's address until it has been decompressed (a frame or more later), and a completed read marks the first archive with a matching slot. Reads finished in 1 ms, so a read on a reused slot completed while the older archive still held it; the newer archive was never marked read and the remix waited for good. The drive now takes time as the console's does (one request at a time, 10 ms of access plus the bytes at 8 MB/s; APPROX). Very likely the same cause as the rare black screen after the strap screen. `QILIN_DVD_TRACE=1` logs the disc's opens, reads and completions.
- **A log file and a report:** started without a console, the log goes to `qilin_run.log` in the data folder; the menu's Game page writes a report (counters and each thread's state) for a game that seems stuck.

### Changed: the settings menu as Punch-Out's
- **Close and Quit the game** at the top right of every page (Quit was at the bottom of the Game page).
- **Controls are set by pressing them:** each Wii Remote button lists what presses it; Add, then a key, a controller button or a click; clicking one removes it; an input taken from another button moves and says so; "Back to the defaults". Kept in the settings file's `[controls]` (`a = pad:A, pad:RB, key:A, key:Right Shift, key:Right, key:Space`; malformed or reserved inputs stop at start with the line). Escape, F1, F3 and F11 are kept for the program. Keys go by SDL's scancode names, so the same place on any layout.
- **F3: frame times** in a corner (`performance_overlay`, kept): the frame rate and average, the 1% and 0.1% lows and the worst frame over the last 20 s, a graph, the display's refresh and how many times each frame is shown, how long before its vblank a frame is presented, and the sound's queue.
- **A CRT television look** (`look = crt`, `scanlines`, `mask`; `shaders/crt.frag`): the console's raster lines as beams with gaps that fade where a line gets too few window rows, and an aperture grille's stripes, in linear light. **"Look at the picture"** hides the menu until any key or button.
- **Internal resolution "Auto"** (`internal_scale = 0`): from the display's height (3x on a 1440-line screen), with a note on what it costs the GPU.
- **The refresh settings apply at once,** and **the lock follows full screen:** the display mode, the clock's lock and the vblank lock are worked out again whenever full screen is switched, the display's mode changes or the menu's refresh settings do (before, only at start: F11 into a 120 Hz mode left the game unlocked). The menu says what the display does now.
- About: the version, and where the saves and pipeline cache are.

### Changed: less lag and stutter
- **The renderer records on its own thread** (toward the Raspberry Pi 4, where the game's single thread is the limit): the game's thread still does everything that reads guest memory or decides (vertex transforms, texture checks and decoding, pipelines, batching, the frame's buffers, images' creation); a render thread, fed an in-order queue, records and submits (descriptor sets, draws, upload copies, clears, EFB copies, acquire, submit, present, the vblank lock), at the game's threads' scheduling class. The game's thread waits for it only to reuse a frame slot, for the lockstep bot, and before the menu parks the game; a Vulkan failure there stops the game with it. Measured over 40 s at the title: the game's thread 9.8% of a core where it was 11.6% (the process 20.6% against 19.3%); frames identical, pixel for pixel; the vblank lock as before (spread 0.16 ms, sound held at 7.6 ms, nothing dropped). At normal priority its presents spread by 2 ms and missed vblanks.
- **A sampling profiler** (`QILIN_SAMPLE=1`, Windows; names from a build with `-DQILIN_DEBUG_SYMBOLS=ON`, which keeps the optimisation): every millisecond each thread is paused, its place read and recorded, and the report lists the hottest functions, with time waiting in the OS apart. Its first findings, fixed: reading the clock at every native call was 7% of the game's CPU (now every 16th call, or at once when an interrupt is queued); MSVC's `std::isnan` and `std::isinf` called into the C runtime, 3% (now bit tests, exact: the differential test still finds 0 mismatches). The game's threads went from 0.195 to 0.18 of a core busy at the title. MSVC's `std::fma` is the runtime's call, but that uses the FMA instruction itself (1.08 against 1.00 ns): left.
- **Draws are batched** (toward the Raspberry Pi 4): consecutive draws with the same pipeline, textures, uniform block and dynamic state, their vertices next to each other, become one `vkCmdDraw`; state the rendering pass already has isn't set again, and a draw allocates nothing. Measured over 45 s from the title on: 1.28 million draws in 0.72 million batches (43% fewer draw calls), 1.0 µs a draw where it was 1.7; 18 dumped frames identical to the unbatched build's, pixel for pixel.
- **Exclusive-mode sound on Windows** (`wasapi.*`, `[audio] exclusive`, on by default): the device for the game alone through WASAPI's exclusive mode, at its shortest period (3 ms on a USB interface where sharing gives 10), with SDL still converting and resampling (an audio stream with no device that the output's thread takes from). Windows' volume and mute are applied in the game where the device doesn't do them itself (exclusive mode bypasses them). If the device can't be had exclusively, the shared mode as before; if it goes away, the output opens again. Measured: held at 7 ms (7.3 on average over 60 s), no underruns, where shared mode held 14.
- **Frames are locked to the display's vblanks** (Windows: the compositor's vblank times): with the display lock on, each present is steered to land 3 ms before a vblank by nudging the game's clock (a PI loop, within 0.2%): a frame is shown as soon after it is drawn as the display allows, every frame alike, and the slow drift between the two clocks no longer brings spells of uneven frames. Measured at 120 Hz: 3.08 ms before the vblank on average, a spread of 0.17 ms, no vblank missed in 60 s; the clock steered by 0.004%. Before, a frame waited anywhere from 0 to a whole refresh.
- **Variable refresh** (`[display] variable_refresh`, off by default; the menu's Timing section): for a G-Sync, FreeSync or VRR display with it on in the driver. The game keeps the console's 59.94 Hz (or 50 Hz), presents with FIFO (which variable refresh follows; mailbox can keep a driver at the fixed rate), and neither locks to the display nor switches its mode: any refresh rate shows the game evenly, a 144 Hz desktop as it is, windowed too where the driver allows. Measured on a 144 Hz desktop: every frame presented with no wait (0.1 ms each), sound held at 7.1 ms. It can't be detected from the program (the driver's setting), so it is a switch.
- **The display lock reaches 480 Hz** in the 60 Hz setting (each frame shown up to 8 times); in the PAL 50 Hz setting it locks only to a 50 Hz display, and the game's clock can now be steered while it runs (`set_time_base_speed` from any thread; the clock never goes back).
- **A burst of sound beyond the target is cut back at once** (beyond the target plus 10 ms, or twice the target): a skip once rather than seconds of extra lag.
- **The sound's lag is held at a set depth** (`[audio] latency_ms`, 10 ms by default, 5–200, raised to what the device can keep up: a period plus 4 ms; the menu's Display page). Before, nothing kept the game's 32 kHz in step with the sound card's clock: the queue between them sat anywhere from 0 to 100 ms, different each session, and clicked when it overflowed or ran dry. Now playing starts once the queue reaches the target, SDL resamples by a ratio that follows the queue's average depth (at most 0.5% off), a dry queue is refilled to the target with silence at once, and a burst after a stall beyond the target plus 40 ms is dropped. The device buffer is asked to be small (128 samples, through WASAPI's low-latency shared mode where the driver allows it). Measured on Windows with a 10 ms device period: held at 14 ms (14.2 on average, 4.7–23.0), no underruns. Measured on Windows (44.1 kHz output, 10 ms device buffer): 30.5 ms queued on average (19.6–39.0), no underruns, ratio 1.00011. The run report shows these numbers.
- **The game locks to the display's refresh** (`[display] lock_to_display`, on with vsync): when the display runs within 0.5% of the game's 59.94 Hz (50 Hz) or a whole multiple of it, the game's clock runs at the display's rate, so no frame is shown twice (at 60 Hz one was, every 16.7 s). The sound follows the same clock. **Fullscreen switches to a refresh that suits** (`match_refresh`) when the desktop's can't show frames evenly: a 75 Hz desktop (every fourth frame held for an extra refresh, a constant judder) goes to the same resolution at 120 Hz where the display has it. Both are set at start and named in the log.
- **Pipelines are made before they're needed:** the configurations met before are kept (`pipelines.keys` beside `pipelines.bin`) and a background thread makes them all at start (20 in 2 ms on a GTX 1080 Ti), so play doesn't compile any. A configuration never met before still compiles when first drawn.
- **FIFO presenting (no mailbox: common on Linux, macOS and the Pi) uses two images**, not three: each extra image was a refresh of lag. The log names the present mode.
- **Windows:** the idle wait sleeps on a high-resolution waitable timer and wakes at once when something is posted (a condition variable's wait rounds to the timer period, and Windows 11 ignores `timeBeginPeriod` for a window that isn't visible); the process opts out of power throttling (EcoQoS and the ignored timer request); the game's threads join the multimedia scheduler's "Games" class.
- **The installer builds without checked memory by default** (about twice as fast in the game's code); `-Checked` builds with it, for reporting a crash. `-Unchecked` is still accepted.
- **A sound device that can't be opened is tried again every 2 s** (a USB interface's driver stuck: WASAPI's "can't initialize audio client"), so sound starts once it works, rather than the whole session being silent; a driver that refuses the small buffer gets its own.
- **The controller's shoulder buttons play A (right) and B (left)**, beside the face buttons and the right trigger.
- **The keyboard's layout:** A = A, Right Shift, Right arrow or Space; B = B, Left Shift or Left arrow (pairs for two hands, right A and left B as on the controller); the d-pad moves to I, J, K, L and the Up and Down arrows; 1 and 2 are only 1 and 2.
- **`QILIN_AUDIO_DUMP` says where its time 0 is** against `QILIN_INPUT`'s: 0.605 s after the start, which was all of the "0.6 s from a press to its sound" seen before. The game itself adds no such lag.

### Added
- **The other Qilin recomps' UI conventions** (`docs/naming.md`): the window is named after the game and opens at the largest whole multiple of the picture that fits the display; F11 or Alt+Enter switch borderless fullscreen; the game's data folder is `<per-user data>/qilin/beatthebeat` (an old `BeatTheBeat-QilinComp` folder moves there on the first run).
- **Controllers** (SDL's gamepads, any it knows, hot-plugged): the first one plays the Wii Remote held upright (south face button A, east and the right trigger B, west 1, north 2, Start +, Back −, Guide Home, the d-pad or left stick); the game's rumble reaches it. The keyboard gains the other recomps' keys (Space or K, L, J, I, Tab) beside its own.
- **The settings file** (`beatthebeat.ini` in the data folder, written with comments on the first run; `settings.*`): presets `original`, `low-end` and `desktop`, keys overriding them, and the console's own settings the game reads (language, 60 Hz, widescreen, …), which were fixed in the code before. A malformed line stops at start, naming the file and line (tested).
- **A settings menu in the window, as the other Qilin recomps have** (`menu.*`, Dear ImGui v1.93.0, MIT, fetched pinned by SHA-256): F1 or Esc (a controller: Back and Start together, since alone they're the remote's − and +) opens it; the game pauses at the end of its frame (`pause.*`) and its clock stops with it, so the rhythm and the time base go on from where they were. Its pages: **Controls** (connected controllers, the Wii Remote's buttons on the keyboard and a controller, rumble), **Display** (full screen, which display, the picture's size: whole multiples, fit or fill the window, smooth, vsync, the preset, internal resolution, anisotropic filtering, the graphics device) and **Game** (the Wii's own settings for the next start, the settings file, quit). Closing it saves the file and applies the display settings in place (new EFB images at a new resolution; samplers; the swapchain). A hint names the key for the first 8 s. `QILIN_MENU_TOGGLE=<seconds>,...` opens and closes it in scripted runs.
- **New settings keys:** `monitor`, `scaling` (`integer`, `fit`, `stretch`), `smooth`, `gpu` in `[display]`; `[controls]` `rumble`. The file is rewritten from the values with its comments (a round trip, unit-tested).
- **Enhancements:** internal resolution (`internal_scale`, the frame buffer at 1–8×: viewports, scissors, clears, display and texture copies scaled; texture copies keep the resolution), anisotropic filtering (`anisotropy`), and `vsync` (mailbox or FIFO; off: immediate). At 3× (1920×1368) the title draws the same picture (coverage and mean colour as at 1×), the GPU at 1.75 ms a frame on a GTX 1080 Ti.

### Added
- **Surround: Dolby Pro Logic II**, which the game uses for the console's surround setting (it stopped before). The channel layout is the game's own (L, R, Ls and Rs per bus, with Rs in aux C's mix slots, read from NW4R's and AX's code); the encoding into two channels is the published Pro Logic II matrix with a 90-degree shift by an all-pass pair of this project's own design (`tools/analysis/design_dpl2_allpass.py`; marked APPROX), unit-tested against the matrix. The menu offers it as "Surround (Dolby Pro Logic II)".

- **The HOME button menu works** (it stopped on its first call): WPAD's pairing calls follow WUD's own code for a Bluetooth manager with no new remote in range (a start succeeds unless one is running, nothing is found, a stop reports whether it ended a search), and `WPADSaveConfig` writes the remote's settings and calls back as WPAD does. The game's screen for adding a remote uses the same calls.
- **Display lists are recorded** (`GXBeginDisplayList`/`GXEndDisplayList`): draws go into the game's buffer as the console's FIFO writes them (padded to 32-byte bursts), for RFL's Mii models; any other GX call while recording stops. Real Miis need a Mii database (the console's), which the runtime doesn't have.
- **Hidden runs:** `QILIN_HIDDEN=1` renders in a window that isn't shown, with no sound; `QILIN_FRAME_DUMP=<folder>` writes frames as BMP files (every `QILIN_FRAME_STATS`th, 60 by default), so a scripted run's picture can be checked without a window in the way.
- **Checked by play:** from the strap screen through the title, save creation, the opening scene and the HOME menu to the timing calibration (the first screen that wants presses on the beat), in stereo and surround, progressive, interlaced and PAL 50 Hz.

- **A licence: MIT** (`LICENSE`) for the project's own code and documentation. `third_party/rhf/` keeps its CC0 licence and the fetched dependencies keep theirs; the game is Nintendo's and covered by none of it (README, "Licence").
- **An installer for Windows** (`install.cmd`, `tools/install/`). It can't carry the game or a built game, so it builds here from the player's own disc: it checks the tools (naming the `winget` command for any that's missing), takes the extracted disc's folder (a folder picker; one level too deep is put right; an image file or another region is refused with the reason) and checks it by hash, builds the recompiler, lifts and builds the game in a folder of its own, and installs for the user alone: a folder under `%LOCALAPPDATA%\Programs`, Start menu and desktop shortcuts, an entry in "Installed apps" and an uninstaller that removes exactly what was installed (saves kept unless asked). `-Portable` makes the folder only.
- **A lockstep test bot** (`QILIN_BOT=1`; `recomp/runtime/bot.*`, `tools/bot/`). The runtime sends each frame's picture (160x114) and audio with the game's clock, and waits for the bot's presses, timed in the game's clock, with the clock stopped meanwhile, so a slow bot or a busy computer changes nothing the game sees. The bot hears the beat in the game's own audio (onsets fitted by least squares), ignores its own presses' sounds, recognises screens from measured picture features, reads the countdown's digits from their strokes, and has a watchdog for stalls. With it the game plays from boot through the calibration, the countdown and "Keep the beat!" to the next tutorial, which fixed-time scripts couldn't.
- **The run report counts disc requests still pending**, to tell a stuck read from a game waiting on something else.

### Fixed
- **Controllers: every gamepad plays, focused or not.** Only the first gamepad SDL listed was opened, so on a computer with another game device listed first (a virtual pad, a wheel) the real controller was never read; and SDL drops controller input while the window isn't focused unless told otherwise. Now every gamepad is opened and their buttons add up (as Zelda64Recomp reads all pads and UnleashedRecomp the one last touched), `SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS` is set (as UnleashedRecomp sets it), each device is named in the log with its type and USB ids, and a device with no gamepad layout says so. `qilin_run --controllers` lists what SDL sees and shows the Wii Remote buttons as they're pressed, without the game.
- **Frame statistics and dumps no longer slow the game.** A sampled frame's picture was read straight after it was submitted (a stall), from uncached memory the CPU reads very slowly; sampled densely, the game ran at half speed. The readback now uses cached memory where the GPU has it and is looked at when the renderer waits on that frame anyway, so a run sampling every sixth frame keeps the full 60 frames a second. `QILIN_FRAME_DUMP_FROM=<frame>` dumps one stretch densely.
- **Sound timing: the DSP mixed only about half of AX's frames.** A handler posted with no latency (the DSP's "frame done" after AX's mail) waited behind a catch-up of several periodic interrupts, so AX found its DSP still busy at the next audio DMA and skipped that frame. The mix fell to about half the DMA rate, the sound skipped, and the game's beat, which follows the sound clock, wavered by up to 100 ms, so the timing calibration couldn't be passed. Such handlers now run straight after the interrupt that caused them, as the console's DSP answers within the period: DSP frames equal audio frames (the run report shows both), and the calibration's signal is steady. With presses on its beat, the calibration passes and the game moves on to the next test.
- **The game gets past the title.** It had been "waiting" because its title asks for A and B together. With both pressed it stopped in the mixer: AXFX's reverb sends to the surround channel even in stereo, which the mixer took for an unknown. AX's own command list shows stereo has no main surround channel (the DSP set-up for stereo, surround and Pro Logic II is budgeted 733, 829 and 925 cycles, one 96-sample channel more each), so stereo now leaves it out, as the console does. The game now plays through creating a save into its opening scene, its sound clean (no clipping, both channels).

### Changed
- **The project is renamed BeatTheBeat-QilinRecomp** (from BeatTheBeat-QilinComp), now at `github.com/Qilin1066/BeatTheBeat-QilinRecomp`, with its sister projects ApbArcade-QilinRecomp, GBTGhoulies-QilinRecomp and PunchOutWii-QilinRecomp. The CMake project, the README, the docs and the installer's entry in Windows' "Installed apps" carry the new name. Nothing a player has saved moves: the `qilin` tools, the `QILIN_*` options and the data folder (`<per-user data>/qilin/beatthebeat`) are as they were, and a data folder still under the old project name is found and moved as before.
- **Efficiency, measured** (`QILIN_PROFILE=1`, `docs/runtime.md`): at the title the runtime went from 61% of a desktop core to 12% windowed and 8% headless (unchecked build).
  - Textures follow the console's coherency rule (`coherence.*`): a texture is re-checked only when the game flushed or DMA wrote a page under it (`DC*` natives, lifted `dcbf`/`dcbst` through `rt::cache_store`, disc and NAND reads), then hashed once. Texture checks went from 102 µs to 0.3 µs a draw.
  - The renderer's rings and descriptor pools start small and grow on demand (spilling, then resizing): about 20 MB of host-visible memory reserved instead of about 210 MB, which matters where the GPU shares the CPU's memory.
  - `-DQILIN_RUNTIME_CHECKED=OFF` builds without checked memory (half the lifted code's time); the default stays checked for bring-up. `-DQILIN_LTO=ON` builds with link-time optimisation (no measurable gain at the title).
  - **The TEV shader is specialised per configuration** (specialisation constants: the driver compiles straight-line code for each, a pipeline each): GPU time 2.18 → 0.61 ms a frame at the title, the same picture (frame statistics identical). The pipeline cache is kept on disk (`pipelines.bin` in the per-user folder), so later runs don't compile again: first use of a configuration 45 ms without it, 0.1 ms with it.
  - **A thread switch wakes only the next thread** (a condition variable per guest thread): about 9% less CPU.
  - The profile measures GPU time per frame (timestamp queries) and pipeline compiles.

### Fixed
From a full review of the runtime (three independent reads, each finding checked against the code before fixing):
- **DVD:** `DVDCancel` and `DVDClose` finish a pending request before returning, its callback run with "cancelled", as the SDK's synchronous cancel does; before, the completion still wrote the file info 1 ms later, after the game may have freed it. Requests are numbered, so a completion for a reused command block does nothing.
- **Threads:** whether a thread is ending is read before the run token goes (the next thread may rewrite its OSThread); a retired host thread no longer leaves a pointer to its destroyed context for reports. `OSLoadContext` unwinds only from the decrementer's handler, and stops, naming itself, anywhere else, instead of escaping uncaught.
- **The time limit** reports at the game's next safe point (an interrupt), not from its own thread while the game runs; a game stuck without safe points still ends 5 s later.
- **GX:** `GX_TEX_DISABLE` on a TEV stage's map is kept (it was truncated into a lookup of map 0); one or three normals follow the vertex format's element count alone, as the command processor parses, and NBT normals stop in the renderer instead of misreading the rest of the vertex; display lists, textures, TLUTs and copies are checked against guest memory; TEV selectors, ops and channels GX doesn't define, fog type 8, copy and display rectangles outside the EFB, a halving copy larger than its source, and a non-positive viewport stop instead of drawing wrong.
- **Renderer:** the depth buffer starts at the far plane (it was undefined); a texture is re-checked after each texture or TLUT load as well as each frame, so a buffer rewritten between draws isn't drawn stale; textures unused for 10 s are freed (the cache grew without bound); an EFB copy's guest bytes are hashed once a frame, not per draw; the sampler's minimum LOD never exceeds its maximum; the window must offer an 8-bit UNORM format that blits can write (no sRGB fallback that would wash the picture out).
- **Audio:** a zero or out-of-memory address in AX's command list stops, instead of becoming a write into low memory.
- **NAND:** a path component with `\` or `:` is refused (on Windows it could leave the flash's folder); paths longer than the flash's 63 characters stop instead of being cut short; read and write buffers are checked against guest memory; a seek outside the file stops (the console's answer isn't pinned down).
- **WPAD:** `WPADDisconnect` disconnects (the connect callback hears it, reports stop) and a button press reconnects, as on a console.
- **OS:** the UART, `__write_file`, `OSPanic` and `OSRegisterVersion` check their guest text.
- **Input script:** `A@:0.3`, `A@nan` and `A@1:` are refused (tested).
- **Interrupts, efficiency:** lifted loops take the slow path only when something is due now, not whenever an I/O completion is queued 1 ms ahead.
- **VI:** `VIWaitForRetrace` delivers what came due while it slept when it turns interrupts back on.

## [0.16.0] - 2026-11-19
The game is seen, heard and controlled: `qilin_run` opens a window, draws with Vulkan 1.3, mixes the game's sound and plays it, and takes the keyboard (or a script) as a Wii Remote. It boots to the title and past the first A.

### Added
- **A scripted Wii Remote** (`QILIN_INPUT`, `recomp/runtime/input.*`): a virtual remote on channel 0 presses buttons on a schedule for headless, repeatable runs. WPAD drives KPAD as KPAD's code expects (connect callback, then sampling callbacks at the report rate, `WPADRead`'s status), with the data format, pointer control and the remote speaker's control protocol; no motion or pointer data is made up. With it, A at the title takes the game to its first sound.
- **The DSP mixer** (`recomp/runtime/audio.cpp`): AX's command list carried out in full, read from AX's and NW4R's code. Exact where game logic looks (play positions, loops and ends, DSP-ADPCM with its loop context, envelope and mix ramps, aux round trips, the write-back AX reads); approximations marked in the code (the polyphase resampler, the compressor); unsupported features stop. `QILIN_AUDIO_DUMP=<file.wav>` records what AI plays.
- **Approximate estimates in the game's build** (`QILIN_APPROX_ESTIMATES`, the owner's decision): where Broadway's `frsqrte`/`fres` table is needed, the exact result rounded to 12 fraction bits (IBM's stated accuracy), marked APPROX. The differential test's build still stops there. The game now runs past the title.
- **A window, the Vulkan renderer, sound and the keyboard** (`host.cpp`, `gx_vulkan.cpp`, `gx_texture.cpp`, `shaders/`): `qilin_run` opens a window and draws GX with Vulkan 1.3 (GX's transform and lighting on the CPU, the TEV in one fragment shader, GX's texture formats decoded and cached), plays AI's output on the default audio device and takes the keyboard as a Wii Remote. SDL3, Khronos' Vulkan headers and glslang are fetched at configure time, pinned by hash, never committed. `QILIN_HEADLESS=1` (or `-DQILIN_HEADLESS_ONLY=ON`) runs as before. Unsupported GX features stop with a message.
- **More of GX on Vulkan:** copies from the EFB to textures (with the copy formats' conversions), mipmaps with the texture object's filters, LOD range and bias (layout read from the SDK's `GXInitTexObjLOD`), lines and points, fog, manual texture-coordinate scaling; Z textures now stop instead of being ignored.
- **The runtime's to-do list from its own lift:** of the 260 replaced functions the game's code can call, 40 had no native code; NAND's asynchronous calls, `NANDPrivateOpen`, `NANDDelete`, `OSPanic`, the OS's exits, `__DVDTestAlarm`, `GXGetPixelFmt`, `__write_file` and `WPADGetInfoAsync` now do, and `OSAlloc.c` is lifted. What's left (display-list recording, the ROM font, the balance board, MotionPlus, pairing) stops when reached.
- **`QILIN_FRAME_STATS=N`:** numbers about every Nth frame (coverage, mean colour), to tell drawn frames from empty ones without looking.
- **Tests:** GX's texture formats on synthetic tiles (I4, I8, IA8, RGB565, both RGB5A3 forms, RGBA8's split halves, C8 through a TLUT, CMPR's two modes, padded sizes, an unknown format stopping) and the input script's parser (presses, combinations, durations, every malformed form).

### Changed
- **One dependency fewer:** the shaders' SPIR-V is committed beside their GLSL with a hash stamp the configure checks; glslang is fetched only with `-DQILIN_BUILD_SHADERS=ON`. A default build needs SDL3 and the Vulkan headers.
- **The input script** is parsed apart from the environment (`parse_input_script`, tested), and its times count from the runtime's start, as documented, instead of from the first `WPADInit`.

### Fixed
- **The renderer** stops on a vertex's matrix index past GX's matrix memory, and on an indexed vertex attribute outside MEM1 and MEM2, instead of reading beyond them.
- **Copies to textures** compare the guest bytes they cover by the copy's own size, so a copy read in a format of another size isn't dropped.

The differential test: 8,108 functions, 64,864 trials, 0 unexplained mismatches.

## [0.15.0] - 2026-11-19
The game runs: it initialises completely, saves on first boot, reaches its title scene and keeps running, a frame copied out on every retrace, with the audio clock at the console's rate. Nothing is shown or heard yet (headless GX; the DSP stops at the first voice), and with no remote connected the game waits at its title.

### Added
- **Audio** (`recomp/runtime/audio.cpp`): AX lifted whole (eight units: CPU code with no hardware access, whose voice structures NW4R writes directly); AI's DMA interrupt every 3 ms (96 stereo samples at 32 kHz); the DSP takes AX's mail (`0xBABE0080`, the command list), decodes the list's set-up and the voice chain, outputs silence while no voice plays and stops when one does. The protocol is AX's own, read from its code.
- **NAND** (`recomp/runtime/nand.*`): saves in a per-user host folder laid out as the flash (`QILIN_NAND` to choose it); create, open, read, write, seek, length, close, move, type, status, check, the home directory, and the asynchronous safe open for reading. Results as the game's backup manager reads them. The first boot writes `Riq.dat` and its banner.
- **Safe points in lifted code:** at every call into native code, and on every backward branch (the lifter emits a poll with the loop's stack pointer: 2,594 in the runtime's lift). A loop waiting for an interrupt gets it, as on the console.
- **The estimate instructions:** `frsqrte` and `fres` lift, exact where the architecture defines them (zeros, infinities, NaNs, negative square roots) and stopping where Broadway's table would be needed. The last five functions that weren't lifted (`PSMTXInverse`, `PSMTXInvXpose`, `PSVECNormalize`, `PSVECMag`, NW4R's `FrSqrt`) now lift: 8,108 functions in the differential test, all 6,202 in the runtime's lift.
- **More lifted out of replaced libraries:** `OSReport`, `OSVReport`, `OSCrc.c`, `NANDInitBanner`, `NANDSetUserData`/`NANDGetUserData`, and the debugger stub's console write (`__TRK_write_console`, `GetUseSerialIO`), which MSL calls on every console.
- **Natives:** the console type (retail), the debug UART (the game's reports to stderr, `[game]`), power and reset callbacks, GameCube pads (none plugged in), `WPADProbe` and `WPADDisconnect` (no remote), `DCFlushRangeNoSync`.
- **Diagnostics:** a guest call stack with every stop; `QILIN_RUN_SECONDS` (ends a run with the counters, every thread's state and stack, and the scheduler's state; exit status 3); counters for audio frames, dropped periodic interrupts and where deliveries happen.
- **Tests:** the estimates, a callee-saved register keeping its constant across a call, a loop's poll.

### Changed
- **Periodic interrupts catch up** when delivered late (each missed audio frame or retrace runs; only a stall beyond 32 periods drops, counted), and `qilin_run` asks Windows for 1 ms timers. Before, four of five audio frames were lost.
- **I/O completions take 1 ms** (queued interrupts have a due time): an instant completion overtook the game's own bookkeeping (it sets its "loading" flag after issuing a read) and left it waiting forever.
- **MEM1's arena ends below the disc's file table**, as a console's apploader puts it (from `sys/fst.bin`'s size), and the runtime's guest scratch lives in the table's place: the game's heap is the console's size (it was 480 KB short, and the game said so).
- **`hwaccess` keeps callee-saved registers across calls** (r1, r2, r13, r14-r31, as the EABI does): 27 more FIFO stores found in lifted code (349 in the runtime's lift), among them the game's sprite drawing (`CCellAnim::draw`).
- The time base has its own file (`recomp/runtime/timebase.cpp`).

## [0.14.0] - 2026-11-19
GX's CPU side: the state the game's GX calls set up, the vertex stream lifted code writes to the FIFO, and VI's retrace. The game initialises its graphics (with the SDK's own GX defaults), controllers and Home Button Menu, loads files from the disc through asynchronous reads, sleeps on alarms, and stops where the Home Button Menu starts its sound. The thread, interrupt, alarm and DVD code from v0.13.0 has now run.

### Added
- **The GX FIFO in lifted code:** the lifter turns the stores `hwaccess` finds on the write-gather pipe (322 in 12 functions in the runtime's lift; `stw`, `sth`, `stfs`; and `psq_st` in the GX library itself) into `rt::fifo_st8/16/32` and `rt::fifo_psq_st`. Other stores stay plain. In the differential test they stop as the original does under Unicorn: 64,824 trials, 0 mismatches, as before.
- **Native GX** (`recomp/runtime/gx.*`, `gx_fifo.cpp`): about 110 setters, loaders and copies keeping GX's state as the API describes it; `GXBegin` and the FIFO stores make draws, `GXCallDisplayList` walks a list's draws, anything else stops. A headless sink counts draws and copies until the Vulkan renderer exists.
- **The SDK's own GX defaults and numbers:** native `GXInit` calls the lifted `__GXInitGX`; `GXSetTevOp` takes its presets from the SDK's tables in the game's data (found through its code); `GXSetDispCopyYScale` ports the SDK's line arithmetic. Lifted out of GX: the texture, TLUT and light object functions, `GXGetTexBufferSize`, `GXGetYScaleFactor`, `GXAdjustForOverscan`, `GXSetTevDirect`, `__GXInitGX`; the natives decode those objects in the SDK's layout, read from its getters.
- **VI:** `VIConfigure`, frame buffers, flush, black, retrace callbacks, and the retrace as a periodic interrupt at the field rate (59.94 or 50 Hz) that wakes `VIWaitForRetrace` (which sleeps through the lifted `OSSleepThread`). Periodic interrupts in `interrupts.cpp`.
- **Input:** WPAD's start-up as KPAD and the controller manager use it, with no remote connected until there is a host input backend; `WPADGetWorkMemorySize` lifted (the console's heap size); GameCube pads: none. Console settings for the pointer and the sound mode.
- **SC** start-up (`SCInit`, `SCCheckStatus`, `SCGetSoundMode`), the **locked cache** (no lifted code addresses it), and **guest scratch** for the runtime's own guest objects.
- `qilin_run` also reports draws, vertices, frames copied out, copies to textures and retraces.
- **Tests:** the lifter hands exactly the FIFO stores to the runtime.

## [0.13.0] - 2026-11-19
The OS and the disc under the game: the OS's threads, mutexes, messages, time and alarms are lifted over a native thread switch and interrupt delivery, and the game's files come from an extracted disc. `qilin_run` gets through the static constructors and `main`'s start-up (video mode, file manager) to its graphics manager's `GXInit`. The new thread, interrupt, alarm and DVD read code is wired in but not yet exercised: the game reaches `GXInit` before it uses any of it.

### Added
- **The OS's software lifted, by translation unit** (`docs/runtime.md`): `OSThread.c`, `OSMutex.c`, `OSMessage.c`, `OSTime.c` and `OSAlarm.c` are lifted out of the replaced OS (`kLiftUnits` in `libraries.cpp`), with exceptions by name (`kNativeAnyway`: `SelectThread`). Names, not addresses. `qilin lift --runtime` fails if a unit or function the plan names isn't in the symbol list, which now carries each function's unit.
- **The thread switch** (`recomp/runtime/threads.cpp`): `SelectThread` ported step by step from the build's own code, each guest thread on its own host thread with a run token handed between them; its globals are read from its instructions and checked at start-up. A new thread starts with the registers `OSCreateThread` left; an exited one ends its host thread. `OSSetCurrentContext`, `OSInitContext` (retires a host thread whose context is reused) and `OSLoadContext` native.
- **Interrupts at safe points** (`recomp/runtime/interrupts.*`): delivered when the game enables interrupts and while the scheduler is idle; queued handlers run as the SDK's dispatcher runs them (scheduler off, handler, scheduler on, reschedule); the decrementer runs the OS's installed handler, whose closing `OSLoadContext` unwinds back to the delivery. `PPCMtdec` sets the deadline; the exception table is native. Idle with nothing that could ever wake a thread stops (`Stop::Idle`).
- **DVD over an extracted disc** (`recomp/runtime/dvd.*`): `qilin_run` takes the folder Dolphin's Extract Entire Disc writes. The disc's own `fst.bin` gives entry numbers and directories; lookup as the SDK's (from the root, `.`/`..`, no case); files found again by the disc offset in the file info, as the SDK does; asynchronous completions arrive as interrupts after the call returns. Eleven DVD functions.
- **Natives that check the code they replace** (`QILIN_NATIVE_CODE`): `qilin_run` refuses to start if the function of that name doesn't begin with the stated instructions (`PPCMtdec`, `PPCHalt`). Natives are bound after the DOL is loaded.
- **VI and SC basics** (`recomp/runtime/vi.cpp`, `console.hpp`): `VIInit`, the TV format and cable, and the console settings the game picks its video mode and language from (60 Hz, progressive, 16:9, English by default; runtime settings until the settings file exists).
- **What a run exercised:** with a stop, `qilin_run` prints its thread switches, threads started, interrupts, files opened and bytes read. Stops are reported from any host thread with function names (`rt::report_stop`); native code calls lifted functions with `rt::call_guest`; `rt::time_base()` is the one 64-bit time base for `mftb` and the decrementer.
- `OSInit` writes the bus and CPU clocks to low memory (243 and 729 MHz), which the SDK's tick conversions read, and runs `__OSInitAlarm` and `__OSThreadInit` in its own order.
- **`tools/analysis/lowmem.py`**: reads a Dolphin MEM1 dump taken at the entry point and prints the low-memory words `OSInit` and `__start` read, next to the runtime's values, flagging those that differ. For confirming the boot values in `docs/runtime.md`.

### Changed
- Low memory is open to lifted code under checked memory: the lifted OS keeps its globals there.
- **`port_symbols.py` checks names against code:** the base library's register accessors must read or write their register (`SIGNATURES`); a name the size alignment put elsewhere moves to the matching function nearby, or the port stops. Eight names moved.
- **The game/base boundary** (`code-analysis.md`, `libraries.cpp`) moves from `0x800DA6A4` to `0x800DA6C0`: the three functions before it are the game's (they return constants and game code calls them), so they are lifted.

### Fixed
- **Eight wrong names in the base library.** A run of equal-size functions had put `PPCMfmsr` … `PPCSync` three functions early, `PPCMtdec` on the function that writes HID0. Natives bound by those names would have replaced the wrong functions; none was yet.
- **`guest.hpp` on zig's macOS target:** with `<chrono>` included before `<cfloat>`, zig's bundled macOS headers lose `DBL_MIN` and `FLT_MIN`, so `dispatch.cpp` didn't compile. The smallest normal values now come from `std::numeric_limits`: same values, no macros. Found by cross-compiling the runtime for Linux and macOS on x86-64 and ARM64 with zig, which now all pass (the first check of `machine.cpp`'s non-Windows memory mapping).

## [0.12.0] - 2026-11-18
The runtime skeleton: `qilin_run` starts the game. It runs `OSInit` natively and the static constructors as lifted code, and stops at the first replaced function it has no native code for, naming it and its caller.

### Added
- **`qilin lift --runtime --symbols <list>`**: the runtime's own lift. Functions of replaced and dropped libraries become calls to native code (`rt::native`), listed in a generated `natives.cpp`; `symbols.cpp` names every function for reports. The differential test's lift is unchanged and still lifts every library.
- **The library plan in code** (`recomp/src/libraries.*`): the lifted, replaced and dropped ranges of `docs/code-analysis.md`, and the functions lifted out of replaced libraries by name: `__init_user`, `__init_cpp`, `exit`, and GX's light-object functions, which only fill in a structure.
- **The registry of native functions** (`recomp/runtime/native.*`): native code registers by the function's name with `QILIN_NATIVE(name)`, so the repository holds no list of PAL addresses. Start-up refuses a registration that matches no replaced function, several, or is repeated. A replaced function without native code stops the game when called (`Stop::Unregistered`).
- **`qilin_run`** (`recomp/runtime/run.cpp`, `machine.*`; CMake `QILIN_RUNTIME_GEN_DIR`): maps MEM1 and MEM2 in a reserved 4 GB guest space, loads the DOL, sets up what `__start` sets up, then calls `OSInit`, `__init_user`, `main` and `exit`. Every stop is reported with function names. Bring-up runs with checked memory: low memory, the uncached mirrors and hardware registers stop lifted code.
- **The first native OS functions** (`recomp/runtime/os.cpp`, 22): `OSInit`, the interrupt enable, the arenas, the cache range functions, `OSRegisterVersion`, `PPCHalt`.
- **`docs/runtime.md`**: how the runtime is built and reached, the boot values still to confirm in Dolphin, and a proposal for the next step: lift the OS's thread, mutex and alarm bookkeeping and replace only the context switch, interrupts and timers under it.
- **Tests** for the library plan, the symbol list reader and the registry.

## [0.11.0] - 2026-11-18
The runtime's to-do list: what lifted code needs from the libraries and hardware the runtime replaces.

### Added
- **`qilin hwaccess`** (`recomp/src/hwaccess.*`): the loads and stores in each function whose address is a constant outside cached MEM1, found by constant propagation over the GPRs through the control flow, classified by region (hardware block, GX FIFO, uncached mirrors, MEM2, EFB, locked cache).
- **`tools/analysis/runtime_todo.py`**: joins the call graph, `qilin hwaccess` and the library plan into the to-do list. Lifted code calls 309 replaced functions directly, and its only direct hardware access is the GX FIFO: 322 stores in 12 functions, from inlined GX calls in NW4R, the Home Button Menu, the Mii library and the game. 5 lift-side functions need the estimate tables. The report is derived from the game and stays out of git.
- **Tests** for the address map and the constant propagation (GX FIFO and VI addresses found, cached MEM1 ignored, registers unknown after a call).

## [0.10.0] - 2026-11-18
The differential test under UBSan, finding no undefined behaviour in lifted code or the runtime across all 64,824 trials. The difftest is now deterministic and isolates its trials.

### Added
- **`QILIN_UBSAN`** (CMake): builds lifted code and `qilin_difftest` with `-fsanitize=undefined -fno-sanitize-recover=all`, for GCC and Clang. CMake refuses it under MSVC, which has no UBSan.
- **`tools/difftest/build_ubsan.py`**: builds the UBSan harness with zig's Clang (`pip install ziglang`) on any host, Windows included, with the project's warnings as errors.
- **A deterministic time base in the difftest** (`QILIN_DETERMINISTIC_TIME`): the k-th time-base read of a trial gives the same value on both sides, so trials that read it are compared (they were known differences) and every trial replays exactly.
- **Trial isolation checks:** Unicorn's whole CPU state is restored before each trial; every 16th trial checks on both sides that MEM1 is the image again; a failure lists the functions the worker ran, for `--only` to replay; a memory mismatch shows which side changed the block, and to what.

### Changed
- **Found:** the rare non-reproducible stops these checks caught were bit flips in the development machine's overclocked non-ECC RAM, not the code. A stress test without any project code reproduced them.
- The roadmap drops "CR bits only where read". `cr` is a local, so the host compiler already removes CR updates nothing reads: Clang folds a record-form update followed by a compare to the compare alone. CR that reaches a call or return is observable, so it has to be computed anyway.

## [0.9.0] - 2026-11-18
Register dataflow around calls: lifted code stores only the registers it changed since the last sync, and reloads only those it reads before overwriting. The game's lifted objects are 10.6% smaller, and the differential test results are unchanged (64,824 trials, 0 unexplained mismatches).

### Changed
- **Sync points** (before a call, return or tail call; after a call) move what two dataflow passes over the function choose, where they used to move every register the function uses: the dirty registers (forward, may) are stored; the live ones (backward, a later store counting as a read) are reloaded. Reads and certain writes come from the emitted code statement by statement, erring towards one store or reload too many. The `out()`/`in()` lambdas are gone.

### Added
- **Tests** for the minimal stores and reloads on the synthetic program. A planted dataflow bug (no reloads after calls) shows up in the difftest as 24 mismatching functions.
- **A Clang check on Windows** without installing LLVM (`ziglang`): the generated code is warning-free under Clang 22 with `-Werror`.

## [0.8.0] - 2026-11-18
Lifter slice 4, paired singles: 8,103 of the game's 8,171 functions lift (554 more). The rest are privileged code and FPSCR access in libraries that get replaced, plus five functions that use Broadway's estimate instructions. A reference model stands in for Unicorn, which has no paired singles: 64,824 trials, 0 unexplained mismatches.

### Added
- **Lifter, slice 4**, from IBM's 750CL user's manual: each FPR's ps1 (`c.ps1[]`); quantised loads and stores through the GQRs (types, scales, rounding toward zero, clamping, NaN and infinity by sign, W = 1); paired arithmetic, multiply-adds, sums, merges, moves and compares. `lfs` and single-precision results now fill both halves; double-precision instructions leave ps1 alone, which CodeWarrior's FPR saves in prologues rely on. A reserved GQR type, or a multiplier lane that isn't a single, stops.
- **`fsel`**, which stops on a denormal selector under non-IEEE mode.
- **Difftest reference model for paired singles** (`tools/difftest/paired.py`), independent of the lifted code's helpers: emulates paired-single instructions and GQR moves in a code hook and keeps ps1. Trials get random ps1 values and GQRs; ps1 is compared bit for bit.
- **Tests** for GQR decoding, quantisation, `psq_l`/`psq_st` and the lifter's paired-single output.

### Changed
- **Difftest hooks:** one code hook per text section, filtered in the driver, where there was one per instruction of interest. Unicorn scans its hooks linearly; trials are now faster than before slice 4 (19 ms on one core).
- **Time-base and special-register reads are found dynamically**, in the trial that makes them, replacing a static call-tree analysis that couldn't see calls through function tables and excused whole call trees.

## [0.7.0] - 2026-11-18
Lifter slice 3, floating point: 7,549 of the game's 8,171 functions lift (1,175 more), in the non-IEEE mode the game sets, and every one runs against the original code: 60,392 trials, 0 unexplained mismatches.

### Added
- **Lifter, slice 3:** FP loads and stores, single- and double-precision add, subtract, multiply and divide, fused multiply-adds (`std::fma`), `frsp`, `fctiwz`, moves, sign operations and compares. Through runtime helpers: non-IEEE mode (FPSCR[NI], which `OSInit` sets), with denormal operands and results flushed to zero of their sign; PowerPC's NaN rules (operand order, the positive default QNaN); the architecture's bit conversions for `lfs` and `stfs`; `fctiwz` saturation and the 750 family's high word.
- **Fail loudly on unsourced Broadway behaviour:** a single-precision multiply whose frC isn't a single, and a compare of a denormal, stop (`rt::fp_unknown`). FPSCR access (only in replaced code), FP record forms and `fres`/`frsqrte` aren't lifted, and the reason is reported.
- **Differential test with FP state:** random FPRs (singles, specials, NaN payloads, denormals) compared bit for bit; MSR[FP] set in Unicorn; hooks correct Unicorn's `fctiwz` (high word, positive overflow); the harness counts non-IEEE flushes, a known difference since Unicorn ignores NI.
- **Tests** for the FP helpers (non-IEEE flushing, NaN selection, fused rounding, `fctiwz`, `lfs`/`stfs` round trips) and the lifter's FP output.

### Changed
- The harness checks a top-level function's return as a lifted caller does: a return anywhere but the caller (a stack smashed by random input) is a bad return, a known difference where Unicorn jumps there.

## [0.6.0] - 2026-11-18
A faster loop: the differential test runs in parallel on Linux, macOS and Windows, a full run at 8 trials per function takes about 2 minutes on 16 cores (v0.5.0 took about 45 minutes at 4 trials on two cores), and `qilin lift` rewrites only what changed, so rebuilds are incremental. 50,992 trials, 0 unexplained mismatches.

### Added
- **Parallel differential test:** `--jobs` workers (default: one per CPU), each with its own Unicorn and `qilin_difftest`. Trials are seeded per function (`--seed` and its address), so results don't depend on scheduling, and `--only` (now a comma-separated list) or the new `--range LO-HI` replays exactly the trials of a full run.
- **The differential test on Windows:** a reader thread replaces `select` for the harness's time-out; the harness reserves the guest space but commits only MEM1, and sets binary mode on its pipes.

### Changed
- **`qilin lift`:** files of 256 consecutive functions counted over every function, lifted or not (35 files, was 25 of 300 lifted functions), so boundaries don't move when more functions lift; a file is written only when its content changes, and stale chunks are removed.
- **Generated code** declares each local separately: MSVC applies `[[maybe_unused]]` only to a declaration's first declarator. It now builds with MSVC `/W4 /WX`, less C4702 (unreachable code after inlining a callee that always stops), which is disabled for generated code.
- **Faster trials** (39 ms to 19 ms on one core): Unicorn's MEM1 is a buffer of the driver's, compared with `memcmp`; neither side copies all of MEM1 per trial; the random heap is drawn in bulk. The trials themselves changed with this, so counts differ from v0.5.0's.
- The default is 8 trials per function, and the results are 50,992 trials.

### Fixed
- **Difftest:** the entry stub at `0x80002F00` was written only into Unicorn's memory, so a function reading memory down to it saw different bytes on each side (a false mismatch, `801E9140`). It is now part of the starting state on both sides.

## [0.5.0] - 2026-11-18
The lifter's first slice and the differential test: 6,374 of the game's functions become C++, and every one runs against the original code under Unicorn: 25,496 trials, 0 unexplained mismatches.

### Added
- **Lifter, slice 1** (`recomp/src/lifter.*`): integer arithmetic with carry and overflow, compares, logical, rotate and shift, every integer load and store, the condition-register and XER instructions, traps, `dcbz`, and all control flow: labels and `goto`, jump tables as a `switch`, direct calls with a check of the return address, tail calls, fall-through into the next function, indirect calls through the function table. Registers live in host locals and are written back only around calls and returns. Floating point, paired singles and privileged instructions stop the lifter with the reason.
- **Runtime** (`recomp/runtime/`): `guest.hpp` (the context, big-endian memory, checked in bring-up builds, and the arithmetic and flag helpers, with Broadway's results for division by zero), `dispatch.cpp` (the function table, special registers, the time base).
- **`qilin lift`:** C++ in 300-function files, stubs that stop for what isn't lifted, the function table, and `lift_report.txt` with the reasons.
- **Differential test** (`tools/difftest/`): lifted functions against the original code under Unicorn's PowerPC 750CL model, from random states, comparing registers, memory and how each stopped; works around four Unicorn problems (XER flags, stale translations, a write hook that misses `dcbz`, `stmw` and `stswi`, `dcbz` fault addresses).
- **Tests:** the lifter's output for the synthetic program, the runtime helpers.

### Fixed
- `ori`, `oris`, `xori` and `xoris` with an odd immediate no longer update CR0 (found by the differential test).

## [0.4.0] - 2026-11-18
The decomp's names on the PAL build, and the library boundaries: 8,043 of the decomp's 8,103 functions match ours exactly, and every library has a PAL range and a plan (lift, replace or drop).

### Added
- **`third_party/rhf`:** the Rhythm Heaven Fever decomp's `symbols.txt` and `splits.txt` (US build, CC0).
- **`tools/analysis/port_symbols.py`:** ports the names to the PAL build by aligning function size sequences, classifies every difference (split, merge, regional change, one side only), and prints each library's PAL range. `--symbols-out` writes a PAL symbol list (derived from the game: not committed).
- **`docs/code-analysis.md`:** the 44 library ranges of the PAL build with function, instruction, floating-point, paired-single and privileged counts, and the lifted/replaced/dropped boundary: 74% of the code lifted, 25% replaced, 1% dropped. Every privileged instruction and every unknown word is on the replaced or dropped side.
- **Tests** for the new CFG rules.

### Fixed
- **Function boundaries, checked against the decomp's:** the `blr` CodeWarrior keeps after a final tail call or trap, and the epilogue after a final call through `bctr`, belong to the function (dead code), not to a new one; a branch to a stack-frame set-up is a tail call to a new function, even inside the branching function's range. 8,301 functions became 8,171, and exact matches with the decomp rose from 7,849 to 8,043.

## [0.3.0] - 2026-11-18
Function discovery and control flow, and the first analysis of the PAL `main.dol`: the build hash confirmed, the decoder agreeing with binutils on every word of the game's code, 8,301 functions, every jump table proven, and every word of the code accounted for.

### Added
- **Function discovery + CFG** (`recomp/src/cfg.*`): strong seeds (entry, `bl` targets), recursive descent bounded by the next start, tail calls, `lis`/`addi` pointers, data pointers outside jump tables, gaps; CodeWarrior jump tables proven by their bound check, including bases held in a data-pool register and bounds checked with a conditional return; functions that fall into the next (register save/restore chains); the get-PC idiom; validation of weak seeds. Details in `docs/recompiler-core.md`.
- **Coverage accounting:** every word of the text is code, padding (zero or `nop`), dead (unreachable code the compiler left inside a function, with nothing pointing at it) or unknown.
- **`qilin cfg`, `coverage`, `suspects`.**
- **Tests:** a synthetic program with a function found each way, a switch, a save chain, the get-PC idiom, an indirect tail call, padding and dead code, and a rejected weak seed.
- **`docs/dol-analysis.md`:** the PAL build's sections (named from `__init_data`'s own tables), instruction profile, decoder cross-check, functions and coverage; the 102 unknown words identified (data in `.init`, an SDK template, the debugger stub). The 0.1 phase's observation about `__init_data`'s tables is confirmed.

### Changed
- The supported build's hash is confirmed on the user's copy of `SOMP01` revision 0.

### Removed
- `COPYING` (GPLv3). It was added in the 0.1 phase because that code patched GPL-licensed projects; nothing in the repository derives from them now.

## [0.2.0] - 2026-11-18
A restart on GBTG-Qilincomp's architecture and requirements: our own PowerPC → C++23 recompiler, the system libraries replaced natively, Vulkan 1.3 only. The first pieces are the DOL loader and a Broadway decoder checked against GNU binutils.

### Added
- **The design:** `docs/roadmap-and-design-targets.md` (the Ghoulies targets applied to the Wii: register model, endianness, memory map and mirrors, the system-library boundary, GX and AX, hardware scope, Vulkan baseline, roadmap), `docs/prior-art.md` (the 0.1 phase, DolRecomp/ModernGekko, the Rhythm Heaven Fever decomp, other Wii and PowerPC recompilations, Dolphin, binutils), `docs/naming.md`, `docs/dol-analysis.md`, `docs/recompiler-core.md`.
- **DOL loader** (`recomp/src/dol.*`): sections, BSS (with the small-data sections inside it), entry point, a flat guest image; `std::expected` errors for anything malformed. The supported build is recognised by the SHA-256 of `main.dol` (our own SHA-256, `recomp/src/sha256.*`).
- **Broadway decoder** (`recomp/src/decoder.*`): all 222 instructions of the 750CL with the paired singles, table-driven, with operand fields and flags for the analysis passes and the lifter. Reserved bits set, invalid forms and instructions the 750CL lacks decode as invalid. Text in objdump's `-M broadway,raw` form.
- **`qilin` CLI:** `info`, `insns`, `disasm`, `profile`, `--version`.
- **Decoder cross-check** (`tools/check/verify_decoder.py`) against GNU objdump: every word of the game's text sections, or a sweep of the encoding space with every single-bit neighbour of each valid word. Over ~38 million words (8 seeds), 0 unexplained disagreements; the reviewed differences are listed in the script and in `docs/recompiler-core.md`.
- **Tests** (`qilin_tests`, no game files): SHA-256 vectors, a synthetic DOL and nine malformed ones, 63 encodings pinned to objdump's text, 18 words that must not decode, and for each of the 222 instructions a canonical word plus every reserved bit set.
- **CI** with warnings as errors on Linux x64 (GCC 14, Clang 19), Linux ARM64 (GCC 14), macOS ARM64 and x64, Windows x64 (MSVC), plus the decoder sweep.

### Changed
- **Scope** is GBTG-Qilincomp's: 64-bit Windows, Linux and macOS on x86-64 or ARM64, and ARM boards with Vulkan 1.3. iPadOS is no longer a target.
- **Version** lives in `CMakeLists.txt` (the `VERSION` file is gone).

### Removed
- **The 0.1 phase's code:** the Windows build script and launcher, the ModernGekko and RecompCore patches, and the native boot probe (`native/`). They depended on DolRecomp (generated C, an interpreter fallback) and on a Dolphin-based runtime. The `native-boot` branch was merged into `main` first, so its history is kept; `v0.1.0-alpha.1` is commit `751b042`.
- The 0.1 phase's documents (`BUILD.md`, `NATIVE-PORT.md`, `PROJECT-STATUS.md`, `PROVENANCE.md`, `VALIDATION.md`). What still holds is in `docs/prior-art.md` §1 and `docs/dol-analysis.md`.

## 0.1.x native probe (never released; superseded by 0.2.0)

These were the 0.1 phase's "Unreleased" entries, kept as written.

- Added a C++23 startup probe that runs locally compiled PAL `SOMP01` code and stops at the first unsupported operation.
- Lowered `dcbf` and `dcbst` at compile time for the native probe's coherent RAM model.
- Verified that Windows x64 passes the initial cache-flush loop and reaches the SDK's `mfhid0` instruction.
- Replaced the cold-boot data and cache setup with native initialization while retaining the SDK DMA error-handler registration. Verified that the PAL WBFS build reaches the performance monitor setup in `OSInit` on Windows x64.
- Replaced the PAL startup monitor reset with an inactive native profiling state. The Windows x64 build now reaches the HID4 configuration in `OSInit`.

## 0.1.0-alpha.1 — 2026-11-18

- Added the initial build for PAL `SOMP01` revision 0 with a C++23 host and a Windows x64 ahead-of-time module.
- Required Vulkan 1.3 in the renderer and added device enumeration and extension handling for MoltenVK. Added a macOS build option for a supplied MoltenVK dynamic library.
- Verified Windows Vulkan startup, native dispatch, and the A+B transition from the title screen to save-slot selection.
- Recorded the exact source revisions, local build procedure, and the Windows gameplay validation milestone.

