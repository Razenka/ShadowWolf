// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ShadowWolfHarvestReservation.h"
#include "ShadowWolfHarvestExecution.h"
#include "ShadowWolfOrbFlight.h"
#include <utility>
#include <limits>
namespace ShadowWolf::Gathering {
    inline bool ReceiptWindowAlive(std::uint64_t now,std::uint64_t start,std::uint64_t limit) noexcept {
        return limit&&now>=start&&now-start<limit;
    }
    // A real engine provider must correlate a delivery with this exact native
    // activation (not merely a matching item added to an inventory). Completion
    // must mean the entire script has finished producing items, not just its first add.
    struct DeferredHarvestObservation {
        std::uint64_t token=0;
        HarvestIdentity identity{};
        bool finished=false, correlated=false, unexpected=false;
        std::int64_t guardedUnits=0;
        int wolfCount=-1,playerCount=-1;
        double weight=-1;
    };
    // Game-thread transaction coordinator. The flight owner reserves the fixed
    // operation cost; native activation still requires verified evidence.
    // Context validation must independently check player cell, wolf, source,
    // menus, teleport and source protection, NOT launch range/combat/hunger.
    class ReservedHarvest {
        HarvestReservation reservation;
        HarvestIdentity identity{};
        HarvestEvidence evidence{};
        std::uint32_t area=0;
        double cost=0;
        bool executing=false, faulted=false;
        std::uint64_t serial=0,waitingToken=0,startedAt=0,timeout=0;
        int beforeWolf=-1,beforePlayer=-1;
        void ClearDeferred() noexcept {waitingToken=startedAt=timeout=0;beforeWolf=beforePlayer=-1;}
        HarvestResult DeferredFault() noexcept {reservation.Cancel();ClearDeferred();faulted=true;return {HarvestStatus::fault,0};}
    public:
        ReservedHarvest()=default;
        ReservedHarvest(const ReservedHarvest&)=delete;
        ReservedHarvest& operator=(const ReservedHarvest&)=delete;
        bool Active() const noexcept {return reservation.Active();}
        bool Faulted() const noexcept {return faulted;}
        double Held() const noexcept {return reservation.Held();}
        double Available(double total) const noexcept {return reservation.Available(total);}
        void Cancel() noexcept {if(!executing){if(waitingToken){DeferredFault();return;}reservation.Cancel();}}
        void ResetForWorld() noexcept {if(!executing){reservation.Cancel();ClearDeferred();identity={};evidence={};area=0;cost=0;faulted=false;}}
        bool AwaitingReceipt() const noexcept {return waitingToken!=0;}
        std::uint64_t ReceiptToken() const noexcept {return waitingToken;}
        // A pending engine invocation outlives the visual hold. Check its
        // deadline without fabricating a receipt or polling inventory.
        bool DeferredContextAlive(std::uint64_t now,bool contextSafe) const noexcept {
            return AwaitingReceipt()&&contextSafe&&ReceiptWindowAlive(now,startedAt,timeout);
        }
        // Explicit opt-in only, separate from the current FLOR/TREE allowlist.
        bool BeginPendingDeferred(TargetSample target,const LiveGatherContext& live) noexcept {
            if(executing||faulted||Active()||!target.identity.ValidDeferred()||!target.safe||!target.area||
                target.area!=live.area||target.gate!=Gate::ready||!std::isfinite(target.distance)||target.distance<0||
                !live.settings.enabled||!Enabled(live.settings,target.identity.category)||
                !reservation.ReservePendingDeferred(target.identity,live.gate,live.energy,live.unitCost))return false;
            identity=target.identity;area=target.area;evidence={};cost=live.unitCost;return true;
        }
        // Arrival consumes exactly one token. The future provider owns native
        // activation, deposit guard lifetime, and verification of source identity.
        // No new worker, timer, or engine mutation is introduced here.
        template<class Activate>
        HarvestResult StartDeferred(OrbFrame& arrival,TargetSample checked,bool contextSafe,HarvestEvidence ev,
            double weight,double capacity,float itemWeight,double energy,int wolfCount,int playerCount,
            std::uint64_t now,std::uint64_t timeoutMs,Activate&& activate) {
            if(executing||AwaitingReceipt()||!reservation.Deferred())return {};
            const auto token=std::exchange(arrival,OrbFrame{});
            if(!contextSafe||token.status!=OrbStatus::arrived||token.arrival!=identity||checked.identity!=identity||
                checked.area!=area||!checked.safe||wolfCount<0||playerCount<0||!timeoutMs||
                serial==(std::numeric_limits<std::uint64_t>::max)()||
                !reservation.AuthorizeDeferred(identity,ev,weight,capacity,itemWeight,energy)){Cancel();return {};}
            evidence=ev;waitingToken=++serial;startedAt=now;timeout=timeoutMs;beforeWolf=wolfCount;beforePlayer=playerCount;
            executing=true;bool accepted=false;
            try{accepted=activate(waitingToken);}catch(...){accepted=false;}
            executing=false;
            if(!accepted)return DeferredFault();
            return {HarvestStatus::pending,0};
        }
        // Existing game-thread owner can call this on its existing monitor/task.
        // A stale token never settles a newer operation. A context loss or
        // unknown outcome after activation faults rather than retrying.
        template<class Account>
        HarvestResult PollDeferred(std::uint64_t now,bool contextSafe,double capacity,
            const DeferredHarvestObservation& receipt,Account&& account) {
            if(executing||!AwaitingReceipt())return {};
            if(!DeferredContextAlive(now,contextSafe))return DeferredFault();
            if(receipt.token!=waitingToken)return {HarvestStatus::pending,0};
            if(receipt.identity!=identity||receipt.unexpected)return DeferredFault();
            if(!receipt.finished)return {HarvestStatus::pending,0};
            const auto delta=static_cast<std::int64_t>(receipt.wolfCount)-beforeWolf;
            if(!receipt.correlated||receipt.wolfCount<0||receipt.playerCount!=beforePlayer||delta<=0||
                delta!=receipt.guardedUnits||static_cast<std::uint64_t>(delta)>evidence.maxUnits||
                !std::isfinite(receipt.weight)||receipt.weight<0||!std::isfinite(capacity)||capacity<0||receipt.weight>capacity+0.00001)return DeferredFault();
            const auto units=static_cast<unsigned>(delta);bool settled=false;executing=true;
            try{settled=account(reservation,identity,units)&&!reservation.Active();}catch(...){settled=false;}
            executing=false;
            if(!settled)return DeferredFault();
            ClearDeferred();return {HarvestStatus::confirmed,units};
        }
        bool BeginPending(TargetSample target,const LiveGatherContext& live) noexcept {
            if(executing||faulted||Active()||!target.Valid()||target.area!=live.area||
                !live.settings.enabled||!Enabled(live.settings,target.identity.category)||
                !reservation.ReservePending(target.identity,live.gate,live.energy,live.unitCost))return false;
            identity=target.identity;area=target.area;evidence={};cost=live.unitCost;return true;
        }
        bool Authorized() const noexcept {return reservation.Authorized();}
        bool Authorize(HarvestEvidence ev,double weight,double capacity,float itemWeight,double total) noexcept {
            if(executing||faulted||!reservation.Authorize(identity,ev,weight,capacity,itemWeight,total))return false;
            evidence=ev;return true;
        }
        bool Begin(TargetSample target,const LiveGatherContext& live,HarvestEvidence ev,float itemWeight) noexcept {
            if(executing||faulted||Active()||!target.Valid()||target.area!=live.area||
                !live.settings.enabled||!Enabled(live.settings,target.identity.category))return false;
            if(!reservation.Reserve(target.identity,ev,live.gate,live.weight,live.capacity,itemWeight,live.energy,live.unitCost))return false;
            identity=target.identity;area=target.area;evidence=ev;cost=live.unitCost;return true;
        }
        struct AllowActivation { bool operator()() const noexcept {return true;} };
        template<class Observe,class Activate,class Account,class CanActivate=AllowActivation>
        HarvestResult CompleteWithAccounting(OrbFrame& arrival,TargetSample checked,bool contextSafe,
            double weight,double capacity,float itemWeight,double energy,
            Observe&& observe,Activate&& activate,Account&& account,CanActivate&& canActivate={}) {
            if(executing||reservation.Deferred())return {};
            const auto token=std::exchange(arrival,OrbFrame{});
            if(!Active())return {};
            if(!contextSafe||token.status!=OrbStatus::arrived||token.arrival!=identity||
                checked.identity!=identity||checked.area!=area||!checked.safe||
                !reservation.CanCommit(identity,weight,capacity,itemWeight,energy)){
                Cancel();return {};
            }
            executing=true;
            HarvestReceipt receipt;
            HarvestResult result{};
            bool activationStarted=false;
            try {
                const auto before=observe();
                // The start gate was already consumed. Only current capacity,
                // reserved funds and confirmed source identity matter here.
                if(receipt.Begin(identity,evidence,before,Gate::ready,weight,capacity,itemWeight,Held(),cost)&&canActivate()){
                    activationStarted=true;
                    const bool accepted=activate();
                    const auto after=observe();
                    const auto units=receipt.Finish(after,accepted);
                    if(units&&account(reservation,identity,units)){
                        result={HarvestStatus::confirmed,units};
                    }else result={HarvestStatus::fault,0};
                }
            }catch(...){result={activationStarted?HarvestStatus::fault:HarvestStatus::skipped,0};}
            executing=false;reservation.Cancel();
            if(result.status==HarvestStatus::fault)faulted=true;
            return result;
        }
        // Local-state caller uses the same settlement path as the runtime owner.
        template<class Observe,class Activate>
        HarvestResult Complete(OrbFrame& arrival,TargetSample checked,bool contextSafe,
            double weight,double capacity,float itemWeight,double& energy,State& stats,
            Observe&& observe,Activate&& activate) {
            return CompleteWithAccounting(arrival,checked,contextSafe,weight,capacity,itemWeight,energy,
                std::forward<Observe>(observe),std::forward<Activate>(activate),
                [&](HarvestReservation& held,HarvestIdentity id,unsigned units) noexcept {
                    return held.SettleOperation(id,units,energy,stats);
                });
        }
    };
}
