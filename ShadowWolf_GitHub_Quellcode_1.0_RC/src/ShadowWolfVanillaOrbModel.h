// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ShadowWolfOrbSceneVisual.h"
#include <string>
#include <string_view>
#include <utility>
namespace ShadowWolf::Gathering {
    // Staged source: paths relative to the engine mesh root, canonical lower-case.
    // Syntax is not approval; no path is approved here. The runtime provider must
    // check the effective resource (including replacers and linked assets) before
    // Demand, then check isolation of all mutable clone state before attachment.
    inline bool ValidOrbMeshPath(std::string_view path) noexcept {
        if(path.size()>240||!path.ends_with(".nif")||
           !(path.starts_with("magic\\")||path.starts_with("dlc01\\magic\\")||path.starts_with("dlc02\\magic\\")))return false;
        std::size_t start=0;
        for(std::size_t i=0;i<path.size();++i){
            const char c=path[i];
            if(c=='\\'){
                if(i==start)return false;
                start=i+1;
            }else if(c=='.'){
                if(i!=path.size()-4||i==start)return false;
            }else if(!((c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='_'||c=='-'))return false;
        }
        return true;
    }
    class VanillaOrbModelSource final:public OrbModelSource {
    public:
        using AssetApproval=bool(*)(std::string_view) noexcept;
        using IsolationAudit=bool(*)(RE::NiNode&,RE::NiAVObject&) noexcept;
        // Callbacks must fail closed; source is immutable once constructed.
        VanillaOrbModelSource(std::string path,AssetApproval approve,IsolationAudit isolate)
            :path_(std::move(path)),approve_(approve),isolate_(isolate){}
        bool Ready() const noexcept override{return ValidOrbMeshPath(path_)&&approve_&&isolate_;}
        RE::NiPointer<RE::NiAVObject> Create() noexcept override {
            if(!Ready()||!approve_(path_))return {};
            RE::NiPointer<RE::NiNode> cached;
            if(RE::BSModelDB::Demand(path_.c_str(),cached,RE::BSModelDB::DBTraits::ArgsType{})!=RE::BSResource::ErrorCode::kNone||!cached)return {};
            // Never attach or modify the cached model. Clone does NOT itself
            // establish exclusive controller/material ownership: require audit.
            RE::NiPointer<RE::NiObject> cloned(cached->Clone());
            // Pinned CommonLib returns NiObject*. Only a NiNode root is acceptable.
            RE::NiPointer<RE::NiAVObject> clone(cloned ? cloned->AsNode() : nullptr);
            if(!clone||clone.get()==cached.get()||clone->parent||!isolate_(*cached.get(),*clone.get()))return {};
            return clone;
        }
    private:
        const std::string path_;
        const AssetApproval approve_;
        const IsolationAudit isolate_;
    };
}
