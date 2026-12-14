// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ShadowWolfInventory.h"
#include <cstdint>
#include <limits>

namespace ShadowWolf::Gathering {
    // Maximum accepted units under our own weight policy, NOT an assertion
    // about the quantity Skyrim's native activation will produce.
    inline unsigned HarvestDepositLimit(double weight,double capacity,float unitWeight) noexcept {
        constexpr auto max=(std::numeric_limits<std::int32_t>::max)();
        if(Companion::CheckDeposit(weight,unitWeight,1,capacity)!=Companion::DepositDecision::allow)return 0;
        unsigned lo=1,hi=static_cast<unsigned>(max);
        while(lo<hi){
            const unsigned mid=lo+(hi-lo+1)/2;
            if(Companion::CheckDeposit(weight,unitWeight,static_cast<std::int32_t>(mid),capacity)==Companion::DepositDecision::allow)lo=mid;
            else hi=mid-1;
        }
        return lo;
    }
    struct HarvestDepositBudget {
        unsigned limit=0,forwarded=0;
        bool rejected=false,unexpected=false;
        bool Accept(std::int32_t count) noexcept {
            if(rejected||unexpected||count<=0||forwarded>limit||static_cast<unsigned>(count)>limit-forwarded){rejected=true;return false;}
            forwarded+=static_cast<unsigned>(count);return true;
        }
        bool Confirm(std::int64_t received) const noexcept {
            return !rejected&&!unexpected&&forwarded>0&&forwarded<=limit&&received==forwarded;
        }
    };
}
