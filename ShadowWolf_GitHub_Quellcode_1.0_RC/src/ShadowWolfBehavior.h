// SPDX-License-Identifier: GPL-3.0-or-later
// ShadowWolf | Project lead: Razenka | AI-assisted development.
#pragma once
#include "ShadowWolfCompanion.h"

namespace ShadowWolf::Companion {
    // Intent, not proof of AI movement. Native follow and hold-position behavior are selected by the ESP.
    enum class Mode { unknown, shadowRealm, follow, wait };

    // Per-world transient state. Presence is always observed from our own actor.
    // No engine pointers, follower factions, global follower counters or timers.
    class BehaviorState final {
    public:
        void Reset() noexcept { mode_ = Mode::unknown; }
        Mode GetMode() const noexcept { return mode_; }
        bool Observe(State presence) noexcept {
            const auto previous = mode_;
            switch (presence) {
            case State::unknown: mode_ = Mode::unknown; break;
            case State::realm: mode_ = Mode::shadowRealm; break;
            case State::present: mode_ = Mode::follow; break;
            case State::waiting: mode_ = Mode::wait; break;
            }
            return mode_ != previous;
        }
        // Reserved for the future independent follow/wait switch. Does not move the actor.
        bool SetActiveIntent(Mode requested) noexcept {
            if ((mode_ != Mode::follow && mode_ != Mode::wait) ||
                (requested != Mode::follow && requested != Mode::wait)) return false;
            mode_ = requested;
            return true;
        }
    private:
        Mode mode_ = Mode::unknown;
    };
}
