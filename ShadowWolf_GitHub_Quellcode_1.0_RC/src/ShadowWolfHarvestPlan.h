// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ShadowWolfGathering.h"
#include "ShadowWolfGatherProtection.h"
#include "ShadowWolfNaturalExclusions.h"
namespace ShadowWolf::Gathering {
    // Engine-independent contract. Evidence must come from a verified adapter;
    // classification, visibility, or a successful Activate call are not evidence.
    struct HarvestEvidence {
        bool receiver=false, boundedYield=false, synchronous=false, reachable=false;
        unsigned maxUnits=0;
        // Explicit proof of an attributable deferred receipt; not inferred from inventory deltas.
        bool correlatedDeferred=false;
    };
    struct HarvestIdentity {
        std::uint32_t reference=0,base=0,produce=0,wolf=0;
        Category category=Category::count;
        bool operator==(const HarvestIdentity&) const = default;
        bool StructuralIdentity() const noexcept {
            return reference&&base&&produce&&wolf&&reference!=wolf&&!PermanentlyExcludedSource(base);
        }
        bool Valid() const noexcept {
            return StructuralIdentity()&&(category==Category::plant||category==Category::mushroom||category==Category::berry);
        }
        // Only the explicit deferred path accepts critter identities. This is
        // structural validation, never permission to activate a scripted source.
        bool ValidDeferred() const noexcept {
            return StructuralIdentity()&&(category==Category::insect||category==Category::fish);
        }
    };
    enum class HarvestDecision { invalid, evidence_missing, gate_closed, insufficient, ready };
    inline HarvestDecision Preflight(HarvestIdentity id,HarvestEvidence ev,Gate gate,
        double weight,double capacity,float unitWeight,double energy,double unitCost) {
        if(!id.Valid())return HarvestDecision::invalid;
        if(gate!=Gate::ready)return HarvestDecision::gate_closed;
        if(!ev.receiver||!ev.boundedYield||!ev.synchronous||!ev.reachable||!ev.maxUnits||ev.correlatedDeferred)return HarvestDecision::evidence_missing;
        if(!Fits(weight,capacity,unitWeight,ev.maxUnits,energy,unitCost))return HarvestDecision::insufficient;
        return HarvestDecision::ready;
    }
    struct HarvestObservation {
        HarvestIdentity identity{};
        int wolfCount=-1,playerCount=-1;
        bool harvested=false;
    };
    // Single-use receipt. No automatic retry after an attempted world mutation,
    // including ambiguous outcomes. This object does not mutate engine state.
    struct HarvestReceipt {
        HarvestIdentity target{};
        HarvestEvidence evidence{};
        HarvestObservation before{};
        bool attempted=false, finalized=false;
        bool Begin(HarvestIdentity id,HarvestEvidence ev,HarvestObservation start,
            Gate gate,double weight,double capacity,float unitWeight,double energy,double unitCost) {
            if(attempted||finalized||id!=start.identity||start.harvested||start.wolfCount<0||start.playerCount<0)return false;
            if(Preflight(id,ev,gate,weight,capacity,unitWeight,energy,unitCost)!=HarvestDecision::ready)return false;
            target=id;evidence=ev;before=start;attempted=true;return true;
        }
        unsigned Finish(HarvestObservation after,bool synchronousObserved) {
            if(!attempted||finalized)return 0;
            finalized=true;
            if(!VerifiedHarvest(evidence.maxUnits,before.wolfCount,after.wolfCount,before.playerCount,after.playerCount,
                before.harvested,after.harvested,target==after.identity,evidence.synchronous&&synchronousObserved))return 0;
            return static_cast<unsigned>(static_cast<std::int64_t>(after.wolfCount)-before.wolfCount);
        }
    };
}
