// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ShadowWolfOrbFlight.h"
#include <array>
namespace ShadowWolf::FlightPreview {
    // Natural resource flight geometry.
    using Gathering::OrbPoint;
    enum class ResourceRoute { rejected, direct, flight };
    // A cheap bounded 3D check for the transient visual lifecycle. Fail
    // closed for nonfinite coordinates and overflow; no square root per frame.
    inline bool WithinRadius(OrbPoint a,OrbPoint b,double radius) noexcept {
        if(!a.Finite()||!b.Finite()||!std::isfinite(radius)||radius<0||radius>2100.0)return false;
        const auto dx=a.x-b.x,dy=a.y-b.y,dz=a.z-b.z;
        return dx*dx+dy*dy+dz*dz<=radius*radius;
    }
    // A mobile target keeps its identity; position updates are not new targets.
    inline constexpr bool MovingResource(Gathering::Category category) noexcept {
        return category==Gathering::Category::insect||category==Gathering::Category::fish;
    }
    struct MovingFrame { OrbPoint position{}; bool valid=false,arrived=false; };
    struct Path {
        OrbPoint start{},end{};
    private:
        OrbPoint movingPosition{};
        std::uint64_t movingElapsed=0;
        double plannedSpeed=0;
        bool moving=false;
        bool detour=false,raisedOrigin=false;
        OrbPoint waypoint{};
        double firstLength=0,routeLength=0;
    public:
        bool TracksMovingTarget() const noexcept {return moving;}
        // xi26: increase the live resource orb pace by 25% (20% shorter
        // planned travel time). Keep the original load/hold and watchdog slack.
        static constexpr double minRange=140.0,maxRange=2100.0,extendedSpeed=218.75;
        static constexpr double pursuitSpeed=Gathering::OrbFlight::speed*1.25;
        static constexpr std::uint64_t baseDuration=1920,hold=250,loadLimit=1200,baseTotalLimit=baseDuration+2600;
        std::uint64_t duration=baseDuration;
        static constexpr bool HoldFinished(std::uint64_t now,std::uint64_t arrivedAt) noexcept {
            return now>=arrivedAt&&now-arrivedAt>=hold;
        }
        std::uint64_t TotalLimit() const noexcept {return baseTotalLimit+duration-baseDuration;}
        // Resource routing uses the actual three-dimensional wolf-to-source
        // distance.
        // A direct route is only a plan, never permission to activate a source.
        ResourceRoute MakeResource(OrbPoint wolf,OrbPoint source,double allowedRange,bool trackMoving=false) noexcept {
            // Every attempted launch resets transient movement state. Static
            // targets retain their established geometry and duration.
            moving=false;movingElapsed=0;plannedSpeed=0;movingPosition={};
            detour=false;raisedOrigin=false;waypoint={};firstLength=routeLength=0;
            if(!wolf.Finite()||!source.Finite()||!std::isfinite(allowedRange)||allowedRange<=0||allowedRange>maxRange)return ResourceRoute::rejected;
            const double distance=wolf.Distance(source);
            if(!std::isfinite(distance)||distance>allowedRange)return ResourceRoute::rejected;
            // Geometry only; dispatcher checks the static route with Havok.
            const OrbPoint from{wolf.x,wolf.y,wolf.z+65.0},to{source.x,source.y,source.z+(trackMoving?0.0:65.0)};
            if(!from.Finite()||!to.Finite())return ResourceRoute::rejected;
            start=from;end=to;
            if(distance<minRange)return ResourceRoute::direct;
            duration=distance<=490.0?baseDuration:(std::max)(baseDuration,static_cast<std::uint64_t>(std::ceil(distance*1000.0/extendedSpeed)));
            if(trackMoving){
                // Follow the actual critter reference, not the plant offset.
                // Initial pace is the planned one; after the planned arrival
                // use the accelerated bounded pursuit speed, within
                // the same absolute watchdog. No additional timer or range gate.
                moving=true;movingPosition=start;
                plannedSpeed=start.Distance(end)*1000.0/static_cast<double>(duration);
            }
            return ResourceRoute::flight;
        }
        template<class Probe,class SelfNear,class LiftNear>
        bool PlanMoving(Probe&& clear,SelfNear&& near,LiftNear&& liftNear,bool allowLift) {
            if(!moving)return false;
            if(clear(start,end,true))return true;
            if(!allowLift||!near(false,start.Distance(end)))return false;
            const OrbPoint raised{start.x,start.y,start.z+70.0};
            if(!clear(raised,start,false)&&!near(true,70.0)&&!liftNear(70.0))return false;
            if(!clear(raised,end,true))return false;
            start=raised;movingPosition=start;raisedOrigin=true;
            duration=(std::max)(duration,static_cast<std::uint64_t>(std::ceil(start.Distance(end)*1000.0/extendedSpeed)));
            plannedSpeed=start.Distance(end)*1000.0/static_cast<double>(duration);
            return true;
        }
        // Recheck the live moving endpoint using the original launch origin.
        // If the unraised origin is now blocked by the exact nearby wolf,
        // reuse the bounded launch clearance rule without changing the visual path.
        template<class Probe,class SelfNear,class LiftNear>
        bool RecheckMoving(OrbPoint destination,Probe&& clear,SelfNear&& near,LiftNear&& liftNear,bool allowLift) const {
            if(!moving||!destination.Finite())return false;
            if(clear(start,destination,true))return true;
            if(raisedOrigin||!allowLift||!near(false,start.Distance(destination)))return false;
            const OrbPoint raised{start.x,start.y,start.z+70.0};
            if(!clear(raised,start,false)&&!near(true,70.0)&&!liftNear(70.0))return false;
            return clear(raised,destination,true);
        }
        MovingFrame AdvanceMoving(std::uint64_t elapsed,OrbPoint destination) noexcept {
            if(!moving||elapsed<movingElapsed||elapsed>=TotalLimit()||!destination.Finite())return {};
            const auto plannedUntil=(std::min)(elapsed,duration);
            const auto plannedBefore=(std::min)(movingElapsed,duration);
            const auto initialMs=plannedUntil-plannedBefore;
            const auto chaseMs=elapsed-movingElapsed-initialMs;
            const double step=(plannedSpeed*static_cast<double>(initialMs)+
                (std::max)(plannedSpeed,pursuitSpeed)*static_cast<double>(chaseMs))/1000.0;
            const double distance=movingPosition.Distance(destination);
            if(!std::isfinite(step)||step<0||!std::isfinite(distance))return {};
            const bool reached=distance<=step+1e-8;
            if(reached)movingPosition=destination;
            else if(step>0)movingPosition=movingPosition.Towards(destination,step/distance);
            movingElapsed=elapsed;
            return {movingPosition,true,reached&&elapsed>=duration};
        }
        // At most seven collision probes per candidate: direct, raised, left,
        // right. No NavMesh pathfinding or persistent collision state. Probe
        // returns true only for a clear segment (or verified terminal target).
        template<class Probe> bool PlanStatic(Probe&& clear,bool allowDetour) {
            detour=false;raisedOrigin=false;firstLength=routeLength=0;
            if(moving||!start.Finite()||!end.Finite())return false;
            if(clear(start,end,true))return true;
            if(!allowDetour)return false;
            const auto middle=start.Towards(end,0.5);
            const auto dx=end.x-start.x,dy=end.y-start.y;
            const auto horizontal=std::hypot(dx,dy);
            const double sx=horizontal>1e-6?-dy/horizontal*140.0:140.0;
            const double sy=horizontal>1e-6?dx/horizontal*140.0:0.0;
            const std::array<OrbPoint,3> alternatives{{
                {middle.x,middle.y,middle.z+140.0},
                {middle.x+sx,middle.y+sy,middle.z},
                {middle.x-sx,middle.y-sy,middle.z}}};
            for(const auto& candidate:alternatives){
                const auto first=start.Distance(candidate),second=candidate.Distance(end);
                const auto length=first+second;
                if(!std::isfinite(length)||first<=0||second<=0||length>maxRange+280.0)continue;
                if(!clear(start,candidate,false)||!clear(candidate,end,true))continue;
                waypoint=candidate;firstLength=first;routeLength=length;detour=true;
                duration=(std::max)(baseDuration,static_cast<std::uint64_t>(std::ceil(length*1000.0/extendedSpeed)));
                return true;
            }
            return false;
        }
        // A confirmed near self-hit can justify a different *actual* launch point,
        // never accepting an obscured ray as clear. Exterior static visual flights
        // only. The downwards clearance ray must miss or end at the private wolf;
        // the complete raised flight segment itself must pass ordinary filtering.
        // All attempts together stay within the original seven-ray budget.
        struct NoDeferredLiftClearance {
            constexpr bool operator()(double) const noexcept {return false;}
        };
        template<class Probe,class SelfNear,class DeferredNear=NoDeferredLiftClearance>
        bool PlanStaticWithLift(Probe&& clear,SelfNear&& selfNear,bool allowDetour,bool allowLift,DeferredNear&& deferredNear={}) {
            unsigned used=0;bool lifted=false,deferred=false;OrbPoint raised{};
            const auto checked=[&](OrbPoint a,OrbPoint b,bool terminal){
                if(used>=7)return false;
                ++used;return clear(a,b,terminal);
            };
            bool ok=PlanStatic([&](OrbPoint a,OrbPoint b,bool terminal){
                const bool first=used==0;
                if(checked(a,b,terminal))return true;
                if(!first||!allowDetour||!allowLift||!selfNear(false,a.Distance(b)))return false;
                const OrbPoint candidate{a.x,a.y,a.z+70.0};
                const double length=candidate.Distance(b);
                if(!candidate.Finite()||!std::isfinite(length)||length>maxRange+280.0)return false;
                if(!checked(candidate,a,false)&&!selfNear(true,70.0)){
                    // Preserve every previously accepted route and its visible start.
                    // Only the new exact layer-30 clearance evidence is deferred;
                    // all existing detours keep their original order and budget.
                    if(deferredNear(70.0)){raised=candidate;deferred=true;}
                    return false;
                }
                if(!checked(candidate,b,true))return false;
                raised=candidate;lifted=true;return true;
            },allowDetour);
            // One fully checked raised-to-target fallback, only after all
            // established routes failed and only inside the same ray budget.
            if(!ok&&deferred&&checked(raised,end,true)){ok=true;lifted=true;}
            if(ok&&lifted){
                start=raised;raisedOrigin=true;
                duration=(std::max)(baseDuration,static_cast<std::uint64_t>(std::ceil(start.Distance(end)*1000.0/extendedSpeed)));
            }
            return ok;
        }
        bool HasRaisedOrigin() const noexcept {return raisedOrigin;}
        template<class Probe> bool RecheckStatic(Probe&& clear) const {
            if(moving)return false;
            return detour?(clear(start,waypoint,false)&&clear(waypoint,end,true)):clear(start,end,true);
        }
        bool HasDetour() const noexcept {return detour;}
        OrbPoint At(std::uint64_t elapsed) const noexcept {
            const double t=(std::min)(1.0,static_cast<double>(elapsed)/duration);
            if(!detour)return start.Towards(end,t);
            const double travelled=t*routeLength;
            if(travelled<=firstLength)return start.Towards(waypoint,travelled/firstLength);
            return waypoint.Towards(end,(travelled-firstLength)/(routeLength-firstLength));
        }
    };
}
