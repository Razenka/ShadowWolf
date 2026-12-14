// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cstdint>
namespace ShadowWolf::Gathering {
    // Observe recent interaction, never prevent another actor or mod from acting.
    struct RecentUses {
        static constexpr std::uint64_t duration=8000;
        struct Entry { std::uint32_t id=0; std::uint64_t time=0; };
        std::array<Entry,64> entries{};
        bool saturated=false;
        std::uint64_t saturationTime=0;
        static bool Active(std::uint64_t now,std::uint64_t time) noexcept {
            return now>=time && now-time<duration;
        }
        void Note(std::uint32_t id,std::uint64_t now) noexcept {
            if(!id)return;
            Entry* vacant=nullptr;
            for(auto& e:entries){
                if(e.id==id){e.time=now;return;}
                if(!vacant&&(!e.id||!Active(now,e.time)))vacant=&e;
            }
            if(vacant)*vacant={id,now};
            else {saturated=true;saturationTime=now;}
        }
        bool Blocked(std::uint32_t id,std::uint64_t now) const noexcept {
            if(!id||(saturated&&Active(now,saturationTime)))return true;
            for(const auto& e:entries)if(e.id==id&&Active(now,e.time))return true;
            return false;
        }
    };
    inline bool PlayerTarget(std::uint32_t id,std::uint32_t aimed,std::uint32_t grabbed) noexcept {
        return !id||id==aimed||id==grabbed;
    }
    // Pure confirmation contract for a future bounded natural harvest adapter.
    // No energy or XP until the source, receiver, amount and timing all agree.
    inline bool VerifiedHarvest(unsigned upperBound,int wolfBefore,int wolfAfter,int playerBefore,int playerAfter,
        bool harvestedBefore,bool harvestedAfter,bool sameSource,bool synchronous) noexcept {
        const auto delta=static_cast<std::int64_t>(wolfAfter)-wolfBefore;
        return upperBound>0&&wolfBefore>=0&&wolfAfter>=0&&playerBefore>=0&&playerAfter>=0&&playerBefore==playerAfter&&
            !harvestedBefore&&harvestedAfter&&sameSource&&synchronous&&delta>0&&static_cast<std::uint64_t>(delta)<=upperBound;
    }
}
