// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
namespace ShadowWolf::Companion {
    enum class TeleportReason { none, differentArea, distance, travelJump, blocked };
    // Pure decision logic. Called only on eligible game-thread samples (2 s).
    // 70 game units per metre, consistent with the existing follow prototype.
    class TeleportState final {
    public:
        static constexpr float kFar = 21000.0f;
        static constexpr float kFollow = 700.0f;
        static constexpr float kJump = 3500.0f;
        static constexpr float kMotion = 70.0f;
        void Reset() noexcept { *this = {}; }
        void Interrupt() noexcept { stalled_ = 0; stalledMs_ = 0; sampleKnown_ = false; }
        void MarkLoading() noexcept { loading_ = true; Interrupt(); }
        void Attempted(std::uint64_t now) noexcept { cooldownStart_ = now; cooling_ = true; Interrupt(); travelPending_ = false; loading_ = false; }
        void Defer(std::uint64_t now) noexcept { cooldownStart_ = now; cooling_ = true; }
        TeleportReason Observe(bool sameArea, float distance, bool havePrevious,
            float playerMotion, float wolfMotion, std::uint64_t now) noexcept {
            // Preserve the original five suppressed 2-second observations.
            if (cooling_ && now < cooldownStart_) cooldownStart_ = now;
            if (cooling_ && now - cooldownStart_ > 10000) cooling_ = false;
            const auto gap = sampleKnown_ && now >= lastSample_ ? now - lastSample_ : 0;
            const bool continuous = sampleKnown_ && gap > 0 && gap <= 3000;
            lastSample_ = now;
            sampleKnown_ = true;
            const bool travel = loading_ || (havePrevious && playerMotion >= kJump);
            loading_ = false;
            if (sameArea && distance <= kFollow) {
                stalled_ = 0; stalledMs_ = 0; travelPending_ = false;
                return TeleportReason::none;
            }
            if (travel) travelPending_ = true;
            if (sameArea && havePrevious && wolfMotion < kMotion) {
                if (!continuous) { stalled_ = 1; stalledMs_ = 0; }
                else {
                    if (stalled_ < 6) ++stalled_;
                    if (stalledMs_ < 10000) stalledMs_ += gap;
                }
            } else { stalled_ = 0; stalledMs_ = 0; }
            if (cooling_) return TeleportReason::none;
            if (!sameArea) return TeleportReason::differentArea;
            if (distance >= kFar) return TeleportReason::distance;
            if (travelPending_) return TeleportReason::travelJump;
            if (stalled_ >= 6 && stalledMs_ >= 10000) return TeleportReason::blocked;
            return TeleportReason::none;
        }
    private:
        unsigned stalled_ = 0;
        std::uint64_t stalledMs_ = 0, lastSample_ = 0;
        bool sampleKnown_ = false;
        std::uint64_t cooldownStart_ = 0;
        bool cooling_ = false;
        bool loading_ = false;
        bool travelPending_ = false;
    };
}
