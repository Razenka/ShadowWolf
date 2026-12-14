// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
namespace ShadowWolf::Companion {
    enum class CombatEdge { none, entered, ended };
    // Per-session observation. User wait is independent of temporary combat hold.
    class CombatReturn final {
    public:
        void Reset() noexcept { fighting_ = false; pending_ = false; attempts_ = 0; }
        CombatEdge Observe(bool fighting, bool following) noexcept {
            if (!following) Cancel();
            if (fighting == fighting_) return CombatEdge::none;
            fighting_ = fighting;
            Cancel();
            if (fighting) return CombatEdge::entered;
            pending_ = following;
            return CombatEdge::ended;
        }
        bool Pending() const noexcept { return pending_ && !fighting_; }
        bool Fighting() const noexcept { return fighting_; }
        void Cancel() noexcept { pending_ = false; attempts_ = 0; }
        bool Retry() noexcept {
            if (!Pending()) return false;
            if (++attempts_ >= 5) { Cancel(); return false; }
            return true;
        }
    private:
        bool fighting_ = false;
        bool pending_ = false;
        unsigned attempts_ = 0;
    };
}
