// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <utility>
namespace ShadowWolf::Gathering {
// Fixed capacity, preserves original first-farthest replacement and tie rules.
template<class T, std::size_t Capacity> class ScanCandidates {
    static_assert(Capacity > 0);
    std::array<T, Capacity> entries{};
    std::size_t used=0, farthest=0;
public:
    void Clear() noexcept {
        std::fill(entries.begin(),entries.begin()+used,T{});
        used=0; farthest=0;
    }
    void CopyActiveFrom(const ScanCandidates& other) {
        if(this==&other) return;
        std::copy(other.begin(),other.end(),entries.begin());
        if(used>other.used) std::fill(entries.begin()+other.used,entries.begin()+used,T{});
        used=other.used; farthest=other.farthest;
    }
    bool empty() const noexcept { return used==0; }
    auto begin() const noexcept { return entries.cbegin(); }
    auto end() const noexcept { return entries.cbegin()+used; }
    template<class Compare> void Sort(Compare compare) {
        std::sort(entries.begin(),entries.begin()+used,compare);
        if(used) farthest=static_cast<std::size_t>(std::max_element(begin(),end(),[](const T& a,const T& b){return a.distance<b.distance;})-begin());
    }
    template<class Predicate> void RemoveIf(Predicate predicate) {
        std::size_t write=0, retainedFarthest=0;
        bool keptFarthest=false;
        for(std::size_t read=0;read<used;++read){
            if(predicate(entries[read])) continue;
            if(read==farthest){retainedFarthest=write;keptFarthest=true;}
            if(write!=read) entries[write]=std::move(entries[read]);
            ++write;
        }
        if(write==used) return;
        std::fill(entries.begin()+write,entries.begin()+used,T{});
        used=write;
        // Stable compaction preserves the first maximum if it survived.
        farthest=keptFarthest?retainedFarthest:(used?static_cast<std::size_t>(std::max_element(begin(),end(),[](const T& a,const T& b){return a.distance<b.distance;})-begin()):0);
    }
    void Add(const T& value) {
        if(used<Capacity){
            if(!used || value.distance>entries[farthest].distance) farthest=used;
            entries[used++]=value;
        } else if(value.distance<entries[farthest].distance){
            const auto previousMaximum=entries[farthest].distance;
            entries[farthest]=value;
            // Distances are finite. The previous maximum is an upper bound;
            // its first surviving occurrence ends the search immediately.
            farthest=0;
            for(std::size_t i=0;i<used;++i){
                if(entries[farthest].distance<entries[i].distance) farthest=i;
                if(entries[i].distance==previousMaximum) break;
            }
        }
    }
};
}
