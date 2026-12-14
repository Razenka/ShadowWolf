// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <SKSE/SKSE.h>
#include <mutex>
#include <atomic>
#include <string>
#include <string_view>
#include "ShadowWolfGathering.h"
#include "ShadowWolfScanCadence.h"
#include "ShadowWolfFlightDiagnostics.h"
namespace ShadowWolf::Gathering {
    inline std::mutex mutex;
    inline State state;
    inline std::atomic<unsigned> nativeResourceMask{kScannable};
    inline ScanCadence scanCadence;
    inline Gate lastGate=Gate::disabled;
    inline bool gateKnown=false;
    inline constexpr std::uint32_t kRecord=0x47415448,kVersion=3;
    inline void Reset(){std::lock_guard lock(mutex);state={};scanCadence.ResetAll();gateKnown=false;lastGate=Gate::disabled;}
    inline State Read(){std::lock_guard lock(mutex);return state;}
    inline Gate LastGate(){std::lock_guard lock(mutex);return lastGate;}
    inline void Interrupt(Gate g=Gate::paused){std::lock_guard lock(mutex);state.Interrupt();scanCadence.Reset();if(!gateKnown||lastGate!=g){gateKnown=true;lastGate=g;if((g!=Gate::paused&&g!=Gate::disabled&&g!=Gate::absent)||FlightDiagnostics::Details())SKSE::log::info("DEV gathering gate: {} elapsed_ms={} interval_ms={}",GateName(g),state.elapsed,Interval(state.settings,state.Collection().interval));}}
    inline bool Due(std::uint64_t now,Gate g,ScanLocation here){
        std::lock_guard lock(mutex);
        const auto& bonuses=state.Collection();
        const auto interval=Interval(state.settings,bonuses.interval);
        if(!gateKnown||lastGate!=g){gateKnown=true;lastGate=g;if((g!=Gate::paused&&g!=Gate::disabled&&g!=Gate::absent)||FlightDiagnostics::Details())SKSE::log::info("DEV gathering gate: {} elapsed_ms={} interval_ms={}",GateName(g),state.elapsed,interval);}
        if(g!=Gate::ready)scanCadence.Reset();
        scanCadence.Observe(here,Range(state.settings,bonuses.range));
        const bool deferred=state.searchDeferred;
        const bool due=interval!=0&&state.Due(now,g,interval,!deferred||scanCadence.SearchDue(now));
        if(due&&deferred)SKSE::log::info("DEV gathering deferred search resumed: interval_ms={}",interval);
        return due;
    }
    inline void DeferWorldSearch(std::uint64_t attemptTick){
        std::lock_guard lock(mutex);
        const auto interval=Interval(state.settings,state.Collection().interval);
        if(state.DeferSearch(attemptTick,interval))SKSE::log::info("DEV gathering due deferred: elapsed_ms={} interval_ms={} search_remaining_ms={}",state.elapsed,interval,scanCadence.SearchRemaining(attemptTick));
    }
    inline bool WorldSearchDue(std::uint64_t now){std::lock_guard lock(mutex);return scanCadence.SearchDue(now);}
    inline std::uint32_t WorldSearchRemaining(std::uint64_t now){std::lock_guard lock(mutex);return scanCadence.SearchRemaining(now);}
    inline bool PermitWorldSearch(std::uint64_t now){std::lock_guard lock(mutex);return scanCadence.PermitSearch(now);}
    inline void ReportScan(ScanOutcome result,ScanLocation here){std::lock_guard lock(mutex);scanCadence.Result(result,here);}
    inline void Confirm(Category c,unsigned n){std::lock_guard lock(mutex);const auto before=state.Collection().level;state.Add(c,n);const auto& after=state.Collection();if(after.level!=before){scanCadence.Reset();SKSE::log::info("Collection level gained: level={} operations={} capacity={} range={} interval={}",after.level,state.operations,after.capacity,after.range,after.interval);}}
    inline bool Configure(std::string_view key,unsigned value){std::lock_guard lock(mutex);auto next=state.settings;if(key=="enabled"&&value<=1)next.enabled=value!=0;else if(key=="mask"&&value<=kAll)next.mask=value;else if(key=="range"&&ValidPercent(value))next.range=value;else if(key=="speed"&&ValidPercent(value))next.speed=value;else return false;state.settings=next;state.ResetTiming();scanCadence.Reset();gateKnown=false;SKSE::log::info("DEV gathering settings: enabled={} mask={} range={} speed={}",next.enabled,next.mask,next.range,next.speed);return true;}
    inline void Fault(){std::lock_guard lock(mutex);state.settings.enabled=false;state.ResetTiming();scanCadence.Reset();lastGate=Gate::unsafe;gateKnown=true;SKSE::log::error("DEV gathering disabled: transfer or accounting mismatch; inspect preceding event");}
    inline void Save(SKSE::SerializationInterface* api){auto s=Read();Record r{};r[0]=s.settings.enabled;r[1]=s.settings.mask;r[2]=s.settings.range;r[3]=s.settings.speed;std::copy(s.units.begin(),s.units.end(),r.begin()+4);r.back()=s.operations;if(!api->WriteRecord(kRecord,kVersion,r.data(),sizeof(r)))SKSE::log::error("DEV gathering save failed");else SKSE::log::info("DEV gathering saved: enabled={} mask={} range={} speed={} total={} operations={}",r[0],r[1],r[2],r[3],s.Total(),s.operations);}
    inline void Load(const Record& r,bool found){Reset();std::lock_guard lock(mutex);if(found&&ValidRecord(r)){state.settings={r[0]!=0,static_cast<unsigned>(r[1]),static_cast<unsigned>(r[2]),static_cast<unsigned>(r[3])};std::copy_n(r.begin()+4,kCategories,state.units.begin());state.operations=r.back();}SKSE::log::info("DEV gathering loaded: record={} enabled={} mask={} total={} operations={}",found,state.settings.enabled,state.settings.mask,state.Total(),state.operations);}
    inline std::string Json(){auto s=Read();const auto& bonuses=s.Collection();std::string j="\"gatherMode\":\"native_natural_harvest\",\"gatherAvailableMask\":"+std::to_string(nativeResourceMask.load())+",\"gatherEnabled\":";j+=s.settings.enabled?"true":"false";j+=",\"gatherMask\":"+std::to_string(s.settings.mask)+",\"gatherRangePercent\":"+std::to_string(s.settings.range)+",\"gatherSpeedPercent\":"+std::to_string(s.settings.speed)+",\"gatherRange\":"+std::to_string(Range(s.settings,bonuses.range))+",\"gatherInterval\":"+std::to_string(Interval(s.settings,bonuses.interval)/1000.0)+",\"gatherTotal\":"+std::to_string(s.Total())+",\"gatherOperations\":"+std::to_string(s.operations)+",\"gatherProgressOperations\":"+std::to_string(s.ProgressOperations())+",\"gatherLevel\":"+std::to_string(bonuses.level)+",\"gatherLevelOperations\":"+std::to_string(OperationsForLevel(bonuses.level))+",\"gatherNextOperations\":"+std::to_string(OperationsForLevel(bonuses.level+1))+",\"gatherGate\":\""+GateName(LastGate())+"\",\"gatherCounts\":[";for(unsigned i=0;i<kCategories;++i){if(i)j+=",";j+=std::to_string(s.units[i]);}return j+"]";}
}
