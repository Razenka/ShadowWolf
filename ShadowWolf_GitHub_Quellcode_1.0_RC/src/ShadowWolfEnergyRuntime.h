// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <SKSE/SKSE.h>
#include <mutex>
#include <array>
#include <string>
#include <string_view>
#include "ShadowWolfEnergy.h"
#include "ShadowWolfFlightDiagnostics.h"
namespace ShadowWolf::Energy {
    inline std::mutex mutex;
    inline State state;
    inline constexpr std::uint32_t kRecord=0x454E5247; // ENRG; same plugin namespace as BOND
    inline constexpr std::uint32_t kVersion=1;
    // Integer milli-energy; 3 independent integer percentage settings. No padding on disk.
    using Record=std::array<std::uint32_t,4>;
    // Development diagnostics only: aggregate the samples already processed by the monitor.
    // Protected by the same mutex as state; never persisted and never used to drive gameplay.
    struct DiagnosticBatch {
        std::uint64_t elapsed=0;
        unsigned samples=0, level=1;
        double before=0, after=0, rate=0, maximum=0;
        Mode mode=Mode::unavailable;
    };
    inline DiagnosticBatch diagnostic;
    inline const char* ModeName(Mode mode) noexcept {
        switch(mode){case Mode::follow:return "follow";case Mode::wait:return "wait";case Mode::realm:return "realm";default:return "unavailable";}
    }
    inline const char* SkipName(Skip kind) noexcept {
        return kind==Skip::sleep?"sleep":kind==Skip::wait?"wait":"none";
    }
    inline void FlushDiagnostic(std::string_view reason){
        if(diagnostic.samples && FlightDiagnostics::Details()) {
            SKSE::log::info("DEV energy interval: reason={} mode={} level={} samples={} credited_ms={} before={:.3f} after={:.3f} gained={:.3f} nominal_per_s={:.6f} maximum={:.3f}",
                reason,ModeName(diagnostic.mode),diagnostic.level,diagnostic.samples,diagnostic.elapsed,diagnostic.before,diagnostic.after,diagnostic.after-diagnostic.before,diagnostic.rate,diagnostic.maximum);
        }
        diagnostic={};
    }
    inline void Reset(unsigned level=1){std::lock_guard lock(mutex);diagnostic={};state.Restore(100,{},level);}
    inline void Interrupt(std::string_view reason="interrupt"){
        std::lock_guard lock(mutex);FlushDiagnostic(reason);
        if(state.sampled&&FlightDiagnostics::Details())SKSE::log::info("DEV energy paused: reason={} mode={} energy={:.3f}",reason,ModeName(state.mode),state.current);
        state.Interrupt();
    }
    inline void Context(Mode mode){
        std::lock_guard lock(mutex);
        if(mode!=state.mode){FlushDiagnostic("mode_change");SKSE::log::info("DEV energy mode: from={} to={} energy={:.3f}",ModeName(state.mode),ModeName(mode),state.current);}
        state.Context(mode);if(mode==Mode::unavailable)state.CancelSkip();
    }
    inline Mode CurrentMode(){std::lock_guard lock(mutex);return state.mode;}
    inline bool SkipActive(){std::lock_guard lock(mutex);return state.skip!=Skip::none;}
    inline void Observe(std::uint64_t now,bool eligible,unsigned level,bool hungry=false,std::uint64_t permittedGapMs=3000){
        std::lock_guard lock(mutex);
        const auto before=state.current;
        const auto mode=state.mode;
        const auto skip=state.skip;
        const auto wasSampled=state.sampled;
        const bool active=eligible&&!hungry&&mode!=Mode::unavailable&&skip==Skip::none;
        const bool credited=active&&wasSampled&&now>=state.last&&now-state.last<=permittedGapMs;
        const auto elapsed=credited?now-state.last:0;
        if(!FlightDiagnostics::Details()&&diagnostic.samples)diagnostic={};
        if(diagnostic.samples&&diagnostic.level!=level)FlushDiagnostic("level_change");
        if(!active||!credited)FlushDiagnostic(!active?"not_eligible":"sample_boundary");
        state.Observe(now,eligible&&(skip!=Skip::none||!hungry),level,permittedGapMs);
        if(skip!=Skip::none&&state.skip==Skip::none)SKSE::log::info("DEV energy time skip auto-cancelled: kind={} energy={:.3f}",SkipName(skip),state.current);
        if(wasSampled&&!active&&FlightDiagnostics::Details())SKSE::log::info("DEV energy paused: reason=not_eligible mode={} energy={:.3f}",ModeName(mode),state.current);
        if(active&&!credited&&(wasSampled||FlightDiagnostics::Details()))SKSE::log::info("DEV energy sampling: mode={} level={} energy={:.3f} nominal_per_s={:.6f} gap_reset={}",ModeName(mode),level,state.current,BaseRate(level,state.settings)*Multiplier(mode),wasSampled);
        if(credited&&FlightDiagnostics::Details()){
            if(!diagnostic.samples){diagnostic.before=before;diagnostic.mode=mode;diagnostic.level=level;diagnostic.rate=BaseRate(level,state.settings)*Multiplier(mode);diagnostic.maximum=Capacity(level,state.settings);}
            diagnostic.elapsed+=elapsed;++diagnostic.samples;diagnostic.after=state.current;
            if(diagnostic.elapsed>=30000)FlushDiagnostic("periodic");
        }
    }
    inline Snapshot Read(unsigned level){std::lock_guard lock(mutex);return state.Read(level);}
    inline bool Configure(Setting field,std::uint32_t value,unsigned level){
        std::lock_guard lock(mutex);if(!ValidPercent(value))return false;FlushDiagnostic("setting_change");const auto before=state.current;if(!state.Configure(field,value,level))return false;
        SKSE::log::info("Phase 6.1 energy setting: field={} percent={} before={:.3f} energy={:.3f} maximum={:.3f}",static_cast<int>(field),value,before,state.current,Capacity(level,state.settings));return true;
    }
    inline void BeginSkip(Skip kind,double hours){
        std::lock_guard lock(mutex);FlushDiagnostic("time_skip_start");
        const bool started=state.BeginSkip(kind,hours);
        SKSE::log::info("DEV energy time skip start: kind={} mode={} game_hours={:.4f} started={} active_kind={} energy={:.3f}",SkipName(kind),ModeName(state.mode),hours,started,SkipName(state.skip),state.current);
    }
    inline void EndSkip(Skip kind,double hours,unsigned level,double fedFraction=1.0){
        std::lock_guard lock(mutex);const auto before=state.current;const auto startMode=state.skipMode;const auto previous=state.skip;
        const auto elapsed=state.EndSkip(kind,hours,level,fedFraction);
        SKSE::log::info("DEV energy time skip end: kind={} previous_kind={} start_mode={} game_hours={:.4f} elapsed_hours={:.4f} level={} bonus={:.2f} fed_fraction={:.4f} before={:.3f} gained={:.3f} energy={:.3f}",SkipName(kind),SkipName(previous),ModeName(startMode),hours,elapsed,level,Multiplier(startMode,kind),fedFraction,before,state.current-before,state.current);
    }
    inline void Save(SKSE::SerializationInterface* api,unsigned level){
        const auto snap=Read(level);const Record record{static_cast<std::uint32_t>(std::llround(snap.current*1000)),snap.settings.capacity,snap.settings.regeneration,snap.settings.consumption};
        if(!api->WriteRecord(kRecord,kVersion,record.data(),sizeof(record))){SKSE::log::error("Phase 6.1 energy save failed");return;}
        SKSE::log::info("Phase 6.1 energy saved: {:.3f}/{:.3f} settings={}/{}/{}",snap.current,snap.maximum,record[1],record[2],record[3]);
    }
    inline bool ValidRecord(const Record& r){return r[0]<=5000000 && Valid({r[1],r[2],r[3]});}
    inline void Load(const Record& r,bool found,unsigned level){
        std::lock_guard lock(mutex);diagnostic={};state.Restore(found?r[0]/1000.0:100.0,found?Settings{r[1],r[2],r[3]}:Settings{},level);
        const auto s=state.Read(level);SKSE::log::info("Phase 6.1 energy loaded: record={} {:.3f}/{:.3f} settings={}/{}/{}",found,s.current,s.maximum,s.settings.capacity,s.settings.regeneration,s.settings.consumption);
    }
    inline std::string Json(const Snapshot& e){
        return "\"energy\":"+std::to_string(e.current)+",\"energyMax\":"+std::to_string(e.maximum)+",\"energyBaseRate\":"+std::to_string(e.baseRate)+",\"energyModeRate\":"+std::to_string(e.modeRate)+",\"energyUnitCost\":"+std::to_string(e.unitCost)+",\"energyCapacityPercent\":"+std::to_string(e.settings.capacity)+",\"energyRegenPercent\":"+std::to_string(e.settings.regeneration)+",\"energyCostPercent\":"+std::to_string(e.settings.consumption);
    }
}
