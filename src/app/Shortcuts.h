// SPDX-License-Identifier: MIT
// Keyboard shortcuts in the shape VSCode uses them: a single chord such as
// "Ctrl+Shift+V" or a two-step chord such as "Ctrl+K V" (press Ctrl+K, let go,
// then press V). The table is pure logic -- no window, no message loop -- so
// the headless tests can drive it directly.
#pragma once

#include <chrono>
#include <functional>
#include <string>
#include <vector>

namespace jrim {

class ShortcutTable {
public:
    using Action = std::function<void()>;
    using Clock = std::chrono::steady_clock;

    struct Step {
        int vk = 0;
        int modifiers = 0;
    };

    // `text` is either one accelerator ("Ctrl+Shift+V") or a space-separated
    // sequence ("Ctrl+K V"). Returns false when any step fails to parse.
    // `priority` bindings are offered to the host before the focused widget, so
    // e.g. Ctrl+Shift+V opens the preview instead of being read as Ctrl+V paste.
    bool Add(const std::string& text, Action action, bool priority = false);

    // Feeds one key-down. Returns true when the key was consumed: either it
    // started a two-step chord (Pending() becomes true) or it completed one.
    // Matched actions are appended to `fired` in binding order.
    bool OnKeyDown(int vk, int modifiers, Clock::time_point now,
                   std::vector<Action>& fired);

    // Feeds a key-down against the priority bindings only.
    bool OnPriorityKeyDown(int vk, int modifiers, Clock::time_point now,
                           std::vector<Action>& fired);

    bool Pending() const { return pending_.active; }
    bool PendingPriority() const { return pending_.priority; }
    void Cancel() { pending_.active = false; }

    // Drops a pending first step whose second key never arrived. Returns true
    // when a stale pending chord was cleared.
    bool Expire(Clock::time_point now);

    // How long a first step waits for its second key (VSCode's chord timeout is
    // not published; 1.5 s feels the same and never eats a later keystroke).
    void SetTimeout(std::chrono::milliseconds timeout) { timeout_ = timeout; }
    std::chrono::milliseconds Timeout() const { return timeout_; }

private:
    struct Binding {
        Step first;
        bool hasSecond = false;
        Step second;
        bool priority = false;
        Action action;
    };
    struct PendingState {
        bool active = false;
        bool priority = false;
        Step first;
        Clock::time_point at{};
    };

    bool Feed(int vk, int modifiers, Clock::time_point now, std::vector<Action>& fired,
              bool priorityOnly);

    std::vector<Binding> bindings_;
    PendingState pending_;
    std::chrono::milliseconds timeout_{1500};
};

} // namespace jrim
