// SPDX-License-Identifier: MIT
#include "Shortcuts.h"

#include <algorithm>
#include <cctype>
#include <string_view>

#include "Core.h"

namespace jrim {
namespace {

std::vector<std::string> Steps(std::string_view text) {
    std::vector<std::string> out;
    size_t from = 0;
    while (from <= text.size()) {
        const size_t space = text.find_first_of(" \t", from);
        const std::string_view step = text.substr(
            from, space == std::string_view::npos ? std::string_view::npos : space - from);
        if (!step.empty()) out.emplace_back(step);
        if (space == std::string_view::npos) break;
        from = space + 1;
    }
    return out;
}

bool SameStep(const ShortcutTable::Step& a, int vk, int modifiers) {
    return a.vk == vk && a.modifiers == modifiers;
}

} // namespace

bool ShortcutTable::Add(const std::string& text, Action action, bool priority) {
    const auto parts = Steps(text);
    if (parts.empty() || parts.size() > 2) return false;
    Binding b;
    if (!wui::ParseAccelerator(parts[0], b.first.vk, b.first.modifiers) || b.first.vk == 0) {
        return false;
    }
    if (parts.size() == 2) {
        if (!wui::ParseAccelerator(parts[1], b.second.vk, b.second.modifiers) ||
            b.second.vk == 0) {
            return false;
        }
        b.hasSecond = true;
    }
    b.priority = priority;
    b.action = std::move(action);
    bindings_.push_back(std::move(b));
    return true;
}

bool ShortcutTable::OnKeyDown(int vk, int modifiers, Clock::time_point now,
                              std::vector<Action>& fired) {
    return Feed(vk, modifiers, now, fired, false);
}

bool ShortcutTable::OnPriorityKeyDown(int vk, int modifiers, Clock::time_point now,
                                      std::vector<Action>& fired) {
    return Feed(vk, modifiers, now, fired, true);
}

bool ShortcutTable::Feed(int vk, int modifiers, Clock::time_point now,
                         std::vector<Action>& fired, bool priorityOnly) {
    if (pending_.active && now - pending_.at > timeout_) pending_.active = false;
    if (pending_.active && pending_.priority == priorityOnly) {
        if (vk == wui::KeyEscape) {
            pending_.active = false;
            return true; // Esc cancels the chord instead of reaching the widget
        }
        // The second key of a chord arrives after Ctrl+K was released, so Ctrl
        // is deliberately ignored on this step ("Ctrl+K V" and "Ctrl+K Ctrl+V"
        // both work). Shift and Alt still have to match exactly.
        const int mask = ~wui::ModCtrl;
        bool firedChord = false;
        for (const auto& b : bindings_) {
            if (!b.hasSecond || b.priority != priorityOnly) continue;
            if (!SameStep(b.first, pending_.first.vk, pending_.first.modifiers)) continue;
            if (b.second.vk != vk ||
                (b.second.modifiers & mask) != (modifiers & mask)) {
                continue;
            }
            fired.push_back(b.action);
            firedChord = true;
        }
        pending_.active = false;
        if (firedChord) return true;
        // A different key abandons the prefix and is offered to the widgets.
    }

    // Complete bindings win over a new chord prefix when the same key matches
    // both (a one-step Ctrl+K binding, for instance).
    for (const auto& b : bindings_) {
        if (b.priority != priorityOnly || b.hasSecond) continue;
        if (SameStep(b.first, vk, modifiers)) {
            fired.push_back(b.action);
            return true;
        }
    }
    for (const auto& b : bindings_) {
        if (b.priority != priorityOnly || !b.hasSecond) continue;
        if (SameStep(b.first, vk, modifiers)) {
            pending_ = {true, priorityOnly, b.first, now};
            return true;
        }
    }
    return false;
}

bool ShortcutTable::Expire(Clock::time_point now) {
    if (pending_.active && now - pending_.at > timeout_) {
        pending_.active = false;
        return true;
    }
    return false;
}

} // namespace jrim
