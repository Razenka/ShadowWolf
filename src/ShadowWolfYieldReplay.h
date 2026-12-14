// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ShadowWolfNativeYield.h"
#include <cstring>
namespace ShadowWolf::Gathering {
    // The exact CALL site in the recorded SE 1.5.97 direct-ingredient path.
    inline constexpr std::uintptr_t kYieldCallRva=0x19CB53;
    inline constexpr auto kYieldCallOffset=kYieldCallRva-kYieldCalculationRva;
    using YieldCallBytes=std::array<unsigned char,5>;
    inline bool EncodeYieldCall(std::uintptr_t site,std::uintptr_t target,YieldCallBytes& out) noexcept {
        constexpr auto max=(std::numeric_limits<std::uintptr_t>::max)();
        if(!site||!target||site>max-5)return false;
        const auto next=site+5;
        std::int64_t delta=0;
        if(target>=next){if(target-next>0x7fffffffu)return false;delta=static_cast<std::int64_t>(target-next);}
        else {if(next-target>0x80000000u)return false;delta=-static_cast<std::int64_t>(next-target);}
        const auto bits=static_cast<std::uint32_t>(delta);
        out[0]=0xe8;for(unsigned i=0;i<4;++i)out[i+1]=static_cast<unsigned char>(bits>>(8*i));return true;
    }
    inline bool NormalizeYieldCall(std::array<unsigned char,kYieldCalculationSize>& bytes,const YieldCallBytes& installed) noexcept {
        YieldCallBytes original{};
        if(!EncodeYieldCall(kYieldCallRva,kYieldEntryPointRva,original))return false;
        for(unsigned i=0;i<5;++i)if(bytes[kYieldCallOffset+i]!=installed[i])return false;
        for(unsigned i=0;i<5;++i)bytes[kYieldCallOffset+i]=original[i];
        return YieldFingerprint(bytes.data(),bytes.size())==kYieldCalculationHash;
    }
    // Complete function windows observed in the SE 1.5.97 xi7 log. These
    // strengthen the pre-activation check, but do not cover called functions
    // or prove an upper bound against arbitrary third-party modifications.
    inline constexpr std::uintptr_t kYieldPathActivationRva=0x19CA00;
    inline constexpr std::uintptr_t kYieldPathWrapperRva=0x28D960;
    inline constexpr std::uintptr_t kYieldPathInventoryRva=0x1D9E10;
    inline constexpr std::size_t kYieldPathActivationSize=1070,kYieldPathWrapperSize=115,kYieldPathInventorySize=2585;
    inline constexpr std::uint64_t kYieldPathActivationHash=0x5C9EBC8EF5E54F28ull;
    inline constexpr std::uint64_t kYieldPathWrapperHash=0x8B82FFAABED696A4ull;
    inline constexpr std::uint64_t kYieldPathInventoryHash=0xA0EEBF5572087FC1ull;
    inline bool YieldPathRange(std::uintptr_t rva,std::size_t size) noexcept {
        return (rva==kYieldPathActivationRva&&size==kYieldPathActivationSize)||
            (rva==kYieldPathWrapperRva&&size==kYieldPathWrapperSize)||
            (rva==kYieldPathInventoryRva&&size==kYieldPathInventorySize);
    }
    inline bool YieldPathAddress(std::uintptr_t base,std::uintptr_t rva,std::size_t size,std::uintptr_t& address) noexcept {
        constexpr auto max=(std::numeric_limits<std::uintptr_t>::max)();
        if(!base||!YieldPathRange(rva,size)||rva>max-base)return false;
        address=base+rva;return size-1<=max-address;
    }
    inline bool YieldPathRegionContains(std::uintptr_t address,std::size_t size,std::uintptr_t region,std::size_t extent) noexcept {
        return size>0&&size<=kYieldPathInventorySize&&address>=region&&address-region<=extent&&size<=extent-(address-region);
    }
    enum class YieldPathStatus { verified, activation, wrapper, inventory };
    template<class Read>
    YieldPathStatus VerifyYieldPath(const YieldCallBytes& installed,Read&& read) {
        std::array<unsigned char,kYieldPathActivationSize> activation{};
        constexpr auto offset=kYieldCallRva-kYieldPathActivationRva;
        static_assert(offset+5<=activation.size());
        if(!read(kYieldPathActivationRva,activation.data(),activation.size()))return YieldPathStatus::activation;
        YieldCallBytes original{};
        if(!EncodeYieldCall(kYieldCallRva,kYieldEntryPointRva,original))return YieldPathStatus::activation;
        for(unsigned i=0;i<5;++i)if(activation[offset+i]!=installed[i])return YieldPathStatus::activation;
        for(unsigned i=0;i<5;++i)activation[offset+i]=original[i];
        if(YieldFingerprint(activation.data(),activation.size())!=kYieldPathActivationHash)return YieldPathStatus::activation;
        std::array<unsigned char,kYieldPathWrapperSize> wrapper{};
        if(!read(kYieldPathWrapperRva,wrapper.data(),wrapper.size())||YieldFingerprint(wrapper.data(),wrapper.size())!=kYieldPathWrapperHash)return YieldPathStatus::wrapper;
        std::array<unsigned char,kYieldPathInventorySize> inventory{};
        if(!read(kYieldPathInventoryRva,inventory.data(),inventory.size())||YieldFingerprint(inventory.data(),inventory.size())!=kYieldPathInventoryHash)return YieldPathStatus::inventory;
        return YieldPathStatus::verified;
    }
    // Scope exists only during the one private synchronous ActivateRef call.
    // No original call is suppressed unless both identities and the scalar
    // context match, and the preflight already allowed the rounded amount.
    struct YieldReplay {
        const void* wolf=nullptr;
        const void* produce=nullptr;
        NativeYieldEstimate estimate{};
        unsigned limit=0;
        bool used=false,unexpected=false;
        bool Try(unsigned entry,const void* owner,const void* item,float* amount,float threshold) noexcept {
            if(owner!=wolf||!wolf)return false;
            if(entry!=87||item!=produce||!produce||!amount||used||unexpected||
                *amount!=estimate.base||threshold!=estimate.threshold||!estimate.Allows(limit)||
                EstimateNativeYield(estimate.base,estimate.threshold,estimate.evaluated).units!=estimate.units){unexpected=true;return false;}
            *amount=estimate.evaluated;used=true;return true;
        }
        bool Confirmed() const noexcept {return used&&!unexpected;}
    };
}
