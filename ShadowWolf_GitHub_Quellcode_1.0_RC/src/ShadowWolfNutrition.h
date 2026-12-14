// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
namespace ShadowWolf::Nutrition {
    enum class Mode { realm, follow, wait, collect, rest };
    inline double Need(unsigned level) { return 20.0+50.0*std::pow((std::clamp(level,1u,100u)-1)/99.0,1.5); }
    inline double Multiplier(Mode m) { return m==Mode::realm?0:m==Mode::wait||m==Mode::rest?0.5:1.0; }
    struct State {
        double satiety=100;
        bool automatic=true;
        unsigned autoThreshold=50;
        static constexpr bool ValidThreshold(unsigned value){return value>=5&&value<=95;}
        std::uint64_t manualFeeds=0,autoFeeds=0,points=0,hungerEnded=0;
        bool Hungry() const { return satiety<=0; }
        // Returns the fraction of this interval during which regeneration is allowed.
        double Advance(double hours,Mode mode) {
            if(!std::isfinite(hours)||hours<=0)return Hungry()?0:1;
            const double loss=hours*100.0/24.0*Multiplier(mode);
            const double fraction=Hungry()?0:loss>0?(std::min)(1.0,satiety/loss):1;
            satiety=(std::max)(0.0,satiety-loss);return fraction;
        }
        bool WantsFood() const {return automatic&&satiety<=autoThreshold;}
        bool Fits(unsigned np,unsigned level) const {return np>0 && np <= (100.0-satiety)*Need(level)/100.0+1e-8;}
        void Feed(unsigned np,unsigned level) { const bool hungry=Hungry();satiety=(std::min)(100.0,satiety+100.0*np/Need(level));points+=np;if(hungry&&!Hungry())++hungerEnded; }
    };
}
