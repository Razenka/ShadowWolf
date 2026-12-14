// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ShadowWolfHarvestPlan.h"
namespace ShadowWolf::Gathering {
    // Pure transient model. No engine objects, movement commands, lights or save data.
    struct OrbPoint {
        double x=0,y=0,z=0;
        bool Finite() const noexcept {return std::isfinite(x)&&std::isfinite(y)&&std::isfinite(z);}
        double Distance(OrbPoint p) const noexcept {return std::hypot(x-p.x,y-p.y,z-p.z);}
        OrbPoint Towards(OrbPoint p,double t) const noexcept {
            return {std::lerp(x,p.x,t),std::lerp(y,p.y,t),std::lerp(z,p.z,t)};
        }
    };
    struct OrbTarget {HarvestIdentity identity{};std::uint32_t area=0;OrbPoint origin{},destination{};};
    // Lightweight lifecycle observations, not the complete resource safety check.
    // The engine adapter must supply the actual current context and clear segment.
    struct OrbContext {
        std::uint32_t wolf=0,area=0,reference=0;
        bool eligible=false,segmentClear=false;
    };
    enum class OrbStatus { idle, flying, arrived, cancelled, expired };
    struct OrbFrame {OrbStatus status=OrbStatus::idle;OrbPoint position{};HarvestIdentity arrival{};};
    class OrbFlight {
        OrbTarget target{};
        std::uint64_t started=0,last=0,duration=0;
        bool active=false;
    public:
        // Provisional visual tuning, not approved gameplay values. 70 game units/m.
        static constexpr double speed=560.0,maxRange=2100.0;
        static constexpr std::uint64_t minDuration=250,maxLifetime=8000;
        bool Active() const noexcept {return active;}
        void Cancel() noexcept {*this={};}
        bool Begin(OrbTarget t,std::uint64_t now,double range) noexcept {
            if(active||!t.identity.Valid()||!t.area||!t.origin.Finite()||!t.destination.Finite()||
                !std::isfinite(range)||range<=0||range>maxRange)return false;
            const auto distance=t.origin.Distance(t.destination);
            if(!std::isfinite(distance)||distance>range)return false;
            target=t;started=last=now;
            duration=(std::max)(minDuration,static_cast<std::uint64_t>(std::ceil(distance*1000.0/speed)));
            active=true;return true;
        }
        // Compute proposed position for a read-only segment check; caller must
        // check from previous displayed position to this point before Advance.
        OrbPoint PositionAt(std::uint64_t now) const noexcept {
            if(!active)return {};
            const auto elapsed=now>=started?now-started:0;
            return target.origin.Towards(target.destination,(std::min)(1.0,static_cast<double>(elapsed)/duration));
        }
        OrbFrame Advance(std::uint64_t now,OrbContext context) noexcept {
            if(!active)return {};
            if(now<last||now-started>=maxLifetime){Cancel();return {OrbStatus::expired};}
            if(!context.eligible||!context.segmentClear||context.wolf!=target.identity.wolf||
                context.area!=target.area||context.reference!=target.identity.reference){Cancel();return {OrbStatus::cancelled};}
            last=now;const auto point=PositionAt(now);
            if(now-started<duration)return {OrbStatus::flying,point};
            const auto id=target.identity;Cancel();
            // Exactly one arrival token; not authorization to harvest. Adapter
            // must resolve the identity and perform the single full inspection.
            return {OrbStatus::arrived,point,id};
        }
    };
}
