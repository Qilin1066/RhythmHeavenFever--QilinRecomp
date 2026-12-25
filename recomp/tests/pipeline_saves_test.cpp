// The pipelines' save bookkeeping (pipeline_saves.hpp): what a save writes, what stays new after a
// failed one, and that a pipeline made while a save is writing neither waits for it nor is lost.
#include "pipeline_saves.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <future>
#include <thread>
#include <vector>

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++failures;
}
}  // namespace

int main() {
    using Saves = qilin::rt::gx::PipelineSaves<int>;
    {
        Saves s;
        s.load({1, 2});
        Saves::Taken t;
        check(!s.dirty() && !s.take(t), "the keys read at start aren't new");
        s.made(2);
        check(s.dirty() && s.take(t) && !t.keys && t.cache, "a pipeline of a known key: only the cache is written");
        s.made(3);
        check(s.take(t) && t.keys && t.cache && t.list == std::vector<int>{1, 2, 3}, "a new key: the whole list and the cache");
        check(!s.dirty() && !s.take(t), "taken: nothing new until another is made");
        s.made(4);
        check(s.take(t), "a fourth");
        s.written(t, false, true);
        Saves::Taken again;
        check(s.take(again) && again.keys && !again.cache && again.list.size() == 4, "a list that failed to be written is written next time, not the cache");
        s.written(again, true, true);
        check(!s.dirty(), "written: nothing new");
        check(s.known() == std::vector<int>{1, 2, 3, 4}, "every key kept, in the order made");
    }
    {
        // A save on another thread, slow to write (a hard disk's sync): the game's thread makes a
        // pipeline meanwhile without waiting for it, and the next save writes that one.
        Saves s;
        s.made(10);
        std::promise<void> taken, finish;
        std::future<void> finished = finish.get_future();
        std::atomic<bool> writing{false};
        std::thread saver([&] {
            Saves::Taken t;
            const bool any = s.take(t);
            writing = true;
            taken.set_value();
            finished.wait();  // the files being written
            s.written(t, any, any);
            writing = false;
        });
        taken.get_future().wait();
        const auto before = std::chrono::steady_clock::now();
        s.made(11);
        const bool quick = std::chrono::steady_clock::now() - before < std::chrono::milliseconds(500);
        check(quick && writing, "a pipeline made during a save's write doesn't wait for it");
        finish.set_value();
        saver.join();
        Saves::Taken t;
        check(s.take(t) && t.keys && t.list == std::vector<int>{10, 11}, "and the next save writes it");
    }
    {
        qilin::rt::gx::FileHolds file;
        check(!file.same("") && !file.same("driver's bytes"), "a file not read yet: anything is written");
        file.set("driver's bytes");
        check(file.same("driver's bytes") && !file.same("driver's bytes and more"), "the same bytes aren't written again, others are");
        file.forget();
        check(!file.same("driver's bytes"), "a damaged file is written over");
    }
    return failures ? 1 : 0;
}
