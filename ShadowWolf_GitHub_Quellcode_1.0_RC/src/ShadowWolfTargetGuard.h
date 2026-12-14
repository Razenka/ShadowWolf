// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ShadowWolfHarvestPlan.h"
namespace ShadowWolf::Gathering {
    // Full inspection result and live context used by the read-only scanner.
    // Flight lifecycle is separate (ShadowWolfOrbFlight.h).
    struct TargetSample {
        HarvestIdentity identity{};
        std::uint32_t area=0;
        double distance=0;
        Gate gate=Gate::unsafe;
        bool safe=false;
        bool Valid() const noexcept {
            return identity.Valid()&&area&&std::isfinite(distance)&&distance>=0&&gate==Gate::ready&&safe;
        }
    };
    struct LiveGatherContext {
        Settings settings{};
        Gate gate=Gate::unsafe;
        std::uint32_t area=0;
        double weight=0,capacity=0,energy=0,unitCost=0;
        double baseRange=kMinCollectionRange;
    };
}
