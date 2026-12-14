// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cmath>
#include <cstdint>
namespace ShadowWolf::Gathering {
    // Game-thread cache, invalidated by the existing wolf inventory event sink.
    // Periodic refresh also covers missing/delayed events, no additional timer.
    class ScanWeight {
    public:
        static constexpr std::uint64_t kMaxAgeMs=30000;
        static constexpr bool RequireFresh(bool collectDue,bool eventsRegistered) noexcept {
            return collectDue||!eventsRegistered;
        }
        void Reset() noexcept { valid_=false; }
        template<class ReadWeight>
        double Read(std::uint64_t now,std::uint32_t owner,std::uint64_t revision,bool force,ReadWeight&& read){
            if(force||!valid_||owner!=owner_||revision!=revision_||now<last_||now-last_>=kMaxAgeMs){
                weight_=read(); owner_=owner; revision_=revision; last_=now;valid_=true;
            }
            return weight_;
        }
        bool SampledNow(std::uint64_t now,std::uint32_t owner,std::uint64_t revision) const noexcept {
            return valid_&&now==last_&&owner==owner_&&revision==revision_;
        }
    private:
        bool valid_=false;
        std::uint32_t owner_=0;
        std::uint64_t revision_=0,last_=0;
        double weight_=-1;
    };
}
