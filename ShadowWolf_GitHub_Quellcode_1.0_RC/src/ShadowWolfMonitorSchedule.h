#pragma once
#include <cstdint>
#include <initializer_list>
namespace ShadowWolf::MonitorSchedule {
    enum class Mode { unknown, collecting, following, sprinting, combat, waiting, realm };
    inline constexpr std::uint32_t fallbackMs = 2000;
    constexpr std::uint32_t Interval(Mode mode, bool continuityVerified) noexcept {
        if (!continuityVerified) return fallbackMs;
        switch (mode) {
        case Mode::following:
        case Mode::sprinting: return 5000;
        case Mode::combat: return 10000;
        case Mode::waiting: return 15000;
        case Mode::realm: return 30000;
        default: return fallbackMs;
        }
    }
    constexpr std::uint32_t Remaining(std::uint64_t now, std::uint64_t last, std::uint32_t period, bool known) noexcept {
        if (!known || now < last || now-last >= period) return 1;
        return static_cast<std::uint32_t>(period-(now-last));
    }
    constexpr std::uint32_t Next(Mode mode, bool verified, std::initializer_list<std::uint32_t> deadlines) noexcept {
        auto delay = Interval(mode, verified);
        if (!verified) return delay;
        for (auto d : deadlines) if (d < delay) delay = d ? d : 1;
        // Avoid rapid retries when a deadline is already overdue.
        return delay < 250 ? 250 : delay;
    }
    // Follow still contains sample-count based teleport and collection logic.
    constexpr std::uint32_t FollowSafetyDeadline(Mode mode) noexcept {
        return mode == Mode::following || mode == Mode::sprinting ? fallbackMs : 30000u;
    }
    // Pure eligibility only: parking also requires synchronized wake coverage.
    constexpr bool RealmIdle(Mode mode, bool skipping, bool hungry,
                             double current, double maximum, unsigned regeneration) noexcept {
        return mode == Mode::realm && !skipping &&
            (hungry || regeneration == 0 || current >= maximum);
    }
    constexpr bool CanPark(bool verified, bool idle, std::uint64_t observedWake,
                           std::uint64_t currentWake) noexcept {
        return verified && idle && observedWake == currentWake;
    }
    // Runtime coverage is not established yet. Do not opt in to longer gaps.
    inline constexpr bool continuityVerified = false;
    inline constexpr bool parkingVerified = false;
    inline constexpr bool wakeEventsEnabled = continuityVerified || parkingVerified;
}
