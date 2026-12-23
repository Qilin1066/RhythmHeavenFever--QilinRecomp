// Running programs on Linux and macOS (process.hpp): fork and exec, output to
// files, each build tool the leader of its own process group so it and
// anything it starts end together.
#include "process.hpp"

#include <fcntl.h>
#include <signal.h>
#include <sys/resource.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#if defined(__linux__)
#include <sys/prctl.h>
#endif

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <set>

extern char** environ;

namespace qilin::launcher {

std::string system_message(unsigned long code) { return std::strerror(static_cast<int>(code)); }

namespace {

// Quoted for a POSIX shell: as it is when it's plain, else in single quotes.
std::string shell_quote(std::string_view s) {
    if (!s.empty() && s.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_./=:+,@%") == std::string_view::npos)
        return std::string(s);
    std::string out = "'";
    for (const char c : s) {
        if (c == '\'') out += "'\\''";
        else out += c;
    }
    return out + "'";
}

// The build tools still running (each its own process group).
std::mutex g_mutex;
std::set<int> g_tools;
// Counts stop_build_tools() calls: a tool forked while one ran (before it was in g_tools) is
// stopped as soon as it is added, as Windows' generation check does.
std::atomic<unsigned> g_stops{0};
#if !defined(__linux__)
std::mutex g_fork_mutex;  // pipe + its flags + fork, one worker at a time (start())
#endif

}  // namespace

std::string describe_command(const Command& command) {
    std::string text = shell_quote(command.exe.filename().string());
    for (const std::string& a : command.args) text += " " + shell_quote(a);
    return text;
}

std::string describe_exit(unsigned long code) {
    if (code > 128 && code < 128 + 65) {
        const int sig = static_cast<int>(code - 128);
        const char* name = strsignal(sig);
        return "signal " + std::to_string(sig) + (name ? std::string(" (") + name + ")" : std::string());
    }
    return "exit code " + std::to_string(code);
}

std::expected<Process, std::string> Process::start(const Command& command) {
    if (command.exe.empty()) return std::unexpected("no program was specified");
    if (auto valid = detail::validate_command(command); !valid) return std::unexpected(valid.error());
    // Everything the child needs is made before the fork: after it, in a
    // program with threads, only async-signal-safe calls are allowed.
    const std::string exe = command.exe.string();
    std::vector<std::string> args_text;
    args_text.push_back(exe);
    for (const std::string& a : command.args) args_text.push_back(a);
    std::vector<char*> argv;
    for (std::string& a : args_text) argv.push_back(a.data());
    argv.push_back(nullptr);

    std::vector<std::string> env_text;
    for (char** e = environ; e && *e; ++e) {
        const std::string_view entry(*e);
        bool replaced = false;
        for (const auto& [name, value] : command.environment)
            if (entry.size() > name.size() && entry.starts_with(name) && entry[name.size()] == '=') replaced = true;
        if (!replaced) env_text.emplace_back(entry);
    }
    // A name given twice takes its last value, as on Windows (process_win.cpp's map): with both
    // in the block, getenv() found the first, so a later value meant to override an earlier one
    // (prepare_shaders appends its environment after game_command's) didn't, here only.
    for (std::size_t i = 0; i < command.environment.size(); ++i) {
        const auto& [name, value] = command.environment[i];
        const bool later = std::any_of(command.environment.begin() + static_cast<std::ptrdiff_t>(i) + 1, command.environment.end(),
                                       [&](const auto& other) { return other.first == name; });
        if (!later) env_text.push_back(name + "=" + value);
    }
    std::vector<char*> envp;
    for (std::string& e : env_text) envp.push_back(e.data());
    envp.push_back(nullptr);

    // A program that can't be started leaves its logs as they were (the last run's errors are
    // what the player needs then), as on Windows, which empties them only once it has started.
    {
        std::filesystem::path program = command.exe;
        if (program.is_relative() && !command.cwd.empty()) program = command.cwd / program;
        if (access(program.c_str(), X_OK) != 0) {
            const int e = errno;
            return std::unexpected("can't start " + command.exe.filename().string() + ": " + std::strerror(e));
        }
    }
    // A log to be replaced is written as a new file beside it, which takes the log's name only
    // once the program has started: emptied at open, the last run's logs were lost when exec
    // itself failed (a program for another processor, a missing interpreter), which access()
    // doesn't see.
    const int flags = O_WRONLY | O_CREAT | O_CLOEXEC | (command.append ? O_APPEND : O_EXCL);
    static std::atomic<unsigned> g_log_serial{0};
    const auto fresh = [&](const std::filesystem::path& log) {
        if (command.append) return log;
        std::filesystem::path name = log;
        name += ".starting-" + std::to_string(getpid()) + "-" + std::to_string(g_log_serial++);
        return name;
    };
    // stderr named as stdout by another spelling (a link, "./run.log") shares its file: two
    // descriptors with their own offsets wrote over each other.
    bool err_is_out = command.err.empty() || command.err == command.out;
    if (!err_is_out && !command.out.empty()) {
        std::error_code same_ec;
        err_is_out = std::filesystem::equivalent(command.out, command.err, same_ec) && !same_ec;
    }
    const std::filesystem::path out_file = command.out.empty() ? std::filesystem::path() : fresh(command.out);
    const std::filesystem::path err_file = err_is_out ? std::filesystem::path() : fresh(command.err);
    const auto discard_new_logs = [&] {
        if (command.append) return;
        if (!out_file.empty()) unlink(out_file.c_str());
        if (!err_file.empty()) unlink(err_file.c_str());
    };
    // Standard input is /dev/null, never the launcher's own (as on Windows).
    const int in = open("/dev/null", O_RDONLY | O_CLOEXEC);
    if (in < 0) return std::unexpected(std::string("can't open /dev/null: ") + std::strerror(errno));
    const int out = command.out.empty() ? open("/dev/null", O_WRONLY | O_CLOEXEC) : open(out_file.c_str(), flags, 0644);
    if (out < 0) {
        const int e = errno;
        close(in);
        return std::unexpected("can't write " + (command.out.empty() ? std::string("/dev/null") : command.out.string()) + ": " + std::strerror(e));
    }
    int err = out;
    if (!err_is_out) {
        err = open(err_file.c_str(), flags, 0644);
        if (err < 0) {
            const int e = errno;
            close(out);
            close(in);
            if (!command.append && !out_file.empty()) unlink(out_file.c_str());
            return std::unexpected("can't write " + command.err.string() + ": " + std::strerror(e));
        }
    }
    const std::string cwd = command.cwd.string();
    // A pipe that closes on exec: the child writes errno into it if exec fails.
    // It must be close-on-exec from the start: the build's workers start
    // compilers at once, and one forked between another's pipe() and its
    // fcntl() would keep that pipe's write end for its whole compile, so the
    // other's read below would wait for it. Linux makes it so in one call;
    // macOS has no pipe2, so pipe, flags and fork happen under one lock.
    int report[2];
#if defined(__linux__)
    std::unique_lock<std::mutex> fork_lock;
    if (pipe2(report, O_CLOEXEC) != 0) {
        const int e = errno;
        close(in);
        close(out);
        if (err != out) close(err);
        discard_new_logs();
        return std::unexpected(std::string("can't start a program: ") + std::strerror(e));
    }
#else
    std::unique_lock fork_lock(g_fork_mutex);
    if (pipe(report) != 0) {
        const int e = errno;
        close(in);
        close(out);
        if (err != out) close(err);
        discard_new_logs();
        return std::unexpected(std::string("can't start a program: ") + std::strerror(e));
    }
    fcntl(report[0], F_SETFD, FD_CLOEXEC);
    fcntl(report[1], F_SETFD, FD_CLOEXEC);
#endif

    const pid_t parent = getpid();
    const unsigned stops = g_stops.load();
    const pid_t pid = fork();
    if (pid == 0) {
        if (command.build_tool) {
            setpgid(0, 0);
#if defined(__linux__)
            prctl(PR_SET_PDEATHSIG, SIGKILL);  // ends with the launcher
            if (getppid() != parent) _exit(127);
#endif
        }
        if (command.low_priority) setpriority(PRIO_PROCESS, 0, 10);
        dup2(in, 0);
        dup2(out, 1);
        dup2(err, 2);
        // dup2 onto itself (a launcher started with 0, 1 or 2 closed, so open() gave it out)
        // keeps close-on-exec: the program would start without it.
        for (int fd = 0; fd <= 2; ++fd) fcntl(fd, F_SETFD, 0);
        if (!cwd.empty() && chdir(cwd.c_str()) != 0) {
            const int e = errno;
            (void)!write(report[1], &e, sizeof e);
            _exit(127);
        }
        execve(exe.c_str(), argv.data(), envp.data());
        const int e = errno;
        (void)!write(report[1], &e, sizeof e);
        _exit(127);
    }
    (void)parent;
    const int fork_errno = errno;
    if (fork_lock.owns_lock()) fork_lock.unlock();
    close(report[1]);
    close(in);
    close(out);
    if (err != out) close(err);
    if (pid < 0) {
        close(report[0]);
        discard_new_logs();
        return std::unexpected(std::string("can't start a program: ") + std::strerror(fork_errno));
    }
    if (command.build_tool) {
        setpgid(pid, pid);  // as the child does: whichever runs first
        const std::lock_guard lock(g_mutex);
        g_tools.insert(pid);
        if (g_stops.load() != stops) kill(-pid, SIGKILL);  // stopped while it was being started
    }
    int child_errno = 0;
    ssize_t got;
    do got = read(report[0], &child_errno, sizeof child_errno);
    while (got < 0 && errno == EINTR);
    close(report[0]);
    Process p(pid);
    if (got == static_cast<ssize_t>(sizeof child_errno)) {
        p.wait();
        discard_new_logs();  // the last run's logs stay as they were
        return std::unexpected("can't start " + command.exe.filename().string() + ": " + std::strerror(child_errno));
    }
    // Started: its new logs take the old ones' names (it goes on writing to them under the new name).
    if (!command.append) {
        // (A rename refused leaves the new log under its own name rather than lose what it gets.)
        if (!out_file.empty()) (void)std::rename(out_file.c_str(), command.out.c_str());
        if (!err_file.empty()) (void)std::rename(err_file.c_str(), command.err.c_str());
    }
    return p;
}

Process::Process(Process&& other) noexcept : pid_(other.pid_), done_(other.done_), code_(other.code_) { other.pid_ = -1; }

Process& Process::operator=(Process&& other) noexcept {
    if (this != &other) {
        pid_ = other.pid_;
        done_ = other.done_;
        code_ = other.code_;
        other.pid_ = -1;
    }
    return *this;
}

Process::~Process() = default;  // a process still running is left to run (the game, after a relaunch)

namespace {

unsigned long exit_code(int status) {
    if (WIFEXITED(status)) return static_cast<unsigned long>(WEXITSTATUS(status));
    if (WIFSIGNALED(status)) return 128ul + static_cast<unsigned long>(WTERMSIG(status));
    return 255;
}

void forget_tool(int pid) {
    const std::lock_guard lock(g_mutex);
    g_tools.erase(pid);
}

}  // namespace

bool Process::running() {
    if (pid_ < 0 || done_) return false;
    int status = 0;
    pid_t r;
    do r = waitpid(pid_, &status, WNOHANG);
    while (r < 0 && errno == EINTR);  // a signal isn't its end (as wait() has it)
    if (r == 0) return true;
    done_ = true;
    code_ = r == pid_ ? exit_code(status) : 255;
    forget_tool(pid_);
    return false;
}

unsigned long Process::wait() {
    if (pid_ < 0) return 255;
    if (!done_) {
        int status = 0;
        pid_t r;
        do r = waitpid(pid_, &status, 0);
        while (r < 0 && errno == EINTR);
        done_ = true;
        code_ = r == pid_ ? exit_code(status) : 255;
        forget_tool(pid_);
    }
    return code_;
}

void Process::terminate() {
    if (pid_ < 0 || done_) return;
    bool tool = false;
    {
        const std::lock_guard lock(g_mutex);
        tool = g_tools.contains(pid_);
    }
    kill(tool ? -pid_ : pid_, SIGKILL);
}

std::expected<unsigned long, std::string> run(const Command& command) {
    auto p = Process::start(command);
    if (!p) return std::unexpected(p.error());
    return p->wait();
}

void stop_build_tools() {
    const std::lock_guard lock(g_mutex);
    ++g_stops;
    for (const int pid : g_tools) kill(-pid, SIGKILL);
}

}  // namespace qilin::launcher
