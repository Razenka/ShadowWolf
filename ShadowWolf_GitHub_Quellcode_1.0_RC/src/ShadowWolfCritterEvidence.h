// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>
#include <limits>
namespace ShadowWolf::Gathering {
    // Diagnostic limits only. No value returned here grants activation rights.
    inline constexpr std::size_t kCritterEvidenceCap=8192;
    inline constexpr std::size_t kCritterEvidenceChunk=64;
    struct CritterCodeWindow {std::uintptr_t start=0;std::size_t size=0;};
    inline bool CritterEvidenceRange(std::uintptr_t address,std::size_t size,
        std::uintptr_t region,std::size_t regionSize) noexcept {
        return address&&size&&address>=region&&address-region<=regionSize&&
            size<=regionSize-(address-region)&&size-1<=(std::numeric_limits<std::uintptr_t>::max)()-address;
    }
    inline CritterCodeWindow CritterEvidenceWindow(std::uintptr_t image,std::uintptr_t begin,
        std::uintptr_t end,std::size_t offset) noexcept {
        if(!image||begin<image||end<=begin||end-begin>kCritterEvidenceCap||offset>=end-begin)return {};
        const auto remaining=end-begin-offset;
        return {begin+offset,static_cast<std::size_t>(remaining<kCritterEvidenceChunk?remaining:kCritterEvidenceChunk)};
    }
    struct InsectEvidenceBudget {
        unsigned inspected=0,recognized=0,reported=0;
        static constexpr unsigned maxInspected=24,maxReported=6;
        bool TryInspect() noexcept {if(inspected>=maxInspected)return false;++inspected;return true;}
        bool Recognized() noexcept {++recognized;if(reported>=maxReported)return false;++reported;return true;}
    };
}
