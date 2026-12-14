#pragma once
#include <cstdint>
namespace ShadowWolf {
struct CombatCadence {
    bool known=false, fighting=false;
    std::uint64_t last=0;
    void Reset() noexcept { *this={}; }
    template<class Read> bool Observe(std::uint64_t now,bool active,Read read) {
        const auto interval=active?2000u:fighting?10000u:5000u;
        if(!known||now<last||now-last>=interval){fighting=read();last=now;known=true;}
        return fighting;
    }
};
}
