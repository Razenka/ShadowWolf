#pragma once
#include <cstdint>
namespace ShadowWolf {
struct ProtectionCadence {
    bool known=false;
    std::uint64_t last=0;
    void Reset() noexcept { *this={}; }
    bool Due(std::uint64_t now, bool eventsRegistered) noexcept {
        const auto interval=eventsRegistered?10000u:2000u;
        if(!known || now<last || now-last>=interval){known=true;last=now;return true;}
        return false;
    }
};
}
