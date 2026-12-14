// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <RE/Skyrim.h>
#include <RE/M/Main.h>
#include <Windows.h>
#include <limits>
#include <RE/B/bhkPickData.h>
#include <RE/B/bhkWorld.h>
#include <RE/C/CollisionLayers.h>
#include <RE/T/TESHavokUtilities.h>
#include <RE/H/hkpCollidable.h>
#include "ShadowWolfFlightPreviewPath.h"
namespace ShadowWolf::FlightPreview {
    // Stack-local allowance for the entire synchronous due selection.
    // Arrival has its own existing 1–2 ray recheck.
    struct ObstacleBudget {
        static constexpr unsigned limit=28;
        unsigned used=0;
        bool Exhausted() const noexcept {return used>=limit;}
        bool Consume() noexcept {if(Exhausted())return false;++used;return true;}
    };
    // Read-only, synchronous query from the existing SKSE game-task route.
    // Never move/disable a collider or change global collision filters. Only
    // the same live Havok world can supply evidence for both endpoints.
    struct ObstacleProbe {
        RE::bhkWorld* world=nullptr;
        RE::TESObjectREFR* source=nullptr;
        RE::Actor* wolf=nullptr;
        RE::TESObjectREFR* player=nullptr;
        // Only immediate identity comparisons; no retained collider or foreign reference.
        unsigned lastHitOwner=0; // 0 unresolved, 1 wolf, 2 source, 3 player, 4 other
        unsigned casts=0;
        unsigned waterContinuations=0;
        ObstacleBudget* budget=nullptr;
        int lastLayer=-1;
        double lastFraction=-1.0; // only scoped exact-owner lift evidence; never a general clearance rule
        bool invalid=false;
        unsigned currentThread=0,mainThread=0;
        const char* reason="unavailable";
        static ObstacleProbe For(RE::Actor* wolf,RE::TESObjectREFR* source,RE::TESObjectCELL* physical,ObstacleBudget* allowance=nullptr) {
            return ForContext(wolf,source,physical,allowance,false);
        }
        static ObstacleProbe ForTrial(RE::Actor* wolf,RE::TESObjectREFR* source,RE::TESObjectCELL* physical) {
            return ForContext(wolf,source,physical,nullptr,true);
        }
    private:
        static ObstacleProbe ForContext(RE::Actor* wolf,RE::TESObjectREFR* source,RE::TESObjectCELL* physical,ObstacleBudget* allowance,bool trial) {
            ObstacleProbe probe;probe.budget=allowance;
            const auto* main=RE::Main::GetSingleton();
            probe.currentThread=GetCurrentThreadId();probe.mainThread=main?main->threadID:0;
            // SKSE task scheduling alone does not establish an OS thread ID.
            // No Havok entry point from an unverified thread; do not silently
            // switch the existing OPT09c13 scheduler or disable the guard.
            // Diagnostic build: no native collision calls until the execution phase is proven.
            constexpr bool diagnosticOnly=true;
            if(diagnosticOnly&&!trial){probe.reason="update_diagnostic_only";return probe;}
            if(!probe.mainThread||probe.currentThread!=probe.mainThread){probe.reason="main_thread_unverified";return probe;}
            auto* cell=wolf?wolf->GetParentCell():nullptr;
            if(!cell||!source||!physical||!cell->IsAttached()||!physical->IsAttached()){probe.reason="cell_unavailable";return probe;}
            auto* w=cell->GetbhkWorld();
            if(!w||physical->GetbhkWorld()!=w||!w->GetWorld1()){probe.reason="havok_world_unavailable_or_different";return probe;}
            probe.world=w;probe.source=source;probe.wolf=wolf;probe.player=RE::PlayerCharacter::GetSingleton();probe.reason="ready";return probe;
        }
    public:
        bool LastNearWolfBody(bool atEnd,double length) const noexcept {
            return !invalid&&lastLayer==57&&lastHitOwner==1&&std::isfinite(lastFraction)&&lastFraction>=0&&lastFraction<=1&&
                std::isfinite(length)&&length>0&&(atEnd?1.0-lastFraction:lastFraction)*length<=35.0;
        }
        // SE 1.5.97 xi4 evidence: the reverse 70-unit lift-clearance ray
        // can end on the exact private wolf on layer 30, rather than 57.
        // This is NOT a general ray filter or an authorization for a forward ray.
        bool LastNearWolfLiftEnd(double length) const noexcept {
            return !invalid&&lastLayer==30&&lastHitOwner==1&&length==70.0&&
                std::isfinite(lastFraction)&&lastFraction>=0&&lastFraction<=1&&
                (1.0-lastFraction)*length<=35.0;
        }
        // A fish may be behind a water surface, not behind a solid obstacle.
        // Never accept the initial water hit alone. Recast the remaining
        // segment once; unknown, repeated water and all solid hits stay blocked.
        bool MovingSegment(OrbPoint from,OrbPoint to,bool terminal,bool fish) {
            lastLayer=-1;lastFraction=-1.0;lastHitOwner=0;
            if((*this)(from,to,terminal))return true;
            if(!fish||!terminal||invalid||lastLayer!=static_cast<int>(RE::COL_LAYER::kWater)||
                (lastHitOwner!=0&&lastHitOwner!=4)||casts>=7)return false;
            const double length=from.Distance(to);
            constexpr double surfaceStep=0.25; // game units; only the water surface is traversed
            const double remaining=(1.0-lastFraction)*length;
            if(!std::isfinite(remaining)||remaining<=surfaceStep)return false;
            const double advance=lastFraction+surfaceStep/length;
            const auto beyond=from.Towards(to,advance);
            // Avoid a zero-length success or an unrepresentable remaining ray.
            if(!beyond.Finite()||beyond.Distance(to)<=1e-6)return false;
            lastLayer=-1;lastFraction=-1.0;lastHitOwner=0;
            ++waterContinuations;
            const bool clear=(*this)(beyond,to,true);
            // Near-owner evidence must refer to the full input segment, not
            // to the shorter continuation after the water surface.
            if(lastFraction>=0&&lastFraction<=1)lastFraction=advance+(1.0-advance)*lastFraction;
            return clear;
        }
        bool operator()(OrbPoint from,OrbPoint to,bool terminal,bool plantTerminal=false) {
            if(invalid||!world||!source||casts>=7||!from.Finite()||!to.Finite()){invalid=true;return false;}
            const auto length=from.Distance(to);
            if(!std::isfinite(length)||length>Path::maxRange+280.0){invalid=true;return false;}
            if(length<1e-6)return true;
            const float scale=RE::bhkWorld::GetWorldScale();
            if(!std::isfinite(scale)||scale<=0){invalid=true;return false;}
            const auto representable=[scale](OrbPoint p){
                const double limit=(std::numeric_limits<float>::max)();
                return std::abs(p.x*scale)<=limit&&std::abs(p.y*scale)<=limit&&std::abs(p.z*scale)<=limit;
            };
            if(!representable(from)||!representable(to)){invalid=true;return false;}
            const auto vector=[scale](OrbPoint p){return RE::hkVector4{static_cast<float>(p.x*scale),static_cast<float>(p.y*scale),static_cast<float>(p.z*scale),0.0f};};
            RE::bhkPickData pick{};
            pick.rayInput.from=vector(from);pick.rayInput.to=vector(to);
            pick.rayInput.filterInfo.filter=static_cast<std::uint32_t>(RE::COL_LAYER::kLOS);
            pick.rayOutput.Reset();
            if(budget&&!budget->Consume()){reason="selection_ray_budget";invalid=true;return false;}
            ++casts;
            const bool hit=world->PickObject(pick);
            if(hit!=pick.rayOutput.HasHit()){invalid=true;return false;}
            if(!hit)return true;
            // Treat any collider as an obstruction unless it is positively
            // identified as the intended source at the terminal endpoint.
            const auto* collider=pick.rayOutput.rootCollidable;
            if(!collider){invalid=true;return false;}
            lastLayer=static_cast<int>(collider->GetCollisionLayer());
            const double fraction=pick.rayOutput.hitFraction;
            lastFraction=fraction;
            if(!std::isfinite(fraction)||fraction<0||fraction>1){invalid=true;return false;}
            const auto* hitRef=RE::TESHavokUtilities::FindCollidableRef(*collider);
            lastHitOwner=!hitRef?0u:hitRef==wolf?1u:hitRef==source?2u:hitRef==player?3u:4u;
            // Layer 57 and all other unknown layers remain blocking. A near-origin
            // hit alone does not establish self-collision or clear space beyond it.
            // Exact intended FLOR/TREE collision near its aim point is arrival,
            // not a foreign obstacle. Only the explicit plant route may use
            // the wider one-metre endpoint allowance; moving and nonterminal
            // segments retain the original limit. Never ignore another owner.
            const double tolerance=plantTerminal&&lastLayer==15?70.0:35.0;
            return terminal&&(1.0-fraction)*length<=tolerance&&hitRef==source;
        }
    };
}
