// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ShadowWolfTargetGuard.h"
#include <utility>
namespace ShadowWolf::Gathering {
    enum class HarvestStatus { skipped, confirmed, fault, pending };
    struct HarvestResult { HarvestStatus status=HarvestStatus::skipped; unsigned units=0; };
    // One execution per arrival; no engine calls when the gate/evidence is missing.
    // Once activation is attempted, ambiguous outcomes are faults, never retries.
    // Callbacks must execute synchronously on the game thread in the real adapter.
    class HarvestExecution {
        bool used=false;
    public:
        template<class Observe,class Activate,class Account>
        HarvestResult Run(TargetSample checked,const LiveGatherContext& live,HarvestEvidence evidence,
            float unitWeight,Observe&& observe,Activate&& activate,Account&& account) {
            if(std::exchange(used,true)||!checked.Valid()||checked.area!=live.area||
                !live.settings.enabled||!Enabled(live.settings,checked.identity.category)||
                Preflight(checked.identity,evidence,live.gate,live.weight,live.capacity,unitWeight,live.energy,live.unitCost)!=HarvestDecision::ready)
                return {};
            HarvestReceipt receipt;
            try {
                const auto before=observe();
                if(!receipt.Begin(checked.identity,evidence,before,live.gate,live.weight,live.capacity,unitWeight,live.energy,live.unitCost))return {};
                const bool accepted=activate(); // exactly one attempted activation
                const auto after=observe(); // observe even if ActivateRef returned false
                const auto units=receipt.Finish(after,accepted);
                if(!units||!account(units))return {HarvestStatus::fault,0};
                return {HarvestStatus::confirmed,units};
            }catch(...){
                return {receipt.attempted?HarvestStatus::fault:HarvestStatus::skipped,0};
            }
        }
    };
}
