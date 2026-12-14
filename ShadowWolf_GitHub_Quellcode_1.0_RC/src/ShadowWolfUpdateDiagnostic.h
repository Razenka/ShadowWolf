// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <RE/Skyrim.h>
#include <RE/M/Main.h>
#include <SKSE/SKSE.h>
#include <Windows.h>
#include <string>
#include <string_view>
#include "ShadowWolfUpdateObservation.h"
#include "ShadowWolfProbeTrial.h"
#include "ShadowWolfCompatibilityLog.h"
#include "ShadowWolfEnvironmentLog.h"
namespace ShadowWolf::UpdateDiagnostic {
    using namespace UpdateObservation;
    using UpdateFn=void(*)(RE::PlayerCharacter*,float);
    inline Samples samples;
    inline Reachability reachability;
    inline std::atomic_uintptr_t lastReportedEntry{0};
    inline std::atomic<unsigned> lastReportedState{0};
    inline std::atomic<UpdateFn> original{nullptr};
    inline std::atomic_bool attempted{false},observe{false};
    inline std::atomic_uintptr_t publishedSlot{0},publishedBase{0};
    inline constexpr std::size_t slot=0xAD;
    inline constexpr std::uintptr_t tableRva=0x16635E0,entryRva=0x69E580;
    inline void SetPhase(Phase p) {
        reachability.Reset();
        ProbeTrial::SetReady(p==Phase::ready);
        samples.phase.store(p,std::memory_order_relaxed);
        SKSE::log::info("DEV update diagnostic lifecycle: phase={} calls={} observing={}",static_cast<unsigned>(p),samples.calls.load(),observe.load());
    }
    inline void Report() {
        SKSE::log::info("DEV update diagnostic summary: calls={} observed_states=0x{:X} overlap={} observing={}",samples.calls.load(),samples.seen.load(),samples.overlapReported.load(),observe.load());
    }
    inline void Update(RE::PlayerCharacter* player,float delta) {
        // Forward exactly once, including nested/overlapping invocations. No
        // extra engine work inside the predecessor, only a bounded read-only trial after the predecessor.
        const auto fn=original.load(std::memory_order_acquire);
        if(!observe.load(std::memory_order_relaxed)){fn(player,delta);return;}
        const auto active=samples.inFlight.fetch_add(1,std::memory_order_relaxed);
        struct Exit {~Exit(){samples.inFlight.fetch_sub(1,std::memory_order_relaxed);}} exit;
        fn(player,delta);
        const auto n=samples.calls.fetch_add(1,std::memory_order_relaxed)+1;
        if(active||samples.inFlight.load(std::memory_order_relaxed)!=1){
            if(!samples.overlapReported.exchange(true))SKSE::log::warn("DEV update diagnostic: overlapping_or_nested_update observed");
            ProbeTrial::enabled.store(false);ProbeTrial::AbortFlight();ProbeTrial::Invalidate();
            return;
        }
        const bool sampleDue=samples.Due(n);
        if(!sampleDue&&!Reachability::Due(n)&&!ProbeTrial::queued.load()&&!ProbeTrial::flightWork.load()&&!ProbeTrial::saveBarrier.load())return;
        const auto p=samples.phase.load(std::memory_order_relaxed);
        const auto current=GetCurrentThreadId();
        const auto* main=RE::Main::GetSingleton();
        const auto mainID=main?main->threadID:0;
        const auto t=Samples::Classify(current,mainID);
        // Only on an already scheduled observation, never add per-frame work.
        if(t==Thread::main&&p==Phase::ready&&CompatibilityLog::TakeRequest()){
            CompatibilityLog::LoadedPlugins(RE::TESDataHandler::GetSingleton());
            EnvironmentLog::LoadedModules();
        }
        // Only a sparse, read-only UI pause query on a matching thread, and
        // only after a world-ready notification; never in loading callbacks.
        Pause pause=Pause::unknown;
        if(t==Thread::main&&p==Phase::ready){
            if(auto* ui=RE::UI::GetSingleton())pause=ui->GameIsPaused()?Pause::paused:Pause::running;
        }
        // Refresh only from the actual callback after the predecessor returned.
        // Sample idle updates sparsely; queued and active work always refresh.
        if(t==Thread::main&&p==Phase::ready&&pause==Pause::running&&ProbeTrial::ready.load()&&!samples.overlapReported.load())
            reachability.Mark(p,t,pause,ProbeTrial::Now());
        // The next actual running main-thread Update releases the save barrier.
        if(t==Thread::main&&p==Phase::ready&&pause==Pause::running&&ProbeTrial::saveBarrier.load())ProbeTrial::ResumeAfterSave();
        if(t==Thread::main&&p==Phase::ready&&ProbeTrial::flightWork.load()){
            try{ProbeTrial::PumpFlight(pause==Pause::running&&!samples.overlapReported.load());}
            catch(...){ProbeTrial::enabled.store(false);ProbeTrial::AbortFlight();ProbeTrial::Invalidate();}
        }
        if(t==Thread::main&&p==Phase::ready&&pause==Pause::running&&ProbeTrial::queued.load()&&!samples.overlapReported.load()) {
            const bool consumed=ProbeTrial::Consume(true,true,ProbeTrial::Run);
            if(consumed&&FlightDiagnostics::Details())SKSE::log::info("DEV probe trial handoff: consumed={} thread={} main_thread={} after_original=true",consumed,current,mainID);
        }
        if(sampleDue&&samples.First(p,t,pause))SKSE::log::info("DEV update diagnostic sample: calls={} phase={} thread={} main_thread={} thread_class={} pause={} after_original=true",n,static_cast<unsigned>(p),current,mainID,static_cast<unsigned>(t),static_cast<unsigned>(pause));
    }
    inline bool ImagePage(std::uintptr_t address,std::uintptr_t base,bool executable) {
        MEMORY_BASIC_INFORMATION info{};
        if(!VirtualQuery(reinterpret_cast<const void*>(address),&info,sizeof(info))||info.State!=MEM_COMMIT||info.Type!=MEM_IMAGE||reinterpret_cast<std::uintptr_t>(info.AllocationBase)!=base||(info.Protect&(PAGE_GUARD|PAGE_NOACCESS)))return false;
        const auto access=info.Protect&0xff;
        if(executable)return access==PAGE_EXECUTE||access==PAGE_EXECUTE_READ||access==PAGE_EXECUTE_READWRITE||access==PAGE_EXECUTE_WRITECOPY;
        return access==PAGE_READONLY||access==PAGE_READWRITE||access==PAGE_WRITECOPY||access==PAGE_EXECUTE_READ||access==PAGE_EXECUTE_READWRITE||access==PAGE_EXECUTE_WRITECOPY;
    }
    // Read-only startup evidence. A mapped image is not proof of hook ownership
    // or of the ABI; the slot contract is the basis for diagnostic chaining.
    struct EntryInfo {
        std::uintptr_t allocationBase=0, offset=0;
        DWORD state=0, type=0, protection=0;
        const char* kind="null";
        bool executable=false;
        std::string module="unknown";
    };
    inline EntryInfo DescribeEntry(std::uintptr_t entry,std::uintptr_t gameBase) {
        EntryInfo out;
        if(!entry)return out;
        MEMORY_BASIC_INFORMATION info{};
        if(!VirtualQuery(reinterpret_cast<const void*>(entry),&info,sizeof(info))){out.kind="query_failed";return out;}
        out.allocationBase=reinterpret_cast<std::uintptr_t>(info.AllocationBase);
        if(out.allocationBase&&entry>=out.allocationBase)out.offset=entry-out.allocationBase;
        out.state=info.State;out.type=info.Type;out.protection=info.Protect;
        const auto access=info.Protect&0xff;
        out.executable=info.State==MEM_COMMIT&&!(info.Protect&(PAGE_GUARD|PAGE_NOACCESS))&&
            (access==PAGE_EXECUTE||access==PAGE_EXECUTE_READ||access==PAGE_EXECUTE_READWRITE||access==PAGE_EXECUTE_WRITECOPY);
        if(info.State!=MEM_COMMIT){out.kind="uncommitted";return out;}
        if(info.Type==MEM_PRIVATE){out.kind="private";return out;}
        if(info.Type==MEM_MAPPED){out.kind="mapped";return out;}
        if(info.Type!=MEM_IMAGE){out.kind="other";return out;}
        out.kind=out.allocationBase==gameBase?"game_image":"other_image";
        if(!out.allocationBase)return out;
        wchar_t path[1024]{};
        const auto n=GetModuleFileNameW(reinterpret_cast<HMODULE>(info.AllocationBase),path,static_cast<DWORD>(sizeof(path)/sizeof(path[0])));
        if(!n||n>=sizeof(path)/sizeof(path[0]))return out;
        std::wstring_view name{path,n};
        const auto slash=name.find_last_of(L"\\/");
        if(slash!=std::wstring_view::npos)name.remove_prefix(slash+1);
        if(name.empty())return out;
        char utf8[4096]{};
        const auto bytes=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,name.data(),static_cast<int>(name.size()),utf8,static_cast<int>(sizeof(utf8)),nullptr,nullptr);
        if(bytes>0)out.module.assign(utf8,static_cast<std::size_t>(bytes));
        return out;
    }
    inline void ReportEntry(std::uintptr_t table,std::uintptr_t expected,std::uintptr_t actual,std::uintptr_t gameBase) {
        const auto entry=DescribeEntry(actual,gameBase);
        SKSE::log::info("DEV update diagnostic entry: table=0x{:X} slot=0xAD expected=0x{:X} actual=0x{:X} game_base=0x{:X} kind={} module={} allocation_base=0x{:X} offset=0x{:X} state=0x{:X} type=0x{:X} protection=0x{:X} executable={}",table,expected,actual,gameBase,entry.kind,entry.module,entry.allocationBase,entry.offset,entry.state,entry.type,entry.protection,entry.executable);
    }
    inline bool HookRecent() noexcept {
        const auto last=reachability.lastRunning.load();
        return observe.load()&&ProbeTrial::enabled.load()&&ProbeTrial::ready.load()&&
            samples.phase.load()==Phase::ready&&!samples.overlapReported.load()&&Reachability::Recent(last,ProbeTrial::Now());
    }
    // The slot is provenance only: a later legitimate wrapper can call us.
    // No calls to a new foreign entry, no writes, and no inferred permission
    // from a readable slot. Actual execution still requires the live Update.
    inline bool CheckPublishedSlot() noexcept {
        if(!HookRecent()){
            if(ProbeTrial::Busy()){
                ProbeTrial::AbortFlight();ProbeTrial::Invalidate();
            }
            if(lastReportedState.exchange(4)!=4)
                SKSE::log::warn("DEV resource update heartbeat unavailable; dispatch deferred; no repatch");
            return false;
        }
        const auto address=publishedSlot.load(),base=publishedBase.load();
        const bool readable=address&&base&&ImagePage(address,base,false);
        const auto actual=readable?*reinterpret_cast<const volatile std::uintptr_t*>(address):0;
        const unsigned state=!readable?3:actual==reinterpret_cast<std::uintptr_t>(&Update)?1:2;
        const auto oldEntry=lastReportedEntry.exchange(actual);
        const auto oldState=lastReportedState.exchange(state);
        if(oldEntry!=actual||oldState!=state){
            SKSE::log::info("DEV resource update reachability: heartbeat_recent=true slot_state={} actual=0x{:X} own=0x{:X} no_repatch=true",state,actual,reinterpret_cast<std::uintptr_t>(&Update));
            if(state==2){try{ReportEntry(address-slot*sizeof(void*),base+entryRva,actual,base);}catch(...){}}
        }
        return true;
    }
    inline void Install() {
        if(attempted.exchange(true))return;
        const auto skip=[](const char* reason){SKSE::log::warn("DEV update diagnostic installed=false reason={}",reason);};
        if(REL::Module::get().version()!=REL::Version{1,5,97,0}){skip("unsupported_runtime");return;}
        const auto base=reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
        REL::Relocation<std::uintptr_t> table{RE::VTABLE_PlayerCharacter[0]};
        if(!base||table.address()!=base+tableRva){skip("vtable_rva_mismatch");return;}
        const auto address=table.address()+slot*sizeof(void*);
        const auto expected=base+entryRva;
        if(!ImagePage(address,base,false)||!ImagePage(expected,base,true)||address%alignof(void*)){skip("unexpected_memory_page");return;}
        const auto actual=*reinterpret_cast<const std::uintptr_t*>(address);
        ReportEntry(table.address(),expected,actual,base);
        // Preserve the current predecessor, never bypass it to call vanilla.
        // Only a named, executable loaded image is eligible for foreign chaining.
        // Keep its module reference for process lifetime if we publish our hook.
        // This is a diagnostic-only experiment, not an engine-phase guarantee.
        HMODULE retained=nullptr;
        if(actual!=expected){
            const auto prior=DescribeEntry(actual,base);
            const auto self=DescribeEntry(reinterpret_cast<std::uintptr_t>(&Update),base);
            if(!prior.executable||std::string_view(prior.kind)!="other_image"||
                prior.module=="unknown"||!prior.allocationBase||!self.allocationBase||
                prior.allocationBase==self.allocationBase||actual==reinterpret_cast<std::uintptr_t>(&Update)){
                skip("unsupported_predecessor");return;
            }
            if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                reinterpret_cast<LPCWSTR>(actual),&retained)) {skip("predecessor_module_retain_failed");return;}
            if(reinterpret_cast<std::uintptr_t>(retained)!=prior.allocationBase||!ImagePage(actual,prior.allocationBase,true)){
                FreeLibrary(retained);skip("predecessor_image_changed");return;
            }
        }
        original.store(reinterpret_cast<UpdateFn>(actual),std::memory_order_release);
        DWORD protection=0;
        auto* location=reinterpret_cast<void*>(address);
        if(!VirtualProtect(location,sizeof(void*),PAGE_READWRITE,&protection)){if(retained)FreeLibrary(retained);skip("protect_failed");return;}
        const auto replaced=InterlockedCompareExchangePointer(reinterpret_cast<void* volatile*>(location),reinterpret_cast<void*>(&Update),reinterpret_cast<void*>(actual));
        DWORD unused=0;
        const bool restored=VirtualProtect(location,sizeof(void*),protection,&unused)!=0;
        const bool installed=reinterpret_cast<std::uintptr_t>(replaced)==actual;
        if(!installed&&retained)FreeLibrary(retained);
        if(!installed)ReportEntry(table.address(),expected,reinterpret_cast<std::uintptr_t>(replaced),base);
        if(!restored)SKSE::log::error("DEV update diagnostic page protection restore failed; observations disabled");
        if(installed&&restored){publishedBase.store(base);publishedSlot.store(address);}
        observe.store(installed&&restored,std::memory_order_release);
        ProbeTrial::enabled.store(installed&&restored);
        SKSE::log::info("DEV update diagnostic installed={} observing={} protection_restored={} slot=0xAD expected_rva=0x69E580 chained={} predecessor=0x{:X} reason={}",installed,observe.load(),restored,installed&&actual!=expected,actual,installed?"diagnostic_only":"entry_changed_before_exchange");
    }
}
