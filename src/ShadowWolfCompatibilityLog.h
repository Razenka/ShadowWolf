// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <RE/Skyrim.h>
#include <SKSE/SKSE.h>
#include <algorithm>
#include <cstdint>
#include <cstddef>
#include <atomic>
#include <string_view>
#include "ShadowWolfFlightDiagnostics.h"
namespace ShadowWolf::CompatibilityLog {
    // One bit only: request an environment report on the existing main-thread
    // update path, never enumerate engine objects on the Magelight page thread.
    inline std::atomic_bool snapshotRequested{false};
    inline void Request(bool enabled) noexcept { snapshotRequested.store(enabled,std::memory_order_release); }
    inline bool TakeRequest() noexcept { return snapshotRequested.exchange(false,std::memory_order_acq_rel); }
    inline std::string_view Filename(const RE::TESFile* file) noexcept {
        return file?file->GetFilename():std::string_view{"unknown"};
    }
    // Source list is the engine's recorded file chain, not proof of which mod
    // changed an individual field or replaced an asset on disk.
    inline void Form(std::string_view stage,RE::FormID context,std::string_view role,const RE::TESForm* form){
        if(!FlightDiagnostics::Details())return;
        if(!form){SKSE::log::info("COMPAT form stage={} ref={:08X} role={} missing=true",stage,context,role);return;}
        const auto id=form->GetFormID();
        const auto* files=form->sourceFiles.array;
        const auto count=files?files->size():0u;
        const auto* first=count?form->GetFile(0):nullptr;
        const auto* last=count?form->GetFile():nullptr;
        const bool dynamic=form->IsDynamicForm();
        const auto local=dynamic?0u:(id>>24)==0xFE?id&0xFFFu:id&0xFFFFFFu;
        SKSE::log::info("COMPAT form stage={} ref={:08X} role={} id={:08X} local_or_zero={:06X} dynamic={} type={} flags={:08X} origin={} last_record_file={} file_count={}",stage,context,role,id,local,dynamic,static_cast<unsigned>(form->GetFormType()),form->GetFormFlags(),Filename(first),Filename(last),count);
        // Bounded per-event output, no remembered IDs. Last file always shown above.
        for(std::uint32_t i=0;i<std::min<std::uint32_t>(count,64u);++i){
            const auto* file=(*files)[i];
            SKSE::log::info("COMPAT record_file ref={:08X} role={} id={:08X} index={} plugin={}",context,role,id,i,Filename(file));
        }
        if(count>64)SKSE::log::info("COMPAT record_file omitted={} ref={:08X} role={} id={:08X}",count-64,context,role,id);
    }
    inline void Keywords(RE::FormID ref,RE::FormID form,const RE::BGSKeywordForm& owner){
        if(!FlightDiagnostics::Details())return;
        const auto keywords=owner.GetKeywords();
        const auto count=keywords.size();
        for(std::size_t i=0;i<std::min<std::size_t>(count,32);++i){
            const auto* keyword=keywords[i];
            SKSE::log::info("COMPAT keyword ref={:08X} form={:08X} index={} keyword={:08X}",ref,form,i,keyword?keyword->GetFormID():0);
        }
        if(count>32)SKSE::log::info("COMPAT keywords omitted={} ref={:08X} form={:08X}",count-32,ref,form);
    }
    inline void Resource(std::string_view stage,RE::TESObjectREFR* ref,RE::TESBoundObject* base,RE::TESForm* produce,bool inspectProduce=true){
        if(!FlightDiagnostics::Details()||!ref)return;
        const auto id=ref->GetFormID();
        Form(stage,id,"reference",ref);Form(stage,id,"base",base);if(inspectProduce)Form(stage,id,"produce",produce);
        const auto* cell=ref->GetParentCell();const auto* world=ref->GetWorldspace();const auto pos=ref->GetPosition();
        SKSE::log::info("COMPAT resource stage={} ref={:08X} cell={:08X} world={:08X} pos={:.2f},{:.2f},{:.2f} disabled={} loaded3d={} persistent={}",stage,id,cell?cell->GetFormID():0,world?world->GetFormID():0,pos.x,pos.y,pos.z,ref->IsDisabled(),ref->Is3DLoaded(),ref->IsPersistent());
        if(base){
            const char* model=nullptr;
            if(auto* flora=base->As<RE::TESFlora>()){model=flora->model.c_str();Keywords(id,base->GetFormID(),*flora);}
            else if(auto* tree=base->As<RE::TESObjectTREE>())model=tree->model.c_str();
            else if(auto* activator=base->As<RE::TESObjectACTI>()){model=activator->model.c_str();Keywords(id,base->GetFormID(),*activator);}
            SKSE::log::info("COMPAT model ref={:08X} base={:08X} record_model={}",id,base->GetFormID(),model?model:"unknown");
        }
        if(produce){
            if(auto* ingredient=produce->As<RE::IngredientItem>())Keywords(id,produce->GetFormID(),*ingredient);
            else if(auto* food=produce->As<RE::AlchemyItem>())Keywords(id,produce->GetFormID(),*food);
        }
    }
    // Previously sampled numeric IDs only; no extra world scan or retaining
    // references across the world iterator. Dynamic reference IDs may be reused;
    // for such samples report only the independently stable base/yield forms.
    inline void Sample(std::string_view stage,RE::FormID ref,RE::FormID base,RE::FormID produce){
        if(!FlightDiagnostics::Details())return;
        if(ref&&(ref>>24)!=0xFF)Form(stage,ref,"sample_reference",RE::TESForm::LookupByID(ref));
        if(base&&(base>>24)!=0xFF)Form(stage,ref,"sample_base",RE::TESForm::LookupByID(base));
        if(produce&&(produce>>24)!=0xFF)Form(stage,ref,"sample_produce",RE::TESForm::LookupByID(produce));
    }
    inline void LoadedPlugins(const RE::TESDataHandler* data){
        if(!FlightDiagnostics::Details())return;
        if(!data){SKSE::log::info("COMPAT load order unavailable");return;}
        const auto full=data->GetLoadedModCount();const auto light=data->GetLoadedLightModCount();
        SKSE::log::info("COMPAT load order full={} light={} (runtime indices, not MO2 asset priority)",full,light);
        const auto* normal=data->GetLoadedMods();const auto* lightMods=data->GetLoadedLightMods();
        for(unsigned i=0;normal&&i<full;++i)if(const auto* file=normal[i])SKSE::log::info("COMPAT plugin index={:02X} name={}",file->GetCompileIndex(),Filename(file));
        for(unsigned i=0;lightMods&&i<light;++i)if(const auto* file=lightMods[i])SKSE::log::info("COMPAT plugin index=FE:{:03X} name={}",file->GetSmallFileCompileIndex(),Filename(file));
    }
}
