// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <atomic>
#include <cstdint>
namespace ShadowWolf::UpdateObservation {
    enum class Phase : unsigned { startup, loading, ready, unavailable };
    enum class Thread : unsigned { unknown, main, other };
    enum class Pause : unsigned { unknown, running, paused };
    // A recent, completed main-thread callback is evidence of reachability,
    // not proof of an exclusive VTable slot or of future engine safety.
    struct Reachability {
        static constexpr std::uint64_t maxAgeMs=5000;
        static constexpr std::uint64_t interval=16;
        std::atomic<std::uint64_t> lastRunning{0};
        void Reset() noexcept {lastRunning.store(0);}
        void Mark(Phase p,Thread t,Pause pause,std::uint64_t now) noexcept {
            if(p==Phase::ready&&t==Thread::main&&pause==Pause::running&&now)lastRunning.store(now);
        }
        static bool Recent(std::uint64_t last,std::uint64_t now) noexcept {
            return last&&now>=last&&now-last<=maxAgeMs;
        }
        static bool Due(std::uint64_t n) noexcept {return n==1||n%interval==0;}
    };
    // Process-wide bounded observations, not a scheduler or an engine-phase proof.
    struct Samples {
        std::atomic<Phase> phase{Phase::startup};
        std::atomic<std::uint64_t> calls{0}, seen{0};
        std::atomic<unsigned> inFlight{0};
        std::atomic_bool overlapReported{false};
        static constexpr std::uint64_t interval=120;
        bool Due(std::uint64_t n) const noexcept {return n==1 || n%interval==0;}
        static Thread Classify(unsigned current,unsigned main) noexcept {
            return !current||!main?Thread::unknown:current==main?Thread::main:Thread::other;
        }
        bool First(Phase p,Thread t,Pause pause) noexcept {
            if(t!=Thread::main)pause=Pause::unknown;
            const unsigned bit=static_cast<unsigned>(p)*9+static_cast<unsigned>(t)*3+static_cast<unsigned>(pause);
            const auto mask=std::uint64_t{1}<<bit;
            return !(seen.fetch_or(mask,std::memory_order_relaxed)&mask);
        }
    };
}
