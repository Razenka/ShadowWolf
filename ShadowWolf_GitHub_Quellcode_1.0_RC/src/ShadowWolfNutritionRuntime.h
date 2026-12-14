// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <SKSE/SKSE.h>
#include <mutex>
#include <array>
#include <string>
#include <string_view>
#include "ShadowWolfNutrition.h"
#include "ShadowWolfFlightDiagnostics.h"
#include "ShadowWolfTimePolicy.h"
namespace ShadowWolf::Nutrition {
    inline std::mutex mutex;
    inline State state;
    inline double lastHours=-1,restHours=-1;
    inline double lastScale=-1;
    inline std::uint64_t lastMs=0;
    inline Mode lastMode=Mode::realm,restMode=Mode::realm;
    inline unsigned restKind=0;
    inline std::uint64_t lastAttempt=0;
    inline bool attempted=false;
    inline unsigned noticeMask=0;
    struct Diagnostic {double hours=0,before=0,after=0;std::uint64_t elapsed=0;Mode mode=Mode::realm;unsigned samples=0;};
    inline Diagnostic diagnostic;
    inline bool jumpLogged=false;
    inline std::uint64_t lastJumpLog=0;
    inline void FlushLocked(const char* reason){if(diagnostic.samples&&FlightDiagnostics::Details())SKSE::log::info("DEV nutrition interval: reason={} mode={} samples={} credited_ms={} game_hours={:.6f} before={:.6f} after={:.6f} loss={:.6f}",reason,static_cast<int>(diagnostic.mode),diagnostic.samples,diagnostic.elapsed,diagnostic.hours,diagnostic.before,diagnostic.after,diagnostic.before-diagnostic.after);diagnostic={};}
    inline constexpr std::uint32_t kRecord=0x464F4F44,kVersion=2;
    using LegacyRecord=std::array<std::uint64_t,6>;
    using Record=std::array<std::uint64_t,7>;
    inline void Reset(){std::lock_guard lock(mutex);state={};lastHours=restHours=-1;restKind=0;lastMs=0;attempted=false;lastAttempt=0;noticeMask=0;diagnostic={};jumpLogged=false;lastJumpLog=0;}
    inline State Read(){std::lock_guard lock(mutex);return state;}
    inline void Interrupt(){std::lock_guard lock(mutex);FlushLocked("interrupted");lastHours=-1;}
    inline void CancelRest(){std::lock_guard lock(mutex);FlushLocked("context_reset");restKind=0;lastHours=restHours=-1;}
    inline void CancelRestIfActive(){std::lock_guard lock(mutex);if(restKind){restKind=0;lastHours=restHours=-1;}}
    inline void StockChanged(){std::lock_guard lock(mutex);attempted=false;}
    inline unsigned TakeNotice(){std::lock_guard lock(mutex);const auto n=noticeMask;noticeMask=0;return n;}
    inline bool AutoAttemptDue(std::uint64_t now){std::lock_guard lock(mutex);if(attempted&&now>=lastAttempt&&now-lastAttempt<30000)return false;attempted=true;lastAttempt=now;return true;}
    inline double AdvanceLocked(double hours,Mode mode,const char* reason){const auto before=state.satiety;const auto fraction=state.Advance(hours,mode);if(before>50&&state.satiety<=50)noticeMask|=1;if(before>state.autoThreshold&&state.satiety<=state.autoThreshold)attempted=false;if(before>10&&state.satiety<=10)noticeMask|=2;if(before>0&&state.Hungry())noticeMask|=4;if((before>50&&state.satiety<=50)||(before>10&&state.satiety<=10)||(before>0&&state.Hungry())||std::string_view(reason)=="rest") SKSE::log::info("DEV nutrition {}: hours={:.5f} mode={} before={:.4f} after={:.4f} regen_fraction={:.4f}",reason,hours,static_cast<int>(mode),before,state.satiety,fraction);return fraction;}
    inline void Observe(std::uint64_t now,double hours,Mode mode,bool eligible,double scale,std::uint64_t permittedGapMs=3000){std::lock_guard lock(mutex);if(!eligible||restKind||!std::isfinite(hours)||hours<0){FlushLocked("not_eligible");lastHours=-1;return;}
        const bool comparable=lastHours>=0&&lastMode==mode&&now>=lastMs;
        const auto result=comparable?TimePolicy::Classify(lastHours,hours,now-lastMs,lastScale,scale,permittedGapMs):TimePolicy::Sample::gap;
        if(comparable&&result==TimePolicy::Sample::jump&&(!jumpLogged||now<lastJumpLog||now-lastJumpLog>=30000)){
            SKSE::log::info("DEV external calendar jump: delta_hours={:.6f} elapsed_ms={} previous_scale={} scale={} policy=ignored",hours-lastHours,now-lastMs,lastScale,scale);
            jumpLogged=true;lastJumpLog=now;
        }
        if(!FlightDiagnostics::Details()&&diagnostic.samples)diagnostic={};
        if(comparable&&result==TimePolicy::Sample::accepted){
            const double before=state.satiety;const auto elapsed=now-lastMs;const auto delta=hours-lastHours;AdvanceLocked(delta,mode,"active");
            if(mode!=Mode::realm&&FlightDiagnostics::Details()){if(!diagnostic.samples){diagnostic.before=before;diagnostic.mode=mode;}diagnostic.after=state.satiety;diagnostic.hours+=delta;diagnostic.elapsed+=elapsed;++diagnostic.samples;if(diagnostic.elapsed>=30000)FlushLocked("periodic");}
        }else FlushLocked("sample_boundary");lastHours=hours;lastMs=now;lastMode=mode;lastScale=scale;}
    inline void BeginRest(unsigned kind,double hours,Mode mode){std::lock_guard lock(mutex);FlushLocked("rest_begin");lastHours=-1;if(!std::isfinite(hours)||hours<0)return;if(restKind){if(kind==2)restKind=2;return;}restKind=kind;restHours=hours;restMode=mode;}
    inline double EndRest(unsigned kind,double hours){std::lock_guard lock(mutex);if(restKind!=kind)return 0;restKind=0;lastHours=-1;const auto delta=TimePolicy::RestDelta(restHours,hours);restHours=-1;return AdvanceLocked(delta,restMode==Mode::realm?Mode::realm:Mode::rest,"rest");}
    inline void Auto(bool enabled){std::lock_guard lock(mutex);state.automatic=enabled;attempted=false;SKSE::log::info("DEV nutrition auto_feed={}",enabled);}
    inline bool SetAutoThreshold(unsigned value){if(!State::ValidThreshold(value))return false;std::lock_guard lock(mutex);state.autoThreshold=value;attempted=false;SKSE::log::info("DEV nutrition auto_threshold={}",value);return true;}
    inline void Save(SKSE::SerializationInterface* api){State s;{std::lock_guard lock(mutex);FlushLocked("save");s=state;}Record r{static_cast<std::uint64_t>(std::llround(s.satiety*1000000)),s.automatic,s.manualFeeds,s.autoFeeds,s.points,s.hungerEnded,s.autoThreshold};if(!api->WriteRecord(kRecord,kVersion,r.data(),sizeof(r)))SKSE::log::error("Nutrition save failed");else SKSE::log::info("DEV nutrition saved: satiety={:.6f} auto={} threshold={} legacy_manual_feeds={} auto_feeds={} np={} hunger_ended={}",s.satiety,s.automatic,s.autoThreshold,s.manualFeeds,s.autoFeeds,s.points,s.hungerEnded);}
    inline bool ValidRecord(const Record& r){return r[0]<=100000000&&r[1]<=1&&r[6]>=5&&r[6]<=95;}
    inline bool MigrateLegacy(const LegacyRecord& old,Record& out){out={old[0],old[1],old[2],old[3],old[4],old[5],50};return ValidRecord(out);}
    inline void Load(const Record& r,bool found){Reset();std::lock_guard lock(mutex);if(found){state.satiety=r[0]/1000000.0;state.automatic=r[1]!=0;state.manualFeeds=r[2];state.autoFeeds=r[3];state.points=r[4];state.hungerEnded=r[5];state.autoThreshold=static_cast<unsigned>(r[6]);}SKSE::log::info("DEV nutrition loaded: record={} satiety={:.6f} auto={} threshold={} legacy_manual_feeds={} auto_feeds={} np={} hunger_ended={}",found,state.satiety,state.automatic,state.autoThreshold,state.manualFeeds,state.autoFeeds,state.points,state.hungerEnded);}
}
