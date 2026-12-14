// SPDX-License-Identifier: GPL-3.0-or-later
// ShadowWolf bounded request mailbox; own V2 prototype, no engine calls.
#pragma once
#include <atomic>
#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include "ShadowWolfFlightOwner.h"
namespace ShadowWolf::Research {
using U64=std::uint64_t;
enum class Stage { selection, arrival };
struct SelectionCandidate {
    std::uint32_t source=0,base=0,produce=0;
    unsigned category=0;
    FlightOwner::Position position{};
};
// One primary plus at most 63 alternatives from the existing 64-candidate list.
// This is not a cache or a second queue; entries belong to this request only.
struct SelectionBatch {
    std::array<SelectionCandidate,63> entries{};
    std::size_t count=0;
    bool Add(const SelectionCandidate& c) noexcept {
        if(count>=entries.size()||!c.source||!c.base||c.category>=5||
            (c.category>=3?c.produce!=0:c.produce==0)||!FlightOwner::Near(c.position,c.position,0))return false;
        entries[count++]=c;return true;
    }
    auto begin() const noexcept {return entries.cbegin();}
    auto end() const noexcept {return entries.cbegin()+count;}
};
struct Request { U64 epoch, sequence, deadline; std::uint32_t wolf, source, cell; Stage stage; FlightOwner::Launch launch{}; SelectionBatch alternatives{}; };
// Continue only after a target-specific pre-route refusal. A route attempt,
// activation, cancellation or global failure ends the entire selection.
template<class Outcome,class Try,class Current>
Outcome SelectCandidates(const Request& request,Try&& attempt,Current&& current){
    if(!current())return {};
    auto result=attempt(request,static_cast<const SelectionCandidate*>(nullptr));
    if(!result.retrySelection||result.clear||result.rays)return result;
    for(const auto& candidate:request.alternatives){
        if(!current())return {};
        result=attempt(request,&candidate);
        if(!result.retrySelection||result.clear||result.rays)return result;
    }
    return {};
}
struct Result { Request request; bool clear; unsigned rays; };
class Handoff {
    enum class State { empty, queued, running, complete };
    std::mutex mutex;
    std::atomic<U64> epoch{1};
    // A consumer lease is distinct from logical validity. Cancellation may
    // invalidate a result, but cannot end the physical engine call.
    std::atomic<U64> runningSequence{0};
    State state=State::empty;
    Request request{};
    Result result{};
    U64 sequence=0;
    bool Current(const Request& r,U64 now) const noexcept {
        return r.epoch==epoch.load() && now<r.deadline;
    }
    void Prune(U64 now) noexcept {
        if(state==State::running){
            // A running lease must never be pruned on deadline/epoch alone.
            if(runningSequence.load()==0)state=State::empty;
            return;
        }
        if(state!=State::empty&&!Current(request,now))state=State::empty;
    }
    bool Matches(const Request& r) const noexcept {
        return r.epoch==request.epoch&&r.sequence==request.sequence;
    }
public:
    U64 Epoch() const noexcept {return epoch.load();}
    // Invalidation never waits for the consumer; it cannot interrupt a native call
    // already underway. Only subsequent result acceptance is invalidated.
    void Invalidate() noexcept {epoch.fetch_add(1);}
    std::optional<Request> Submit(U64 expected,U64 now,U64 deadline,std::uint32_t wolf,std::uint32_t source,std::uint32_t cell,Stage stage,FlightOwner::Launch launch={},const SelectionBatch& alternatives={}) {
        std::unique_lock lock(mutex,std::try_to_lock);
        if(!lock)return {};
        Prune(now);
        if(state!=State::empty||expected!=Epoch()||deadline<=now||!wolf||!source||!cell)return {};
        request={expected,++sequence,deadline,wolf,source,cell,stage,launch,alternatives};state=State::queued;return request;
    }
    // Caller must prove thread AND engine phase independently. Nothing runs here.
    std::optional<Request> Take(U64 now,bool threadVerified,bool phaseVerified) {
        if(!threadVerified||!phaseVerified)return {};
        std::unique_lock lock(mutex,std::try_to_lock);
        if(!lock)return {};
        Prune(now);if(state!=State::queued)return {};
        runningSequence.store(request.sequence);state=State::running;return request;
    }
    bool StillCurrent(const Request& r,U64 now) const noexcept {return Current(r,now);}
    // Called exactly once by the consumer after all engine work has returned.
    // If the result lock is contended, discard the result but release the
    // physical lease; the next operation may safely prune the abandoned slot.
    // Never call Finish from a cancellation path or while native work runs.
    bool Finish(const Request& r,U64 now,bool clear,unsigned rays) {
        if(!r.sequence||runningSequence.load()!=r.sequence)return false;
        std::unique_lock lock(mutex,std::try_to_lock);
        if(!lock){
            auto expected=r.sequence;
            runningSequence.compare_exchange_strong(expected,0);
            return false;
        }
        if(state!=State::running||!Matches(r)||runningSequence.load()!=r.sequence)return false;
        const bool valid=Current(r,now)&&rays<=(request.stage==Stage::selection?28u:2u);
        if(valid){result={request,clear,rays};state=State::complete;}
        else state=State::empty;
        runningSequence.store(0);
        return valid;
    }
    std::optional<Result> Poll(const Request& r,U64 now) {
        std::unique_lock lock(mutex,std::try_to_lock);
        if(!lock)return {};
        Prune(now);if(state!=State::complete||!Matches(r)||!Current(r,now))return {};
        state=State::empty;return result;
    }
};
}
