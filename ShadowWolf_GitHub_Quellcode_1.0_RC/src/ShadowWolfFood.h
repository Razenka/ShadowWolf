// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <RE/Skyrim.h>
#include <array>
#include <utility>
#include <algorithm>
#include <vector>
#include <unordered_map>
#include <fstream>
#include <filesystem>
#include <sstream>
#include <charconv>
#include <RE/I/InventoryEntryData.h>
#include "ShadowWolfNutritionRuntime.h"
#include "ShadowWolfFoodPolicy.h"
#include "ShadowWolfCompatibilityLog.h"
namespace ShadowWolf::Nutrition {
    inline std::unordered_map<RE::FormID,unsigned> additionalFood; // immutable after DataLoaded
    inline std::unordered_map<RE::FormID,unsigned> knownDlcFood; // independently fixed official IDs
    inline unsigned BuiltinMeatPoints(RE::FormID id){
        switch(id){
        case 0x65C99:case 0x65C9A:case 0x65C9B:case 0x65C9C:case 0x65C9D:case 0x65C9E:case 0x65C9F:case 0x669A2:case 0xF2011:case 0xEBA03:return 10;
        case 0x721E8:case 0x7224C:case 0x7224E:case 0x722B0:case 0x722BD:case 0x722C2:case 0x722C7:case 0xE8947:case 0x64B3B:case 0x64B3C:return 6;
        case 0xE8448:return 15;
        default:return 0;
        }
    }
    inline unsigned FoodPoints(RE::TESBoundObject* item){
        if(!item)return 0;
        // Mandatory ALCH food flag before any allowlist or keyword. INGR is never food.
        const auto* food=item->As<RE::AlchemyItem>();
        if(!food||!food->IsFood())return 0;
        const auto id=item->GetFormID();
        const auto known=BuiltinMeatPoints(id);
        if(known)return known;
        const auto dlc=knownDlcFood.find(id);
        if(dlc!=knownDlcFood.end()&&dlc->second)return dlc->second;
        FoodEvidence evidence;
        for(const auto* keyword:food->GetKeywords())if(keyword){
            if(const auto* editorID=keyword->GetFormEditorID())evidence.Observe(editorID);
            if(evidence.meat&&evidence.raw)break;
        }
        if(!evidence.meat)return 0;
        const auto it=additionalFood.find(id);
        return MeatFoodPoints(true,true,0,it==additionalFood.end()?0:it->second,true,evidence.raw);
    }
    // Log only existing inventory-filter visits; no extra enumeration or stored IDs.
    inline bool InspectFoodForInventory(RE::TESBoundObject& item,const char* stage){
        const auto np=FoodPoints(&item);
        if(FlightDiagnostics::Details())if(const auto* food=item.As<RE::AlchemyItem>()){
            const auto id=item.GetFormID();
            SKSE::log::info("COMPAT food stage={} form={:08X} food_flag={} np={} accepted={}",stage,id,food->IsFood(),np,np>0);
            CompatibilityLog::Form(stage,id,"food",&item);
            const auto keywords=food->GetKeywords();
            for(std::size_t i=0;i<std::min<std::size_t>(keywords.size(),32u)&&FlightDiagnostics::Details();++i){
                const auto* keyword=keywords[i];const auto* editorID=keyword?keyword->GetFormEditorID():nullptr;
                SKSE::log::info("COMPAT food keyword form={:08X} index={} keyword={:08X} editor_id={}",id,i,keyword?keyword->GetFormID():0,editorID?editorID:"unknown");
            }
            if(keywords.size()>32&&FlightDiagnostics::Details())SKSE::log::info("COMPAT food keywords omitted={} form={:08X}",keywords.size()-32,id);
        }
        return np>0;
    }
    // Explicit opt-in classifications by plugin/local FormID, not translated names.
    // Files from independent patches can be added later without a DLL or ESP edit.
    inline void LoadDefinitions(const std::filesystem::path& directory){
        additionalFood.clear();knownDlcFood.clear();
        auto* data=RE::TESDataHandler::GetSingleton();if(!data)return;
        // Preserve the two previously supported official Dragonborn food IDs.
        // Their values cannot be overridden by an arbitrary TSV row.
        for(const auto& [local,np]:std::array<std::pair<RE::FormID,unsigned>,2>{{{0x03BD14,10},{0x03BD15,15}}}){
            auto* form=data->LookupForm(local,"Dragonborn.esm");
            auto* food=form?form->As<RE::AlchemyItem>():nullptr;
            if(food&&food->IsFood())knownDlcFood.emplace(food->GetFormID(),np);
        }
        std::error_code ec;std::vector<std::filesystem::path> paths;
        for(std::filesystem::directory_iterator it(directory,ec),end;!ec&&it!=end;it.increment(ec))if(it->path().extension()==L".tsv"&&it->is_regular_file(ec))paths.push_back(it->path());
        std::sort(paths.begin(),paths.end());
        for(const auto& path:paths){std::ifstream in(path);std::string line;unsigned lineNo=0;while(std::getline(in,line)){
            ++lineNo;if(line.empty()||line[0]=='#')continue;if(line.back()=='\r')line.pop_back();
            std::istringstream row(line);std::string plugin,idText,category;if(!std::getline(row,plugin,'\t')||!std::getline(row,idText,'\t')||!std::getline(row,category)||category.find('\t')!=std::string::npos){SKSE::log::warn("Food definition invalid row {}",lineNo);continue;}
            unsigned id=0;auto parsed=std::from_chars(idText.data(),idText.data()+idText.size(),id,16);
            unsigned np=category=="raw_meat"||category=="raw_fish"||category=="dried_meat"?10:category=="cooked_meat"||category=="cooked_fish"?6:category=="creature_meat"?15:0;
            if(!np||!id||id>0xFFFFFF||parsed.ec!=std::errc{}||parsed.ptr!=idText.data()+idText.size()){SKSE::log::warn("Food definition invalid plugin={} row={}",plugin,lineNo);continue;}
            auto* form=data->LookupForm(id,plugin);auto* food=form?form->As<RE::AlchemyItem>():nullptr;
            if(!food||!food->IsFood()) {SKSE::log::info("DEV food definition skipped: plugin={} local={:06X} unavailable_or_wrong_type=true",plugin,id);continue;}
            // No overrides of built-in rules or previous definitions.
            if(BuiltinMeatPoints(food->GetFormID())||knownDlcFood.contains(food->GetFormID())||additionalFood.contains(food->GetFormID())){SKSE::log::info("DEV food definition duplicate: plugin={} local={:06X}",plugin,id);continue;}
            // A definition alone cannot establish that an item is meat.
            // FoodPoints checks the live keyword (including late distributors).
            additionalFood.emplace(food->GetFormID(),np);SKSE::log::info("DEV food definition loaded: plugin={} local={:06X} form={:08X} category={} np={}",plugin,id,food->GetFormID(),category,np);
        }}
        SKSE::log::info("DEV food definition count={} files={}",additionalFood.size(),paths.size());
    }
    inline bool UsableFoodEntry(const RE::InventoryEntryData* entry){return entry&&!entry->IsQuestObject()&&!entry->IsFavorited();}
    struct Stock {std::uint64_t items=0,points=0;};
    inline Stock ReadStock(RE::TESObjectREFR* owner){Stock result;if(!owner)return result;auto entries=owner->GetInventory([](RE::TESBoundObject& item){return InspectFoodForInventory(item,"food_stock");});for(const auto& [item,entry]:entries)if(entry.first>0&&UsableFoodEntry(entry.second.get())){result.items+=entry.first;result.points+=static_cast<std::uint64_t>(entry.first)*FoodPoints(item);}return result;}
    inline bool FeedFrom(RE::TESObjectREFR* owner,unsigned level){
        if(!owner||!Read().WantsFood())return false;
        constexpr unsigned maxUnits=32;
        auto entries=owner->GetInventory([](RE::TESBoundObject& item){return InspectFoodForInventory(item,"food_auto_feed");});
        bool fed=false;unsigned consumed=0;
        // No Nährwert preference. Continue towards full only within this feeding action.
        for(const auto& [item,entry]:entries){const auto np=FoodPoints(item);const auto count=entry.first;if(!np||count<=0||!UsableFoodEntry(entry.second.get()))continue;for(int i=0;i<count&&consumed<maxUnits&&Read().Fits(np,level);++i){
            // Re-read the real quantity before and after the native operation.
            const auto quantity=[&](){auto map=owner->GetInventoryCounts([&](RE::TESBoundObject& candidate){return &candidate==item;});auto it=map.find(item);return it==map.end()?0:it->second;};
            auto currentEntries=owner->GetInventory([&](RE::TESBoundObject& candidate){return &candidate==item;});
            auto found=currentEntries.find(item);if(found==currentEntries.end()||!UsableFoodEntry(found->second.second.get()))break;
            const auto before=found->second.first;if(before<=0)break;
            owner->RemoveItem(item,1,RE::ITEM_REMOVE_REASON::kRemove,nullptr,nullptr);
            const auto after=quantity();if(before-after!=1){SKSE::log::warn("DEV nutrition removal unconfirmed: form={:08X} before={} after={}",item->GetFormID(),before,after);break;}
            {std::lock_guard lock(mutex);FlushLocked("feeding");const auto old=state.satiety;state.Feed(np,level);SKSE::log::info("DEV nutrition consumed: form={:08X} np={} before={:.5f} after={:.5f} count_before={} count_after={}",item->GetFormID(),np,old,state.satiety,before,after);}
            fed=true;++consumed;
        }if(Read().satiety>=100||consumed>=maxUnits)break;}
        if(fed){std::lock_guard lock(mutex);++state.autoFeeds;}
        SKSE::log::info("DEV nutrition auto feed: consumed={} satiety={:.5f}",consumed,Read().satiety);return fed;
    }
}
