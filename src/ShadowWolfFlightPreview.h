// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <RE/Skyrim.h>
#include <SKSE/SKSE.h>
#include <Windows.h>
#include <array>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <optional>
#include <string_view>
#include <utility>
#include "ShadowWolfFlightPreviewPath.h"
#include "ShadowWolfFlightDiagnostics.h"
#include "ShadowWolfObstacleProbe.h"
#include "ShadowWolfProbeTrial.h"
#include "ShadowWolfOrbLayers.h"
#include "ShadowWolfGatherWorld.h"
#include "ShadowWolfNativeHarvest.h"
#include "ShadowWolfNativeCritter.h"
namespace ShadowWolf::FlightPreview {
    // Natural resource flight renderer. One main-thread owner and one active job slot.
    // Both routes share the guarded native harvest adapter.
    inline constexpr auto kPlugin="ShadowWolf.esp";
    inline constexpr auto kLegacyPlugin="ShadowWolf_FlightPreview.esp";
    inline constexpr RE::FormID kCoreLocal=0x80D, kAuraLocal=0x80E;
    // The main ESP is a full (non-ESL) localized plugin; keep all old IDs.
    // Anchor the new IDs to its existing NPC, not to the old test light index.
    inline RE::FormID ResolveID(RE::TESDataHandler* data,RE::FormID local){
        if(!data||!data->LookupLoadedModByName(kPlugin))return 0;
        if(local!=kCoreLocal&&local!=kAuraLocal)return 0;
        auto* anchor=data->LookupForm<RE::TESNPC>(0x800,kPlugin);
        if(!anchor)return 0;
        const auto anchorID=anchor->GetFormID();
        if((anchorID&0x00FFFFFFu)!=0x800u||(anchorID>>24)>=0xFEu)return 0;
        const auto expected=static_cast<RE::FormID>((anchorID&0xFF000000u)|local);
        return data->LookupFormID(local,kPlugin)==expected?expected:0;
    }
    // Do not accept traversal, arbitrary directories, suffixes or other models.
    inline constexpr char ModelChar(char c) noexcept {
        if(c>='A'&&c<='Z')return static_cast<char>(c-'A'+'a');
        return c=='/'?'\\':c;
    }
    inline constexpr bool SameSpelling(std::string_view a,std::string_view b) noexcept {
        if(a.size()!=b.size())return false;
        for(std::size_t i=0;i<a.size();++i)if(ModelChar(a[i])!=ModelChar(b[i]))return false;
        return true;
    }
    inline constexpr bool MatchesModel(std::string_view actual,std::string_view expected) noexcept {
        if(actual.size()>=7&&SameSpelling(actual.substr(0,7),"meshes\\"))actual.remove_prefix(7);
        return SameSpelling(actual,expected);
    }
    // Resolve only the two private records and their expected model paths.
    // Shared by world initialization and the actual spawn, never mutates forms.
    inline bool ResolveVisualBases(RE::TESDataHandler* data,std::array<RE::TESObjectSTAT*,2>& bases,bool reportSuccess=true){
        bases={};
        if(!data)return false;
        constexpr std::array paths{Gathering::kOrbCoreCandidate,Gathering::kOrbAuraCandidate};
        bool verified=true;
        for(std::size_t i=0;i<bases.size();++i){
            const auto local=i==0?kCoreLocal:kAuraLocal;
            const auto expectedID=ResolveID(data,local);
            // Resolve only the exact new ID belonging to the existing main ESP.
            auto* form=expectedID?RE::TESForm::LookupByID(expectedID):nullptr;
            bases[i]=form?form->As<RE::TESObjectSTAT>():nullptr;
            const auto* model=bases[i]?bases[i]->GetModel():nullptr;
            const bool valid=bases[i]&&bases[i]->GetFormID()==expectedID&&model&&MatchesModel(model,paths[i]);
            const bool detailed=FlightDiagnostics::Details();
            if(reportSuccess||!valid||detailed){
                const auto resolvedID=data->LookupFormID(local,kPlugin); // diagnostic only; ResolveID already verifies
                SKSE::log::info("Resource flight form check: slot={} expected={:08X} standard_lookup={:08X} actual={:08X} static={} model='{}' expected_model='{}' match={}",i,expectedID,resolvedID,form?form->GetFormID():0u,bases[i]!=nullptr,model?model:"<missing>",paths[i],valid);
            }
            verified=verified&&valid;
        }
        return verified;
    }
    inline std::atomic_bool enabled{false},active{false},cleanupFailed{false},receiptFault{false},worldInvalidated{false};
    inline auto& abortRequested=ProbeTrial::abortFlight;
    inline FlightOwner::Gate ownerGate;
    inline bool loading=true,reachedEnd=false;
    inline std::uint64_t lastFrame=0;
    inline FlightOwner::Position lastWolf{},lastPlayer{};
    inline std::atomic_uint64_t activeSettings{0};
    inline bool MainThread() noexcept {const auto* m=RE::Main::GetSingleton();return m&&m->threadID&&GetCurrentThreadId()==m->threadID;}
    inline std::uint64_t SettingsKey(const Gathering::Settings& s) noexcept {
        return s.enabled?(1ull|(static_cast<std::uint64_t>(s.mask)<<1)|(static_cast<std::uint64_t>(s.range)<<8)|(static_cast<std::uint64_t>(s.speed)<<18)):0;
    }
    inline FlightOwner::Position Position(const RE::NiPoint3& p) noexcept {return {p.x,p.y,p.z};}
    inline bool PlayerAlive(RE::PlayerCharacter* player) noexcept {
        return player&&!player->IsDead()&&player->GetLifeState()==RE::ACTOR_LIFE_STATE::kAlive;
    }
    inline std::uint64_t spawnedAt=0,flightAt=0,arrivedAt=0;
    inline unsigned moves=0,sceneCorrections=0;
    inline bool midLogged=false;
    inline Path path;
    struct ResourceJob {
        Gathering::OrbLaunchTicket ticket;
        Gathering::SourceKind kind;
        Gathering::Settings settings;
        double rangeUnits=0;
        RE::FormID launchPlayerCell=0;
        RE::FormID launchSourceCell=0; // reported parent, never changed
        RE::FormID launchSpatialCell=0; // only a resolved persistent plant grid cell
        std::uint64_t epoch=0; // cancellation generation, not the queue deadline
    };
    // Main-thread owner only; worker readers see published atomics.
    inline std::optional<ResourceJob> resourceJob;
    inline Gathering::ReservedHarvest resourceHarvest; // same game-thread slot, no second timer
    // Game-thread only. Known hard backend blocks must stop discovery too.
    inline bool ResourceBackendReady() noexcept {
        return enabled.load()&&ProbeTrial::enabled.load()&&ProbeTrial::HookRecent()&&!ProbeTrial::saveBarrier.load()&&!worldInvalidated.load()&&!cleanupFailed.load()&&!receiptFault.load()&&Gathering::NativeDepositReady()&&Gathering::NativeYieldBackendAvailable()&&Gathering::plantAuditAvailable.load();
    }
    inline unsigned ResourceMask() noexcept {
        // Known insects and swimming fish share the existing audited receiver.
        const auto mask=Gathering::kScannable|(Gathering::NativeCritterReady()?24u:0u);
        Gathering::nativeResourceMask.store(mask);
        return mask;
    }
    inline bool AwaitingNativeReceipt() noexcept {return Gathering::critterReceiptActive.load();}
    inline Gathering::HarvestResult resourceResult{};
    inline RE::ObjectRefHandle wolfHandle;
    inline RE::FormID cellID=0,observedWolfCell=0;
    struct Part {RE::ObjectRefHandle handle;RE::FormID id=0,base=0; RE::NiAVObject* root=nullptr;};
    inline std::array<Part,2> parts{};
    inline std::uint64_t Now() noexcept {
        return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
    }
    inline OrbPoint Point(const RE::NiPoint3& p) noexcept {return {p.x,p.y,p.z};}
    inline bool Owned(RE::TESObjectREFR* r,const Part& p) noexcept {
        if(!r||!p.id||r->GetFormID()!=p.id||!r->IsDynamicForm())return false;
        const auto* base=r->GetBaseObject();
        return base&&base->GetFormID()==p.base;
    }
    inline void Remove(Part& p) {
        if(p.id){
            const auto r=std::as_const(p.handle).get();
            if(Owned(r.get(),p)){
                if(!r->IsMarkedForDeletion()){
                    r->Disable();
                    if(r->IsDisabled())r->SetDelete(true);
                }
                const bool disabled=r->IsDisabled(),deleted=r->IsMarkedForDeletion();
                if(!disabled||!deleted)cleanupFailed=true;
                if(!disabled||!deleted)SKSE::log::warn("Resource flight cleanup ref={:08X} disabled={} marked_for_deletion={}",p.id,disabled,deleted);
                else if(FlightDiagnostics::Details())SKSE::log::info("Resource flight cleanup ref={:08X} disabled={} marked_for_deletion={}",p.id,disabled,deleted);
            }else {cleanupFailed=true;SKSE::log::warn("Resource flight cleanup handle unavailable ref={:08X}; discard test save",p.id);}
        }
        p={};
    }
    // Visual lifetime is independent of a native asynchronous receipt.
    // Main-thread owner only; unpublish the active visual before removal.
    inline void StopVisuals(const char* reason) {
        const bool wasActive=active.exchange(false);
        
        if(wasActive||parts[0].id||parts[1].id){
            Remove(parts[1]);Remove(parts[0]);
            SKSE::log::info("Resource flight end reason={} core_updates={} scene_corrections={} harvest={}",reason,moves,sceneCorrections,resourceResult.status==Gathering::HarvestStatus::confirmed);
        }
    }
    // All non-visual lifetime state is released only at transaction completion
    // or a genuine cancellation. An already dispatched unknown native result
    // is a fault, not a harmless skipped collection or an automatic retry.
    inline void CancelOwned(const char* reason="lifecycle",bool persistReceiptFault=true) {
        StopVisuals(reason);
        if(resourceJob)SKSE::log::info("DEV resource flight ended: ref={:08X} reason={} endpoint={} cleanup_ok={} harvest={} units={}",resourceJob->ticket.target.identity.reference,reason,reachedEnd,!cleanupFailed,resourceResult.status==Gathering::HarvestStatus::confirmed,resourceResult.units);
        const bool pending=resourceHarvest.AwaitingReceipt();
        const bool deferredFault=resourceJob&&resourceJob->kind==Gathering::SourceKind::critter&&resourceHarvest.Faulted();
        if(resourceHarvest.Active()){
            SKSE::log::info("Resource operation reservation released: reason={} held={:.3f} charged=0",reason,resourceHarvest.Held());
            resourceHarvest.Cancel();
        }
        if(pending||deferredFault){
            SKSE::log::error("Deferred native harvest ended without receipt: reason={}; no retry or player-inventory correction",reason);
            if(persistReceiptFault)Gathering::Fault();
        }
        Gathering::CancelNativeCritter();
        resourceJob.reset();resourceResult={};wolfHandle.reset();cellID=0;observedWolfCell=0;loading=true;reachedEnd=false;arrivedAt=0;moves=0;sceneCorrections=0;midLogged=false;
        activeSettings.store(0);receiptFault.store(resourceHarvest.Faulted());ProbeTrial::flightWork.store(false);
    }
    // The existing visual hold can expire long before a latent Papyrus call.
    // Keep ticket, context, energy and single-job ownership in that case.
    inline void FinishVisualHold() {
        if(!resourceHarvest.AwaitingReceipt()){CancelOwned("arrived");return;}
        if(!resourceJob||!cellID){CancelOwned("receipt_owner_missing");return;}
        StopVisuals("awaiting_native_receipt");
        if(cleanupFailed)CancelOwned("receipt_visual_cleanup_failed");
    }
    // External cancellation is a signal first. Reentrant or worker callbacks
    // cannot remove references or release a reservation owned by the main thread.
    inline void Cancel(const char* reason="lifecycle",bool persistReceiptFault=true) {
        ProbeTrial::Invalidate();abortRequested.store(true);
        // Even a main-thread event callback may be inside an engine lock.
        // Cleanup is owned by the Update pump or explicit save/load boundary.
        (void)reason;(void)persistReceiptFault;
    }
    // SKSE SaveGame notification precedes the engine save call. Only the
    // exclusive main-thread owner may remove our current-world references.
    inline void BeforeSave(){
        ProbeTrial::BeginSave();
        FlightOwner::Lease lease(ownerGate,MainThread());
        try{if(lease&&!worldInvalidated.load()&&ProbeTrial::flightWork.load())CancelOwned("before_save");}
        catch(...){cleanupFailed.store(true);}
        if(FlightOwner::BoundaryUnverified(ProbeTrial::flightWork.load(),ProbeTrial::running.load(),cleanupFailed.load(),worldInvalidated.load())){
            cleanupFailed.store(true);enabled.store(false);
            SKSE::log::error("DEV resource save boundary unverified; backend disabled; do not rely on this test save");
        }else SKSE::log::info("DEV resource save boundary: no active owned flight; cleanup_failed=false");
    }
    inline void Reset(){
        enabled.store(false);ProbeTrial::Invalidate();abortRequested.store(true);
        FlightOwner::Lease lease(ownerGate,MainThread());
        if(!lease){worldInvalidated.store(true);cleanupFailed.store(true);SKSE::log::error("Resource owner reset refused: wrong thread or reentrant; backend disabled");return;}
        if(worldInvalidated.exchange(false)){
            // Old handles may now resolve in another loaded world. Forget only
            // our bookkeeping, never delete references from the new world.
            parts={};active.store(false);resourceJob.reset();resourceResult={};wolfHandle.reset();cellID=0;observedWolfCell=0;
            activeSettings.store(0);ProbeTrial::flightWork.store(false);
            SKSE::log::error("DEV old visual bookkeeping discarded after unverified world transition; restart from a clean test save");
        }else {
            try{CancelOwned("world_reset",false);}
            catch(...){worldInvalidated.store(true);cleanupFailed.store(true);SKSE::log::error("DEV resource world cleanup failed; backend disabled");return;}
        }
        resourceHarvest.ResetForWorld();Gathering::ResetNativeCritter();Gathering::nativeResourceMask.store(Gathering::kScannable);
        // Never erase evidence of failed cleanup by merely loading another save.
        receiptFault.store(false);
    }
    inline void Configure(){
        FlightOwner::Lease lease(ownerGate,MainThread());
        if(!lease||cleanupFailed.load()){enabled.store(false);return;}
        auto* data=RE::TESDataHandler::GetSingleton();
        const bool present=data&&data->LookupLoadedModByName(kPlugin);
        const bool legacy=data&&(data->LookupLoadedLightModByName(kLegacyPlugin)||data->LookupLoadedModByName(kLegacyPlugin));
        const bool supported=REL::Module::get().version()==REL::Version{1,5,97,0};
        std::array<RE::TESObjectSTAT*,2> bases{};
        const bool valid=present&&supported&&!legacy&&ResolveVisualBases(data,bases);
        enabled.store(valid);
        ResourceMask();
        if(present&&supported&&!legacy&&!valid)SKSE::log::warn("Resource collection disabled: private flight forms or model paths invalid");
        if(legacy)SKSE::log::warn("Resource flight disabled: remove old separate ShadowWolf_FlightPreview.esp; use a save from before its installation");
        if(present)SKSE::log::info("Resource flight enabled={} (SE 1.5.97; automatic natural resource routing)",enabled.load());
    }
    // Menu/loading callbacks may run off-thread. Only record signals there.
    inline void Menu(std::string_view /*name*/,bool opening,bool blocking) noexcept {
        if(!enabled.load())return;
        // Off-thread: signal only, including after deferred visuals have stopped.
        if(opening&&blocking){ProbeTrial::Invalidate();abortRequested.store(true);}
    }
    inline void Loading() noexcept {if(enabled.load()){ProbeTrial::Invalidate();abortRequested.store(true);}}
    // Thread-safe publication; renderer/receipt internals belong to the main owner.
    inline bool Busy() noexcept {return ProbeTrial::Busy();}
    inline bool ResourceBusy() noexcept {return Busy();}
    inline bool SameResourceSettings(const Gathering::Settings& s) noexcept {const auto key=activeSettings.load();return !key||SettingsKey(s)==key;}
    inline bool SameResourceSettingsOwned(const Gathering::Settings& s) noexcept {
        if(!resourceJob)return false;
        const auto& expected=resourceJob->settings;
        return s.enabled&&s.mask==expected.mask&&s.range==expected.range&&s.speed==expected.speed;
    }
    inline bool SameAttachedExteriorWorld(RE::TESObjectCELL* a,RE::TESObjectCELL* b,RE::FormID area){
        if(!a||!b||!area||a->IsInteriorCell()||b->IsInteriorCell()||!a->IsAttached()||!b->IsAttached())return false;
        const auto* space=a->GetRuntimeData().worldSpace;
        if(!space||space!=b->GetRuntimeData().worldSpace||space->GetFormID()!=area)return false;
        auto* world=a->GetbhkWorld();return world&&world==b->GetbhkWorld()&&world->GetWorld1();
    }
    inline bool Context(RE::Actor* wolf,RE::PlayerCharacter* player,const char** rejection=nullptr,bool staticPlant=false) {
        const auto reject=[&](const char* reason){if(rejection)*rejection=reason;return false;};
        if(!enabled.load()||abortRequested.load()||(resourceJob&&resourceJob->epoch!=ProbeTrial::mailbox.Epoch()))return reject("resource_disabled_or_abort");
        if(!wolf||!PlayerAlive(player)||wolf->IsDead(false)||wolf->IsDisabled())return reject("resource_actor_invalid");
        if(!wolf->Is3DLoaded()||!player->Is3DLoaded())return reject("resource_actor_3d_unloaded");
        if(player->IsInMidair()||player->IsOnMount()||player->IsInWater()||wolf->IsInWater())return reject("resource_actor_movement_context");
        if(!Gathering::MenusClear())return reject("resource_menu_blocked");
        auto* cell=wolf->GetParentCell();const auto* playerCell=player->GetParentCell();
        if(!cell||!playerCell)return reject("resource_cell_missing");
        // The original cell identity remains fixed. A committed visual plant
        // job may continue across a normal exterior boundary while both cells
        // stay attached to the same physics world; pending/direct jobs stay strict.
        if(cellID){
            if(!resourceJob)return reject("resource_player_cell_changed");
            staticPlant=resourceJob->kind!=Gathering::SourceKind::critter;
            const auto currentWolfCell=cell->GetFormID();
            const bool wolfCrossing=currentWolfCell!=cellID;
            const bool safeCrossing=wolfCrossing&&active.load()&&staticPlant&&
                SameAttachedExteriorWorld(RE::TESForm::LookupByID<RE::TESObjectCELL>(cellID),cell,resourceJob->ticket.target.area);
            if(!FlightOwner::WolfCellAllowed(cellID,currentWolfCell,active.load()&&staticPlant,safeCrossing))return reject("resource_wolf_cell_changed");
            const auto currentPlayerCell=playerCell->GetFormID();
            // Exterior crossing evidence is only consumed for a changed player
            // cell on the plant route. Keep the independent area check below.
            const bool sameExterior=staticPlant&&currentPlayerCell!=resourceJob->launchPlayerCell&&
                !cell->IsInteriorCell()&&!playerCell->IsInteriorCell()&&cell->IsAttached()&&playerCell->IsAttached()&&
                Gathering::SameLoadedGatherArea(wolf,player)&&Gathering::OrbArea(player)==resourceJob->ticket.target.area;
            if(!FlightOwner::PlayerCellAllowed(resourceJob->launchPlayerCell,currentPlayerCell,staticPlant,sameExterior))return reject("resource_player_cell_changed");
        }
        if(cell!=playerCell&&(!staticPlant||!Gathering::SameLoadedGatherArea(wolf,player)))return reject("resource_player_area_mismatch");
        auto* data=RE::TESDataHandler::GetSingleton();
        const auto* wait=data?data->LookupForm<RE::TESGlobal>(0x804,"ShadowWolf.esp"):nullptr;
        return wait&&wait->value==0.0f?true:reject("resource_not_following");
    }
    // Called by the existing companion monitor, including combat ticks.
    // Source absence is expected after a dispatched Critter activation; do
    // not reapply source-loaded or start-range gates to the pending receipt.
    inline void WatchdogOwned(){
        const auto now=Now();
        if(resourceHarvest.AwaitingReceipt()){
            const auto w=std::as_const(wolfHandle).get();auto* wolf=w?w->As<RE::Actor>():nullptr;
            auto* player=RE::PlayerCharacter::GetSingleton();
            const bool safe=resourceJob&&cellID&&wolf&&wolf->GetFormID()==resourceJob->ticket.target.identity.wolf&&
                !cleanupFailed&&Gathering::NativeCritterReady()&&Context(wolf,player);
            if(!resourceHarvest.DeferredContextAlive(now,safe)){CancelOwned("receipt_context_or_timeout");return;}
            // No second timer; inventory is sampled only after matching events
            // and source removal. Event evidence is provisional, not VM-stack proof.
            const auto result=Gathering::PollNativeCritter(resourceHarvest,now);
            if(result.status==Gathering::HarvestStatus::fault){resourceResult=result;CancelOwned("native_critter_receipt_fault");return;}
            if(result.status==Gathering::HarvestStatus::confirmed){
                resourceResult=result;Gathering::CancelNativeCritter();
                if(!active.load())CancelOwned("native_critter_receipt_confirmed");
                return;
            }
            if(active.load()&&(now<spawnedAt||now-spawnedAt>=path.TotalLimit()))FinishVisualHold();
            return;
        }
        if(!active.load()&&resourceJob){CancelOwned("receipt_owner_finished");return;}
        if(active.load()&&(abortRequested.load()||now<spawnedAt||now-spawnedAt>=path.TotalLimit()))CancelOwned("monitor_watchdog");
    }
    // Lightweight checks during flight. No repeated script/quest inspection,
    // inventory scan, world enumeration, or expensive line-of-sight query.
    // The native source remains completely untouched.
    inline bool ResourceTargetPresent(const ResourceJob& job,RE::Actor* wolf,RE::PlayerCharacter* player,bool atLaunch=false,OrbPoint* current=nullptr) {
        const auto& target=job.ticket.target;
        const auto& id=target.identity;
        if(!wolf||!player||wolf->GetFormID()!=id.wolf)return false;
        const auto source=job.ticket.source.get();
        if(!source||source->GetFormID()!=id.reference||source->IsDisabled()||source->IsMarkedForDeletion()||!source->Is3DLoaded()||
            (job.kind==Gathering::SourceKind::critter?!id.ValidDeferred():Gathering::Harvested(source.get(),job.kind)))return false;
        const auto* sourceCell=source->GetParentCell();
        const bool wolfSourceCell=sourceCell&&sourceCell==wolf->GetParentCell();
        const bool sharedCell=wolfSourceCell&&sourceCell==player->GetParentCell();
        if(job.kind==Gathering::SourceKind::critter){if(!sharedCell)return false;}
        else {
            if(!sourceCell||!job.launchSourceCell||sourceCell->GetFormID()!=job.launchSourceCell||
                !Gathering::SameLoadedGatherArea(wolf,player)||Gathering::OrbArea(wolf)!=target.area)return false;
            if(job.launchSpatialCell){
                // No position-to-cell native lookup per frame. Only this special
                // route resolves the saved cell ID and checks its live geometry.
                auto* physical=RE::TESForm::LookupByID<RE::TESObjectCELL>(job.launchSpatialCell);
                if(!Gathering::PhysicalPlantCellValid(source.get(),wolf,physical))return false;
            }else if(!Gathering::SameLoadedGatherArea(wolf,source.get())||Gathering::PersistentPlantParent(source.get(),wolf))return false;
        }
        const auto* base=source->GetBaseObject();
        if(!base||base->GetFormID()!=id.base)return false;
        const auto position=Point(source->GetPosition());
        // Plants remain fixed to the launch point. A mobile resource may move
        // only as the same validated reference/base in the same cell. The
        // launch snapshot must still be fresh for both routes. Never reapply
        // the moving wolf/player radius after a committed launch.
        if(atLaunch||!MovingResource(id.category)){
            if(!WithinRadius(position,target.destination,2.0))return false;
        }else if(!position.Finite())return false;
        if(atLaunch&&!WithinRadius(position,Point(wolf->GetPosition()),job.rangeUnits))return false;
        if(current)*current=position;
        return true;
    }
    // Reuse the bounded route table for a short, pre-activation Critter refusal.
    // No new search, no permanent exclusion and no mutation of the target.
    inline void DeferRefusedCritter(const ResourceJob& job,RE::Actor* wolf,RE::PlayerCharacter* player){
        if(job.kind!=Gathering::SourceKind::critter||!wolf||!player||abortRequested.load()||job.epoch!=ProbeTrial::mailbox.Epoch())return;
        const auto source=job.ticket.source.get();const auto& id=job.ticket.target.identity;
        const auto* wc=wolf->GetParentCell();const auto* pc=player->GetParentCell();const auto* sc=source?source->GetParentCell():nullptr;
        if(!wc||!pc||!sc||!source->GetBaseObject()||source->GetFormID()!=id.reference||source->GetBaseObject()->GetFormID()!=id.base)return;
        const FlightOwner::Launch launch{id.base,0,job.ticket.target.area,wc->GetFormID(),pc->GetFormID(),sc->GetFormID(),
            static_cast<unsigned>(id.category),job.settings.mask,job.settings.range,job.settings.speed,
            Position(wolf->GetPosition()),Position(player->GetPosition()),Position(source->GetPosition())};
        FlightOwner::blockedRoutes.RememberMovingRefusal(id.reference,job.epoch,Now(),launch);
    }
    // Last cheap owner check after native inventory observation, before irreversible activation.
    // No repeated script walk, no physics query, no extra inventory read.
    inline bool FinalHarvestContext(RE::Actor* wolf,RE::PlayerCharacter* player,bool direct){
        if(!MainThread()||!ProbeTrial::ready.load()||!ProbeTrial::CheckHook()||!ResourceBackendReady()||
            !resourceJob||!resourceHarvest.Active()||!ProbeTrial::flightWork.load()||
            RE::PlayerCharacter::GetSingleton()!=player||!Context(wolf,player,nullptr,true)||
            !ResourceTargetPresent(*resourceJob,wolf,player,direct))return false;
        // Direct arrival must still refer to the same short, checked ray origin.
        if(direct&&(player->IsInCombat()||wolf->IsInCombat()||
            !WithinRadius(Point(wolf->GetPosition()),resourceJob->ticket.target.origin,2.0)||
            Point(wolf->GetPosition()).Distance(resourceJob->ticket.target.destination)>=Path::minRange))return false;
        if(!direct&&(!FlightOwner::TravelContinuous(lastWolf,Position(wolf->GetPosition()))||
            !FlightOwner::TravelContinuous(lastPlayer,Position(player->GetPosition()))))return false;
        return !abortRequested.load()&&!ProbeTrial::saveBarrier.load()&&resourceJob->epoch==ProbeTrial::mailbox.Epoch();
    }
    // A conservative one-time collision-tree check after loading. This is NOT a
    // shader/controller/rights audit; only the private user-selected test assets.
    inline bool CollisionFree(RE::NiAVObject* root) noexcept {
        if(!root)return false;
        std::array<RE::NiAVObject*,256> todo{};
        std::size_t count=1,cursor=0,slots=0;todo[0]=root;
        while(cursor<count){
            auto* node=todo[cursor++];
            if(node->collisionObject)return false;
            if(auto* branch=node->AsNode())for(const auto& child:branch->GetChildren()){
                if(++slots>4096)return false;
                if(!child)continue;
                if(count>=todo.size()||std::find(todo.begin(),todo.begin()+count,child.get())!=todo.begin()+count)return false;
                todo[count++]=child.get();
            }
        }
        return true;
    }
    // Only private collision-free references move; never force a cell transfer.
    // Core: original or source cell. Aura: original or the wolf's current cell.
    // Different cells must remain attached to the original exterior physics world.
    inline bool VisualCellAllowed(RE::TESObjectREFR* r,bool core){
        auto* cell=r?r->GetParentCell():nullptr;
        if(!cell||!cellID)return false;
        const auto current=cell->GetFormID();
        if(current==cellID)return true;
        if(!resourceJob||resourceJob->kind==Gathering::SourceKind::critter)return false;
        RE::FormID allowed=resourceJob->launchSpatialCell?resourceJob->launchSpatialCell:resourceJob->launchSourceCell;
        if(!core){
            const auto w=std::as_const(wolfHandle).get();
            const auto* wc=w?w->GetParentCell():nullptr;
            if(!wc)return false;
            allowed=wc->GetFormID();
        }
        return FlightOwner::VisualOwnerCellAllowed(cellID,current,allowed,active.load(),
            current==allowed&&SameAttachedExteriorWorld(RE::TESForm::LookupByID<RE::TESObjectCELL>(cellID),cell,resourceJob->ticket.target.area));
    }
    inline bool MovePart(Part& part,OrbPoint p,bool sample=false) {
        if(!p.Finite())return false;
        const RE::NiPoint3 point{static_cast<float>(p.x),static_cast<float>(p.y),static_cast<float>(p.z)};
        const auto r=std::as_const(part.handle).get();
        if(!Owned(r.get(),part)||r->IsDisabled()||r->IsMarkedForDeletion()||r->Get3D()!=part.root||!part.root||
           !VisualCellAllowed(r.get(),&part==&parts[0]))return false;
        const bool detailed=FlightDiagnostics::Details();
        const auto before=detailed?Point(part.root->world.translate):OrbPoint{};
        const auto previousReference=Point(r->GetPosition());
        if(!previousReference.Finite())return false;
        // No intervening engine mutation on the stationary path. Retain the
        // fresh read after SetPosition, which may fail or change the reference.
        auto actualReference=previousReference;
        if(previousReference.Distance(p)>0.1){r->SetPosition(point);actualReference=Point(r->GetPosition());}
        if(r->Get3D()!=part.root||!VisualCellAllowed(r.get(),&part==&parts[0])||!actualReference.Finite()||actualReference.Distance(p)>2.0)return false;
        const auto afterReference=Point(part.root->world.translate);
        if(!afterReference.Finite())return false;
        if(afterReference.Distance(p)>2.0){
            // SetPosition may not propagate a static object's graphical root.
            // Convert target to the root's parent's coordinates; never mutate it.
            auto* parent=part.root->parent;
            auto local=point;
            if(parent){
                const auto& transform=parent->world;
                if(!std::isfinite(transform.scale)||transform.scale<=0.0001f)return false;
                local=transform.Invert()*point;
            }
            if(!Point(local).Finite())return false;
            part.root->local.translate=local;
            RE::NiUpdateData update{};
            part.root->Update(update);
            ++sceneCorrections;
            if(r->Get3D()!=part.root||part.root->parent!=parent)return false;
        }
        const auto scene=Point(part.root->world.translate);
        const bool ok=scene.Finite()&&scene.Distance(p)<=2.0;
        if(detailed){
            if(sample||!ok)SKSE::log::info("Resource flight scene ref={:08X} target=({:.1f},{:.1f},{:.1f}) root_before=({:.1f},{:.1f},{:.1f}) root_after_reference=({:.1f},{:.1f},{:.1f}) root_final=({:.1f},{:.1f},{:.1f}) match={}",part.id,p.x,p.y,p.z,before.x,before.y,before.z,afterReference.x,afterReference.y,afterReference.z,scene.x,scene.y,scene.z,ok);
        }else if(!ok)SKSE::log::info("Resource flight scene mismatch: ref={:08X} target=({:.1f},{:.1f},{:.1f}) root_final=({:.1f},{:.1f},{:.1f})",part.id,p.x,p.y,p.z,scene.x,scene.y,scene.z);
        return ok;
    }
    inline OrbPoint AuraAt(RE::Actor* wolf) noexcept {
        const auto p=Point(wolf->GetPosition());return {p.x,p.y,p.z+65.0};
    }
    inline void Tick(){
        if(!active.load())return;
        const auto now=Now();
        const auto w=std::as_const(wolfHandle).get();auto* wolf=w?w->As<RE::Actor>():nullptr;
        auto* player=RE::PlayerCharacter::GetSingleton();
        const char* rejection="context_or_timeout";
        if(!Context(wolf,player,&rejection)){CancelOwned(rejection);return;}
        const auto currentWolfCell=wolf->GetParentCell()->GetFormID();
        if(observedWolfCell!=currentWolfCell){
            SKSE::log::info("DEV resource wolf exterior crossing: from={:08X} to={:08X} launch={:08X}",observedWolfCell,currentWolfCell,cellID);
            observedWolfCell=currentWolfCell;
        }
        if(now<spawnedAt||now-spawnedAt>=path.TotalLimit()){
            if(resourceHarvest.AwaitingReceipt()&&resourceHarvest.DeferredContextAlive(now,true))FinishVisualHold();
            else CancelOwned(rejection);
            return;
        }
        const bool tracksMoving=path.TracksMovingTarget();
        OrbPoint currentTarget{};
        if(resourceJob&&!reachedEnd&&!ResourceTargetPresent(*resourceJob,wolf,player,false,tracksMoving?&currentTarget:nullptr)){CancelOwned("resource_target_lost_or_cell_changed");return;}
        if(loading){
            bool all=true;
            for(auto& part:parts){
                const auto r=std::as_const(part.handle).get();
                if(!Owned(r.get(),part)||r->IsDisabled()||r->IsMarkedForDeletion()){CancelOwned("reference_lost");return;}
                if(!r->Is3DLoaded())all=false;
            }
            if(!all){if(now-spawnedAt>=Path::loadLimit)CancelOwned("3d_timeout");return;}
            for(auto& part:parts){
                const auto r=std::as_const(part.handle).get();
                if(!Owned(r.get(),part)){CancelOwned("reference_lost");return;}
                part.root=r->Get3D();
                if(!CollisionFree(part.root)){CancelOwned("collision_or_tree_limit");return;}
            }
            if(parts[0].root==parts[1].root||!MovePart(parts[0],path.start,true)||!MovePart(parts[1],AuraAt(wolf),true)){CancelOwned("initial_position_failed");return;}
            ++moves;loading=false;flightAt=now;
            if(FlightDiagnostics::Details())SKSE::log::info("Resource flight both 3D roots ready; core flight and wolf aura separated");
            return;
        }
        if(now<flightAt){CancelOwned("clock");return;}
        const auto elapsed=now-flightAt;
        // Both effects share one lifetime; only the core follows the flight path.
        // A delayed game-thread tick can cross the planned arrival and hold
        // window in one step. Do not lose the committed arrival: the existing
        // absolute lifecycle deadline above still bounds all work.
        if(reachedEnd&&Path::HoldFinished(now,arrivedAt)){FinishVisualHold();return;}
        if(!reachedEnd){
            OrbPoint next{};bool arrived=false;
            if(tracksMoving){
                if(!resourceJob){CancelOwned("moving_target_job_missing");return;}
                const auto frame=path.AdvanceMoving(elapsed,currentTarget);
                if(!frame.valid){CancelOwned("moving_target_geometry_invalid");return;}
                next=frame.position;arrived=frame.arrived;
            }else {next=path.At(elapsed);arrived=elapsed>=path.duration;}
            const bool sample=(!midLogged&&elapsed>=path.duration/2)||arrived;
            if(!MovePart(parts[0],next,sample)){CancelOwned("core_position_or_3d_changed");return;}
            ++moves;if(sample)midLogged=true;
            if(arrived){
                // One committed arrival token. NativeHarvest owns the full
                // source recheck; no new search, moving-range or start gates.
                if(resourceJob){
                    if(resourceJob->kind!=Gathering::SourceKind::critter){
                        if(!Context(wolf,player,&rejection)){CancelOwned(rejection);return;}
                        if(!ResourceTargetPresent(*resourceJob,wolf,player)){CancelOwned("resource_endpoint_source_cell_or_geometry");return;}
                        // Recheck the bounded planned route once before native
                        // activation. No collision queries in ordinary flight frames.
                        const auto source=resourceJob->ticket.source.get();
                        auto* physical=resourceJob->launchSpatialCell?RE::TESForm::LookupByID<RE::TESObjectCELL>(resourceJob->launchSpatialCell):(source?source->GetParentCell():nullptr);
                        auto probe=ObstacleProbe::ForTrial(wolf,source.get(),physical);
                        const bool clear=probe.world&&path.RecheckStatic([&](OrbPoint from,OrbPoint to,bool terminal){return probe(from,to,terminal,true);});
                        if(!clear||probe.invalid||FlightDiagnostics::Details())SKSE::log::info("DEV plant obstacle arrival: ref={:08X} clear={} casts={} last_layer={} available={} invalid={} reason={} thread={} main_thread={}",resourceJob->ticket.target.identity.reference,clear,probe.casts,probe.lastLayer,probe.world!=nullptr,probe.invalid,probe.reason,probe.currentThread,probe.mainThread);
                        if(!clear){CancelOwned("resource_endpoint_obstacle");return;}
                    }else{
                        if(!Context(wolf,player,&rejection)||!ResourceTargetPresent(*resourceJob,wolf,player,false,&currentTarget)){CancelOwned("critter_arrival_context");return;}
                        const auto source=resourceJob->ticket.source.get();
                        auto probe=ObstacleProbe::ForTrial(wolf,source.get(),source?source->GetParentCell():nullptr);
                        const bool fish=resourceJob->ticket.target.identity.category==Gathering::Category::fish;
                        const auto segment=[&](OrbPoint from,OrbPoint to,bool terminal){return !abortRequested.load()&&probe.MovingSegment(from,to,terminal,fish);};
                        const bool exterior=wolf->GetParentCell()&&!wolf->GetParentCell()->IsInteriorCell();
                        const bool clear=probe.world&&path.RecheckMoving(currentTarget,segment,
                            [&](bool atEnd,double length){return !abortRequested.load()&&probe.LastNearWolfBody(atEnd,length);},
                            [&](double length){return !abortRequested.load()&&probe.LastNearWolfLiftEnd(length);},exterior)&&!probe.invalid&&!abortRequested.load();
                        if(!clear||probe.invalid||FlightDiagnostics::Details())SKSE::log::info("DEV {} obstacle arrival: ref={:08X} clear={} casts={} last_layer={} hit_owner={} fraction={:.4f} water_crossings={} available={} invalid={}",fish?"fish":"insect",resourceJob->ticket.target.identity.reference,clear,probe.casts,probe.lastLayer,probe.lastHitOwner,probe.lastFraction,probe.waterContinuations,probe.world!=nullptr,probe.invalid);
                        if(!clear){CancelOwned("critter_arrival_obstacle");return;}
                    }
                    auto settings=Gathering::Read().settings;settings.mask&=ResourceMask();
                    if(!SameResourceSettingsOwned(settings)){CancelOwned("resource_endpoint_settings_changed");return;}
                    if(!FlightOwner::enableHarvest){
                        resourceHarvest.Cancel();
                        reachedEnd=true;arrivedAt=Now();
                        SKSE::log::info("DEV visual-only resource endpoint: ref={:08X}; no activation, no charge",resourceJob->ticket.target.identity.reference);
                        return;
                    }
                    Gathering::OrbFrame arrival{Gathering::OrbStatus::arrived,tracksMoving?currentTarget:resourceJob->ticket.target.destination,resourceJob->ticket.target.identity};
                    bool endpointValid=false;
                    resourceResult=resourceJob->kind==Gathering::SourceKind::critter?
                        Gathering::NativeCritterHarvest(resourceHarvest,arrival,resourceJob->ticket,resourceJob->launchPlayerCell,settings,true,endpointValid,now,abortRequested):
                        Gathering::NativeHarvest(resourceHarvest,arrival,resourceJob->ticket,player->GetParentCell()?player->GetParentCell()->GetFormID():0,settings,true,endpointValid,abortRequested,resourceJob->epoch,[&]{return FinalHarvestContext(wolf,player,false);});
                    if(!endpointValid||resourceResult.status!=Gathering::HarvestStatus::confirmed||FlightDiagnostics::Details())SKSE::log::info("DEV resource endpoint: ref={:08X} valid={} status={} units={}",resourceJob->ticket.target.identity.reference,endpointValid,resourceResult.status==Gathering::HarvestStatus::confirmed?"confirmed":resourceResult.status==Gathering::HarvestStatus::fault?"fault":resourceResult.status==Gathering::HarvestStatus::pending?"pending":"skipped",resourceResult.units);
                    if(!endpointValid){
                        if(resourceResult.status==Gathering::HarvestStatus::skipped)DeferRefusedCritter(*resourceJob,wolf,player);
                        CancelOwned("resource_endpoint_blocked");return;
                    }
                    if(resourceResult.status==Gathering::HarvestStatus::fault){CancelOwned("resource_harvest_fault");return;}
                }
                arrivedAt=Now();reachedEnd=true;if(FlightDiagnostics::Details())SKSE::log::info("Resource flight core endpoint confirmed: reference and 3D root");
            }
        }
        // Aura never uses the flight path. Only reposition if the wolf moves
        // or its root needs synchronization; no repeated spawn or new timer.
        if(!MovePart(parts[1],AuraAt(wolf))){CancelOwned("aura_position_or_3d_changed");return;}
    }
    // Existing monitor only sees published atomics. It must not run a frame or
    // inspect the owned reservation/scene state on an arbitrary SKSE worker.
    inline void Watchdog() noexcept {
        ProbeTrial::ExpirePending(Now());
        if(ProbeTrial::Busy()&&!ProbeTrial::CheckHook()){
            // No renderer access on a worker; main Update (if still chained),
            // save or pre-load may perform cleanup. No forced hook restoration.
            abortRequested.store(true);
        }
    }
    inline void PumpMain(bool allowed) {
        if(!ProbeTrial::flightWork.load()||worldInvalidated.load())return;
        FlightOwner::Lease lease(ownerGate,MainThread());
        if(!lease)return;
        if(!allowed||ProbeTrial::saveBarrier.load()||abortRequested.load()||!ProbeTrial::ready.load()||!ProbeTrial::enabled.load()||!resourceJob||resourceJob->epoch!=ProbeTrial::mailbox.Epoch()){
            CancelOwned("main_owner_context_or_abort");return;
        }
        const auto now=Now();
        if(!FlightOwner::FrameDue(now,lastFrame))return;
        lastFrame=now;
        const auto w=std::as_const(wolfHandle).get();
        auto* wolf=w?w->As<RE::Actor>():nullptr;auto* player=RE::PlayerCharacter::GetSingleton();
        if(!wolf||!PlayerAlive(player)){CancelOwned("defeat_or_position_discontinuity");return;}
        const auto wolfPosition=Position(wolf->GetPosition());
        if(!FlightOwner::TravelContinuous(lastWolf,wolfPosition)){CancelOwned("defeat_or_position_discontinuity");return;}
        const auto playerPosition=Position(player->GetPosition());
        if(!FlightOwner::TravelContinuous(lastPlayer,playerPosition)){CancelOwned("defeat_or_position_discontinuity");return;}
        // Publish exactly the samples just validated; no second position read.
        // Tick and FinalHarvestContext retain their independent fresh checks.
        lastWolf=wolfPosition;lastPlayer=playerPosition;
        auto settings=Gathering::Read().settings;settings.mask&=ResourceMask();
        if(!SameResourceSettingsOwned(settings)){CancelOwned("resource_settings_changed");return;}
        WatchdogOwned();
        if(active.load())Tick();
    }
    // Shared verified form resolution, spawn, 3D checks and cleanup.
    // Callers prepare one path; neither can start while the slot is occupied.
    inline bool StartVisuals(RE::Actor* wolf){
        if(!FlightOwner::enableVisual||!MainThread()||!enabled.load()||active.load()||cleanupFailed.load()||abortRequested.load()||!wolf||!wolf->GetParentCell())return false;
        auto* data=RE::TESDataHandler::GetSingleton();
        if(!data){SKSE::log::warn("Resource flight refused: data handler unavailable");return false;}
        std::array<RE::TESObjectSTAT*,2> bases{};
        if(!ResolveVisualBases(data,bases,false)){
            // A known hard backend mismatch cannot be fixed by another scan.
            // Revalidate at the next normal world initialization only.
            enabled.store(false);
            SKSE::log::warn("Resource flight disabled: exact form/model validation failed; see form check failure");
            return false;
        }
        cellID=wolf->GetParentCell()->GetFormID();observedWolfCell=cellID;
        wolfHandle=static_cast<RE::TESObjectREFR*>(wolf)->GetHandle();
        for(std::size_t i=0;i<bases.size();++i){
            if(abortRequested.load()||!resourceJob||resourceJob->epoch!=ProbeTrial::mailbox.Epoch()){CancelOwned("spawn_aborted");return false;}
            auto r=wolf->PlaceObjectAtMe(bases[i],false);
            if(!r||!r->IsDynamicForm()||r->GetBaseObject()!=bases[i]){if(r)cleanupFailed=true;CancelOwned("spawn_failed_or_unexpected_identity");return false;}
            parts[i]={r->GetHandle(),r->GetFormID(),bases[i]->GetFormID(),nullptr};
            // Do not change any base record. These are our two new references.
            r->SetActivationBlocked(true);
            if(!std::as_const(parts[i].handle).get()){r->Disable();r->SetDelete(true);if(!r->IsDisabled()||!r->IsMarkedForDeletion())cleanupFailed=true;parts[i]={};CancelOwned("handle_failed");return false;}
            // Stay at the spawn position until both 3D roots have passed CollisionFree.
            // MovePart performs the initial movement after that check.
            if(FlightDiagnostics::Details())SKSE::log::info("Resource flight spawned ref={:08X} base={:08X}",parts[i].id,parts[i].base);
        }
        spawnedAt=Now();lastFrame=spawnedAt;loading=true;reachedEnd=false;arrivedAt=0;moves=0;sceneCorrections=0;midLogged=false;
        lastWolf=Position(wolf->GetPosition());
        auto* player=RE::PlayerCharacter::GetSingleton();if(!PlayerAlive(player)||abortRequested.load()){CancelOwned("spawn_context_changed");return false;}
        if(!resourceJob||resourceJob->epoch!=ProbeTrial::mailbox.Epoch()){CancelOwned("spawn_epoch_changed");return false;}
        lastPlayer=Position(player->GetPosition());active.store(true);ProbeTrial::flightWork.store(true);
        if(FlightDiagnostics::Details())SKSE::log::info("Resource flight started: core flight={}ms, wolf aura shares core lifetime",path.duration);return true;
    }
    // The existing scanner publishes an immutable command; no visual path,
    // reservation, or engine pointer is shared across the worker boundary.
    inline Gathering::ResourceDispatch TryResource(RE::Actor* wolf,RE::PlayerCharacter* player,const Gathering::OrbLaunchTicket& ticket,
        const Gathering::LiveGatherContext& live,Gathering::SourceKind kind,ObstacleBudget& budget,
        std::span<const Gathering::Candidate> remaining={}){
        using Dispatch=Gathering::ResourceDispatch;
        const auto& id=ticket.target.identity;
        if(!ResourceBackendReady()||Busy()||!ProbeTrial::CheckHook()||ProbeTrial::saveBarrier.load()||!wolf||!PlayerAlive(player)||live.gate!=Gathering::Gate::ready||
            !live.settings.enabled||!Gathering::Enabled(live.settings,id.category)||live.area!=ticket.target.area)return Dispatch::pending;
        const bool critter=kind==Gathering::SourceKind::critter;
        if(critter){if(!Gathering::NativeCritterReady()||!MovingResource(id.category)||id.produce||!id.reference||!id.base||!id.wolf)return Dispatch::target_rejected;}
        else if(!id.Valid()||(kind!=Gathering::SourceKind::flora&&kind!=Gathering::SourceKind::tree))return Dispatch::target_rejected;
        if(budget.Exhausted())return Dispatch::pending;
        const auto selectionEpoch=ProbeTrial::mailbox.Epoch();
        const auto source=ticket.source.get();
        if(!source||source->GetFormID()!=id.reference)return Dispatch::target_rejected;
        const auto* wc=wolf->GetParentCell();const auto* pc=player->GetParentCell();const auto* sc=source->GetParentCell();
        auto* physical=critter?source->GetParentCell():Gathering::ResolvePlantCell(source.get(),wolf);
        if(!wc||!pc||!sc||!physical||(critter&&(wc!=pc||wc!=sc)))return Dispatch::target_rejected;
        const FlightOwner::Launch launch{id.base,id.produce,live.area,wc->GetFormID(),pc->GetFormID(),sc->GetFormID(),
            static_cast<unsigned>(id.category),live.settings.mask,live.settings.range,live.settings.speed,
            Position(wolf->GetPosition()),Position(player->GetPosition()),Position(source->GetPosition())};
        if(!launch.Valid()||!WithinRadius(Point(source->GetPosition()),ticket.target.destination,critter?140.0:2.0)||
            !WithinRadius(Point(wolf->GetPosition()),ticket.target.origin,140.0))return Dispatch::target_rejected;
        if(FlightOwner::blockedRoutes.Contains(id.reference,selectionEpoch,Now(),launch,live.weight,live.capacity))return Dispatch::target_rejected;
        Research::SelectionBatch alternatives;
        // Static targets already passed the worker's weight inspection. Only a
        // moving primary can have an unknown declared yield at this point.
        if(critter)for(const auto& candidate:remaining){
            const auto& other=candidate.identity;
            if(other.wolf!=id.wolf||other.reference==id.reference)continue;
            alternatives.Add({other.reference,other.base,other.produce,static_cast<unsigned>(other.category),
                {candidate.position.x,candidate.position.y,candidate.position.z}});
        }
        if(ProbeTrial::Submit(wolf->GetFormID(),id.reference,physical->GetFormID(),launch,selectionEpoch,alternatives))
            if(FlightDiagnostics::Details())SKSE::log::info("DEV resource command queued: wolf={:08X} source={:08X} cell={:08X} snapshot=true",wolf->GetFormID(),id.reference,physical->GetFormID());
        return Dispatch::pending;
    }
    // Only the main-thread consumer, holding the owner lease, may commit this
    // freshly checked plan. It never uses a cached boolean diagnostic result.
    inline bool CommitPlanned(RE::Actor* wolf,RE::PlayerCharacter* player,const Gathering::OrbLaunchTicket& ticket,
        const Gathering::LiveGatherContext& live,Gathering::SourceKind kind,RE::TESObjectCELL* physical,
        const Path& planned,ResourceRoute route,const Research::Request& command){
        if(!FlightOwner::enableVisual||!MainThread()||!ProbeTrial::CheckHook()||ProbeTrial::saveBarrier.load()||!ProbeTrial::mailbox.StillCurrent(command,Now())||
            abortRequested.load()||active.load()||resourceJob||resourceHarvest.Active()||!ResourceBackendReady()||
            !Context(wolf,player,nullptr,true)||player->IsInCombat()||wolf->IsInCombat()||live.gate!=Gathering::Gate::ready)return false;
        const auto source=ticket.source.get();const auto* pc=player->GetParentCell();const auto* sc=source?source->GetParentCell():nullptr;
        if(!source||!pc||!sc||!physical||route==ResourceRoute::rejected)return false;
        const auto& target=ticket.target;const auto& id=target.identity;
        const bool critter=kind==Gathering::SourceKind::critter;
        const ResourceJob job{ticket,kind,live.settings,Gathering::Range(live.settings,live.baseRange)*70.0,pc->GetFormID(),sc->GetFormID(),physical!=sc?physical->GetFormID():0,command.epoch};
        // Run has already read complete Critter metadata on this same main-thread
        // owner lease before the bounded path check. Do not repeat VM/alias/yield
        // inspection just to reserve or render. The actual native adapter reads
        // it afresh before any activation, including the direct route. Plant
        // launch inspection stays intact (worker selection is not evidence).
        if(!ResourceTargetPresent(job,wolf,player,true)||(!critter&&!Gathering::InspectCommittedSource(ticket,wolf,player,live.settings))||
            !ProbeTrial::mailbox.StillCurrent(command,Now())||abortRequested.load()||
            !Context(wolf,player,nullptr,true)||player->IsInCombat()||wolf->IsInCombat()||
            !WithinRadius(Point(wolf->GetPosition()),target.origin,35.0)||!WithinRadius(Point(source->GetPosition()),target.destination,2.0))return false;
        auto current=Gathering::Read().settings;current.mask&=ResourceMask();
        if(SettingsKey(current)!=SettingsKey(live.settings)||!player->GetParentCell()||player->GetParentCell()->GetFormID()!=command.launch.playerCell||!wolf->GetParentCell()||wolf->GetParentCell()->GetFormID()!=command.launch.wolfCell)return false;
        const Gathering::TargetSample selected{id,target.area,target.origin.Distance(target.destination),live.gate,true};
        // Short direct route uses the guarded native adapter only after explicit release.
        if(route==ResourceRoute::direct&&!FlightOwner::enableHarvest)return false;
        if(!(critter?resourceHarvest.BeginPendingDeferred(selected,live):resourceHarvest.BeginPending(selected,live)))return false;
        path=planned;resourceJob=job;activeSettings.store(SettingsKey(live.settings));ProbeTrial::flightWork.store(true);
        if(route==ResourceRoute::direct){
            // Same cell ownership contract as the rendered path, even without graphics.
            cellID=command.launch.wolfCell;
            Gathering::OrbFrame arrival{Gathering::OrbStatus::arrived,target.destination,id};bool endpointValid=false;
            if(critter){
                // Direct activation also retains the single owner until the asynchronous receipt.
                wolfHandle=ticket.wolf;observedWolfCell=cellID;lastWolf=Position(wolf->GetPosition());lastPlayer=Position(player->GetPosition());lastFrame=Now();
                if(ProbeTrial::mailbox.StillCurrent(command,Now())&&!abortRequested.load()&&FinalHarvestContext(wolf,player,true)){
                    resourceResult=Gathering::NativeCritterHarvest(resourceHarvest,arrival,ticket,pc->GetFormID(),live.settings,true,endpointValid,Now(),abortRequested);
                    if(!endpointValid&&resourceResult.status==Gathering::HarvestStatus::skipped)DeferRefusedCritter(job,wolf,player);
                }
                if(resourceResult.status==Gathering::HarvestStatus::pending)return true;
                CancelOwned("direct_critter_ended");return false;
            }
            if(ProbeTrial::mailbox.StillCurrent(command,Now())&&!abortRequested.load()&&Context(wolf,player,nullptr,true))
                resourceResult=Gathering::NativeHarvest(resourceHarvest,arrival,ticket,pc->GetFormID(),live.settings,true,endpointValid,abortRequested,command.epoch,[&]{return FinalHarvestContext(wolf,player,true)&&ProbeTrial::mailbox.StillCurrent(command,Now());});
            const bool confirmed=resourceResult.status==Gathering::HarvestStatus::confirmed;
            SKSE::log::info("Resource direct route: ref={:08X} endpoint={} harvest={} units={}",id.reference,endpointValid,confirmed,resourceResult.units);
            CancelOwned("direct_complete");return confirmed;
        }
        if(!StartVisuals(wolf)){CancelOwned("resource_start_failed");return false;}
        SKSE::log::info("Resource flight started: ref={:08X} distance_m={:.2f} duration_ms={} held={:.3f} main_owner=true",id.reference,selected.distance/70.0,path.duration,resourceHarvest.Held());
        return true;
    }
}
