// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
namespace ShadowWolf::Gathering {
    enum class ScanOutcome { incomplete, empty, candidate, search_deferred };
    struct ScanLocation {
        std::uint32_t wolf{}, wolfCell{}, playerCell{};
        double x{}, y{}, z{};
        bool Valid() const noexcept {return wolf&&wolfCell&&playerCell&&std::isfinite(x)&&std::isfinite(y)&&std::isfinite(z);}
        bool SameCell(const ScanLocation& o) const noexcept {return wolf==o.wolf&&wolfCell==o.wolfCell&&playerCell==o.playerCell;}
        bool Near(const ScanLocation& o,double threshold=210.0) const noexcept {
            const auto dx=x-o.x,dy=y-o.y,dz=z-o.z;
            return dx*dx+dy*dy+dz*dz<threshold*threshold; // 3 m, same conversion as scanner
        }
    };
    class ScanCadence {
        ScanLocation anchor{};
        unsigned misses=0;
        std::uint64_t lastSearch=0;
        bool searched=false;
        double movement=210.0;
    public:
        void Reset() noexcept {anchor={};misses=0;}
        void ResetAll() noexcept {Reset();searched=false;lastSearch=0;}
        bool SearchDue(std::uint64_t now) const noexcept {return !searched||now<lastSearch||now-lastSearch>=Interval(10000);}
        std::uint32_t SearchRemaining(std::uint64_t now) const noexcept {
            if(SearchDue(now))return 1;
            return static_cast<std::uint32_t>(Interval(10000)-(now-lastSearch));
        }
        bool PermitSearch(std::uint64_t now) noexcept {
            if(!SearchDue(now))return false;
            searched=true;lastSearch=now;return true;
        }
        void Observe(ScanLocation here,double range=3.0) noexcept {
            movement=std::clamp(range*35.0,70.0,525.0);
            if(misses&&(!here.Valid()||!here.SameCell(anchor)||!here.Near(anchor,movement)))Reset();
        }
        void Result(ScanOutcome result,ScanLocation here) noexcept {
            if(misses&&(!here.Valid()||!here.SameCell(anchor)||!here.Near(anchor,movement)))Reset();
            if(result!=ScanOutcome::empty||!here.Valid()){Reset();return;}
            if(!misses)anchor=here;
            misses=(std::min)(misses+1u,4u);
        }
        std::uint64_t Interval(std::uint64_t base) const noexcept {
            // Never shorten the configured interval, including very slow settings.
            if(!base)return 0;
            base=std::max<std::uint64_t>(10000,base);
            if(!misses||base>=120000)return base;
            return std::min<std::uint64_t>(120000,base*(1u<<misses));
        }
    };
}
