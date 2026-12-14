// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ShadowWolfGatherWorld.h"
#include "ShadowWolfFlightDiagnostics.h"
#include "ShadowWolfReservedHarvest.h"
#include "ShadowWolfNativeDeposit.h"
#include "ShadowWolfPlantReceiptAudit.h"
#include "ShadowWolfNativeYield.h"
#include "ShadowWolfYieldReplay.h"
#include <array>
#if defined(_WIN64)
#include <Windows.h>
#include <RE/B/BGSEntryPoint.h>
#endif
#include "ShadowWolfProbeTrial.h"
#include <utility>
#include <atomic>
namespace ShadowWolf::Gathering {
    // The existing shared arrival adapter uses Skyrim's own activation for
    // protected, unbound FLOR/TREE only. No manual source flag, respawn or model
    // mutation. A native return value alone is not a receipt.
    // The Character vtable guard is active ONLY in this synchronous game-thread
    // operation and only for the exact private wolf and produce. Other calls
    // forward unchanged. Native calls bypassing this vfunc remain an unverified
    // engine risk; the development receipt below requires the synchronous
    // existing container audit plus independent full inventory postconditions.
    using NativeAddABI=void(*)(RE::Actor*,RE::TESBoundObject*,RE::ExtraDataList*,std::int32_t,RE::TESObjectREFR*);
    inline NativeAddABI previousNativeAdd=nullptr;
    inline bool nativeDepositInstalled=false;
    inline const std::uintptr_t* nativeDepositSlot=nullptr;
    inline void GuardNativeHarvestAdd(RE::Actor*,RE::TESBoundObject*,RE::ExtraDataList*,std::int32_t,RE::TESObjectREFR*);
    // Fail closed if a subsequent plugin replaces this slot, even if it might
    // chain to our guard. Do not start an unguarded native operation.
    inline bool NativeDepositReady() noexcept {return nativeDepositInstalled&&previousNativeAdd&&nativeDepositSlot&&*nativeDepositSlot==reinterpret_cast<std::uintptr_t>(&GuardNativeHarvestAdd);}
    struct NativeDepositScope {
        RE::Actor* wolf;
        RE::TESObjectREFR* source;
        RE::TESBoundObject* produce;
        HarvestDepositBudget budget;
        PlantTransferAudit audit;
    };
    inline thread_local NativeDepositScope* nativeDepositScope=nullptr;
    inline std::atomic_uint64_t plantAuditRevision{0};
    inline std::atomic_bool plantAuditAvailable{false};
    // Reuse the already registered wolf container audit. No engine reads or
    // mutation here; events outside this synchronous scope cannot be receipts.
    inline void RecordPlantTransfer(RE::FormID from,RE::FormID to,RE::FormID item,std::int32_t count) noexcept {
        plantAuditRevision.fetch_add(1);
        auto* d=nativeDepositScope;
        if(!d||!d->audit.wolf)return;
        d->audit.Observe(from,to,item,count,d->budget.limit);
    }
    inline void GuardNativeHarvestAdd(RE::Actor* owner,RE::TESBoundObject* item,RE::ExtraDataList* extra,
        std::int32_t count,RE::TESObjectREFR* from){
        auto* scope=nativeDepositScope;
        if(scope&&owner==scope->wolf){
            // Never intercept an unrelated transfer, even a reentrant one.
            // Its presence makes this receipt ambiguous; postcheck also reads
            // the actual inventory weight. No player inventory modifications.
            if(item!=scope->produce||(from&&from!=scope->source))scope->budget.unexpected=true;
            else if(!scope->budget.Accept(count)){
                SKSE::log::warn("Native harvest deposit refused: wolf={:08X} item={:08X} count={} allowed={} forwarded={}",owner->GetFormID(),item->GetFormID(),count,scope->budget.limit,scope->budget.forwarded);
                return; // whole requested stack refused; never silently truncate
            }
        }
        previousNativeAdd(owner,item,extra,count,from);
    }
    inline void InstallNativeDepositGuard(){
        if(nativeDepositInstalled||REL::Module::get().version()!=REL::Version{1,5,97,0})return;
        REL::Relocation<std::uintptr_t> table{RE::VTABLE_Character[0]};
        constexpr std::size_t slot=0x5A; // Actor::AddObjectToContainer, SE flat layout
        const auto address=table.address()+slot*sizeof(std::uintptr_t);
        const auto old=*reinterpret_cast<const std::uintptr_t*>(address);
        const auto replacement=reinterpret_cast<std::uintptr_t>(&GuardNativeHarvestAdd);
        if(!old||old==replacement){SKSE::log::error("Native harvest deposit guard unavailable: invalid previous entry");return;}
        previousNativeAdd=reinterpret_cast<NativeAddABI>(old);
        const auto replaced=table.write_vfunc(slot,replacement);
        previousNativeAdd=reinterpret_cast<NativeAddABI>(replaced);
        nativeDepositSlot=reinterpret_cast<const std::uintptr_t*>(address);
        nativeDepositInstalled=previousNativeAdd!=nullptr;
        SKSE::log::info("Native harvest deposit guard installed={} (SE 1.5.97 Character 0x5A; private active receipt only)",nativeDepositInstalled);
    }
#if defined(_WIN64)
    inline bool ReadNativeYieldImage(std::uintptr_t base,std::uintptr_t rva,void* out,std::size_t size,bool executable,bool fullPath=false) noexcept {
        std::uintptr_t address=0;
        if(!out||(fullPath?(!executable||!YieldPathAddress(base,rva,size,address)):!YieldAddress(base,rva,size,address)))return false;
        MEMORY_BASIC_INFORMATION region{};
        if(!VirtualQuery(reinterpret_cast<const void*>(address),&region,sizeof(region))||region.State!=MEM_COMMIT||
            region.Type!=MEM_IMAGE||reinterpret_cast<std::uintptr_t>(region.AllocationBase)!=base||
            (region.Protect&(PAGE_GUARD|PAGE_NOACCESS))||
            !(fullPath?YieldPathRegionContains(address,size,reinterpret_cast<std::uintptr_t>(region.BaseAddress),region.RegionSize):
                YieldRegionContains(address,size,reinterpret_cast<std::uintptr_t>(region.BaseAddress),region.RegionSize)))return false;
        const auto protection=region.Protect&0xff;
        const bool code=protection==PAGE_EXECUTE_READ||protection==PAGE_EXECUTE_READWRITE||protection==PAGE_EXECUTE_WRITECOPY;
        const bool data=protection==PAGE_READONLY||protection==PAGE_READWRITE||protection==PAGE_WRITECOPY;
        if(!code&&(executable||!data))return false;
        SIZE_T read=0;
        return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<const void*>(address),out,size,&read)&&read==size;
    }
#endif
    // A private branch-pool allocation avoids replacing any other trampoline.
    // Installation is attempted once at DataLoaded, never during play.
#if defined(_WIN64)
    using NativeYieldOriginal=void(*)(std::uint32_t,RE::Actor*,...);
    inline NativeYieldOriginal previousYieldCall=nullptr;
    inline SKSE::Trampoline yieldTrampoline;
    inline std::uintptr_t yieldImageBase=0,yieldStub=0;
    inline YieldCallBytes yieldInstalledBytes{};
    inline bool yieldInstallAttempted=false,yieldInstalled=false;
    inline thread_local YieldReplay* activeYieldReplay=nullptr;
    inline void NativeYieldCall(std::uint32_t entry,RE::Actor* wolf,RE::TESBoundObject* produce,float* amount){
        auto* replay=activeYieldReplay;
        if(replay&&replay->wolf==wolf){
            float threshold=std::numeric_limits<float>::quiet_NaN();
            if(!ReadNativeYieldImage(yieldImageBase,kYieldThresholdRva,&threshold,sizeof(threshold),false))threshold=std::numeric_limits<float>::quiet_NaN();
            if(replay->Try(entry,wolf,produce,amount,threshold))return;
        }
        previousYieldCall(entry,wolf,produce,amount);
    }
    inline bool YieldPoolRegion(std::uintptr_t address,std::size_t size,bool writing) noexcept {
        MEMORY_BASIC_INFORMATION region{};
        if(!address||!VirtualQuery(reinterpret_cast<const void*>(address),&region,sizeof(region))||region.State!=MEM_COMMIT||
            (region.Protect&(PAGE_GUARD|PAGE_NOACCESS))||!YieldRegionContains(address,size,reinterpret_cast<std::uintptr_t>(region.BaseAddress),region.RegionSize))return false;
        const auto protection=region.Protect&0xff;
        return protection==PAGE_EXECUTE_READWRITE||protection==PAGE_EXECUTE_WRITECOPY||(!writing&&protection==PAGE_EXECUTE_READ);
    }
    inline bool YieldStubMatches() noexcept {
        if(!YieldPoolRegion(yieldStub,14,false))return false;
        std::array<unsigned char,14> stub{};
        SIZE_T read=0;
        if(!ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<const void*>(yieldStub),stub.data(),stub.size(),&read)||read!=stub.size())return false;
        if(stub[0]!=0xff||stub[1]!=0x25||stub[2]||stub[3]||stub[4]||stub[5])return false;
        std::uintptr_t destination=0;
        std::memcpy(&destination,stub.data()+6,sizeof(destination));
        return destination==reinterpret_cast<std::uintptr_t>(&NativeYieldCall);
    }
    inline bool YieldReplayReady() noexcept {
        if(!yieldInstalled||!previousYieldCall||!YieldStubMatches())return false;
        std::array<unsigned char,kYieldCalculationSize> bytes{};
        std::array<unsigned char,kYieldNonPlayerDepositSize> deposit{};
        return ReadNativeYieldImage(yieldImageBase,kYieldCalculationRva,bytes.data(),bytes.size(),true)&&NormalizeYieldCall(bytes,yieldInstalledBytes)&&
            ReadNativeYieldImage(yieldImageBase,kYieldNonPlayerDepositRva,deposit.data(),deposit.size(),true)&&YieldFingerprint(deposit.data(),deposit.size())==kYieldNonPlayerDepositHash;
    }
    inline YieldPathStatus NativeYieldPathStatus() {
        return VerifyYieldPath(yieldInstalledBytes,[](std::uintptr_t rva,void* out,std::size_t size){
            return ReadNativeYieldImage(yieldImageBase,rva,out,size,true,true);
        });
    }
    inline bool nativeYieldPathLogged=false;
    inline void InstallYieldReplay(){
        if(yieldInstallAttempted)return;
        yieldInstallAttempted=true;
        const auto reject=[](const char* reason){SKSE::log::warn("Native yield replay unavailable: reason={}",reason);};
        if(REL::Module::get().version()!=REL::Version{1,5,97,0}){reject("runtime");return;}
        const auto base=reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
        REL::Relocation<std::uintptr_t> entry{REL::ID(23073)};
        std::uintptr_t site=0;
        if(!YieldAddress(base,kYieldCallRva,5,site)||entry.address()<base||entry.address()-base!=kYieldEntryPointRva){reject("entry_address");return;}
        std::array<unsigned char,kYieldCalculationSize> calculation{};
        std::array<unsigned char,kYieldNonPlayerDepositSize> deposit{};
        const auto originalMatches=[&]{return ReadNativeYieldImage(base,kYieldCalculationRva,calculation.data(),calculation.size(),true)&&YieldFingerprint(calculation.data(),calculation.size())==kYieldCalculationHash&&
            ReadNativeYieldImage(base,kYieldNonPlayerDepositRva,deposit.data(),deposit.size(),true)&&YieldFingerprint(deposit.data(),deposit.size())==kYieldNonPlayerDepositHash;};
        if(!originalMatches()){reject("original_fingerprint");return;}
        const auto* pool=SKSE::GetTrampolineInterface();
        if(!pool){reject("branch_pool_unavailable");return;}
        constexpr std::size_t reserve=32;
        auto* memory=pool->AllocateFromBranchPool(reserve);
        const auto stub=reinterpret_cast<std::uintptr_t>(memory);
        YieldCallBytes installed{};
        if(!memory||!EncodeYieldCall(site,stub,installed)){reject("branch_pool_range");return;}
        if(!YieldPoolRegion(stub,reserve,true)){reject("branch_pool_protection");return;}
        if(!originalMatches()){reject("original_changed");return;}
        // Forwarding is initialized before publishing the patch. No overwrite
        // of an already patched caller and no reinstallation later in play.
        previousYieldCall=reinterpret_cast<NativeYieldOriginal>(entry.address());
        yieldImageBase=base;yieldStub=stub;yieldInstalledBytes=installed;
        yieldTrampoline.set_trampoline(memory,reserve);
        const auto old=yieldTrampoline.write_call<5>(site,&NativeYieldCall);
        const bool flushed=FlushInstructionCache(GetCurrentProcess(),reinterpret_cast<const void*>(stub),14)&&
            FlushInstructionCache(GetCurrentProcess(),reinterpret_cast<const void*>(site),5);
        yieldInstalled=old==entry.address()&&flushed;
        if(!YieldReplayReady()){yieldInstalled=false;reject("post_install_validation");return;}
        SKSE::log::info("Native yield replay installed=true (SE 1.5.97 verified call site; private synchronous scope only)");
    }
    inline bool NativeYieldBackendAvailable() noexcept {return yieldInstalled;}
#else
    inline void InstallYieldReplay(){}
    inline bool NativeYieldBackendAvailable() noexcept {return true;} // portable adapter doubles
#endif
    struct DefaultNativeYieldProbe {
        NativeYieldEstimate operator()(RE::Actor* wolf,RE::TESBoundObject* produce) const {
#if defined(_WIN64)
            if(!wolf||!produce||!produce->As<RE::IngredientItem>()||wolf==RE::PlayerCharacter::GetSingleton()||
                REL::Module::get().version()!=REL::Version{1,5,97,0})return {};
            const auto base=reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
            if(!base||!YieldReplayReady())return {};
            // Address Library ID from the public CommonLibSSE-NG declaration.
            REL::Relocation<std::uintptr_t> entry{REL::ID(23073)};
            if(entry.address()<base)return {};
            return ProbeNativeYield(entry.address()-base,
                [&](std::uintptr_t rva,void* out,std::size_t size,bool executable){
                    if(rva!=kYieldCalculationRva)return ReadNativeYieldImage(base,rva,out,size,executable);
                    std::array<unsigned char,kYieldCalculationSize> normalized{};
                    if(size!=normalized.size()||!ReadNativeYieldImage(base,rva,normalized.data(),size,true)||!NormalizeYieldCall(normalized,yieldInstalledBytes))return false;
                    std::memcpy(out,normalized.data(),size);return true;
                },
                [&](float& amount){RE::BGSEntryPoint::HandleEntryPoint(RE::BGSEntryPoint::ENTRY_POINTS::kModIngredientsHarvested,wolf,produce,&amount);});
#else
            (void)wolf;(void)produce;return {};
#endif
        }
    };
    inline bool nativeYieldUnavailableLogged=false; // game-thread adapter only
    inline bool nativeHarvestBusy=false;
    struct DefaultFinalHarvestCheck {bool operator()() const noexcept {return false;}};
    // Irreversible activation requires a fresh check by the exclusive runtime owner.
    template<class FinalCheck=DefaultFinalHarvestCheck,class YieldProbe=DefaultNativeYieldProbe>
    inline HarvestResult NativeHarvest(ReservedHarvest& job,OrbFrame& arrival,
        OrbLaunchTicket ticket,RE::FormID launchPlayerCell,
        const Settings& settings,bool lifecycleSafe,bool& endpointValid,const std::atomic_bool& abortSignal,std::uint64_t epoch,FinalCheck&& finalCheck={},YieldProbe&& yieldProbe={}){
        endpointValid=false;
        const auto refID=ticket.target.identity.reference;
        if(nativeHarvestBusy){SKSE::log::info("DEV native plant blocked: ref={:08X} reason=adapter_busy",refID);return {};}
        const auto reject=[&](const char* reason){SKSE::log::info("DEV native plant blocked: ref={:08X} reason={}",refID,reason);arrival={};job.Cancel();return HarvestResult{};};
        if(!NativeDepositReady()||!plantAuditAvailable.load()||REL::Module::get().version()!=REL::Version{1,5,97,0}||
            !job.Active()||!lifecycleSafe||ProbeTrial::saveBarrier.load()||abortSignal.load()||epoch!=ProbeTrial::mailbox.Epoch()||!launchPlayerCell||
            arrival.status!=OrbStatus::arrived||arrival.arrival!=ticket.target.identity)return reject("backend_reservation_context_or_arrival");
        struct Guard {Guard(){nativeHarvestBusy=true;}~Guard(){nativeHarvestBusy=false;}} guard;
        auto* player=RE::PlayerCharacter::GetSingleton();
        auto* data=RE::TESDataHandler::GetSingleton();
        auto* expected=data?data->LookupForm<RE::Actor>(0x802,"ShadowWolf.esp"):nullptr;
        auto* expectedBase=data?data->LookupForm<RE::TESNPC>(0x800,"ShadowWolf.esp"):nullptr;
        auto wolf=ticket.wolf.get(),source=ticket.source.get();
        if(!player||!expected||!expectedBase||!wolf||!source||wolf.get()!=expected||
            expected->GetBaseObject()!=expectedBase||wolf.get()==player||source.get()==player||source.get()==wolf.get()||
            expected->IsDead(false)||player->IsDead()||player->GetLifeState()!=RE::ACTOR_LIFE_STATE::kAlive||expected->IsDisabled()||!expected->Is3DLoaded()||!player->Is3DLoaded())return reject("private_wolf_player_or_source_identity");
        const auto* cell=player->GetParentCell();
        if(!cell||cell->GetFormID()!=launchPlayerCell||
            !InspectCommittedSource(ticket,expected,player,settings))return reject("committed_source_or_cell");
        endpointValid=true;
        TargetSample checked{};checked.identity=ticket.target.identity;checked.area=ticket.target.area;checked.safe=true;
        const auto description=DescribeSource(source->GetBaseObject());
        auto* produce=description.produce;
        if((description.kind!=SourceKind::flora&&description.kind!=SourceKind::tree)||
            !produce||!produce->As<RE::IngredientItem>()||produce->GetFormID()!=ticket.target.identity.produce||
            description.category!=ticket.target.identity.category)return reject("produce_identity_changed");
        // Fresh inventory snapshot only at the actual endpoint. The same read
        // supplies both weight and before-count. No polling during flight.
        const auto weigh=[](const auto& counts){
            Companion::InventoryWeight inventoryWeight;
            for(const auto& [item,count]:counts){
                if(count<=0)continue;
                if(!item){inventoryWeight.Invalidate();break;}
                inventoryWeight.Add(item->GetWeight(),count);
            }
            return inventoryWeight.PreciseValue();
        };
        const auto auditBefore=plantAuditRevision.load();
        const auto counts=expected->GetInventoryCounts([](RE::TESBoundObject&){return true;});
        const double weight=weigh(counts),capacity=Read().Collection().capacity;
        if(weight<0)return reject("invalid_inventory_weight");
        double energyBefore;
        {std::lock_guard lock(Energy::mutex);energyBefore=Energy::state.current;}
        const auto unitWeight=produce->GetWeight();
        const auto limit=HarvestDepositLimit(weight,capacity,unitWeight);
        // The budget is the maximum fitting inventory count, not a proof of native yield.
        // Boundary test permits one fitting unit, then requires a verified native
        // estimate and replay before activation. Legacy test retains 16 units.
        // Both receipt paths are audited; this is not a hard downstream bound.
        const HarvestEvidence boundedReceipt{true,true,true,true,limit};
        if(limit<kPlantTestHeadroom||!job.Authorize(boundedReceipt,weight,capacity,produce->GetWeight(),energyBefore)){
            SKSE::log::info("DEV native plant preflight: ref={:08X} weight={:.3f} capacity={:.3f} held={:.3f} energy={:.3f} unit_weight={:.3f} limit={} min_test_headroom={}",checked.identity.reference,weight,capacity,job.Held(),energyBefore,produce->GetWeight(),limit,kPlantTestHeadroom);
            return reject("deposit_limit_or_authorization");
        }
        NativeDepositScope deposit{expected,source.get(),produce,{limit},{expected->GetFormID(),refID,produce->GetFormID()}};
        const auto quantity=[&](RE::TESObjectREFR* owner){
            const auto items=owner->GetInventoryCounts([&](RE::TESBoundObject& candidate){return &candidate==produce;});
            const auto it=items.find(produce);return it==items.end()?0:it->second;
        };
        bool firstObservation=true,activationReturned=false,activationCalled=false;
        const char* receiptStage="pre_observation";
        double weightAfter=-1;bool otherItemsUnchanged=false;
        HarvestObservation beforeReceipt{},afterReceipt{};
        const auto observe=[&]()->HarvestObservation {
            HarvestObservation out{};
            const auto w=ticket.wolf.get(),r=ticket.source.get();
            if(!w||!r||w.get()!=expected||r.get()!=source.get()||RE::PlayerCharacter::GetSingleton()!=player||
                OrbArea(w.get())!=checked.area||OrbArea(r.get())!=checked.area||
                !player->GetParentCell()||player->GetParentCell()->GetFormID()!=launchPlayerCell||
                !w->Is3DLoaded()||!r->Is3DLoaded()||r->IsDisabled()||r->IsMarkedForDeletion())return out;
            auto* base=r->GetBaseObject();const auto desc=DescribeSource(base);
            if(!base||desc.produce!=produce||desc.kind!=description.kind)return out;
            out.identity={r->GetFormID(),base->GetFormID(),produce->GetFormID(),w->GetFormID(),desc.category};
            out.harvested=Harvested(r.get(),desc.kind);
            if(firstObservation){
                const auto it=counts.find(produce);out.wolfCount=it==counts.end()?0:it->second;
                out.playerCount=quantity(player);beforeReceipt=out;firstObservation=false;
            }else{
                const auto after=w->GetInventoryCounts([](RE::TESBoundObject&){return true;});
                const auto it=after.find(produce);out.wolfCount=it==after.end()?0:it->second;
                weightAfter=weigh(after);otherItemsUnchanged=SameOtherInventory(counts,after,produce);out.playerCount=quantity(player);afterReceipt=out;
            }
            return out;
        };
        NativeYieldEstimate yield{};
        bool replayConfirmed=true; // portable adapter tests use injected estimates
#if defined(_WIN64)
        replayConfirmed=false;
        bool replayUsed=false,replayUnexpected=false,pathRejected=false;
#endif
        unsigned oldLevel=0,newLevel=0;
        double energyAfter=energyBefore;
        std::uint64_t operations=0;
        const auto result=job.CompleteWithAccounting(arrival,checked,true,weight,capacity,produce->GetWeight(),energyBefore,observe,[&]{
            // No direct source mutation or manual item insertion. Skyrim
            // processes the activation with our wolf as the explicit activator.
            // A scoped hook checks quantity when reached; the existing container
            // audit correlates a bypass. No active receipt survives the call.
            receiptStage="deposit_guard_recheck";
            if(!NativeDepositReady()||!plantAuditAvailable.load()||plantAuditRevision.load()!=auditBefore)return false;
            receiptStage="native_activation";
            if(FlightDiagnostics::Details())SKSE::log::info("DEV native plant activate: ref={:08X} wolf={:08X} produce={:08X} limit={} wolf_before={} player_before={} harvested_before={} requested_count=1",refID,checked.identity.wolf,checked.identity.produce,limit,beforeReceipt.wolfCount,beforeReceipt.playerCount,beforeReceipt.harvested);
            {
                struct Scope {NativeDepositScope* previous;explicit Scope(NativeDepositScope& d):previous(std::exchange(nativeDepositScope,&d)){}~Scope(){nativeDepositScope=previous;}} scope(deposit);
                activationCalled=true;
                // The native count argument is not a bound on the actual yield.
#if defined(_WIN64)
                YieldReplay replay{expected,produce,yield,limit};
                struct ReplayScope {YieldReplay* previous;explicit ReplayScope(YieldReplay& value):previous(std::exchange(activeYieldReplay,&value)){}~ReplayScope(){activeYieldReplay=previous;}} replayScope(replay);
#endif
                activationReturned=source->ActivateRef(expected,0,nullptr,1,false);
#if defined(_WIN64)
                replayConfirmed=replay.Confirmed();replayUsed=replay.used;replayUnexpected=replay.unexpected;
#endif
            } // receipt scope ends before logging or any further engine observation
#if defined(_WIN64)
            if(!replayConfirmed||replayUnexpected||FlightDiagnostics::Details())SKSE::log::info("DEV native yield replay: ref={:08X} used={} unexpected={} confirmed={}",refID,replayUsed,replayUnexpected,replayConfirmed);
#endif
            receiptStage="receipt_validation";
            return activationReturned&&!deposit.budget.rejected&&!deposit.budget.unexpected;
        },[&](HarvestReservation& held,HarvestIdentity id,unsigned units){
            receiptStage="deposit_or_capacity_confirmation";
            const auto auditDelta=plantAuditRevision.load()-auditBefore;
            const bool confirmed=deposit.audit.Confirm(units,deposit.budget,auditDelta,otherItemsUnchanged,weight,weightAfter,capacity,produce->GetWeight());
            if(!confirmed||FlightDiagnostics::Details())SKSE::log::info("DEV native plant receipt audit: ref={:08X} mode={} units={} guard_forwarded={} audit_units={} audit_events={} revision_delta={} unexpected={} other_items_unchanged={} confirmed={}",
                refID,deposit.budget.forwarded?"guarded":"development_audit_only",units,deposit.budget.forwarded,deposit.audit.units,deposit.audit.events,auditDelta,deposit.audit.unexpected,otherItemsUnchanged,confirmed);
            if(yield.status==NativeYieldStatus::estimated){
                if(!confirmed||yield.units!=units||FlightDiagnostics::Details())SKSE::log::info("DEV native yield comparison: ref={:08X} predicted={} actual={} match={} confirmed={}",refID,yield.units,units,yield.units==units,confirmed);
                // A differing second evaluation is possible. Actual receipt is
                // authoritative; the existing audit still checks capacity.
            }
            if constexpr(kPlantBoundaryTest){
                if(limit<kPlantLegacyHeadroom)SKSE::log::info("DEV boundary receipt: ref={:08X} before={:.6f} after={:.6f} capacity={:.6f} limit={} predicted={} actual={} replay_confirmed={} receipt_confirmed={}",refID,weight,weightAfter,capacity,limit,yield.units,units,replayConfirmed,confirmed);
            }
            if(!confirmed)return false;
            receiptStage="accounting";
            std::scoped_lock lock(Energy::mutex,Gathering::mutex);
            oldLevel=Gathering::state.Collection().level;
            if(!held.SettleOperation(id,units,Energy::state.current,Gathering::state))return false;
            energyAfter=Energy::state.current;
            operations=Gathering::state.operations;
            newLevel=Gathering::state.Collection().level;
            if(newLevel!=oldLevel)Gathering::scanCadence.Reset();
            return true;
        },[&]{
            // Recheck after the before-inventory snapshot, immediately before
            // allowing an irreversible activation. A refused preflight is a
            // clean skip, not an ambiguous native result.
            const auto current=Read().settings;
            const char* reason=nullptr;
            if(!current.enabled||(current.mask&kScannable)!=(settings.mask&kScannable)||current.range!=settings.range||current.speed!=settings.speed)reason="settings_changed";
            else if(!NativeDepositReady()||!plantAuditAvailable.load())reason="deposit_guard_changed";
            else if(plantAuditRevision.load()!=auditBefore)reason="inventory_changed_before_activation";
            else if(player->IsDead()||player->GetLifeState()!=RE::ACTOR_LIFE_STATE::kAlive)reason="player_defeated";
            else if(!MenusClear())reason="menu_opened";
            else if(ProbeTrial::saveBarrier.load()||abortSignal.load()||epoch!=ProbeTrial::mailbox.Epoch())reason="lifecycle_abort";
            else {
                // No lock or active receipt during the extra perk evaluation.
                // The verified context is rechecked afterwards; no assumption
                // that the estimate is a strict upper bound on the real yield.
                yield=yieldProbe(expected,produce);
                if(yield.status!=NativeYieldStatus::unavailable||!nativeYieldUnavailableLogged){
                    if(!yield.Allows(limit)||FlightDiagnostics::Details())SKSE::log::info("DEV native yield preflight: ref={:08X} status={} reason={} base={:.6f} threshold={:.6f} evaluated={:.6f} predicted={} limit={} allow={}",
                        refID,static_cast<unsigned>(yield.status),yield.reason,yield.base,yield.threshold,yield.evaluated,yield.units,limit,yield.Allows(limit));
                    if(yield.status==NativeYieldStatus::unavailable)nativeYieldUnavailableLogged=true;
                }
                if constexpr(kPlantBoundaryTest){
                    if(limit<kPlantLegacyHeadroom)SKSE::log::info("DEV boundary preflight: ref={:08X} weight={:.6f} capacity={:.6f} unit_weight={:.6f} limit={} predicted={} allow={}",refID,weight,capacity,unitWeight,limit,yield.units,yield.Allows(limit));
                }
                const auto afterEstimate=Read().settings;
                if(yield.status==NativeYieldStatus::unavailable)reason="native_yield_unverified";
                else if(!yield.Allows(limit))reason="native_yield_prediction_invalid_or_overweight";
                else if(!afterEstimate.enabled||(afterEstimate.mask&kScannable)!=(settings.mask&kScannable)||afterEstimate.range!=settings.range||afterEstimate.speed!=settings.speed)reason="settings_changed_after_yield";
                else if(!NativeDepositReady()||!plantAuditAvailable.load()||plantAuditRevision.load()!=auditBefore)reason="deposit_or_inventory_changed_after_yield";
                else if(player->IsDead()||player->GetLifeState()!=RE::ACTOR_LIFE_STATE::kAlive||!MenusClear())reason="player_or_menu_changed_after_yield";
                else if(ProbeTrial::saveBarrier.load()||abortSignal.load()||epoch!=ProbeTrial::mailbox.Epoch())reason="lifecycle_abort_after_yield";
                else if(!finalCheck())reason="final_owner_context";
                else if(ProbeTrial::saveBarrier.load()||abortSignal.load()||epoch!=ProbeTrial::mailbox.Epoch())reason="lifecycle_abort_after_final_check";
                else if(plantAuditRevision.load()!=auditBefore)reason="inventory_changed_after_final_check";
                else if(Read().Collection().capacity!=capacity||produce->GetWeight()!=unitWeight)reason="capacity_or_unit_weight_changed_after_yield";
#if defined(_WIN64)
                else if(!YieldReplayReady())reason="native_yield_replay_changed";
                else {
                    const auto path=NativeYieldPathStatus();
                    if(path!=YieldPathStatus::verified){
                        pathRejected=true;reason="native_yield_path_changed";
                        SKSE::log::warn("Native yield path rejected: ref={:08X} status={}; no activation; automatic gathering stopped",refID,static_cast<unsigned>(path));
                    }else if(!nativeYieldPathLogged){
                        nativeYieldPathLogged=true;
                        SKSE::log::info("Native yield path verified: activation=1070 wrapper=115 inventory=2585 bytes; test_headroom={} boundary_test={}",kPlantTestHeadroom,kPlantBoundaryTest);
                    }
                }
#endif
                // A missing/delayed container event must not authorize stale
                // capacity. Only one extra endpoint snapshot; never poll in flight.
                // The native callback may still be modified downstream, so this
                // is a pre-activation safeguard, not a universal deposit lock.
                if(!reason){
                    const auto freshPlayerCount=quantity(player);
                    const auto fresh=expected->GetInventoryCounts([](RE::TESBoundObject&){return true;});
                    const auto it=fresh.find(produce);
                    const auto freshCount=it==fresh.end()?0:it->second;
                    const double freshWeight=weigh(fresh);
                    const auto freshSettings=Read().settings;
                    if(freshCount!=beforeReceipt.wolfCount||freshPlayerCount!=beforeReceipt.playerCount||
                        !SameOtherInventory(counts,fresh,produce)||freshWeight<0||std::abs(freshWeight-weight)>0.00001)
                        reason="inventory_snapshot_changed_before_activation";
                    else if(Read().Collection().capacity!=capacity||produce->GetWeight()!=unitWeight||
                        !yield.Allows(HarvestDepositLimit(freshWeight,capacity,unitWeight)))
                        reason="fresh_inventory_capacity_changed";
                    else if(plantAuditRevision.load()!=auditBefore||!NativeDepositReady()||!plantAuditAvailable.load()||
                        ProbeTrial::saveBarrier.load()||abortSignal.load()||epoch!=ProbeTrial::mailbox.Epoch()||!MenusClear()||
                        !freshSettings.enabled||(freshSettings.mask&kScannable)!=(settings.mask&kScannable)||freshSettings.range!=settings.range||freshSettings.speed!=settings.speed)
                        reason="context_changed_during_inventory_recheck";
                }
            }
            if(!reason)return true;
            receiptStage="pre_activation_cancelled";endpointValid=false;
            SKSE::log::info("DEV native plant pre-activation cancelled: ref={:08X} reason={} held={:.3f}",refID,reason,job.Held());
            return false;
        });
#if defined(_WIN64)
        if(pathRejected)Fault(); // pre-activation refusal; no native receipt or charge
#endif
        if(result.status!=HarvestStatus::confirmed)SKSE::log::info("DEV native plant result: ref={:08X} stage={} activation_called={} status={} before_wolf={} before_player={} harvested_before={}",refID,receiptStage,activationCalled,result.status==HarvestStatus::fault?"fault":"skipped",beforeReceipt.wolfCount,beforeReceipt.playerCount,beforeReceipt.harvested);
        if(result.status==HarvestStatus::fault){
            SKSE::log::error("Native plant harvest ambiguous: ref={:08X} activation={} guard_forwarded={} guard_rejected={} unexpected={} audit_units={} audit_events={} audit_unexpected={} wolf_before={} wolf_after={} player_before={} player_after={} harvested_after={} weight_before={:.3f} weight_after={:.3f} capacity={:.3f}; no retry or player-inventory correction",checked.identity.reference,activationReturned,deposit.budget.forwarded,deposit.budget.rejected,deposit.budget.unexpected,deposit.audit.units,deposit.audit.events,deposit.audit.unexpected,beforeReceipt.wolfCount,afterReceipt.wolfCount,beforeReceipt.playerCount,afterReceipt.playerCount,afterReceipt.harvested,weight,weightAfter,capacity);
            Fault(); // stop collection after an ambiguous engine or accounting result
        }else if(result.status==HarvestStatus::confirmed){
            SKSE::log::info("Native plant harvest confirmed: ref={:08X} wolf={:08X} units={} operations={} wolf_before={} wolf_after={} player_before={} player_after={} weight_after={:.3f} energy_before={:.3f} energy_after={:.3f}",checked.identity.reference,checked.identity.wolf,result.units,operations,beforeReceipt.wolfCount,afterReceipt.wolfCount,beforeReceipt.playerCount,afterReceipt.playerCount,weightAfter,energyBefore,energyAfter);
            if(newLevel!=oldLevel)SKSE::log::info("Collection level gained: level={} operations={}",newLevel,operations);
            // The real receipt has already been settled exactly once. Stop future
            // collection after a prediction mismatch; never undo a valid receipt.
            if(!replayConfirmed||(yield.status==NativeYieldStatus::estimated&&yield.units!=result.units)){
                SKSE::log::warn("Native yield replay or prediction mismatch: ref={:08X} predicted={} actual={} replay_confirmed={}; confirmed receipt retained; automatic gathering stopped",refID,yield.units,result.units,replayConfirmed);
                Fault();
            }
        }
        return result;
    }
}
