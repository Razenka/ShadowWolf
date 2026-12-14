// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ShadowWolfOrbFlight.h"
#include <type_traits>
namespace ShadowWolf::Gathering {
    // Renderer contract: only our temporary scene node; no gameplay reference,
    // light, collision, global effect removal or save record. Calls on game thread.
    // Backend must outlive session; Remove must be safe even after partial Spawn.
    struct OrbVisual {
        virtual ~OrbVisual()=default;
        virtual bool Ready() const noexcept=0;
        virtual bool Spawn(OrbPoint) noexcept=0;
        virtual bool Move(OrbPoint) noexcept=0;
        virtual void Remove() noexcept=0;
    };
    struct OrbObservation {
        HarvestIdentity identity{};
        OrbContext context{};
        OrbPoint destination{};
    };
    // Collection rules belong to launch and the final synchronous harvest check.
    // An in-flight visual may finish despite a changed collection setting.
    // No arrival token authorizes activation on its own.
    constexpr bool AllowsVisualFlight(Gate gate) noexcept {
        switch(gate){
        case Gate::ready: case Gate::energy: case Gate::full: case Gate::hungry:
        case Gate::disabled: case Gate::no_category: case Gate::no_range: case Gate::no_speed:
            return true;
        default: return false; // lifecycle, combat, pause, faults and unknown states
        }
    }
    class OrbSession {
        OrbVisual& visual;
        OrbFlight flight;
        OrbTarget target{};
        OrbPoint displayed{};
        bool ownsVisual=false;
    public:
        explicit OrbSession(OrbVisual& v) noexcept:visual(v){}
        OrbSession(const OrbSession&)=delete;
        OrbSession& operator=(const OrbSession&)=delete;
        ~OrbSession(){Cancel();}
        bool Active() const noexcept{return flight.Active();}
        void Cancel() noexcept {
            flight.Cancel();
            if(ownsVisual){ownsVisual=false;visual.Remove();}
            target={};displayed={};
        }
        bool Begin(OrbTarget t,std::uint64_t now,double range) noexcept {
            if(Active()||!visual.Ready()||!flight.Begin(t,now,range))return false;
            target=t;displayed=t.origin;ownsVisual=true;
            if(!visual.Spawn(displayed)){Cancel();return false;}
            return true;
        }
        // Only a cheap lifecycle status from existing events/state, not a new
        // collection Check or inventory query per frame. Deferred gates are
        // evaluated by the single full harvest inspection on arrival.
        template<class ClearSegment>
        OrbFrame TickWhenReady(Gate gate,std::uint64_t now,OrbObservation o,ClearSegment&& clear) noexcept {
            if(!Active())return {};
            if(!AllowsVisualFlight(gate)){Cancel();return {OrbStatus::cancelled};}
            return Tick(now,o,static_cast<ClearSegment&&>(clear));
        }
        // Observe only identity/lifecycle/position; not the complete resource check.
        // A real segment test is required, not the player's line of sight alone.
        template<class ClearSegment>
        OrbFrame Tick(std::uint64_t now,OrbObservation o,ClearSegment&& clear) noexcept {
            static_assert(std::is_nothrow_invocable_r_v<bool,ClearSegment&,OrbPoint,OrbPoint>);
            if(!Active())return {};
            if(!visual.Ready()||o.identity!=target.identity||!o.destination.Finite()||
                o.destination.Distance(target.destination)>1.0||!o.context.eligible||
                o.context.wolf!=target.identity.wolf||o.context.area!=target.area||
                o.context.reference!=target.identity.reference){Cancel();return {OrbStatus::cancelled};}
            const auto next=flight.PositionAt(now);
            // Caller must supply a verified engine segment test; false/unknown aborts.
            o.context.segmentClear=clear(displayed,next);
            auto frame=flight.Advance(now,o.context);
            if(frame.status==OrbStatus::flying||frame.status==OrbStatus::arrived){
                if(!visual.Move(frame.position)){Cancel();return {OrbStatus::cancelled};}
                displayed=frame.position;
            }
            if(frame.status!=OrbStatus::flying)Cancel();
            // Arrival is only a single-use notification, never harvest authorization.
            return frame;
        }
    };
}
