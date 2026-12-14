// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ShadowWolfNativeHarvest.h"
#include <map>
#include <mutex>
#include <atomic>
#include <chrono>
namespace ShadowWolf::Gathering {
    // Disposable-save native insect and swimming fish test. Reuse the native script and existing
    // container event sink; no Papyrus hook and no writes to foreign scripts.
    // Temporal receipt evidence is not proof of VM stack origin or a hard
    // pre-deposit bound for arbitrary modded scripts.
    inline constexpr std::uint64_t kCritterReceiptTimeoutMs=10000;
    inline std::atomic_bool critterReceiptActive{false};
    // Main owner publishes the declared incoming weight before dispatch.
    // Manual player deposits use this value even if the receipt is cancelled
    // or faults: an accepted latent script may still deliver later. A fault
    // leaves a conservative hold until the world is reset; never undo items.
    inline std::atomic<double> critterReservedWeight{0.0};
    inline double CritterReservedWeight() noexcept {return critterReservedWeight.load();}
    inline std::mutex critterAuditMutex;
    inline PlantTransferAudit critterAudit;
    inline unsigned critterAuditLimit=0;
    inline bool NativeCritterReady() noexcept {
        return NativeDepositReady()&&plantAuditAvailable.load()&&REL::Module::get().version()==REL::Version{1,5,97,0};
    }
    struct CritterInventorySample {
        double weight=-1;int quantity=-1;
        std::map<RE::TESBoundObject*,int> counts;
    };
    inline CritterInventorySample CritterInventory(RE::TESObjectREFR* owner,RE::TESBoundObject* produce){
        if(!owner||!produce)return {};
        CritterInventorySample out;
        const auto counts=owner->GetInventoryCounts([](RE::TESBoundObject&){return true;});
        Companion::InventoryWeight weight;
        for(const auto& [item,count]:counts){if(count<=0)continue;if(!item){weight.Invalidate();break;}weight.Add(item->GetWeight(),count);out.counts.emplace(item,count);}
        const auto it=counts.find(produce);out.weight=weight.PreciseValue();out.quantity=it==counts.end()?0:it->second;
        return out;
    }
    inline int CritterQuantity(RE::TESObjectREFR* owner,RE::TESBoundObject* produce){
        if(!owner||!produce)return -1;
        const auto items=owner->GetInventoryCounts([&](RE::TESBoundObject& candidate){return &candidate==produce;});
        const auto it=items.find(produce);return it==items.end()?0:it->second;
    }
    struct NativeCritterPending {
        HarvestIdentity identity{};
        RE::ObjectRefHandle wolf,source;
        std::uint64_t token=0,revision=0;
        RE::FormID cell=0;
        unsigned units=0;
        int beforePlayer=-1;
        float unitWeight=-1;
        CritterInventorySample before;
    };
    inline NativeCritterPending nativeCritter;
    // Called on the event's thread. Only the small audit record is shared.
    // No engine reads, VM access, inventory mutation or owner-state access here.
    inline void RecordCritterTransfer(RE::FormID from,RE::FormID to,RE::FormID item,std::int32_t count) noexcept {
        if(!critterReceiptActive.load())return;
        std::lock_guard lock(critterAuditMutex);
        if(critterReceiptActive.load())critterAudit.Observe(from,to,item,count,critterAuditLimit);
    }
    inline void CancelNativeCritter() noexcept {
        {std::lock_guard lock(critterAuditMutex);critterReceiptActive.store(false);critterAudit={};critterAuditLimit=0;}
        nativeCritter={};
    }
    inline void ResetNativeCritter() noexcept {CancelNativeCritter();critterReservedWeight.store(0.0);}
    inline HarvestResult NativeCritterHarvest(ReservedHarvest& job,OrbFrame& arrival,const OrbLaunchTicket& ticket,
        RE::FormID launchPlayerCell,const Settings& settings,bool lifecycleSafe,bool& endpointValid,std::uint64_t now,const std::atomic_bool& abortSignal){
        endpointValid=false;
        const auto reject=[&](const char* reason){SKSE::log::info("Native critter skipped: ref={:08X} reason={}",ticket.target.identity.reference,reason);arrival={};job.Cancel();return HarvestResult{};};
        if(!NativeCritterReady()||nativeCritter.token||CritterReservedWeight()>0.0||!job.Active()||!lifecycleSafe||abortSignal.load()||!launchPlayerCell||
            arrival.status!=OrbStatus::arrived||arrival.arrival!=ticket.target.identity||(ticket.target.identity.category!=Category::insect&&ticket.target.identity.category!=Category::fish))return reject("backend_reservation_context_or_arrival");
        auto* player=RE::PlayerCharacter::GetSingleton();auto* data=RE::TESDataHandler::GetSingleton();
        auto* expected=data?data->LookupForm<RE::Actor>(0x802,"ShadowWolf.esp"):nullptr;
        auto* expectedBase=data?data->LookupForm<RE::TESNPC>(0x800,"ShadowWolf.esp"):nullptr;
        const auto wolf=ticket.wolf.get(),source=ticket.source.get();
        if(!player||!expected||!expectedBase||!wolf||!source||wolf.get()!=expected||expected->GetBaseObject()!=expectedBase||
            expected->IsDead(false)||player->IsDead()||expected->IsDisabled()||!expected->Is3DLoaded()||!player->Is3DLoaded())return reject("private_wolf_player_or_source_identity");
        const auto metadata=InspectCommittedCritter(ticket,expected,player,settings,launchPlayerCell);
        const auto* cell=player->GetParentCell();
        if(!cell||cell->GetFormID()!=launchPlayerCell||!metadata.Valid()||!metadata.script)return reject("committed_critter_metadata_or_cell");
        endpointValid=true;
        const auto revision=plantAuditRevision.load();
        auto inventory=CritterInventory(expected,metadata.produce);
        const auto playerCount=CritterQuantity(player,metadata.produce);
        const auto capacity=Read().Collection().capacity;
        const auto itemWeight=metadata.produce->GetWeight();
        double energy;{std::lock_guard lock(Energy::mutex);energy=Energy::state.current;}
        if(abortSignal.load()||!MenusClear()||plantAuditRevision.load()!=revision)return reject("inventory_or_context_changed");
        TargetSample checked{};checked.identity=metadata.identity;checked.area=ticket.target.area;checked.safe=true;
        // Test-only: the script's declared direct yield is the preflight bound.
        const HarvestEvidence evidence{true,true,false,true,metadata.declaredUnits,true};
        const auto result=job.StartDeferred(arrival,checked,true,evidence,inventory.weight,capacity,itemWeight,energy,
            inventory.quantity,playerCount,now,kCritterReceiptTimeoutMs,[&](std::uint64_t token){
            nativeCritter={metadata.identity,ticket.wolf,ticket.source,token,revision,launchPlayerCell,metadata.declaredUnits,playerCount,itemWeight,std::move(inventory)};
            {std::lock_guard lock(critterAuditMutex);
                critterAudit={metadata.identity.wolf,metadata.identity.reference,metadata.identity.produce};
                critterAuditLimit=metadata.declaredUnits;critterReceiptActive.store(true);
            }
            const double heldWeight=static_cast<double>(itemWeight)*metadata.declaredUnits;
            critterReservedWeight.store(heldWeight);
            // No second inventory scan: the existing event revision protects
            // our snapshot. Recheck the live capacity and unit weight before
            // the asynchronous dispatch, not after the critter is consumed.
            if(abortSignal.load()||!MenusClear()||plantAuditRevision.load()!=revision||
                metadata.produce->GetWeight()!=itemWeight||
                Companion::CheckDeposit(nativeCritter.before.weight,itemWeight,
                    static_cast<std::int32_t>(metadata.declaredUnits),Read().Collection().capacity)!=Companion::DepositDecision::allow){
                critterReservedWeight.store(0.0);return false;
            }
            const bool accepted=source->ActivateRef(expected,0,nullptr,1,false);
            SKSE::log::info("Native {} activation: ref={:08X} wolf={:08X} produce={:08X} declared={} accepted={}",Names[static_cast<unsigned>(metadata.identity.category)],metadata.identity.reference,metadata.identity.wolf,metadata.identity.produce,metadata.declaredUnits,accepted);
            return accepted;
        });
        if(result.status!=HarvestStatus::pending){SKSE::log::info("Native {} start ended: ref={:08X} status={} capacity={:.3f} declared={}",Names[static_cast<unsigned>(metadata.identity.category)],metadata.identity.reference,result.status==HarvestStatus::fault?"fault":"skipped",capacity,metadata.declaredUnits);CancelNativeCritter();}
        return result;
    }
    inline HarvestResult PollNativeCritter(ReservedHarvest& job,std::uint64_t now){
        const auto& pending=nativeCritter;
        const auto fault=[&]{DeferredHarvestObservation bad{};bad.token=job.ReceiptToken();bad.unexpected=true;
            return job.PollDeferred(now,true,0,bad,[](auto&,auto,unsigned){return false;});};
        if(!job.AwaitingReceipt()||!pending.token||pending.token!=job.ReceiptToken()||!NativeCritterReady()||!critterReceiptActive.load())return fault();
        PlantTransferAudit audit;
        {std::lock_guard lock(critterAuditMutex);audit=critterAudit;}
        if(audit.unexpected)return fault();
        if(audit.units!=pending.units)return {HarvestStatus::pending,0};
        // Only sample inventory after the expected event total and source removal.
        const auto wolf=pending.wolf.get(),source=pending.source.get();
        auto* player=RE::PlayerCharacter::GetSingleton();
        auto* produce=RE::TESForm::LookupByID<RE::TESBoundObject>(pending.identity.produce);
        if(!wolf||wolf->GetFormID()!=pending.identity.wolf||!player||!produce)return fault();
        if(source&&!source->IsDisabled()&&!source->IsMarkedForDeletion())return {HarvestStatus::pending,0};
        const auto revision=plantAuditRevision.load();
        const auto inventory=CritterInventory(wolf.get(),produce);
        const auto playerCount=CritterQuantity(player,produce);
        const auto capacity=Read().Collection().capacity;
        {std::lock_guard lock(critterAuditMutex);
            if(critterAudit.unexpected||critterAudit.events!=audit.events||critterAudit.units!=audit.units||
                revision-pending.revision!=audit.events||plantAuditRevision.load()!=revision)return fault();
            // Atomically close this observation window before single settlement.
            critterReceiptActive.store(false);
        }
        const bool valid=SameOtherInventory(pending.before.counts,inventory.counts,produce)&&produce->GetWeight()==pending.unitWeight&&
            std::abs(inventory.weight-(pending.before.weight+static_cast<double>(pending.unitWeight)*pending.units))<=0.00001;
        DeferredHarvestObservation receipt{};receipt.token=pending.token;receipt.identity=pending.identity;
        receipt.finished=true;receipt.correlated=valid;receipt.guardedUnits=audit.units;
        receipt.wolfCount=inventory.quantity;receipt.playerCount=playerCount;receipt.weight=inventory.weight;
        const auto result=job.PollDeferred(now,true,capacity,receipt,[&](HarvestReservation& held,HarvestIdentity id,unsigned units){
            std::scoped_lock lock(Energy::mutex,Gathering::mutex);
            const auto oldLevel=Gathering::state.Collection().level;
            if(!held.SettleOperation(id,units,Energy::state.current,Gathering::state))return false;
            if(Gathering::state.Collection().level!=oldLevel)Gathering::scanCadence.Reset();
            return true;
        });
        if(result.status==HarvestStatus::confirmed)critterReservedWeight.store(0.0);
        SKSE::log::info("Native {} receipt: ref={:08X} confirmed={} observed={} actual={} player_before={} player_after={} weight={:.3f} mode=development_event_audit",Names[static_cast<unsigned>(pending.identity.category)],pending.identity.reference,result.status==HarvestStatus::confirmed,audit.units,result.units,pending.beforePlayer,playerCount,inventory.weight);
        return result;
    }
}
