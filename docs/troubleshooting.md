# Troubleshooting

What the launcher and the game say when something is wrong, and what helps. The words in quotes are the messages' own, in English; much of the launcher and the menu shows them in your language.

The data folder, with the saves, the settings (`beatthebeat.ini`) and the game's log (`qilin_run.log`, the run before's as `qilin_run.old.log`), is `%LOCALAPPDATA%\qilin\beatthebeat` on Windows. The menu's Game page (F1 or Esc) names it and has a button that opens it. On Android, **Save troubleshooting log** on the start screen collects the logs.

## The game doesn't build

| Message | What to do |
|---|---|
| "Building the game needs about", "the drive is full" | Make room on the drive named, or move the whole download to another. |
| "ran out of memory" | Close other programs, then build again. |
| "This download is incomplete" | An antivirus program may have taken a file, or the zip was opened without unpacking all of it. **Repair this download**, or unpack it again. |
| "Smart App Control" (Windows) | It refuses programs that nobody has signed, and has no exception for a single one. Turning it off lowers the protection of the whole PC, so that is for you to decide. |
| "which can be too long for the compiler" (Windows) | Move the download to a short path, such as `C:\Games`. |
| "Building the game needs Apple's command line tools" (Mac) | Install them with the button there. |

If nothing else helps, **Build again from scratch** compiles everything anew.

## An update doesn't finish

| What you see | What to do |
|---|---|
| "The download failed", "The download size differs from the published size" | Nothing was changed, and the version you have still plays. Try again. |
| "Can't move the kit folder aside" | A program has a file of the download open: a build, the game, an antivirus scan. Close it and try again. |
| "Unpacking and installing..." stays (versions 0.23.0 and 0.23.1) | The new version is in place already, only the launcher doesn't come back. End it and start it again. |

Saves and settings are in the data folder, which no update touches.

## The game doesn't start

- "The game's picture can't be started": install the newest driver for the graphics card from its maker. The game needs Vulkan 1.3.
- "This account may not use the graphics card" (Linux): add your account to the groups `render` and `video`, then log in again.
- A setting makes it unplayable: close the game and rename `beatthebeat.ini` in the data folder. The next start has the default settings.

## Picture

- **Slow:** F3 shows the frame times, the graphics card's time for a frame, and what holds the rate back. If it is the graphics card, press **Light** on the menu's Display page.
- **Uneven:** the game draws 60 pictures a second (50 with the console at 50 Hz). A display whose rate is a multiple of that shows each for the same time; F3 says when it isn't.
- **It looks wrong:** tick **Original** at the top of the Display page. If the fault goes, one of the settings there causes it.
- **The wrong graphics card draws** (a laptop with two): Display page, **Graphics device**. It changes at the next start.

## Sound and timing

- **A beat is heard late:** wireless headphones add a tenth of a second or more, which the game can't take away. Use a cable or the speakers, then press **Least delay** on the Sound page. **Test your timing** there plays a beat and says how late your presses come, so you can see what the headphones or the television add.
- **Crackling:** turn **Exclusive sound** off on the Sound page if it is on, then raise **Sound latency** a little (55 ms is a good value on Windows). The page counts the gaps since the start, so you can see whether a change helped. On a laptop that crackles while it charges, tick **Leave out the sound driver's own effects** there.
- **Too loud and too quiet by turns:** **Night mode**. With a single earbud, **One channel for both ears**.
- **No sound at all:** **Sound off** on the same page, or the wrong **Sound device**.

## Controllers

- **Test the controllers** on the Controls page shows what each one sends: a stick that moves by itself or a button that does nothing is the controller's.
- "connected, but this account may not read it" (Linux): install your distribution's `steam-devices` package, then connect the controller again.
- The first press of a controller only connects it to a Wii Remote, as on the console.

## Reporting a problem

Press F9 when it happens: the next pictures, the log and the settings go into one file in the data folder's `captures`. If the game stopped, **Save crash report** in the launcher packs the logs into one file. Say in which rhythm game it happened, and whether it happens there again.
