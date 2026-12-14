// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ShadowWolfScanCandidates.h"
#include <algorithm>
#include <cstdint>
#include <cmath>
namespace ShadowWolf::Gathering {
struct ResourceCacheKey {
    std::uint32_t owner{}, playerCell{}, wolfCell{}, mask{};
    double range{};
    bool operator==(const ResourceCacheKey&) const = default;
};
struct ResourcePoint { double x{},y{},z{}; double Distance2(ResourcePoint p) const noexcept {const auto a=x-p.x,b=y-p.y,c=z-p.z;return a*a+b*b+c*c;} };
template<class T> class ResourceCache {
    ScanCandidates<T,64> entries;
    ResourceCacheKey key{};
    ResourcePoint anchor{};
    std::uint64_t stamp{};
    bool valid=false;
    bool Matches(ResourceCacheKey k,std::uint64_t now) const noexcept {
        return valid&&key==k&&now>=stamp&&now-stamp<=60000;
    }
    bool WithinReach(const T& entry,ResourcePoint p,double limit,double& d) const noexcept {
        d=entry.position.Distance2(p);
        return std::isfinite(d)&&d<=limit;
    }
public:
    struct Query { bool valid; double discoveryRange; };
    Query Evaluate(ResourceCacheKey k,std::uint64_t now,ResourcePoint p) const noexcept {
        if(!Matches(k,now))return {false,k.range};
        const auto d=p.Distance2(anchor);
        return {d<=1050.0*1050.0,d>=70.0*70.0?(std::max)(k.range,30.0):k.range};
    }
    bool HasReachable(ResourceCacheKey k,std::uint64_t now,ResourcePoint p) const noexcept {
        return HasReachable(k,p,Evaluate(k,now,p));
    }
    bool HasReachable(ResourceCacheKey k,ResourcePoint p,Query query) const noexcept {
        if(!query.valid)return false;
        const auto limit=k.range*70.0*k.range*70.0;
        for(const auto& entry:entries){double d; if(WithinReach(entry,p,limit,d))return true;}
        return false;
    }
    void Reset() noexcept {entries.Clear();valid=false;}
    bool Valid(ResourceCacheKey k,std::uint64_t now,ResourcePoint p) const noexcept {
        return Matches(k,now)&&p.Distance2(anchor)<=1050.0*1050.0;
    }
    double DiscoveryRange(ResourceCacheKey k,std::uint64_t now,ResourcePoint p) const noexcept {
        return Matches(k,now)&&p.Distance2(anchor)>=70.0*70.0?(std::max)(k.range,30.0):k.range;
    }
    void Store(ResourceCacheKey k,std::uint64_t now,ResourcePoint p,const ScanCandidates<T,64>& found){key=k;stamp=now;anchor=p;entries.CopyActiveFrom(found);valid=true;}
    ScanCandidates<T,64> Reachable(ResourceCacheKey k,std::uint64_t now,ResourcePoint p) const {
        return Reachable(k,p,Evaluate(k,now,p));
    }
    ScanCandidates<T,64> Reachable(ResourceCacheKey k,ResourcePoint p,Query query) const {
        ScanCandidates<T,64> out;
        FillReachable(k,p,query,out);
        return out;
    }
    // Output must be a separate list; cached entries remain untouched.
    void FillReachable(ResourceCacheKey k,ResourcePoint p,Query query,ScanCandidates<T,64>& out) const {
        out.Clear();
        if(!query.valid)return;
        const auto limit=k.range*70.0*k.range*70.0;
        for(const auto& entry:entries){double d;if(WithinReach(entry,p,limit,d)){auto c=entry;c.distance=static_cast<float>(d);out.Add(c);}}
    }
    void Remove(std::uint32_t id){entries.RemoveIf([id](const T& c){return c.identity.reference==id;});}
};
}
