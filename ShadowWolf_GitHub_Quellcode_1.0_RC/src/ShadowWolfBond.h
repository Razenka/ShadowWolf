// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <algorithm>
#include <cstdint>
namespace ShadowWolf::Bond {
    // PCHIP interpolated level thresholds, rounded to the nearest whole XP.
    // One XP per active real second; level 1 begins at zero.
    inline constexpr std::array<std::uint32_t,100> kThresholds = {
        0, 64, 174, 326, 513, 730, 973, 1236, 1513, 1800,
        2125, 2516, 2967, 3470, 4018, 4605, 5224, 5867, 6528, 7200,
        7904, 8664, 9475, 10332, 11231, 12168, 13138, 14136, 15158, 16200,
        17260, 18345, 19462, 20619, 21823, 23081, 24400, 25788, 27253, 28800,
        30461, 32254, 34172, 36207, 38349, 40592, 42927, 45345, 47839, 50400,
        53073, 55902, 58876, 61983, 65211, 68551, 71991, 75520, 79127, 82800,
        86553, 90412, 94384, 98476, 102698, 107055, 111556, 116209, 121021, 126000,
        131207, 136683, 142403, 148342, 154476, 160779, 167228, 173798, 180463, 187200,
        194030, 200999, 208115, 215387, 222824, 230435, 238230, 246216, 254403, 262800,
        271439, 280339, 289494, 298894, 308531, 318398, 328487, 338789, 349296, 360000
    };
    inline constexpr std::uint64_t kMaxMs = 360000000; // XP cap
    inline constexpr std::uint64_t kMaxActiveMs = 9007199254740991ULL; // exact integer in JS
    inline constexpr std::uint64_t kMaxSampleGapMs = 3000;
    struct Snapshot {
        std::uint64_t milliseconds = 0;
        std::uint32_t level = 1;
        std::uint32_t xp = 0;
        std::uint32_t levelXP = 0;
        std::uint32_t nextXP = 0;
    };
    constexpr Snapshot Describe(std::uint64_t ms) noexcept {
        Snapshot result{};
        result.milliseconds = ms;
        result.xp = static_cast<std::uint32_t>((ms > kMaxMs ? kMaxMs : ms) / 1000);
        result.level = static_cast<std::uint32_t>(std::upper_bound(kThresholds.begin(), kThresholds.end(), result.xp) - kThresholds.begin());
        result.levelXP = kThresholds[result.level - 1];
        result.nextXP = result.level < 100 ? kThresholds[result.level] : result.levelXP;
        return result;
    }
    struct Clock {
        std::uint64_t total = 0, last = 0;
        bool sampled = false;
        void Interrupt() noexcept { sampled = false; }
        void Restore(std::uint64_t ms) noexcept { total = ms <= kMaxActiveMs ? ms : 0; Interrupt(); }
        void Observe(std::uint64_t now, bool eligible, std::uint64_t permittedGapMs = kMaxSampleGapMs) noexcept {
            if (!eligible) { Interrupt(); return; }
            if (sampled && now >= last && now - last <= permittedGapMs) {
                const auto delta = now - last;
                total += delta < kMaxActiveMs - total ? delta : kMaxActiveMs - total;
            }
            last = now;
            sampled = true;
        }
    };
}
