// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ShadowWolfOrbSession.h"
#include <array>
#include <string_view>
namespace ShadowWolf::Gathering {
    // Selected in private in-game A/B preview, 2026-12-09.
    // Candidate paths only: no approval or real provider is implied.
    inline constexpr std::string_view kOrbCoreCandidate=R"(magic\maginvabsorb.nif)";
    inline constexpr std::string_view kOrbAuraCandidate=R"(dlc01\magic\dlc1harkonabsorbredfx.nif)";
    // One logical orb; selected core and aura. Three-part overload is retained
    // for regression tests/possible future visual options, not the chosen design.
    // All parts must be available; no invisible harvest / incomplete fallback.
    // All backends must outlive this group and own only their own scene node.
    // No registration or game-thread binding in this staged class.
    class OrbLayers final:public OrbVisual {
        const std::array<OrbVisual*,3> parts;
        const std::size_t count;
        std::size_t started=0;
    public:
        OrbLayers(OrbVisual& core,OrbVisual& aura) noexcept:parts{&core,&aura,nullptr},count(2){}
        OrbLayers(OrbVisual& core,OrbVisual& shadows,OrbVisual& red) noexcept:parts{&core,&shadows,&red},count(3){}
        OrbLayers(const OrbLayers&)=delete;
        OrbLayers& operator=(const OrbLayers&)=delete;
        ~OrbLayers() override{Remove();}
        bool Ready() const noexcept override {
            for(std::size_t i=0;i<count;++i){
                for(std::size_t j=0;j<i;++j)if(parts[i]==parts[j])return false;
                if(!parts[i]||!parts[i]->Ready())return false;
            }
            return true;
        }
        bool Spawn(OrbPoint p) noexcept override {
            if(started||!p.Finite()||!Ready())return false;
            for(std::size_t i=0;i<count;++i){
                auto* part=parts[i];
                ++started; // failed Spawn may have partially attached a node
                if(!part->Spawn(p)){Remove();return false;}
            }
            return true;
        }
        bool Move(OrbPoint p) noexcept override {
            if(started!=count||!p.Finite()||!Ready()){Remove();return false;}
            for(std::size_t i=0;i<count;++i)if(!parts[i]->Move(p)){Remove();return false;}
            return true;
        }
        void Remove() noexcept override {
            while(started)parts[--started]->Remove();
        }
    };
}
