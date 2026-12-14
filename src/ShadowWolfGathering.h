// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include "ShadowWolfInventory.h"
namespace ShadowWolf::Gathering {
    enum class Category : unsigned { plant, mushroom, berry, insect, fish, count };
    inline constexpr unsigned kCategories=static_cast<unsigned>(Category::count);
    inline constexpr unsigned kAll=(1u<<kCategories)-1u;
    inline constexpr unsigned kScannable=7u; // FLOR/TREE only; live creatures require separate adapters.
    inline constexpr std::uint64_t kMaxCounter=9007199254740991ULL;
    inline constexpr const char* Names[]={"plant","mushroom","berry","insect","fish"};
    struct Settings { bool enabled=false; unsigned mask=kAll,range=100,speed=100; };
    inline bool ValidPercent(unsigned p){return p<=500&&p%5==0;}
    inline bool Valid(Settings s){return !(s.mask&~kAll)&&ValidPercent(s.range)&&ValidPercent(s.speed);}
    inline bool Enabled(Settings s,Category c){const auto i=static_cast<unsigned>(c);return i<kCategories&&(s.mask&(1u<<i));}
    // Shared base endpoints for collection range; the settings cap stays at 30 m.
    inline constexpr double kMinCollectionRange=6.0,kMaxCollectionRange=20.0;
    inline double Range(Settings s,double base=kMinCollectionRange){return std::clamp(base*s.range/100.0,0.0,30.0);}
    inline constexpr double kStartCollectionInterval=60.0,kEndCollectionInterval=20.0;
    inline std::uint64_t Interval(Settings s,double base=kStartCollectionInterval){return s.speed?static_cast<std::uint64_t>(std::ceil(base*100000.0/s.speed)):0;}
    enum class Gate { ready, disabled, no_category, no_range, no_speed, absent, not_following, combat, paused, hungry, context, full, energy, unsafe, no_target, validation_pending };
    inline const char* GateName(Gate g){switch(g){case Gate::ready:return "ready";case Gate::disabled:return "disabled";case Gate::no_category:return "no_category";case Gate::no_range:return "no_range";case Gate::no_speed:return "no_speed";case Gate::absent:return "absent";case Gate::not_following:return "not_following";case Gate::combat:return "combat";case Gate::paused:return "paused";case Gate::hungry:return "hungry";case Gate::context:return "context";case Gate::full:return "full";case Gate::energy:return "energy";case Gate::unsafe:return "unsafe";case Gate::validation_pending:return "validation_pending";default:return "no_target";}}
    inline Gate Check(Settings s,bool present,bool follow,bool combat,bool eligible,bool hungry,bool context,double weight,double capacity,double energy,double unitCost){
        if(!s.enabled)return Gate::disabled;
        if(!s.mask)return Gate::no_category;
        if(!s.range)return Gate::no_range;
        if(!s.speed)return Gate::no_speed;
        if(!present)return Gate::absent;
        if(!follow)return Gate::not_following;
        if(combat)return Gate::combat;
        if(!eligible)return Gate::paused;
        if(hungry)return Gate::hungry;
        if(!context)return Gate::context;
        if(!std::isfinite(weight)||weight<0||!std::isfinite(capacity)||capacity<0||!std::isfinite(energy)||energy<0||!std::isfinite(unitCost)||unitCost<0)return Gate::unsafe;
        if(weight>=capacity)return Gate::full;
        if(energy<unitCost)return Gate::energy;
        return Gate::ready;
    }
    inline bool Fits(double weight,double capacity,float unitWeight,unsigned units,double energy,double unitCost){
        return units>0&&units<=2147483647u&&std::isfinite(energy)&&energy>=0&&std::isfinite(unitCost)&&unitCost>=0&&unitCost<=energy&&Companion::CheckDeposit(weight,unitWeight,static_cast<std::int32_t>(units),capacity)==Companion::DepositDecision::allow;
    }
    using UnitRecord=std::array<std::uint64_t,4+kCategories>; // v2
    using Record=std::array<std::uint64_t,5+kCategories>; // v3: actual units + confirmed operations
    inline constexpr std::uint64_t kMaxLevelOperations=30000;
    struct CollectionBonuses { unsigned level=1; double capacity=50.0,range=kMinCollectionRange,interval=kStartCollectionInterval; };
    inline constexpr unsigned CollectionLevel(std::uint64_t operations) noexcept {
        return 1u+static_cast<unsigned>((std::min)(operations,kMaxLevelOperations)*99/kMaxLevelOperations);
    }
    inline constexpr std::uint64_t OperationsForLevel(unsigned level) noexcept {
        const auto n=std::clamp(level,1u,100u)-1u;
        return (n*kMaxLevelOperations+98)/99;
    }
    inline const CollectionBonuses& Bonuses(std::uint64_t operations) noexcept {
        // Provisional equal operation thresholds; approved bonus factors applied
        // to normalized level progress. Calculate the 100 rows only once.
        static const auto table=[] {
            std::array<CollectionBonuses,100> rows{};
            for(unsigned i=0;i<rows.size();++i){
                const double t=static_cast<double>(i)/99.0;
                rows[i]={i+1,50.0+2950.0*std::pow(t,2.4),kMinCollectionRange+(kMaxCollectionRange-kMinCollectionRange)*std::pow(t,1.4),kStartCollectionInterval-(kStartCollectionInterval-kEndCollectionInterval)*std::pow(t,1.7)};
            }
            return rows;
        }();
        return table[CollectionLevel(operations)-1];
    }
    using LegacyRecord=std::array<std::uint64_t,13>;
    template<std::size_t N> inline bool ValidRecordFields(const std::array<std::uint64_t,N>& r,unsigned mask){
        if(r[0]>1||r[1]>mask||r[2]>500||r[3]>500||!ValidPercent(static_cast<unsigned>(r[2]))||!ValidPercent(static_cast<unsigned>(r[3])))return false;
        for(std::size_t i=4;i<N;++i)if(r[i]>kMaxCounter)return false;
        return true;
    }
    inline bool ValidRecord(const Record& r){return ValidRecordFields(r,kAll);}
    inline bool MigrateUnits(const UnitRecord& old,Record& result){
        if(!ValidRecordFields(old,kAll))return false;
        result={};std::copy(old.begin(),old.end(),result.begin());return true; // no inferred operations from item count
    }
    inline bool MigrateLegacy(const LegacyRecord& old,Record& result){
        if(!ValidRecordFields(old,511))return false;
        // Old ingredient/plant choices merge. Removed categories and all loose-pickup counts are discarded.
        // Do not automatically start the new system on an older save.
        result={};result[1]=((old[1]&3)?1u:0u)|((old[1]>>1)&30u);result[2]=old[2];result[3]=old[3];return true;
    }
    enum class SourceKind { other, flora, tree, critter };
    // Identification only, never proof that activation is safe or that the yield is bounded.
    inline Category NaturalCategory(SourceKind kind,bool ingredient,std::uint32_t item){
        if((kind!=SourceKind::flora&&kind!=SourceKind::tree)||!ingredient)return Category::count;
        switch(item){
        case 0x4DA00:case 0x4DA20:case 0x4DA22:case 0x4DA23:case 0x4DA24:case 0x4DA25:
        case 0xEC870:case 0x7EE01:case 0x6F950:case 0x7E8B7:return Category::mushroom;
        case 0x5076E:case 0x1B3BD:case 0x6AC4A:return Category::berry;
        case 0x77E1C:case 0x77E1D:case 0x77E1E:case 0x6ABCB:case 0xB2183:case 0x516C8:
        case 0x889A2:case 0x7E8C1:case 0x83E64:case 0x57F91:case 0x45C28:case 0x2F44C:
        case 0x59B86:case 0x134AA:case 0x3F7F8:case 0x4B0BA:return Category::plant;
        default:return Category::count; // Unknown produce, eggs, animal parts, fish and insects are not plant harvests.
        }
    }
    struct State { Settings settings{}; std::array<std::uint64_t,kCategories> units{}; std::uint64_t operations=0; bool armed=false; std::uint64_t last=0,elapsed=0;
        bool searchDeferred=false; // only an already-due attempt blocked by the world-search cadence
        bool dueAttempt=false; // one issued attempt, not reusable after a timing reset
        void Interrupt(){armed=false;}
        void ResetTiming(){Interrupt();elapsed=0;searchDeferred=false;dueAttempt=false;}
        bool DeferSearch(std::uint64_t attemptTick,std::uint64_t interval) noexcept {
            // Do not restore an obsolete attempt after a setting/lifecycle change.
            if(!dueAttempt||last!=attemptTick||!interval||elapsed!=0||searchDeferred||!settings.enabled)return false;
            elapsed=interval;searchDeferred=true;dueAttempt=false;return true;
        }
        bool Due(std::uint64_t now,Gate gate,std::uint64_t intervalOverride=0,bool searchReady=true){
            dueAttempt=false;
            if(gate!=Gate::ready){Interrupt();return false;}
            if(!armed||now<last){last=now;armed=true;if(!searchDeferred)return false;}
            else {const auto delta=now-last;last=now;if(!searchDeferred&&delta<=3000)elapsed+=delta;}
            const auto interval=intervalOverride?intervalOverride:Interval(settings);
            if(!interval)return false;
            if(searchDeferred){if(!searchReady)return false;}
            else if(elapsed<interval)return false;
            elapsed=0;searchDeferred=false;dueAttempt=true;return true;
        }
        void Add(Category c,unsigned n){auto i=static_cast<unsigned>(c);if(i<units.size()&&n){units[i]+=std::min<std::uint64_t>(n,kMaxCounter-units[i]);if(operations<kMaxCounter)++operations;}}
        const CollectionBonuses& Collection() const noexcept {return Bonuses(operations);}
        std::uint64_t ProgressOperations() const {return (std::min)(operations,kMaxLevelOperations);}
        std::uint64_t Total() const {std::uint64_t n=0;for(auto u:units)n+=(std::min)(u,kMaxCounter-n);return n;}
    };
}
