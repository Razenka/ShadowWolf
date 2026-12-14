// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ShadowWolfGathering.h"
#include <string_view>
namespace ShadowWolf::Gathering {
    // Ingredient identities only. No entry authorizes native activation.
    struct DLCIdentity { std::string_view plugin; std::uint32_t local; Category category; };
    inline constexpr std::array<DLCIdentity,8> kNaturalDLC{{
        {"Dawnguard.esm",0xB097,Category::plant}, // Gleamblossom
        {"Dawnguard.esm",0x185FB,Category::plant}, // Poison Bloom: script safety still required
        {"Dawnguard.esm",0x2A78,Category::plant}, // Yellow Mountain Flower
        {"Dragonborn.esm",0x1CD74,Category::plant}, // Ash Creep Cluster
        {"Dragonborn.esm",0x16E26,Category::plant}, // Ashen Grass Pod
        {"Dragonborn.esm",0x1FF75,Category::mushroom}, // Emperor Parasol Moss (fungus)
        {"Dragonborn.esm",0x17E97,Category::plant}, // Scathecraw
        {"Dragonborn.esm",0x17008,Category::plant} // Trama Root
    }};
    struct DLCRegistry {
        std::array<std::uint32_t,kNaturalDLC.size()> resolved{};
        // Resolver must return 0 for missing forms or wrong type. Never infer a load index.
        template<class Resolver> unsigned Load(Resolver resolve){
            resolved={};unsigned count=0;
            for(std::size_t i=0;i<resolved.size();++i){
                const auto& rule=kNaturalDLC[i]; const auto id=resolve(rule.plugin,rule.local);
                // Reject invalid/dynamic IDs and any ambiguous resolver output.
                if(id && (id>>24)!=0 && (id>>24)!=0xFF)resolved[i]=id;
            }
            const auto snapshot=resolved;
            for(std::size_t i=0;i<resolved.size();++i){
                if(resolved[i]&&std::count(snapshot.begin(),snapshot.end(),resolved[i])!=1)resolved[i]=0;
                if(resolved[i])++count;
            }
            return count;
        }
        Category Classify(SourceKind kind,bool ingredient,std::uint32_t id) const noexcept {
            if(!ingredient||!id||(kind!=SourceKind::flora&&kind!=SourceKind::tree))return Category::count;
            const auto base=NaturalCategory(kind,ingredient,id);
            if(base!=Category::count)return base;
            for(std::size_t i=0;i<resolved.size();++i)if(resolved[i]==id)return kNaturalDLC[i].category;
            return Category::count;
        }
    };
}
