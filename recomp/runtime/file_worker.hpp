// Files written while the game plays, on a thread of their own.
//
// The settings a key or the menu changed, an F9 capture or an F12 screenshot are each made durable
// with a sync (10-150 ms on a hard disk, more on a busy one or a network folder; a capture is
// megabytes on top), and the thread that wrote them reads input and presents the picture: the game
// stopped for it. A FileWorker runs those writes in the order they are posted, one at a time.
//
// - A job returns what the player is to be told ("" for nothing): take_notes() hands those to the
//   thread that shows them, so a failed write is still seen.
// - A job posted with a slot replaces a job of the same slot that hasn't begun: of several settings
//   saves in a row only the newest is written, and an older copy is never written after it.
// - wait() returns once every job posted before it has run (at exit, before a restart, and in the
//   fatal handlers, so nothing asked for is lost).
// - With no thread to be had (std::system_error), a job runs on the caller's thread, as before.
// Header only: the settings code and its tests use it without another library.
#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <exception>
#include <functional>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace qilin::host {

class FileWorker {
public:
    using Job = std::function<std::string()>;
    static constexpr int kNoSlot = -1;
    static constexpr std::size_t kNotesKept = 16;  // (with nobody taking them, the oldest go)

    FileWorker() = default;
    FileWorker(const FileWorker&) = delete;
    FileWorker& operator=(const FileWorker&) = delete;
    // Runs what is left, then joins.
    ~FileWorker() {
        {
            const std::lock_guard hold(mutex_);
            stop_ = true;
        }
        wake_.notify_all();
        if (thread_.joinable()) thread_.join();
    }

    void post(Job job, int slot = kNoSlot) {
        if (!job) return;
        {
            const std::lock_guard hold(mutex_);
            if (slot != kNoSlot)
                for (Entry& queued : jobs_)
                    if (queued.slot == slot) {
                        queued.job = std::move(job);
                        return;
                    }
            if (!thread_.joinable()) {
                try {
                    thread_ = std::thread([this] { run(); });
                    thread_id_ = thread_.get_id();
                } catch (const std::system_error&) {
                    thread_ = std::thread();
                }
            }
            if (thread_.joinable()) {
                jobs_.push_back(Entry{std::move(job), slot});
                under_way_.fetch_add(1);
                job = nullptr;
            }
        }
        if (!job) {
            wake_.notify_one();
            return;
        }
        note(run_job(job));  // (no thread: here)
    }

    // True once every job posted before has run; false if `limit` passed first, or when called
    // from a job (which would wait for itself).
    bool wait(std::chrono::milliseconds limit = std::chrono::milliseconds(3'600'000)) {
        std::unique_lock hold(mutex_);
        if (thread_.joinable() && std::this_thread::get_id() == thread_id_) return false;
        return idle_.wait_for(hold, limit, [this] { return jobs_.empty() && !busy_; });
    }

    // wait() for a crash's handler: whatever the crash left locked, it takes no lock and ends at
    // `limit`. True if nothing is left to run. (On this worker's own thread, which crashed in a
    // job, at once: the jobs behind it can't run any more.)
    bool settle(std::chrono::milliseconds limit) const {
        const auto from = std::chrono::steady_clock::now();
        while (under_way_.load() != 0) {
            if (runner_.load() == std::this_thread::get_id() || std::chrono::steady_clock::now() - from >= limit) return false;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return true;
    }

    // What the jobs that ran since the last call had to say, oldest first.
    std::vector<std::string> take_notes() {
        const std::lock_guard hold(mutex_);
        return std::exchange(notes_, {});
    }

    bool idle() const {
        const std::lock_guard hold(mutex_);
        return jobs_.empty() && !busy_;
    }

private:
    struct Entry {
        Job job;
        int slot = kNoSlot;
    };

    static std::string run_job(const Job& job) {
        try {
            return job();
        } catch (const std::exception& e) {
            return std::string("A file couldn't be written: ") + e.what();
        } catch (...) {
            return "A file couldn't be written.";
        }
    }

    void note(std::string text) {
        if (text.empty()) return;
        const std::lock_guard hold(mutex_);
        if (notes_.size() >= kNotesKept) notes_.erase(notes_.begin());
        notes_.push_back(std::move(text));
    }

    void run() {
        runner_ = std::this_thread::get_id();
        std::unique_lock hold(mutex_);
        for (;;) {
            wake_.wait(hold, [this] { return !jobs_.empty() || stop_; });
            if (jobs_.empty()) return;  // stopping, with nothing left to run
            Job job = std::move(jobs_.front().job);
            jobs_.pop_front();
            busy_ = true;
            hold.unlock();
            std::string said = run_job(job);
            job = nullptr;  // (what it holds let go of off the lock too)
            under_way_.fetch_sub(1);
            hold.lock();
            if (!said.empty()) {
                if (notes_.size() >= kNotesKept) notes_.erase(notes_.begin());
                notes_.push_back(std::move(said));
            }
            busy_ = false;
            if (jobs_.empty()) idle_.notify_all();
        }
    }

    mutable std::mutex mutex_;
    std::condition_variable wake_, idle_;
    std::deque<Entry> jobs_;
    std::vector<std::string> notes_;
    bool busy_ = false, stop_ = false;
    std::thread thread_;
    std::thread::id thread_id_;
    std::atomic<unsigned> under_way_{0};  // jobs posted and not yet run (settle)
    std::atomic<std::thread::id> runner_{};
};

// The program's one. Made at its first use and never destroyed: the program ends by std::_Exit, and a
// condition variable torn down by static destructors under a thread still waiting on it hangs glibc.
inline FileWorker& file_writes() {
    static FileWorker* const worker = new FileWorker;
    return *worker;
}

// The slot the settings file's saves share (newest wins).
inline constexpr int kSettingsFileSlot = 1;
// The renderer's pipeline cache and keys (one save waiting at most: it writes whatever is new then).
inline constexpr int kPipelinesSlot = 2;

}  // namespace qilin::host
