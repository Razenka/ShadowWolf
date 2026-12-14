// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
namespace ShadowWolf::TimePolicy {
    enum class Sample { accepted, invalid, gap, jump };
    inline Sample Classify(double before,double after,std::uint64_t ms,double oldScale,double scale,std::uint64_t permittedGapMs=3000) noexcept {
        if(!std::isfinite(before)||!std::isfinite(after)||before<0||after<before ) return Sample::invalid;
        if(ms>permittedGapMs) return Sample::gap;
        const auto delta=after-before;
        if(!std::isfinite(oldScale)||!std::isfinite(scale)||oldScale<0||scale<0) return delta<=1 ? Sample::accepted : Sample::jump; // legacy fallback
        // Allow calendar float quantization and sampling jitter; reject only anomalous jumps.
        const double tolerance=(std::max)(0.005, std::abs(after)*2.0e-7);
        const double expected=(std::max)(oldScale,scale)*static_cast<double>(ms)/3600000.0;
        return delta<=expected*2.0+tolerance ? Sample::accepted : Sample::jump;
    }
    inline bool ActiveDelta(double before,double after,std::uint64_t ms,double oldScale,double scale,std::uint64_t permittedGapMs=3000) noexcept {
        return Classify(before,after,ms,oldScale,scale,permittedGapMs)==Sample::accepted;
    }
    inline double RestDelta(double before,double after) noexcept {
        return std::isfinite(before)&&std::isfinite(after)&&before>=0&&after>=before?after-before:0.0;
    }
}
