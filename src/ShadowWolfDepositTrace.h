// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <cstddef>
#include <array>
#include <limits>
namespace ShadowWolf::Gathering {
    // Diagnostic window only: never authorizes or installs a hook.
    struct DepositTraceWindow {std::uintptr_t start=0;std::size_t size=0;};
    inline DepositTraceWindow DepositCallWindow(std::uintptr_t begin,std::uintptr_t end,std::uintptr_t ret) noexcept {
        if(!begin||end<=begin||ret<=begin||ret>end)return {};
        const auto before=ret-begin<64?ret-begin:64;
        const auto after=end-ret<8?end-ret:8;
        return {ret-before,static_cast<std::size_t>(before+after)};
    }
    inline DepositTraceWindow DepositEntryWindow(std::uintptr_t begin,std::uintptr_t end) noexcept {
        if(!begin||end<=begin)return {};
        return {begin,static_cast<std::size_t>(end-begin<32?end-begin:32)};
    }
    inline constexpr std::size_t kDepositTraceFunctionCap=768;
    inline DepositTraceWindow DepositFunctionChunk(std::uintptr_t begin,std::uintptr_t end,std::size_t offset) noexcept {
        if(!begin||end<=begin||end-begin>kDepositTraceFunctionCap||offset>=end-begin)return {};
        const auto remaining=end-begin-offset;
        return {begin+offset,static_cast<std::size_t>(remaining<64?remaining:64)};
    }
    // xi7: event-dispatch frames 1/2 were captured in xi6. Inspect their
    // callers instead; a runtime-function range is not a proven symbol/ABI.
    inline constexpr unsigned kDepositCallerFrames=6;
    inline constexpr std::size_t kDepositCallerFunctionCap=3072;
    inline std::size_t DepositCallerBodyCap(unsigned ordinal) noexcept {
        return ordinal>=3&&ordinal<=kDepositCallerFrames?kDepositCallerFunctionCap:0;
    }
    inline DepositTraceWindow DepositCallerChunk(std::uintptr_t begin,std::uintptr_t end,
        std::size_t offset,unsigned ordinal) noexcept {
        const auto cap=DepositCallerBodyCap(ordinal);
        if(!cap||!begin||end<=begin||end-begin>cap||offset>=end-begin)return {};
        const auto remaining=end-begin-offset;
        return {begin+offset,static_cast<std::size_t>(remaining<64?remaining:64)};
    }
    inline bool DepositTraceInsideRegion(DepositTraceWindow w,std::uintptr_t base,std::size_t size) noexcept {
        return w.size&&w.size<=72&&w.start>=base&&w.start-base<=size&&w.size<=size-(w.start-base);
    }
    // E8 in the five bytes before a return PC is only a possible rel32 call;
    // x86 instructions are variable length. Do not treat this as a disassembly.
    inline std::uintptr_t DepositRel32Candidate(DepositTraceWindow w,const std::uint8_t* bytes,std::uintptr_t ret) noexcept {
        if(!bytes||!w.size||w.size>72||ret<w.start||ret-w.start<5||ret-w.start>w.size)return 0;
        const auto i=static_cast<std::size_t>(ret-w.start-5);
        if(bytes[i]!=0xE8)return 0;
        const std::uint32_t raw=std::uint32_t(bytes[i+1])|(std::uint32_t(bytes[i+2])<<8)|(std::uint32_t(bytes[i+3])<<16)|(std::uint32_t(bytes[i+4])<<24);
        const std::int64_t delta=raw<=0x7FFFFFFFu?std::int64_t(raw):std::int64_t(raw)-0x100000000LL;
        if(delta<0){const auto n=static_cast<std::uintptr_t>(-delta);return n<ret?ret-n:0;}
        const auto n=static_cast<std::uintptr_t>(delta);
        return n<=(std::numeric_limits<std::uintptr_t>::max)()-ret?ret+n:0;
    }
}
