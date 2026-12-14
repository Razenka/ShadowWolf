// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ShadowWolfNativeDeposit.h"
#include <cstdint>
#include <cmath>
#include <limits>
namespace ShadowWolf::Gathering {
    // xi12: dedicated disposable-save boundary test. Not release protection.
    // Build with SHADOWWOLF_BOUNDARY_TEST=0 to retain xi11's 16-unit precaution.
    // The native bypass can still be altered by downstream code; audit is not prevention.
#ifndef SHADOWWOLF_BOUNDARY_TEST
#define SHADOWWOLF_BOUNDARY_TEST 1
#endif
    static_assert(SHADOWWOLF_BOUNDARY_TEST==0||SHADOWWOLF_BOUNDARY_TEST==1);
    inline constexpr bool kPlantBoundaryTest=SHADOWWOLF_BOUNDARY_TEST==1;
    inline constexpr unsigned kPlantLegacyHeadroom=16;
    inline constexpr unsigned kPlantTestHeadroom=kPlantBoundaryTest?1:kPlantLegacyHeadroom;
    struct PlantTransferAudit {
        std::uint32_t wolf=0,source=0,produce=0;
        unsigned units=0,events=0;
        bool unexpected=false;
        void Observe(std::uint32_t from,std::uint32_t to,std::uint32_t item,std::int32_t count,unsigned limit) noexcept {
            if(from!=wolf&&to!=wolf)return;
            if(events==(std::numeric_limits<unsigned>::max)()){unexpected=true;return;}
            ++events;
            if(!wolf||!source||!produce||to!=wolf||(from&&from!=source)||item!=produce||count<=0||units>limit||static_cast<unsigned>(count)>limit-units){unexpected=true;return;}
            units+=static_cast<unsigned>(count);
        }
        bool Confirm(unsigned received,const HarvestDepositBudget& budget,std::uint64_t revisionDelta,
                     bool otherItemsUnchanged,double before,double after,double capacity,float unitWeight) const noexcept {
            if(unexpected||budget.rejected||budget.unexpected||!received||received>budget.limit||!events||units!=received||revisionDelta!=events||!otherItemsUnchanged||
               !std::isfinite(before)||before<0||!std::isfinite(after)||after<0||!std::isfinite(capacity)||capacity<0||!std::isfinite(unitWeight)||unitWeight<0||
               after>capacity+0.00001||std::abs(after-(before+static_cast<double>(unitWeight)*received))>0.00001)return false;
            // Exactly one receipt path. A partial intercepted count is ambiguous.
            if(budget.forwarded)return budget.Confirm(received);
            // Development-only audited native bypass. This cannot prevent an
            // excessive native deposit before it happens. Never truncate or undo.
            return budget.limit>=kPlantTestHeadroom;
        }
    };
    template<class Map,class Key>
    bool SameOtherInventory(const Map& before,const Map& after,Key produce) {
        const auto count=[](const Map& m,const auto& item){const auto it=m.find(item);return it==m.end()?0:it->second>0?it->second:0;};
        for(const auto& [item,n]:before)if(item!=produce&&(n>0?n:0)!=count(after,item))return false;
        for(const auto& [item,n]:after)if(item!=produce&&(n>0?n:0)!=count(before,item))return false;
        return true;
    }
}
