// iPadOS and iOS (QILIN_IOS builds only, ios.cpp): what the system needs
// that the desktops don't, as Toy Commander's host/include/qilin/host/ios.hpp
// has it. docs/platforms.md has the design ("The game on iPadOS").
// Runtime code: no std::format.
#pragma once

#include <cstddef>
#include <filesystem>

namespace qilin::rt::ios {

// First thing in main: SDL's hints for a full-screen game (landscape, the
// home indicator hidden and the screen's edges kept for the game) and SDL's
// video (for messages before the window opens). The log (stderr) is moved
// into the data folder as qilin_run.log next, by machine.hpp's
// log_to_file_without_console, unless QILIN_LOG=console.
void start();

// QILIN_IOS_SELFTEST=1 (CI, in the Simulator): the start-up runs as far as
// it can without game data, logging instead of showing messages, then opens
// the window and draws with MoltenVK (host::self_test_display).
bool self_test();

// The app's Documents folder: what the Files app shows as On My iPad, <the
// game's name>. The extracted disc's folder goes there.
std::filesystem::path documents();

// The extracted disc in Documents: the one folder there holding sys/main.dol
// (the Mac app's "Play on iPad" copies it as Documents/<its name>/). With
// none, or more than one, says so and waits (Check again, Quit). Empty: the
// player chose Quit (or the self test, which only logs the message).
std::filesystem::path find_game_data();

// A message with one button, waited for. In the self test: logged only.
void tell(const char* title, const char* text);
// A message with two buttons: true for `yes`. In the self test: logged, false.
bool ask(const char* title, const char* text, const char* yes, const char* no);
// What stopped the game, shown before the app ends (with where the log is).
void show_fatal(const char* message);

// The main thread's stack is 1 MB on iOS (8 MB on macOS): runs body(arg) on
// a stack of `bytes` of its own, still on the main thread (UIKit's and
// SDL's), and returns what it returns. body must not throw.
int run_on_big_stack(int (*body)(void*), void* arg, size_t bytes);

// The self test's diagnosis (CI's Simulator keeps no crash report): a fatal
// signal or exit() logs what ended the program, with a backtrace.
void diagnose_ends();

}  // namespace qilin::rt::ios

// The audio session (ios_audio.m, Objective-C; host.cpp uses these).
extern "C" {
// The hardware I/O buffer: asks for `seconds` and returns what the session
// prefers now (or a negative number if it refused); the buffer it has now,
// and the output's own latency after it (wireless headphones: a tenth of a
// second and more), in seconds.
double qilin_ios_prefer_io_buffer(double seconds);
double qilin_ios_io_buffer(void);
double qilin_ios_output_latency(void);
// The output in use and its sample rate, as text for the log.
void qilin_ios_audio_describe(char* text, size_t size);
// Starts watching the session (once). Then: whether an interruption is on
// (a call, an alarm, Siri: SDL has paused its queue), which the host ends
// itself when the app is active again, as SDL does (the system doesn't
// always say an interruption ended); how many times the output changed
// (headphones in or out, a wireless speaker), and how many times the
// system's sound service started again.
void qilin_ios_audio_watch(void);
int qilin_ios_audio_interrupted(void);
void qilin_ios_audio_interruption_over(void);
int qilin_ios_audio_route_changes(void);
int qilin_ios_audio_resets(void);
}
