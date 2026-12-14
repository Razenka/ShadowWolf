// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
namespace ShadowWolf::MovementChainPolicy {
    enum class Kind { unknown, direct, indirect, overflow };
    struct Step { Kind kind; std::uint64_t address; };
    constexpr Step Relative(std::uint64_t ip, unsigned length, std::uint32_t displacement, bool indirect) noexcept {
        constexpr auto max=(std::numeric_limits<std::uint64_t>::max)();
        if(ip>max-length)return {Kind::overflow,0};
        const auto next=ip+length;
        const auto type=indirect?Kind::indirect:Kind::direct;
        if(displacement&0x80000000u){
            const auto back=0x100000000ull-displacement;
            if(next<back)return {Kind::overflow,0};
            return {type,next-back};
        }
        if(next>max-displacement)return {Kind::overflow,0};
        return {type,next+displacement};
    }
    constexpr std::uint32_t U32(const std::array<std::uint8_t,12>& bytes, std::size_t offset) noexcept {
        return std::uint32_t(bytes[offset]) | (std::uint32_t(bytes[offset+1])<<8) |
            (std::uint32_t(bytes[offset+2])<<16) | (std::uint32_t(bytes[offset+3])<<24);
    }
    // Recognize only unconditional transfer stubs. Never follow a CALL or an arbitrary instruction.
    constexpr Step Decode(std::uint64_t ip,const std::array<std::uint8_t,12>& b,std::size_t n) noexcept {
        if(n>=6 && b[0]==0xff && b[1]==0x25)return Relative(ip,6,U32(b,2),true);
        if(n>=5 && b[0]==0xe9)return Relative(ip,5,U32(b,1),false);
        if(n>=2 && b[0]==0xeb){
            const std::uint32_t disp=b[1]&0x80?0xffffff00u|b[1]:b[1];
            return Relative(ip,2,disp,false);
        }
        if(n>=12 && b[0]==0x48 && b[1]==0xb8 && b[10]==0xff && b[11]==0xe0){
            return {Kind::direct,std::uint64_t(U32(b,2))|(std::uint64_t(U32(b,6))<<32)};
        }
        return {Kind::unknown,0};
    }
    inline constexpr std::size_t kMaxHops=4;
    constexpr bool Seen(const std::array<std::uint64_t,kMaxHops>& previous,std::size_t count,std::uint64_t address) noexcept {
        for(std::size_t i=0;i<count && i<previous.size();++i)if(previous[i]==address)return true;
        return false;
    }
}
