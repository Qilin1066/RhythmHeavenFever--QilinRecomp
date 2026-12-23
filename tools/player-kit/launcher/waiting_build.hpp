// A build waiting on something outside the launcher (Apple's compiler, on a
// Mac: apple_tools.hpp): what runs when that is ready, and what undoes the
// wait when the player declines it. Portable and free of the UI, so the
// launcher's tests check it on every system.
#pragma once

#include <functional>
#include <utility>

namespace qilin::launcher {

class WaitingBuild {
public:
    // The build waits: `then` when ready, `declined` if the player says not now. A new wait
    // replaces the one before (the same build asking again), whose `declined` isn't run.
    void wait(std::function<void()> then, std::function<void()> declined) {
        then_ = std::move(then);
        declined_ = std::move(declined);
    }
    bool waiting() const { return static_cast<bool>(then_); }
    // Ready: the build goes on (and may wait again from inside `then`).
    void resume() {
        auto then = std::exchange(then_, nullptr);
        declined_ = nullptr;
        if (then) then();
    }
    // Not now: the wait is dropped, and the launcher told, so it isn't left showing a build that
    // will never start (and refusing every other build and Play while it does).
    void decline() {
        then_ = nullptr;
        auto declined = std::exchange(declined_, nullptr);
        if (declined) declined();
    }

private:
    std::function<void()> then_;
    std::function<void()> declined_;
};

}  // namespace qilin::launcher
