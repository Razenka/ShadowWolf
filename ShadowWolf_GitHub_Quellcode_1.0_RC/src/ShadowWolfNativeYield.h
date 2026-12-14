// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace ShadowWolf::Gathering {
    enum class NativeYieldStatus { unavailable, invalid, estimated };
    struct NativeYieldEstimate {
        NativeYieldStatus status=NativeYieldStatus::unavailable;
        unsigned units=0;
        float base=0,threshold=0,evaluated=0;
        const char* reason="unavailable";
        // Refuse any unverified, invalid, zero or oversized estimate before activation.
        // This is a conservative gate, not a bound on a second engine evaluation.
        bool Allows(unsigned limit) const noexcept {
            return status==NativeYieldStatus::estimated&&units>0&&units<=limit;
        }
    };
    // SE 1.5.97, direct-ingredient, non-player activation evidence from xi7.
    // A matching fingerprint is a prerequisite for a diagnostic prediction,
    // never a proof that a second perk evaluation gives the same result.
    inline constexpr std::uintptr_t kYieldCalculationRva=0x19CB33;
    inline constexpr std::uintptr_t kYieldNonPlayerDepositRva=0x19CD90;
    inline constexpr std::uintptr_t kYieldEntryPointRva=0x32ECE0;
    inline constexpr std::uintptr_t kYieldBaseRva=0x15232D8;
    inline constexpr std::uintptr_t kYieldThresholdRva=0x1536B98;
    inline constexpr std::size_t kYieldCalculationSize=76,kYieldNonPlayerDepositSize=26;
    inline constexpr std::uint64_t kYieldCalculationHash=0x5874F6A948E6C5F8ull;
    inline constexpr std::uint64_t kYieldNonPlayerDepositHash=0xA5D5A9E071F32D84ull;
    inline std::uint64_t YieldFingerprint(const void* data,std::size_t size) noexcept {
        const auto* bytes=static_cast<const unsigned char*>(data);
        std::uint64_t h=14695981039346656037ull;
        for(std::size_t i=0;i<size;++i){h^=bytes[i];h*=1099511628211ull;}
        return h;
    }
    inline bool YieldRegionContains(std::uintptr_t address,std::size_t size,std::uintptr_t region,std::size_t extent) noexcept {
        return size>0&&size<=kYieldCalculationSize&&address>=region&&address-region<=extent&&size<=extent-(address-region);
    }
    inline bool YieldAddress(std::uintptr_t base,std::uintptr_t rva,std::size_t size,std::uintptr_t& address) noexcept {
        constexpr auto max=(std::numeric_limits<std::uintptr_t>::max)();
        if(!base||!size||size>kYieldCalculationSize||rva>max-base)return false;
        address=base+rva;return size-1<=max-address;
    }
    inline bool ValidYieldInputs(float base,float threshold) noexcept {
        return std::isfinite(base)&&base>=0.f&&base<65536.f&&std::isfinite(threshold)&&threshold>=0.f&&threshold<=1.f;
    }
    // Reproduce the observed truncate + fractional comparison for its safe
    // unsigned-16-bit domain. Refuse rather than emulate wrap/NaN/overflow.
    inline NativeYieldEstimate EstimateNativeYield(float base,float threshold,float evaluated) noexcept {
        NativeYieldEstimate out{NativeYieldStatus::invalid,0,base,threshold,evaluated,"invalid_quantity"};
        if(!ValidYieldInputs(base,threshold)||!std::isfinite(evaluated)||evaluated<0.f||evaluated>=65536.f)return out;
        const auto whole=static_cast<unsigned>(evaluated);
        const auto units=whole+static_cast<unsigned>(evaluated-static_cast<float>(whole)>=threshold);
        if(units>65535u)return out;
        out.status=NativeYieldStatus::estimated;out.units=units;out.reason="estimated";return out;
    }
    // Only read the two verified instruction windows and two scalar constants.
    // The evaluator calls the documented perk API, not an arbitrary address.
    template<class Read,class Evaluate>
    NativeYieldEstimate ProbeNativeYield(std::uintptr_t entryRva,Read&& read,Evaluate&& evaluate) {
        NativeYieldEstimate unavailable{};
        unavailable.reason="entrypoint_mismatch";
        if(entryRva!=kYieldEntryPointRva)return unavailable;
        std::array<unsigned char,kYieldCalculationSize> calculation{};
        std::array<unsigned char,kYieldNonPlayerDepositSize> deposit{};
        unavailable.reason="calculation_fingerprint";
        if(!read(kYieldCalculationRva,calculation.data(),calculation.size(),true)||
            YieldFingerprint(calculation.data(),calculation.size())!=kYieldCalculationHash)return unavailable;
        unavailable.reason="deposit_fingerprint";
        if(!read(kYieldNonPlayerDepositRva,deposit.data(),deposit.size(),true)||
            YieldFingerprint(deposit.data(),deposit.size())!=kYieldNonPlayerDepositHash)return unavailable;
        float base=0,threshold=0;
        unavailable.reason="constant_read";
        if(!read(kYieldBaseRva,&base,sizeof(base),false)||!read(kYieldThresholdRva,&threshold,sizeof(threshold),false))return unavailable;
        if(!ValidYieldInputs(base,threshold))return {NativeYieldStatus::invalid,0,base,threshold,base,"invalid_constants"};
        float evaluated=base;
        evaluate(evaluated);
        return EstimateNativeYield(base,threshold,evaluated);
    }
}
