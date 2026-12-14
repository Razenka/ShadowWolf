// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ShadowWolfTimePolicy.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
namespace ShadowWolf::Energy {
    enum class Mode { unavailable, follow, wait, realm };
    enum class Skip { none, wait, sleep };
    enum class Setting { capacity, regeneration, consumption };
    struct Settings { std::uint32_t capacity=100, regeneration=100, consumption=100; };
    inline bool ValidPercent(std::uint32_t p) noexcept { return p<=500 && p%5==0; }
    inline bool Valid(Settings s) noexcept { return ValidPercent(s.capacity)&&ValidPercent(s.regeneration)&&ValidPercent(s.consumption); }
    inline double Progress(unsigned level) noexcept {
        const double t=(std::clamp(level,1u,100u)-1)/99.0; return t*t;
    }
    inline double Capacity(unsigned level, Settings s) noexcept { return (100.0+900.0*Progress(level))*s.capacity/100.0; }
    inline double BaseRate(unsigned level, Settings s) noexcept { return 0.3*(1.0+1.5*Progress(level))*s.regeneration/100.0; }
    inline double UnitCost(unsigned level, Settings s) noexcept { return 10.0*(1.0-0.45*Progress(level))*s.consumption/100.0; }
    inline double Multiplier(Mode m, Skip skip=Skip::none) noexcept {
        if(m==Mode::unavailable) return 0;
        return (std::max)(m==Mode::realm?2.5:m==Mode::wait?1.5:1.0,skip==Skip::sleep?2.0:skip==Skip::wait?1.5:0.0);
    }
    struct Snapshot { double current, maximum, baseRate, modeRate, unitCost; Settings settings; };
    struct State {
        Settings settings{};
        double current=100.0;
        Mode mode=Mode::unavailable;
        std::uint64_t last=0;
        bool sampled=false;
        Skip skip=Skip::none;
        double skipStart=0;
        Mode skipMode=Mode::unavailable;
        unsigned resumedSamples=0;
        std::uint64_t resumedSince=0, resumedLast=0;
        void Interrupt() noexcept { sampled=false; }
        void CancelSkip() noexcept { skip=Skip::none; resumedSamples=0; resumedSince=resumedLast=0; Interrupt(); }
        void Context(Mode m) noexcept { if(m!=mode) { Interrupt(); mode=m; } }
        void Clamp(unsigned level) noexcept { current=std::clamp(current,0.0,Capacity(level,settings)); }
        void Restore(double value, Settings s, unsigned level) noexcept {
            *this=State{}; if(Valid(s)&&std::isfinite(value)&&value>=0&&value<=5000) { settings=s;current=value; } Clamp(level);
        }
        Snapshot Read(unsigned level) noexcept { const auto maximum=Capacity(level,settings); current=std::clamp(current,0.0,maximum); const auto rate=BaseRate(level,settings); return {current,maximum,rate,rate*Multiplier(mode),UnitCost(level,settings),settings}; }
        bool Configure(Setting field,std::uint32_t value,unsigned level) noexcept {
            if(!ValidPercent(value))return false;
            switch(field){case Setting::capacity:settings.capacity=value;break;case Setting::regeneration:settings.regeneration=value;break;case Setting::consumption:settings.consumption=value;break;}
            Clamp(level);Interrupt();return true;
        }
        void Add(double seconds,double multiplier,unsigned level) noexcept {
            if(std::isfinite(seconds)&&seconds>0&&multiplier>0) current=(std::min)(Capacity(level,settings),current+seconds*BaseRate(level,settings)*multiplier);
        }
        // Future collection integration: charge once per successful collection operation. No other activity costs energy.
        bool SpendOperation(unsigned level) noexcept {
            Clamp(level); const auto cost=UnitCost(level,settings);
            if(cost>current)return false;
            current-=cost;return true;
        }
        void Observe(std::uint64_t now,bool eligible,unsigned level,std::uint64_t permittedGapMs=3000) noexcept {
            const auto maximum=Capacity(level,settings);
            current=std::clamp(current,0.0,maximum);
            if(skip!=Skip::none) {
                Interrupt();
                if(!eligible) { resumedSamples=0; resumedSince=resumedLast=0; return; }
                if(!resumedSamples || now<resumedLast || now-resumedLast>permittedGapMs) {
                    resumedSamples=1; resumedSince=now;
                } else if(resumedSamples<5) ++resumedSamples;
                resumedLast=now;
                // Five original 2 s samples span 8 s from first to last.
                if(resumedSamples>=2 && now-resumedSince>=8000) CancelSkip();
                return;
            }
            if(!eligible||mode==Mode::unavailable){Interrupt();return;}
            if(sampled&&now>last&&now-last<=permittedGapMs&&current<maximum) {
                const auto seconds=(now-last)/1000.0;
                const auto multiplier=Multiplier(mode);
                if(multiplier>0) current=(std::min)(maximum,current+seconds*BaseRate(level,settings)*multiplier);
            }
            last=now;sampled=true;
        }
        bool BeginSkip(Skip kind,double hours) noexcept {
            if(kind==Skip::none||mode==Mode::unavailable||!std::isfinite(hours)||hours<0)return false;
            Interrupt();
            if(skip!=Skip::none){if(skip==Skip::wait&&kind==Skip::sleep)skip=kind;return false;}
            skip=kind;skipStart=hours;skipMode=mode;resumedSamples=0;resumedSince=resumedLast=0;return true;
        }
        double EndSkip(Skip kind,double hours,unsigned level,double fedFraction=1.0) noexcept {
            if(skip!=kind)return 0;
            const double elapsed=TimePolicy::RestDelta(skipStart,hours);const auto bonus=Multiplier(skipMode,skip);
            CancelSkip();
            if(mode==Mode::unavailable||!std::isfinite(elapsed)||elapsed<=0)return 0;
            Add(elapsed*180.0*std::clamp(fedFraction,0.0,1.0),bonus,level);return elapsed;
        }
    };
}
