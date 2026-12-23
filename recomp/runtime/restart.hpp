// OSRestart (the HOME Menu's Reset, and a game's own restart): the game asks
// to start again from the disc. There is no console to reset, so the process
// starts itself again: the player kit's launcher (which started it) is told
// by the exit status and starts the game again, else the program replaces
// itself (exec on Linux and macOS, a new process on Windows). On Android the
// app's activity starts the game again in a new process once this one has
// ended (RestartActivity, with the launcher's guard against a restart at
// every start); iOS lets no app start itself, so the player is told to open
// it again. Runtime code: no std::format.
#pragma once

#include <cstdint>
#include <optional>

namespace qilin::rt {

// The exit status of a run that asks to be started again (run.cpp's list: 0
// the game ended, 1 stopped, 2 couldn't start, 3 the time limit, 4 another
// copy has the data folder, 70 crashed).
inline constexpr int kExitRestart = 5;

// qilin_run's command line, kept at start for restart_process.
void remember_command_line(int argc, char** argv);
// Whether the player kit's launcher started this run (it sets QILIN_LAUNCHED=1):
// it shows a stop or a restart itself.
bool started_by_launcher();
// After the log is flushed: starts the game again and ends this process.
// With the launcher, the exit status says so; with none, the program is
// started again with the same command line. Only returns if that couldn't
// be done (said in the log): the caller then ends the run as a quit.
void restart_process();

// OSRestart's reset code, for the new start's OSGetResetCode (the console hands it to the game it
// starts again): kept in the data folder (reset_code) until the next start takes it. False if it
// couldn't be written (said).
bool keep_reset_code(uint32_t code);
// The reset code the run before kept, if it asked for this start in the last two minutes (a code
// left by a restart that never came is no reset of this one); the file goes either way.
std::optional<uint32_t> take_reset_code();

}  // namespace qilin::rt
