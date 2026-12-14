// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ShadowWolfOrbSession.h"
#include <optional>
#include <utility>
#include <type_traits>

namespace ShadowWolf::Gathering {
    // Game-thread-only glue between an owned launch ticket and the visual session.
    // The verified visual and frame pump must outlive this work slot. No timer,
    // world access or save data here. Never register until providers are audited.
    template<class Ticket> class OrbWork {
        OrbSession session;
        std::optional<Ticket> ticket;
        bool dispatching=false;
    public:
        explicit OrbWork(OrbVisual& visual) noexcept:session(visual){}
        OrbWork(const OrbWork&)=delete;
        OrbWork& operator=(const OrbWork&)=delete;
        bool Busy() const noexcept {return ticket.has_value()||dispatching;}
        void Cancel() noexcept {session.Cancel();ticket.reset();}
        bool Start(Ticket t,std::uint64_t now,double range) noexcept {
            static_assert(std::is_nothrow_move_constructible_v<Ticket>);
            if(Busy())return false;
            ticket.emplace(std::move(t));
            if(!session.Begin(ticket->target,now,range)){Cancel();return false;}
            return true;
        }
        // Observe and final callback execute synchronously on the game thread.
        // The arrival callback must perform the single full source inspection
        // and obtain verified evidence before any native harvest. No retry.
        template<class Observe,class Segment,class Arrival>
        OrbStatus Advance(std::uint64_t now,Gate lifecycle,Observe&& observe,Segment&& segment,Arrival&& arrival) noexcept {
            static_assert(std::is_nothrow_invocable_r_v<OrbObservation,Observe&,const Ticket&>);
            static_assert(std::is_nothrow_invocable_v<Arrival&,const Ticket&,OrbFrame&>);
            if(dispatching||!ticket)return OrbStatus::idle;
            if(!AllowsVisualFlight(lifecycle)){Cancel();return OrbStatus::cancelled;}
            auto frame=session.Tick(now,observe(*ticket),std::forward<Segment>(segment));
            if(frame.status==OrbStatus::flying)return frame.status;
            auto completed=std::move(*ticket);
            ticket.reset();
            if(frame.status==OrbStatus::arrived){
                dispatching=true;
                arrival(completed,frame);
                dispatching=false;
                frame={}; // do not hand out a second arrival token
                return OrbStatus::arrived;
            }
            return frame.status;
        }
    };
}
