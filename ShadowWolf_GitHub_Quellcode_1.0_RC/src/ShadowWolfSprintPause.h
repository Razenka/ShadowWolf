// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
namespace ShadowWolf::Gathering {
class SprintPause {
    bool sampled=false, active=false, cooling=false;
    std::uint64_t last=0, since=0;
public:
    void Reset() noexcept {*this={};}
    template<class Probe> bool Blocked(std::uint64_t now,Probe probe) {
        if(sampled&&now<last) Reset();
        if(!sampled||now-last>=5000){
            sampled=true;last=now;
            if(probe()){active=true;cooling=false;}
            else if(active){active=false;cooling=true;since=now;}
        }
        if(cooling&&now-since>=5000)cooling=false;
        return active||cooling;
    }
};
}
