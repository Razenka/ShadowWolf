// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <atomic>
#include <array>
#include <cstdint>
#include <cmath>
#include <mutex>
#include <limits>
#include "ShadowWolfInventory.h"
namespace ShadowWolf::FlightOwner {
    // Development test, not a release. Both paths use the same main owner.
    inline constexpr bool enableVisual=true, enableHarvest=true;
    static_assert(!enableHarvest||enableVisual);
    using ID=std::uint32_t;
    using Position=std::array<double,3>;
    inline bool Near(Position a,Position b,double max) noexcept {
        return std::isfinite(max)&&max>=0&&std::isfinite(a[0])&&std::isfinite(a[1])&&std::isfinite(a[2])&&
            std::isfinite(b[0])&&std::isfinite(b[1])&&std::isfinite(b[2])&&std::hypot(a[0]-b[0],a[1]-b[1],a[2]-b[2])<=max;
    }
    // No engine pointers or references to stack-owned scan context cross threads.
    struct Launch {
        ID base=0,produce=0,area=0,wolfCell=0,playerCell=0,sourceParent=0;
        unsigned category=0,mask=0,range=0,speed=0;
        Position wolf{},player{},source{};
        bool Valid() const noexcept {
            return base&&(category>=3?!produce:produce!=0)&&area&&wolfCell&&playerCell&&sourceParent&&category<5&&
                (mask&(1u<<category))&&!(mask&~31u)&&range&&range<=500&&speed&&speed<=500&&
                Near(wolf,wolf,0)&&Near(player,player,0)&&Near(source,source,0);
        }
        bool SameSettings(unsigned m,unsigned r,unsigned s) const noexcept {return mask==m&&range==r&&speed==s;}
        bool SameContext(ID a,ID w,ID pl,ID sp,Position wp,Position pp,Position sr) const noexcept {
            // Delayed handoffs are not permission to harvest after a respawn/teleport.
            // A fresh route uses current positions, not the old scan's origin.
            return Valid()&&area==a&&wolfCell==w&&playerCell==pl&&sourceParent==sp&&Near(wolf,wp,140)&&Near(player,pp,140)&&Near(source,sr,category>=3?140.0:2.0);
        }
    };
    // A small local suppression table, not a permanent resource exclusion.
    // Only completed, valid blocked plans are remembered; no engine calls or
    // additional scans. Changed context/settings/epoch or movement permits retry.
    class BlockedRoutes {
        struct Entry { ID ref=0; std::uint64_t epoch=0,until=0; Launch launch{}; bool movingRefusal=false; float unitWeight=0; std::int32_t units=0; };
        std::array<Entry,4> entries{};
        std::mutex mutex;
        unsigned next=0;
    public:
        void Remember(ID ref,std::uint64_t epoch,std::uint64_t now,const Launch& launch) noexcept {
            if(!ref||!epoch||!launch.Valid()||now>(std::numeric_limits<std::uint64_t>::max)()-120000)return;
            std::unique_lock lock(mutex,std::try_to_lock);if(!lock)return;
            for(auto& e:entries)if(e.ref==ref){e={ref,epoch,now+120000,launch};return;}
            entries[next]={ref,epoch,now+120000,launch};next=(next+1)%entries.size();
        }
        // Briefly defer a moving target refused before activation. Unlike a blocked
        // geometric route, its movement alone must not immediately invalidate this.
        void RememberMovingRefusal(ID ref,std::uint64_t epoch,std::uint64_t now,const Launch& launch) noexcept {
            if(!ref||!epoch||!launch.Valid()||launch.category<3||now>(std::numeric_limits<std::uint64_t>::max)()-30000)return;
            std::unique_lock lock(mutex,std::try_to_lock);if(!lock)return;
            for(auto& e:entries)if(e.ref==ref){e={ref,epoch,now+30000,launch,true};return;}
            entries[next]={ref,epoch,now+30000,launch,true};next=(next+1)%entries.size();
        }
        // Only a freshly inspected, overweight moving yield is remembered.
        // This is a selection hint, never permission to activate. Re-evaluate
        // against the current scan's weight/capacity; movement alone is irrelevant.
        void RememberOverweight(ID ref,std::uint64_t epoch,std::uint64_t now,const Launch& launch,
            double weight,double capacity,float unitWeight,std::int32_t units) noexcept {
            if(!ref||!epoch||!launch.Valid()||launch.category<3||now>(std::numeric_limits<std::uint64_t>::max)()-120000||
                Companion::CheckDeposit(weight,unitWeight,units,capacity)!=Companion::DepositDecision::overweight)return;
            std::unique_lock lock(mutex,std::try_to_lock);if(!lock)return;
            const Entry entry{ref,epoch,now+120000,launch,true,unitWeight,units};
            for(auto& e:entries)if(e.ref==ref){e=entry;return;}
            entries[next]=entry;next=(next+1)%entries.size();
        }
        bool Contains(ID ref,std::uint64_t epoch,std::uint64_t now,const Launch& launch,
            double weight=-1,double capacity=-1) noexcept {
            if(!ref||!launch.Valid())return false;
            std::unique_lock lock(mutex,std::try_to_lock);if(!lock)return false;
            for(const auto& e:entries)if(e.ref==ref&&e.epoch==epoch&&now<e.until&&
                e.launch.base==launch.base&&e.launch.produce==launch.produce&&e.launch.category==launch.category&&
                e.launch.SameSettings(launch.mask,launch.range,launch.speed)&&
                (!e.units||Companion::CheckDeposit(weight,e.unitWeight,e.units,capacity)==Companion::DepositDecision::overweight)&&
                (e.movingRefusal?(e.launch.area==launch.area&&e.launch.wolfCell==launch.wolfCell&&e.launch.playerCell==launch.playerCell&&e.launch.sourceParent==launch.sourceParent):
                e.launch.SameContext(launch.area,launch.wolfCell,launch.playerCell,launch.sourceParent,launch.wolf,launch.player,launch.source)))return true;
            return false;
        }
    };
    inline BlockedRoutes blockedRoutes;
    // Exclusive owner for actual renderer/reservation state. No waiting, no mutex
    // held across engine calls, no cleanup from a reentrant callback.
    class Gate {
        std::atomic_flag occupied=ATOMIC_FLAG_INIT;
    public:
        bool Enter(bool mainThread) noexcept {return mainThread&&!occupied.test_and_set(std::memory_order_acquire);}
        void Leave() noexcept {occupied.clear(std::memory_order_release);}
    };
    class Lease {
        Gate* owner;
    public:
        Lease(Gate& gate,bool mainThread) noexcept:owner(gate.Enter(mainThread)?&gate:nullptr){}
        Lease(const Lease&)=delete;Lease& operator=(const Lease&)=delete;
        ~Lease(){if(owner)owner->Leave();}
        explicit operator bool() const noexcept{return owner!=nullptr;}
    };
    inline constexpr bool BoundaryUnverified(bool work,bool running,bool cleanup,bool stale) noexcept {return work||running||cleanup||stale;}
    inline constexpr unsigned frameMs=50;
    inline constexpr bool FrameDue(std::uint64_t now,std::uint64_t last) noexcept {return now>=last&&now-last>=frameMs;}
    inline bool TravelContinuous(Position previous,Position current) noexcept {return Near(previous,current,700);}
    // Wolf crossing may only occur after visual ownership has begun. The
    // launch cell remains the fixed identity, not a mutable authorization.
    inline bool WolfCellAllowed(ID launch,ID current,bool activeStaticPlant,bool sameAttachedExteriorWorld) noexcept {
        return launch&&current&&(launch==current||(activeStaticPlant&&sameAttachedExteriorWorld));
    }
    inline bool VisualOwnerCellAllowed(ID launch,ID current,ID other,bool activeStaticPlant,bool sameAttachedExteriorWorld) noexcept {
        return launch&&current&&(current==launch||(activeStaticPlant&&sameAttachedExteriorWorld&&other&&current==other));
    }
    inline bool PlayerCellAllowed(ID launch,ID current,bool staticPlant,bool attachedExteriorSameArea) noexcept {
        return launch&&current&&(launch==current||(staticPlant&&attachedExteriorSameArea));
    }
}
