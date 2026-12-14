// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
namespace ShadowWolf::Gathering {
    // Skyrim.esm base identities, not produce identities. The four ambient FX
    // salmon are excluded even if a mod changes their yield or script.
    // Dead salmon are excluded independently of their current produce field.
    // Full base IDs are used: never compare another plugin's low 24 bits.
    inline constexpr bool PermanentlyExcludedSource(std::uint32_t base) noexcept {
        switch(base){
        case 0x00108E35: case 0x00108E36: case 0x00108E37: case 0x00108E38:
        case 0x0010C3B4: case 0x0010C3B5: case 0x000F5ECA: case 0x000F5ECB:
        case 0x000176CD: case 0x000176B2: return true;
        default: return false;
        }
    }
}
