// The game ending other than by its window or its menu (host_end.cpp): the system asking for it, and
// a crash told to the player. Runtime code: no std::format.
#pragma once

#include <string>

namespace qilin::rt::host {

// Ctrl+C, Ctrl+Break, the console window closed, logging off and shutting down (Windows), and the
// terminal closing (SIGHUP; SDL makes SIGINT and SIGTERM its own quit event): from here on they are
// counted for the main loop, which ends the game as its window's close does. They ended the process
// on the spot, in the middle of a save perhaps, a controller left buzzing.
void catch_host_quits();
// Windows' sign-out, shutdown and restart reach a program with a window by its windows' messages only,
// not as the console's events (Microsoft: SetConsoleCtrlHandler, remarks), and SDL looks at neither
// message: the game was ended where it stood. From here on they are counted as well, and the system is
// held for the main loop to end the game. After the window is made: SDL sets the process's DPI
// awareness as its video starts, and that must come before any window. Elsewhere nothing.
void watch_session_end();
int host_quits();       // how many so far
bool host_quit_soon();  // the system ends the process itself within 5 s of the last one

// Windows: a crash is told in a box as well, naming `log` (empty: none), when the game was started
// without the launcher: the window was simply gone. Elsewhere nothing: the system says it.
void show_crashes(const std::string& log);

}  // namespace qilin::rt::host
