// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ShadowWolfHarvestPlan.h"
namespace ShadowWolf::Gathering {
    // Transient game-thread reservation. No engine or save mutation.
    // Available energy excludes the hold, but total energy remains unchanged
    // until settlement. One reservation per committed collection. A future
    // runtime owner must protect the hold from competing spends/settings edits.
    class HarvestReservation {
        HarvestIdentity target{};
        HarvestEvidence evidence{};
        double operationCost=0,held=0;
        bool active=false,deferred=false;
        bool ReserveHold(HarvestIdentity id,Gate gate,double total,double cost) noexcept {
            if(active||gate!=Gate::ready||!std::isfinite(total)||total<0||!std::isfinite(cost)||cost<0||cost>total)return false;
            target=id;evidence={};operationCost=cost;held=cost;active=true;return true;
        }
    public:
        bool Active() const noexcept {return active;}
        double Held() const noexcept {return held;}
        double Available(double total) const noexcept {
            return std::isfinite(total)&&total>=0?(std::max)(0.0,total-held):0.0;
        }
        // The selected source has already passed the minimum-weight scan check.
        // Reserve only the fixed operation cost. This does NOT authorize activation.
        bool ReservePending(HarvestIdentity id,Gate gate,double total,double cost) noexcept {
            return id.Valid()&&ReserveHold(id,gate,total,cost);
        }
        bool ReservePendingDeferred(HarvestIdentity id,Gate gate,double total,double cost) noexcept {
            if(!id.ValidDeferred()||!ReserveHold(id,gate,total,cost))return false;
            deferred=true;return true;
        }
        bool Deferred() const noexcept {return active&&deferred;}
        // Only a genuinely verified evidence provider may promote a pending hold.
        bool Authorize(HarvestIdentity id,HarvestEvidence ev,double weight,double capacity,
            float itemWeight,double total) noexcept {
            if(!active||deferred||id!=target||evidence.maxUnits||!std::isfinite(total)||total<held||
                Preflight(id,ev,Gate::ready,weight,capacity,itemWeight,held,operationCost)!=HarvestDecision::ready)return false;
            evidence=ev;return true;
        }
        bool AuthorizeDeferred(HarvestIdentity id,HarvestEvidence ev,double weight,double capacity,float itemWeight,double total) noexcept {
            if(!Deferred()||id!=target||evidence.maxUnits||!id.ValidDeferred()||!ev.receiver||!ev.boundedYield||ev.synchronous||!ev.reachable||!ev.correlatedDeferred||
                !std::isfinite(total)||total<held||!Fits(weight,capacity,itemWeight,ev.maxUnits,held,operationCost))return false;
            evidence=ev;return true;
        }
        bool Authorized() const noexcept {return active&&evidence.receiver&&evidence.boundedYield&&evidence.reachable&&evidence.maxUnits>0&&
            (deferred?(!evidence.synchronous&&evidence.correlatedDeferred):(evidence.synchronous&&!evidence.correlatedDeferred));}
        bool Reserve(HarvestIdentity id,HarvestEvidence ev,Gate gate,double weight,double capacity,
            float itemWeight,double total,double cost) noexcept {
            if(active||Preflight(id,ev,gate,weight,capacity,itemWeight,total,cost)!=HarvestDecision::ready)return false;
            const auto amount=cost;
            if(!std::isfinite(amount))return false;
            target=id;evidence=ev;operationCost=cost;held=amount;active=true;return true;
        }
        // No hunger/combat/range start gates at arrival. Caller must independently
        // verify the committed source, context, cell and fresh inventory capacity.
        bool CanCommit(HarvestIdentity id,double weight,double capacity,float itemWeight,double total) const noexcept {
            return Authorized()&&target==id&&std::isfinite(total)&&total>=held&&
                Fits(weight,capacity,itemWeight,evidence.maxUnits,held,operationCost);
        }
        void Cancel() noexcept {*this={};}
        // Settle exactly once, only following a verified receipt. On rejection
        // leave energy untouched; caller must fault and release rather than retry.
        bool Settle(HarvestIdentity id,unsigned units,double& total) noexcept {
            if(!Authorized()||id!=target||!units||units>evidence.maxUnits||!std::isfinite(total)||total<held)return false;
            const auto cost=operationCost;
            if(!std::isfinite(cost)||cost>held)return false;
            total-=cost;Cancel();return true;
        }
        // A verified receipt is one operation; actual units are tracked separately.
        // Both mutations are non-allocating and must be owned by the same caller.
        bool SettleOperation(HarvestIdentity id,unsigned units,double& total,State& stats) noexcept {
            if(!Settle(id,units,total))return false;
            stats.Add(id.category,units);return true;
        }
    };
}
