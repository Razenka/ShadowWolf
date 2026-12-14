// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cstdint>
#include <limits>
namespace ShadowWolf::MovementSitePolicy {
    enum class Kind { other, call, jump, overflow };
    struct Result { Kind kind; std::uint64_t target; };
    // Decode just the 5-byte x64 relative branch; no ABI inference.
    constexpr Result Decode(std::uint64_t site, const std::array<std::uint8_t,5>& bytes) noexcept {
        if (bytes[0]!=0xE8 && bytes[0]!=0xE9) return {Kind::other,0};
        constexpr auto max=(std::numeric_limits<std::uint64_t>::max)();
        if(site>max-5) return {Kind::overflow,0};
        const auto next=site+5;
        const std::uint32_t raw=std::uint32_t(bytes[1]) | (std::uint32_t(bytes[2])<<8) |
            (std::uint32_t(bytes[3])<<16) | (std::uint32_t(bytes[4])<<24);
        std::uint64_t target=0;
        if(raw&0x80000000u){
            const auto back=0x100000000ull-raw;
            if(next<back) return {Kind::overflow,0};
            target=next-back;
        }else{
            if(next>max-raw) return {Kind::overflow,0};
            target=next+raw;
        }
        return {bytes[0]==0xE8?Kind::call:Kind::jump,target};
    }
}
