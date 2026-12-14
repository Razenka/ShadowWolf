// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ShadowWolfMainThreadHandoff.h"
#include <chrono>
namespace ShadowWolf::ProbeTrial {
    // Single command mailbox; no process-lifetime collection quota.
    inline constexpr unsigned maxRays=7;
    inline Research::Handoff mailbox;
    inline std::atomic_bool enabled{false},ready{false},queued{false},running{false},flightWork{false};
    inline std::atomic_bool saveBarrier{false};
    bool HookRecent() noexcept; // cheap heartbeat check before discovery
    bool CheckHook() noexcept; // defined by the existing plugin entry point
    inline bool Busy() noexcept {return queued.load()||running.load()||flightWork.load();}
    void PumpFlight(bool allowed);
    inline std::atomic_bool abortFlight{false};
    inline void AbortFlight() noexcept {abortFlight.store(true);}
    // Serialize the short publication/take transaction, never the engine call.
    inline std::mutex publication;
    inline std::optional<Research::Request> pending;
    inline std::uint64_t Now() noexcept {
        return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
    }
    inline void Invalidate() noexcept {
        mailbox.Invalidate();
        std::unique_lock lock(publication,std::try_to_lock);
        if(lock){pending.reset();queued.store(false);}
    }
    inline void SetReady(bool value) noexcept {
        ready.store(false);Invalidate();AbortFlight();if(!value)saveBarrier.store(false);ready.store(value);
    }
    // Existing monitor can clear expired publications even when Update has stopped.
    inline void ExpirePending(std::uint64_t now) noexcept {
        if(!queued.load())return;
        std::unique_lock lock(publication,std::try_to_lock);
        if(lock&&pending&&(!ready.load()||!enabled.load()||saveBarrier.load()||!mailbox.StillCurrent(*pending,now))){pending.reset();queued.store(false);}
    }
    inline void BeginSave() noexcept {saveBarrier.store(true);Invalidate();AbortFlight();}
    inline void ResumeAfterSave() noexcept {saveBarrier.store(false);}
    inline bool Submit(std::uint32_t wolf,std::uint32_t source,std::uint32_t cell,FlightOwner::Launch launch={},std::uint64_t selectionEpoch=0,const Research::SelectionBatch& alternatives={}) {
        if(!enabled.load()||!ready.load()||saveBarrier.load()||running.load()||flightWork.load())return false;
        const auto expectedEpoch=selectionEpoch?selectionEpoch:mailbox.Epoch();
        std::unique_lock lock(publication,std::try_to_lock);
        if(!lock||!ready.load()||!enabled.load()||saveBarrier.load()||running.load()||flightWork.load())return false;
        const auto now=Now();
        if(pending&&!mailbox.StillCurrent(*pending,now)){pending.reset();queued.store(false);}
        if(pending)return false;
        if(!ready.load()||!enabled.load()||saveBarrier.load()||expectedEpoch!=mailbox.Epoch())return false;
        auto ticket=mailbox.Submit(expectedEpoch,now,now+15000,wolf,source,cell,Research::Stage::selection,launch,alternatives);
        if(!ticket)return false;
        pending=*ticket;queued.store(true);
        return true;
    }
    struct Outcome {bool clear=false;unsigned rays=0;bool retrySelection=false;};
    Outcome Run(const Research::Request& request);
    template<class Runner> bool Consume(bool mainThread,bool activeWorld,Runner&& run) {
        if(!mainThread||!activeWorld||!enabled.load()||!ready.load()||saveBarrier.load()||!queued.load())return false;
        std::optional<Research::Request> request;
        {
            std::unique_lock lock(publication,std::try_to_lock);
            if(!lock||!pending)return false;
            const auto now=Now();
            if(!ready.load()||!enabled.load()||saveBarrier.load()||!mailbox.StillCurrent(*pending,now)){pending.reset();queued.store(false);return false;}
            request=mailbox.Take(now,true,true); // diagnostic permission, not proof of physics phase
            if(!request)return false; // keep published ticket on transient contention
            running.store(true);pending.reset();queued.store(false);
        }
        struct Release {~Release(){running.store(false);}} release;
        Outcome result{};
        try {
            if(ready.load()&&enabled.load()&&!saveBarrier.load()&&mailbox.StillCurrent(*request,Now()))result=run(*request);
        } catch(...) {
            AbortFlight();
            (void)mailbox.Finish(*request,Now(),false,0);
            (void)mailbox.Poll(*request,Now());
            return false;
        }
        // Exclusive lease ends only after Run returns. The engine owner may commit a freshly checked path before returning; the mailbox result itself is never permission.
        if(result.rays>maxRays){result.clear=false;result.rays=0;}
        if(mailbox.Finish(*request,Now(),result.clear,result.rays)) (void)mailbox.Poll(*request,Now());
        return true;
    }
}
