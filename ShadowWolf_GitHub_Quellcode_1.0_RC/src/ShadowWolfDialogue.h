// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
namespace ShadowWolf::Companion {
    // Times are monotonic milliseconds. The caller serializes access.
    struct DialogueHandoff {
        enum class Decision { idle, wait, open, expired, cancelled };
        static constexpr std::uint64_t kRecentCloseMs = 2500;
        static constexpr std::uint64_t kTimeoutMs = 6000;
        static constexpr std::uint64_t kSettleMs = 150;
        std::uint32_t target = 0;
        bool dialogue = false, closed = false, used = false, pending = false;
        std::uint64_t closedAt = 0, deadline = 0;
        void Reset(std::uint32_t ref = 0) noexcept { *this = {}; target = ref; }
        void Menu(bool opening, std::uint64_t now) noexcept {
            if (opening) {
                pending = false; dialogue = true; closed = false; used = false;
            } else if (dialogue) {
                dialogue = false; closed = true; closedAt = now;
            }
        }
        void Cancel() noexcept { pending = false; used = true; }
        bool Request(std::uint32_t sender, std::uint64_t now) noexcept {
            if (!target || sender != target || used || pending ||
                (!dialogue && (!closed || now < closedAt || now - closedAt > kRecentCloseMs))) return false;
            pending = used = true; deadline = now + kTimeoutMs; return true;
        }
        Decision Check(std::uint64_t now, bool menuOpen, bool otherMenu, bool paused) noexcept {
            if (!pending) return Decision::idle;
            if (now >= deadline) { Cancel(); return Decision::expired; }
            if (otherMenu) { Cancel(); return Decision::cancelled; }
            if (dialogue || menuOpen || !closed || paused || now < closedAt || now - closedAt < kSettleMs)
                return Decision::wait;
            pending = false;
            return Decision::open;
        }
    };
}
