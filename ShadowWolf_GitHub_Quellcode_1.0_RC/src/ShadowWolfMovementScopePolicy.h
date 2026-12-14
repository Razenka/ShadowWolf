// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <atomic>
namespace ShadowWolf::MovementScopePolicy {
    constexpr std::uint32_t noCollision = 1u << 14;
    constexpr bool IsPair(std::uint32_t mover, std::uint32_t player, std::uint32_t hit, std::uint32_t wolf) noexcept {
        return player && wolf && player != wolf && mover == player && hit == wolf;
    }
    // A non-blocking lease serializes only our own player-movement mutation.
    // Never wait or acquire an engine lock inside the native callback.
    class InvocationLease {
        std::atomic_flag& flag;
        bool held;
    public:
        explicit InvocationLease(std::atomic_flag& value) noexcept : flag(value), held(!flag.test_and_set(std::memory_order_acquire)) {}
        ~InvocationLease() { if (held) flag.clear(std::memory_order_release); }
        InvocationLease(const InvocationLease&) = delete;
        InvocationLease& operator=(const InvocationLease&) = delete;
        bool Held() const noexcept { return held; }
    };
    // Own only the bit introduced by this scope. Never restore an entire word.
    class BitLease {
        std::uint32_t& word;
        bool owned;
    public:
        explicit BitLease(std::uint32_t& value) noexcept : word(value), owned(!(word & noCollision)) {
            if (owned) word |= noCollision;
        }
        ~BitLease() { if (owned) word &= ~noCollision; }
        BitLease(const BitLease&) = delete;
        BitLease& operator=(const BitLease&) = delete;
        bool Owns() const noexcept { return owned; }
    };
}
