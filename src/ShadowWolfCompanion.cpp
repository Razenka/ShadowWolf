// SPDX-License-Identifier: GPL-3.0-or-later
// Project lead Razenka; AI-assisted development.
#include <RE/Skyrim.h>
#include <SKSE/SKSE.h>
#include <cmath>
#include <chrono>
#include <mutex>
#include <string_view>
#include <span>
#include <RE/M/MenuOpenCloseEvent.h>
#include <RE/T/TESContainerChangedEvent.h>
#include <RE/T/TESCombatEvent.h>
#include "ShadowWolfProtectionCadence.h"
#include <RE/C/ContainerMenu.h>
#include <RE/S/SendUIMessage.h>
#include <REL/Relocation.h>
#include <memory>
#include <cstring>
#include <RE/I/InventoryEntryData.h>
#include <RE/S/ScriptEventSourceHolder.h>
#include <RE/C/Calendar.h>
#include <RE/M/Misc.h>
#include <RE/S/Setting.h>
#include <atomic>
#include <cstdint>
#include <exception>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include "ShadowWolfCombat.h"
#include "ShadowWolfCombatCadence.h"
#include "ShadowWolfMonitorSchedule.h"
#include "ShadowWolfCompanion.h"
#include "ShadowWolfBehavior.h"
#include "ShadowWolfTeleport.h"
#include "ShadowWolfInventory.h"
#include "ShadowWolfDialogue.h"
#include "ShadowWolfBondRuntime.h"
#include "ShadowWolfFood.h"
#include "ShadowWolfGatherWorld.h"
#include "ShadowWolfGatherScanWeight.h"
#include "ShadowWolfSprintPause.h"
#include "ShadowWolfFlightDiagnostics.h"
#include "ShadowWolfFlightPreview.h" // natural resource flight and guarded arrival adapter
// Only called from the confirmed main-thread, running-world Update hook.
// Read-only by default; the staged owner can commit only after explicit release.
namespace ShadowWolf::ProbeTrial {
    void PumpFlight(bool allowed){FlightPreview::PumpMain(allowed);}
    static Outcome RunOne(const Research::Request& primary,std::optional<double>& sampledWeight,const Research::SelectionCandidate* candidate) {
        const bool fallback=candidate!=nullptr;
        // Alternatives are local views of the original request, not new mailbox
        // submissions. All share the original wolf/player context and epoch.
        Research::Request request{primary.epoch,primary.sequence,primary.deadline,primary.wolf,
            fallback?candidate->source:primary.source,fallback?0u:primary.cell,primary.stage,primary.launch};
        auto& launch=request.launch;
        if(fallback){launch.base=candidate->base;launch.produce=candidate->produce;launch.category=candidate->category;launch.source=candidate->position;}
        const auto fail=[&](const char* reason){SKSE::log::info("DEV probe trial skipped: ref={:08X} reason={}",request.source,reason);return Outcome{};};
        const auto reject=[&](const char* reason){auto result=fail(reason);result.retrySelection=fallback;return result;};
        auto* player=RE::PlayerCharacter::GetSingleton();
        auto* data=RE::TESDataHandler::GetSingleton();
        auto* wolf=data?data->LookupForm<RE::Actor>(0x802,"ShadowWolf.esp"):nullptr;
        auto* expectedBase=data?data->LookupForm<RE::TESNPC>(0x800,"ShadowWolf.esp"):nullptr;
        auto* source=RE::TESForm::LookupByID<RE::TESObjectREFR>(request.source);
        const bool critter=FlightPreview::MovingResource(static_cast<Gathering::Category>(launch.category));
        if(!FlightPreview::PlayerAlive(player)||!wolf||!expectedBase||wolf->GetBaseObject()!=expectedBase||wolf->GetFormID()!=request.wolf||
            player->IsInCombat()||wolf->IsInCombat()||player->IsSprinting()||Energy::SkipActive()||!FlightPreview::Context(wolf,player,nullptr,true))return fail("live_context");
        if(!source||source==wolf||source==player||!source->Is3DLoaded()||source->IsDisabled()||source->IsMarkedForDeletion()||(!critter&&source->IsDynamicForm()))return reject("source_lifecycle");
        const auto* wc=wolf->GetParentCell();const auto* pc=player->GetParentCell();const auto* sc=source->GetParentCell();
        if(!wc||!pc||!Gathering::SameLoadedGatherArea(wolf,player)||launch.area!=Gathering::OrbArea(wolf)||
            launch.wolfCell!=wc->GetFormID()||launch.playerCell!=pc->GetFormID()||
            !FlightOwner::Near(launch.wolf,FlightPreview::Position(wolf->GetPosition()),140)||
            !FlightOwner::Near(launch.player,FlightPreview::Position(player->GetPosition()),140))return fail("launch_context_changed");
        const auto* sourceBase=sc?source->GetBaseObject():nullptr;
        if(!sc||!sourceBase||sourceBase->GetFormID()!=launch.base||
            !FlightOwner::Near(launch.source,FlightPreview::Position(source->GetPosition()),critter?140.0:2.0))return reject("source_identity_or_position");
        if(fallback){
            if(Gathering::OrbArea(source)!=launch.area||(critter&&(wc!=pc||wc!=sc)))return reject("fallback_source_area");
            launch.sourceParent=sc->GetFormID();
        }else if(launch.sourceParent!=sc->GetFormID())return fail("launch_context_changed");
        if(!launch.Valid())return reject("source_identity_or_harvested");
        const auto gather=Gathering::Read();
        auto description=Gathering::DescribeSource(source->GetBaseObject());
        const auto energy=Energy::Read(Bond::Read().level);
        Gathering::LiveGatherContext live;live.settings=gather.settings;live.settings.mask&=FlightPreview::ResourceMask();
        live.area=launch.area;live.capacity=gather.Collection().capacity;live.baseRange=gather.Collection().range;live.energy=energy.current;live.unitCost=energy.unitCost;
        if(!live.settings.enabled||!launch.SameSettings(live.settings.mask,live.settings.range,live.settings.speed)||!Gathering::Enabled(live.settings,static_cast<Gathering::Category>(launch.category)))return fail("settings_changed");
        if(fallback&&FlightOwner::blockedRoutes.Contains(request.source,request.epoch,Now(),launch,sampledWeight.value_or(-1),live.capacity))return reject("fallback_route_rejected");
        unsigned declared=0;
        if(critter){
            if(!Gathering::NativeCritterReady())return fail("critter_backend");
            const auto meta=Gathering::ReadCritterSource(source,wolf,player,gather.settings);
            if(!meta.Valid()||static_cast<unsigned>(meta.identity.category)!=launch.category)return reject("critter_metadata");
            declared=meta.declaredUnits;description.kind=Gathering::SourceKind::critter;description.category=meta.identity.category;description.produce=meta.produce;
            SKSE::log::info("Native {} candidate: ref={:08X} produce={:08X} declared={}",Gathering::Names[launch.category],request.source,meta.identity.produce,declared);
        }else if((description.kind!=Gathering::SourceKind::flora&&description.kind!=Gathering::SourceKind::tree)||!description.produce||
            description.produce->GetFormID()!=launch.produce||static_cast<unsigned>(description.category)!=launch.category||Gathering::Harvested(source,description.kind))return reject("source_identity_or_harvested");
        // Diagnostic reads no additional inventory; the future enabled renderer
        // uses one fresh count before reservation (arrival keeps its own receipt).
        if constexpr(FlightOwner::enableVisual){
            if(!sampledWeight){
                Companion::InventoryWeight weight;
                const auto counts=wolf->GetInventoryCounts([](RE::TESBoundObject&){return true;});
                for(const auto& [item,count]:counts){if(count<=0)continue;if(!item){weight.Invalidate();break;}weight.Add(item->GetWeight(),count);}
                sampledWeight=weight.PreciseValue();
            }
            // Same exclusive pre-route selection, no activation or other own
            // inventory mutation between attempts. Arrival still rereads weight.
            live.weight=*sampledWeight;
        }
        live.gate=Gathering::Check(live.settings,true,true,false,true,Nutrition::Read().Hungry(),true,live.weight,live.capacity,live.energy,live.unitCost);
        if(live.gate!=Gathering::Gate::ready)return fail("live_gate");
        if constexpr(FlightOwner::enableVisual){
            const auto unitWeight=description.produce->GetWeight();
            const unsigned units=critter?declared:Gathering::kPlantTestHeadroom;
            const auto deposit=units>0&&units<=2147483647u?
                Companion::CheckDeposit(live.weight,unitWeight,static_cast<std::int32_t>(units),live.capacity):Companion::DepositDecision::invalid;
            // Global eligibility was checked above; only a proven capacity
            // refusal may advance the primary to the next existing target.
            if(deposit==Companion::DepositDecision::overweight){
                // The optional old hint is kept only for the primary; many
                // alternatives must not churn the shared four route slots.
                if(critter&&!fallback&&!abortFlight.load()&&ready.load()&&mailbox.StillCurrent(request,Now()))
                    FlightOwner::blockedRoutes.RememberOverweight(request.source,request.epoch,Now(),launch,
                        live.weight,live.capacity,unitWeight,static_cast<std::int32_t>(units));
                auto result=fail(critter?"critter_capacity":"plant_capacity");result.retrySelection=true;return result;
            }
            if(deposit!=Companion::DepositDecision::allow)return fail("fresh_test_headroom_or_energy");
        }
        // Alternatives bypassed worker inspection; perform the usual full plant
        // inspection only for a fitting plant, before any ray/commit.
        if(fallback&&!critter){
            const char* block=nullptr;
            const auto checked=Gathering::InspectTarget(request.source,wolf,player,live,block);
            if(!checked.Valid()||checked.identity.base!=launch.base||checked.identity.produce!=launch.produce||
                static_cast<unsigned>(checked.identity.category)!=launch.category)return reject("fallback_plant_inspection");
        }
        auto* physical=critter?source->GetParentCell():Gathering::ResolvePlantCell(source,wolf);
        if(!physical||(!fallback&&physical->GetFormID()!=request.cell))return reject("physical_cell_changed");
        if(fallback)request.cell=physical->GetFormID();
        const Gathering::HarvestIdentity identity{request.source,launch.base,description.produce->GetFormID(),request.wolf,description.category};
        const Gathering::OrbTarget target{identity,launch.area,Gathering::OrbPosition(wolf),Gathering::OrbPosition(source)};
        const Gathering::OrbLaunchTicket ticket{static_cast<RE::TESObjectREFR*>(wolf)->GetHandle(),source->GetHandle(),target,declared};
        FlightPreview::Path trialPath;
        const auto route=trialPath.MakeResource(target.origin,target.destination,Gathering::Range(live.settings,live.baseRange)*70.0,critter);
        if(route==FlightPreview::ResourceRoute::rejected)return reject("range_or_position");
        auto probe=FlightPreview::ObstacleProbe::ForTrial(wolf,source,physical);
        if(!probe.world)return fail(probe.reason);
        if(abortFlight.load()||!ready.load()||!mailbox.StillCurrent(request,Now()))return fail("stale_before_call");
        if(FlightDiagnostics::Details())SKSE::log::info("DEV probe trial begin: ref={:08X} sequence={} thread={} main_thread={} max_rays={} detour_allowed={}",request.source,request.sequence,probe.currentThread,probe.mainThread,maxRays,route==FlightPreview::ResourceRoute::flight);
        const auto start=Now();bool canceled=false;
        const auto segment=[&](auto from,auto to,bool terminal){
            if(canceled||probe.invalid||probe.casts>=maxRays)return false;
            if(abortFlight.load()||!ready.load()||!mailbox.StillCurrent(request,Now())){canceled=true;return false;}
            const auto before=probe.casts;probe.lastLayer=-1;probe.lastFraction=-1.0;probe.lastHitOwner=0;
            const bool clear=critter?probe.MovingSegment(from,to,terminal,description.category==Gathering::Category::fish):probe(from,to,terminal,true);
            if(probe.casts!=before&&(probe.invalid||FlightDiagnostics::Details()))SKSE::log::info("DEV probe trial ray: ref={:08X} sequence={} index={} terminal={} clear={} invalid={} layer={} fraction={:.4f} hit_owner={}",request.source,request.sequence,probe.casts,terminal,clear,probe.invalid,probe.lastLayer,probe.lastFraction,probe.lastHitOwner);
            return clear;
        };
        const bool visual=route==FlightPreview::ResourceRoute::flight;
        const bool exterior=wolf->GetParentCell()&&!wolf->GetParentCell()->IsInteriorCell();
        bool deferredLift=false;
        const bool planned=critter&&visual?trialPath.PlanMoving(segment,[&](bool atEnd,double length){return !canceled&&!abortFlight.load()&&probe.LastNearWolfBody(atEnd,length);},[&](double length){return !canceled&&!abortFlight.load()&&probe.LastNearWolfLiftEnd(length);},exterior):trialPath.PlanStaticWithLift(segment,[&](bool atEnd,double length){
            return !canceled&&!abortFlight.load()&&probe.LastNearWolfBody(atEnd,length);
        },visual,exterior,[&](double length){
            deferredLift=!canceled&&!abortFlight.load()&&probe.LastNearWolfLiftEnd(length);
            return deferredLift;
        });
        if(deferredLift)SKSE::log::info("DEV resource deferred lift: ref={:08X} own_layer=30 selected={} rays={}",request.source,planned&&trialPath.HasRaisedOrigin(),probe.casts);
        if(planned&&trialPath.HasRaisedOrigin())SKSE::log::info("DEV resource raised launch: ref={:08X} lift_units=70 full_route_clear=true deferred_layer30={}",request.source,deferredLift);
        const bool clear=planned&&!canceled&&!probe.invalid&&!abortFlight.load()&&ready.load()&&mailbox.StillCurrent(request,Now());
        const auto elapsed=Now()-start;
        if(!clear||FlightDiagnostics::Details())SKSE::log::info("DEV probe trial end: ref={:08X} sequence={} clear={} detour={} rays={} invalid={} canceled={} layer={} elapsed_ms={} diagnostic_only={}",request.source,request.sequence,clear,clear&&trialPath.HasDetour(),probe.casts,probe.invalid,canceled,probe.lastLayer,elapsed,!FlightOwner::enableVisual);
        // Suppress only a geometrically blocked, non-stale, fully evaluated
        // route. The next ordinary due scan may select another candidate.
        if(!planned&&!canceled&&!probe.invalid&&probe.casts>0&&!abortFlight.load()&&ready.load()&&mailbox.StillCurrent(request,Now())){
            auto sampled=launch;
            sampled.wolf=FlightPreview::Position(wolf->GetPosition());sampled.player=FlightPreview::Position(player->GetPosition());
            // Store the original sampled origin only if it still agrees with the path.
            if(FlightPreview::WithinRadius(FlightPreview::Point(wolf->GetPosition()),target.origin,2.0)&&
                FlightPreview::WithinRadius(FlightPreview::Point(source->GetPosition()),target.destination,2.0)){
                FlightOwner::blockedRoutes.Remember(request.source,request.epoch,Now(),sampled);
                SKSE::log::info("DEV blocked resource route: ref={:08X} next normal selection may choose another target",request.source);
            }
        }
        if constexpr(FlightOwner::enableVisual){
            if(clear)FlightPreview::CommitPlanned(wolf,player,ticket,live,description.kind,physical,trialPath,route,request);
        }
        return {clear,probe.casts}; // Never continue after a route/commit attempt.
    }
    Outcome Run(const Research::Request& request) {
        FlightOwner::Lease lease(FlightPreview::ownerGate,FlightPreview::MainThread());
        if(!lease||!ready.load()||!enabled.load()||!mailbox.StillCurrent(request,Now())||flightWork.load())return {};
        abortFlight.store(false); // exactly once for this owner/epoch
        const auto current=[&]{return ready.load()&&enabled.load()&&!saveBarrier.load()&&!abortFlight.load()&&
            !flightWork.load()&&mailbox.StillCurrent(request,Now());};
        std::optional<double> sampledWeight;
        unsigned alternativesChecked=0;
        const auto result=Research::SelectCandidates<Outcome>(request,[&](const Research::Request& primary,const Research::SelectionCandidate* candidate)->Outcome{
            if(candidate)++alternativesChecked;
            return RunOne(primary,sampledWeight,candidate);
        },current);
        if(alternativesChecked)SKSE::log::info("DEV resource capacity selection: primary={:08X} alternatives_checked={} clear={} rays={}",request.source,alternativesChecked,result.clear,result.rays);
        return result;
    }

}
namespace ShadowWolf::Forms { bool Validate(); }
namespace ShadowWolf::Companion {
    void FoodNotification(const char*,const char*);
    namespace {
        // Accessed only from game-thread lifecycle, state reads and commands.
        bool worldReady = false;
        std::atomic<RE::FormID> weightLimitRef{0};
        bool weightAuditRegistered = false;
        std::atomic<std::uint64_t> gatherWeightRevision{0};
        Gathering::ScanWeight gatherScanWeight;
        Gathering::SprintPause gatherSprintPause;
        RE::FormID gatherPlayerCell=0;
        // MS x64 member ABI: the nontrivial ObjectRefHandle return has a hidden
        // result pointer immediately after this. Never use a free function that
        // returns ObjectRefHandle by value as the vtable replacement.
        using RemoveItemABI = RE::ObjectRefHandle* (*)(RE::Actor*, RE::ObjectRefHandle*,
            RE::TESBoundObject*, std::int32_t, RE::ITEM_REMOVE_REASON, RE::ExtraDataList*,
            RE::TESObjectREFR*, const RE::NiPoint3*, const RE::NiPoint3*);
        RemoveItemABI previousRemoveItem = nullptr;
        bool weightHookInstalled = false;
        BehaviorState behavior;
        CombatReturn combat;
        ShadowWolf::CombatCadence combatCadence;
        ShadowWolf::ProtectionCadence protectionCadence;
        std::atomic<RE::FormID> protectionRef{0};
        std::atomic_bool protectionQueued{false};
        bool protectionEventsRegistered=false;
        RE::FormID protectionCell=0;
        TeleportState teleport;
        std::atomic_bool loadingObserved{false};
        bool haveTeleportSample = false;
        RE::NiPoint3 previousPlayer{};
        RE::NiPoint3 previousWolf{};
        RE::FormID previousPlayerArea = 0;
        RE::FormID previousWolfArea = 0;
        void ResetTeleport() {
            gatherSprintPause.Reset();
            gatherPlayerCell=0;
            teleport.Reset();
            loadingObserved.store(false);
            haveTeleportSample = false;
        }
        // A system thread-pool timer posts at most one outstanding game task.
        // Timer callbacks never read or mutate RE objects. Kept for process lifetime,
        // disarmed on dismiss and before loading; old tasks are generation-checked.
        PTP_TIMER combatTimer = nullptr;
        std::atomic_bool monitoring{false};
        std::atomic_bool tickQueued{false};
        std::atomic<std::uint64_t> monitorEpoch{0};
        void RequestMonitorWake(std::uint64_t epoch) noexcept;
        void ReactivateMonitor() noexcept;
        std::mutex monitorTimerMutex;
        std::mutex dialogueMutex;
        DialogueHandoff dialogueHandoff;
        bool dialogueEventsRegistered = false;
        bool inventoryAwaiting = false;
        std::uint64_t inventoryConfirmDeadline = 0;
        std::uint64_t NowMs() noexcept {
            return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count());
        }
        void ResetDialogueHandoff(RE::FormID ref = 0) {
            std::lock_guard lock(dialogueMutex);
            dialogueHandoff.Reset(ref);
            inventoryAwaiting = false;
        }
        // Cancel only our queued action, not the engine dialogue or camera.
        void CancelDialogueHandoff() {
            std::lock_guard lock(dialogueMutex);
            dialogueHandoff.Cancel();
            inventoryAwaiting = false;
        }
        bool OtherInventoryMenu(std::string_view name) noexcept {
            return name == "Main Menu" || name == "Loading Menu" || name == "TweenMenu" ||
                name == "MagelightFocus" || name == "InventoryMenu" || name == "ContainerMenu" ||
                name == "BarterMenu" || name == "GiftMenu" || name == "MagicMenu" ||
                name == "MapMenu" || name == "Journal Menu" || name == "Console" ||
                name == "Crafting Menu" || name == "Book Menu" || name == "Sleep/Wait Menu";
        }
        // Bond-only exclusions; do not broaden the existing dialogue cancellations.
        bool BondBlockingMenu(std::string_view name) noexcept {
            return OtherInventoryMenu(name) || name == "Dialogue Menu" ||
                name == "StatsMenu" || name == "MessageBoxMenu" || name == "FavoritesMenu" ||
                name == "Lockpicking Menu" || name == "RaceSex Menu" ||
                name == "Training Menu" || name == "LevelUp Menu" || name == "Tutorial Menu";
        }
        class DialogueEventSink final : public RE::BSTEventSink<SKSE::ModCallbackEvent>,
            public RE::BSTEventSink<RE::MenuOpenCloseEvent> {
        public:
            RE::BSEventNotifyControl ProcessEvent(const SKSE::ModCallbackEvent* event,
                RE::BSTEventSource<SKSE::ModCallbackEvent>*) override {
                if(!event)return RE::BSEventNotifyControl::kContinue;
                const std::string_view name(event->eventName.c_str());
                if(name!="ShadowWolf_InventoryRequest")return RE::BSEventNotifyControl::kContinue;
                const auto sender = event->sender ? event->sender->GetFormID() : RE::FormID{0};
                bool accepted;
                {
                    std::lock_guard lock(dialogueMutex);
                    accepted = monitoring.load() && dialogueHandoff.Request(sender, NowMs());
                }
                if (accepted && MonitorSchedule::wakeEventsEnabled) ReactivateMonitor();
                SKSE::log::info("DEV dialogue OnEnd: action=inventory sender={:08X} accepted={}",sender,accepted);
                return RE::BSEventNotifyControl::kContinue;
            }
            RE::BSEventNotifyControl ProcessEvent(const RE::MenuOpenCloseEvent* event,
                RE::BSTEventSource<RE::MenuOpenCloseEvent>*) override {
                if (!event) return RE::BSEventNotifyControl::kContinue;
                const std::string_view name(event->menuName.c_str());
                // Non-pausing QuickLoot does not reset the gathering interval.
                const bool blocking = BondBlockingMenu(name);
                FlightPreview::Menu(name,event->opening,blocking);
                if (blocking) {
                    Bond::Interrupt(); Energy::Interrupt(name); Nutrition::Interrupt(); Gathering::Interrupt();
                    if constexpr (MonitorSchedule::wakeEventsEnabled) ReactivateMonitor();
                }
                const bool dialogue = name == "Dialogue Menu";
                if (!dialogue && (!event->opening || !OtherInventoryMenu(name)))
                    return RE::BSEventNotifyControl::kContinue;
                std::lock_guard lock(dialogueMutex);
                if (dialogue) {
                    dialogueHandoff.Menu(event->opening, NowMs());
                    if (event->opening) inventoryAwaiting = false;
                } else {
                    if (dialogueHandoff.pending) {
                        SKSE::log::info("Phase 4.6d handoff cancelled by menu {}", name);
                    }
                    dialogueHandoff.Cancel();
                    if (name == "ContainerMenu" && inventoryAwaiting)
                        SKSE::log::info("Phase 4.6d ContainerMenu opening observed; target not yet verified");
                    if (name == "Main Menu" || name == "Loading Menu") {
                        if (name == "Main Menu") Energy::Context(Energy::Mode::unavailable);
                        dialogueHandoff.Reset(dialogueHandoff.target);
                        inventoryAwaiting = false;
                    }
                }
                return RE::BSEventNotifyControl::kContinue;
            }
        };
        DialogueEventSink dialogueEventSink;
        void RegisterDialogueEvents() {
            if (dialogueEventsRegistered) return;
            auto* events = SKSE::GetModCallbackEventSource();
            auto* ui = RE::UI::GetSingleton();
            if (!events || !ui) {
                SKSE::log::warn("Phase 4.6d dialogue event sources unavailable");
                return;
            }
            events->AddEventSink(&dialogueEventSink);
            ui->AddEventSink<RE::MenuOpenCloseEvent>(&dialogueEventSink);
            dialogueEventsRegistered = true;
            SKSE::log::info("Phase 4.6d dialogue handoff registered (no extra timer or hook)");
        }
        // Observe native time-skip events; calendar delta, not the requested wait duration.
        Nutrition::Mode FoodMode(Energy::Mode mode){return mode==Energy::Mode::realm||mode==Energy::Mode::unavailable?Nutrition::Mode::realm:mode==Energy::Mode::wait?Nutrition::Mode::wait:Nutrition::Mode::follow;}
        class EnergyRestSink final : public RE::BSTEventSink<RE::TESSleepStartEvent>,
            public RE::BSTEventSink<RE::TESSleepStopEvent>, public RE::BSTEventSink<RE::TESWaitStartEvent>,
            public RE::BSTEventSink<RE::TESWaitStopEvent> {
            static double Hours() {
                auto* calendar=RE::Calendar::GetSingleton();
                return calendar ? calendar->GetHoursPassed() : -1.0;
            }
        public:
            RE::BSEventNotifyControl ProcessEvent(const RE::TESSleepStartEvent* e,RE::BSTEventSource<RE::TESSleepStartEvent>*) override {
                if(e){ Bond::Interrupt(); const auto h=Hours(); Nutrition::BeginRest(2,h,FoodMode(Energy::CurrentMode())); Energy::BeginSkip(Energy::Skip::sleep,h); if constexpr (MonitorSchedule::wakeEventsEnabled) ReactivateMonitor(); }
                return RE::BSEventNotifyControl::kContinue;
            }
            RE::BSEventNotifyControl ProcessEvent(const RE::TESSleepStopEvent* e,RE::BSTEventSource<RE::TESSleepStopEvent>*) override {
                if(e){ Bond::Interrupt(); const auto h=Hours(); const auto fraction=Nutrition::EndRest(2,h); Energy::EndSkip(Energy::Skip::sleep,h,Bond::Read().level,fraction); if constexpr (MonitorSchedule::wakeEventsEnabled) ReactivateMonitor(); }
                return RE::BSEventNotifyControl::kContinue;
            }
            RE::BSEventNotifyControl ProcessEvent(const RE::TESWaitStartEvent* e,RE::BSTEventSource<RE::TESWaitStartEvent>*) override {
                if(e){ Bond::Interrupt(); const auto h=Hours(); Nutrition::BeginRest(1,h,FoodMode(Energy::CurrentMode())); Energy::BeginSkip(Energy::Skip::wait,h); if constexpr (MonitorSchedule::wakeEventsEnabled) ReactivateMonitor(); }
                return RE::BSEventNotifyControl::kContinue;
            }
            RE::BSEventNotifyControl ProcessEvent(const RE::TESWaitStopEvent* e,RE::BSTEventSource<RE::TESWaitStopEvent>*) override {
                if(e){ Bond::Interrupt(); const auto h=Hours(); const auto fraction=Nutrition::EndRest(1,h); Energy::EndSkip(Energy::Skip::wait,h,Bond::Read().level,fraction); if constexpr (MonitorSchedule::wakeEventsEnabled) ReactivateMonitor(); }
                return RE::BSEventNotifyControl::kContinue;
            }
        };
        EnergyRestSink energyRestSink;
        bool energyRestRegistered=false;
        void RegisterEnergyRestEvents(){
            if(energyRestRegistered)return;
            auto* source=RE::ScriptEventSourceHolder::GetSingleton();
            if(!source){SKSE::log::warn("Phase 6.1 sleep/wait events unavailable");return;}
            source->AddEventSink<RE::TESSleepStartEvent>(&energyRestSink);
            source->AddEventSink<RE::TESSleepStopEvent>(&energyRestSink);
            source->AddEventSink<RE::TESWaitStartEvent>(&energyRestSink);
            source->AddEventSink<RE::TESWaitStopEvent>(&energyRestSink);
            energyRestRegistered=true;
            SKSE::log::info("Phase 6.1 native sleep/wait events registered");
        }
        MonitorSchedule::Mode CombatTick();
        std::uint32_t armedMonitorInterval = 0;
        std::uint64_t monitorWakeRevision = 0; // protected by monitorTimerMutex
        // Main-thread timer configuration; the periodic fallback also retries failed task submissions.
        void ArmMonitorTimerLocked(MonitorSchedule::Mode mode) noexcept {
            auto interval = MonitorSchedule::Interval(mode, MonitorSchedule::continuityVerified);
            if constexpr (MonitorSchedule::continuityVerified) {
                if (mode != MonitorSchedule::Mode::realm && mode != MonitorSchedule::Mode::unknown) {
                    const auto now = NowMs();
                    interval = MonitorSchedule::Next(mode, true, {
                        MonitorSchedule::Remaining(now, combatCadence.last, mode == MonitorSchedule::Mode::collecting ? 2000u : combatCadence.fighting ? 10000u : 5000u, combatCadence.known),
                        MonitorSchedule::Remaining(now, protectionCadence.last, protectionEventsRegistered ? 10000u : 2000u, protectionCadence.known),
                        MonitorSchedule::FollowSafetyDeadline(mode),
                        mode == MonitorSchedule::Mode::following ? Gathering::WorldSearchRemaining(now) : 30000u
                    });
                }
            }
            if (armedMonitorInterval == interval) return;
            armedMonitorInterval = interval;
            ULARGE_INTEGER relative{};
            relative.QuadPart = static_cast<ULONGLONG>(-static_cast<LONGLONG>(interval) * 10000LL);
            FILETIME due{relative.LowPart, relative.HighPart};
            SetThreadpoolTimer(combatTimer, &due, interval, 50);
        }
        void RequestMonitorWake(std::uint64_t epoch) noexcept {
            if (!monitoring.load() || tickQueued.exchange(true)) return;
            if (!monitoring.load() || monitorEpoch.load() != epoch) {
                tickQueued.store(false);
                return;
            }
            try {
                auto* tasks = SKSE::GetTaskInterface();
                if (!tasks) { tickQueued.store(false); return; }
                tasks->AddTask([epoch] {
                    struct Release { ~Release() { tickQueued.store(false); } } release;
                    if (monitoring.load() && monitorEpoch.load() == epoch) {
                        std::uint64_t observedWake = 0;
                        if constexpr (MonitorSchedule::parkingVerified) {
                            std::scoped_lock lock(monitorTimerMutex);
                            observedWake = monitorWakeRevision;
                        }
                        const auto mode = CombatTick();
                        bool idle = false;
                        if constexpr (MonitorSchedule::parkingVerified) {
                            if (mode == MonitorSchedule::Mode::realm) {
                                const auto energy = Energy::Read(Bond::Read().level);
                                idle = MonitorSchedule::RealmIdle(mode, Energy::SkipActive(), Nutrition::Read().Hungry(), energy.current, energy.maximum, energy.settings.regeneration);
                            }
                        }
                        {
                            std::scoped_lock lock(monitorTimerMutex);
                            if (monitoring.load() && monitorEpoch.load() == epoch) {
                                if (MonitorSchedule::CanPark(MonitorSchedule::parkingVerified, idle, observedWake, monitorWakeRevision)) {
                                    // Discard ordinary time baselines before parking; preserve rest state.
                                    Bond::Interrupt();
                                    Energy::Interrupt("realm_idle");
                                    Nutrition::Interrupt();
                                    SetThreadpoolTimer(combatTimer, nullptr, 0, 0);
                                    armedMonitorInterval = 0;
                                } else ArmMonitorTimerLocked(mode);
                            }
                        }
                    }
                });
            } catch (...) {
                tickQueued.store(false);
            }
        }
        void ReactivateMonitor() noexcept {
            const auto epoch = monitorEpoch.load();
            {
                std::scoped_lock lock(monitorTimerMutex);
                if (!monitoring.load() || !combatTimer || monitorEpoch.load() != epoch) return;
                ++monitorWakeRevision;
                if (armedMonitorInterval == 0) ArmMonitorTimerLocked(MonitorSchedule::Mode::unknown);
            }
            RequestMonitorWake(epoch);
        }
        void CALLBACK CombatTimerCallback(PTP_CALLBACK_INSTANCE, PVOID, PTP_TIMER) noexcept {
            RequestMonitorWake(monitorEpoch.load());
        }
        void StopMonitor() {
            Gathering::CancelOrb(); FlightPreview::Cancel(); // before dismiss/load teardown, game thread
            Gathering::Interrupt(Gathering::Gate::absent);
            Nutrition::CancelRest();
            Energy::Context(Energy::Mode::unavailable);
            Bond::Interrupt();
            {
                std::scoped_lock lock(monitorTimerMutex);
                monitoring.store(false);
                ++monitorEpoch;
                if (combatTimer) SetThreadpoolTimer(combatTimer, nullptr, 0, 0);
                armedMonitorInterval = 0;
            }
            CancelDialogueHandoff();
            combat.Reset(); combatCadence.Reset(); protectionCadence.Reset(); protectionCell=0;
            ResetTeleport();
        }
        void StartMonitor() {
            std::unique_lock lock(monitorTimerMutex);
            if (monitoring.load()) {
                // A registered monitor may eventually be parked in the realm.
                // Restore the periodic safety timer before requesting work.
                if (combatTimer && armedMonitorInterval == 0) {
                    Energy::Interrupt();
                    Bond::Interrupt();
                    lock.unlock();
                    ReactivateMonitor();
                }
                return;
            }
            Energy::Interrupt();
            Bond::Interrupt();
            if (!combatTimer) combatTimer = CreateThreadpoolTimer(CombatTimerCallback, nullptr, nullptr);
            if (!combatTimer) { SKSE::log::warn("Combat monitor unavailable; native follow condition remains active"); return; }
            ++monitorEpoch;
            combat.Reset(); combatCadence.Reset(); protectionCadence.Reset(); protectionCell=0;
            monitoring.store(true);
            ArmMonitorTimerLocked(MonitorSchedule::Mode::unknown);
            SKSE::log::info("Phase 3.7.4d combat monitor started (2000 ms; one outstanding task)");
        }
        const char* ModeName(Mode mode) noexcept {
            switch (mode) {
            case Mode::shadowRealm: return "shadow_realm";
            case Mode::follow: return "follow_intent";
            case Mode::wait: return "wait_intent";
            default: return "unknown";
            }
        }
        RE::Actor* Resolve() {
            if (!Forms::Validate()) return nullptr;
            auto* data = RE::TESDataHandler::GetSingleton();
            auto* wolf = data ? data->LookupForm<RE::Actor>(0x802, "ShadowWolf.esp") : nullptr;
            return wolf && wolf->IsPersistent() && !wolf->IsMarkedForDeletion() ? wolf : nullptr;
        }
        // Public Papyrus Extender API; no imported implementation or custom hooks.
        // Static calls are asynchronous. Dispatch success means accepted by the VM,
        // not confirmed protection. Query results below are diagnostic only.
        bool ExtenderLoaded() noexcept {
            return GetModuleHandleW(L"po3_PapyrusExtender.dll") != nullptr ||
                   GetModuleHandleW(L"po3_papyrusextender64.dll") != nullptr;
        }
        class DetectionResult final : public RE::BSScript::IStackCallbackFunctor {
        public:
            DetectionResult(const char* function, RE::FormID ref) : function_(function), ref_(ref) {}
            void operator()(RE::BSScript::Variable result) override {
                // No actor access or game-state mutation from the VM callback.
                if (!result.IsInt()) {
                    SKSE::log::warn("Phase 3.7.4d PO3 {} ref={:08X}: unexpected return type", function_, ref_);
                    return;
                }
                const auto value = result.GetSInt();
                SKSE::log::info("Phase 3.7.4d PO3 {} ref={:08X}: {} (0=blocked, 1=normal, 2=forced)", function_, ref_, value);
                if (value != 0) SKSE::log::warn("Phase 3.7.4d detection not blocked: {} ref={:08X}", function_, ref_);
            }
            void SetObject(const RE::BSTSmartPointer<RE::BSScript::Object>&) override {}
        private:
            const char* function_; // Only static string literals are passed.
            RE::FormID ref_;
        };
        bool RequestDetection(RE::Actor* wolf, const char* function, bool query = false) {
            if (!wolf || !ExtenderLoaded()) return false;
            auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
            if (!vm) return false;
            RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> callback;
            if (query) callback = RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor>{new DetectionResult(function, wolf->GetFormID())};
            const bool accepted = vm->DispatchStaticCall(RE::BSFixedString("PO3_SKSEFunctions"),
                RE::BSFixedString(function), RE::MakeFunctionArguments(static_cast<RE::Actor*>(wolf)), callback);
            if (!accepted) SKSE::log::warn("Phase 3.7.4d PO3 dispatch rejected: {}", function);
            return accepted;
        }
        bool RequestPassiveProtection(RE::Actor* wolf) {
            if (!wolf || !ExtenderLoaded()) {
                SKSE::log::error("Phase 3.7.4d: required Papyrus Extender DLL unavailable or invalid wolf");
                return false;
            }
            const bool incoming = RequestDetection(wolf, "PreventActorDetection");
            const bool outgoing = RequestDetection(wolf, "PreventActorDetecting");
            SKSE::log::info("Phase 3.7.4d PO3 requests accepted: incoming={} outgoing={} ref={:08X} (asynchronous)",
                incoming, outgoing, wolf->GetFormID());
            return incoming && outgoing;
        }
        // Migrate old saves through the native Actor method, not by writing actor flags.
        // Teammate status caused automatic equipment selection in the live test.
        void RequestNonTeammate(RE::Actor* wolf) {
            if (!wolf) return;
            if (!wolf->IsPlayerTeammate()) {
                SKSE::log::info("Phase 9e teammate already disabled: ref={:08X}", wolf->GetFormID());
                return;
            }
            auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
            auto* policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
            if (!policy) {
                SKSE::log::warn("Phase 9e disable teammate request unavailable: no VM handle policy");
                return;
            }
            const auto handle = policy->GetHandleForObject(RE::Actor::FORMTYPE, wolf);
            if (handle == policy->EmptyHandle()) {
                SKSE::log::warn("Phase 9e disable teammate request unavailable: invalid handle");
                return;
            }
            RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> callback;
            const bool accepted = vm->DispatchMethodCall(handle, RE::BSFixedString("Actor"),
                RE::BSFixedString("SetPlayerTeammate"), RE::MakeFunctionArguments(false, false), callback);
            if (accepted) SKSE::log::info("Phase 9e disable teammate request accepted: ref={:08X} teammate=false favors=false (asynchronous)", wolf->GetFormID());
            else SKSE::log::warn("Phase 9e disable teammate request rejected: ref={:08X}", wolf->GetFormID());
        }
        // Phase 4: native persistent actor inventory. No second container or custom item copy.
        unsigned appliedCollectionLevel=0; // game-thread only; reset on world change
        void ConfigureCarryCapacity(RE::Actor* wolf,const Gathering::CollectionBonuses& bonus) {
            auto* values = wolf ? wolf->AsActorValueOwner() : nullptr;
            if (!values) return;
            const auto capacity=static_cast<float>(bonus.capacity);
            if (values->GetBaseActorValue(RE::ActorValue::kCarryWeight) != capacity)
                values->SetBaseActorValue(RE::ActorValue::kCarryWeight, capacity);
            appliedCollectionLevel=bonus.level;
        }
        // The private CK dialogue quest owns the inventory command. No activation
        // sink, direct opening, or vanilla follower quest is required.
        void ConfigureDialogue(RE::Actor* wolf) {
            if (!wolf) return;
            auto* data = RE::TESDataHandler::GetSingleton();
            const auto* quest = data ? data->LookupForm<RE::TESQuest>(0x805, "ShadowWolf.esp") : nullptr;
            if (!quest) {
                SKSE::log::error("Phase 4.6 dialogue quest missing: install the matching CK-authored ESP and scripts");
                return;
            }
            RegisterDialogueEvents();
            ResetDialogueHandoff(wolf->GetFormID());
            // Undo the reference-level block that may persist in older saves.
            wolf->SetActivationBlocked(false);
            auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
            auto* policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
            bool dialogueAccepted = false;
            if (policy) {
                const auto handle = policy->GetHandleForObject(RE::Actor::FORMTYPE, wolf);
                if (handle != policy->EmptyHandle()) {
                    RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> callback;
                    dialogueAccepted = vm->DispatchMethodCall(handle, RE::BSFixedString("Actor"),
                        RE::BSFixedString("AllowPCDialogue"), RE::MakeFunctionArguments(true), callback);
                }
            }
            SKSE::log::info("Phase 4.6 native dialogue configured: ref={:08X} quest={:08X} blocked={} allow_dialogue_requested={}",
                wolf->GetFormID(), quest->GetFormID(), wolf->IsActivationBlocked(), dialogueAccepted);
        }
        RE::TESGlobal* WaitMode() {
            auto* data = RE::TESDataHandler::GetSingleton();
            return data ? data->LookupForm<RE::TESGlobal>(0x804, "ShadowWolf.esp") : nullptr;
        }
        bool Finite(const RE::NiPoint3& p) {
            return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
        }
        bool GameplayReady(RE::PlayerCharacter* player) {
            auto* ui = RE::UI::GetSingleton();
            return ui && player && !player->IsDead() && !ui->GameIsPaused() &&
                !ui->IsMenuOpen("Main Menu") && !ui->IsMenuOpen("Loading Menu") &&
                !ui->IsMenuOpen("TweenMenu") && !ui->IsMenuOpen("MagelightFocus") &&
                !ui->IsMenuOpen("ContainerMenu") && !ui->IsMenuOpen("Dialogue Menu");
        }
        // Lightweight lookup for timer ticks: no repeated form-validation logging.
        RE::Actor* ResolveForTick() {
            auto* data = RE::TESDataHandler::GetSingleton();
            auto* wolf = data ? data->LookupForm<RE::Actor>(0x802, "ShadowWolf.esp") : nullptr;
            auto* npc = data ? data->LookupForm<RE::TESNPC>(0x800, "ShadowWolf.esp") : nullptr;
            return wolf && npc && wolf->GetBaseObject() == npc && wolf->IsPersistent() &&
                !wolf->IsMarkedForDeletion() ? wolf : nullptr;
        }
        void CheckWolfProtection(RE::Actor* wolf) {
            if (wolf && !wolf->IsDisabled() && !wolf->IsDead(false) &&
                wolf->Is3DLoaded() && wolf->IsInCombat()) wolf->StopCombat();
        }
        class WolfCombatSink final : public RE::BSTEventSink<RE::TESCombatEvent> {
        public:
            RE::BSEventNotifyControl ProcessEvent(const RE::TESCombatEvent* event,
                RE::BSTEventSource<RE::TESCombatEvent>*) override {
                const auto epoch=monitorEpoch.load();
                const auto ref=protectionRef.load();
                if (!event || !ref || !monitoring.load() || !event->actor ||
                    event->actor->GetFormID()!=ref || protectionQueued.exchange(true))
                    return RE::BSEventNotifyControl::kContinue;
                if (!monitoring.load() || monitorEpoch.load()!=epoch || protectionRef.load()!=ref) {
                    protectionQueued.store(false);
                    return RE::BSEventNotifyControl::kContinue;
                }
                try {
                    auto* tasks=SKSE::GetTaskInterface();
                    if (!tasks) { protectionQueued.store(false); return RE::BSEventNotifyControl::kContinue; }
                    tasks->AddTask([epoch,ref] {
                        struct Release { ~Release(){protectionQueued.store(false);} } release;
                        if (!worldReady || !monitoring.load() || monitorEpoch.load()!=epoch || protectionRef.load()!=ref) return;
                        auto* wolf=ResolveForTick();
                        if (wolf && wolf->GetFormID()==ref) CheckWolfProtection(wolf);
                    });
                } catch (...) { protectionQueued.store(false); }
                return RE::BSEventNotifyControl::kContinue;
            }
        };
        WolfCombatSink wolfCombatSink;
        void RegisterWolfCombatEvents() {
            if (protectionEventsRegistered) return;
            auto* source=RE::ScriptEventSourceHolder::GetSingleton();
            if (!source || !SKSE::GetTaskInterface()) return;
            source->AddEventSink<RE::TESCombatEvent>(&wolfCombatSink);
            protectionEventsRegistered=true;
        }
        InventoryWeight CountInventory(RE::TESObjectREFR* owner, std::size_t* forms = nullptr) {
            InventoryWeight total;
            if (!owner) { total.Invalidate(); return total; }
            const auto counts = owner->GetInventoryCounts([](RE::TESBoundObject&) { return true; });
            if (forms) *forms = counts.size();
            for (const auto& [item, count] : counts) {
                if (count <= 0) continue;
                if (!item) { total.Invalidate(); break; }
                total.Add(item->GetWeight(), count);
            }
            return total;
        }
        bool IsWolfDeposit(RE::Actor* source, RE::TESObjectREFR* destination) {
            const auto target = weightLimitRef.load();
            if (!target || !source || !destination || destination->GetFormID() != target ||
                source != RE::PlayerCharacter::GetSingleton()) return false;
            auto* ui = RE::UI::GetSingleton();
            if (!ui || !ui->IsMenuOpen("ContainerMenu")) return false;
            RE::NiPointer<RE::TESObjectREFR> menuTarget;
            return RE::LookupReferenceByHandle(RE::ContainerMenu::GetTargetRefHandle(), menuTarget) &&
                menuTarget.get() == destination;
        }
        RE::ObjectRefHandle* GuardPlayerRemoveItem(RE::Actor* source, RE::ObjectRefHandle* result,
            RE::TESBoundObject* item, std::int32_t count, RE::ITEM_REMOVE_REASON reason,
            RE::ExtraDataList* extra, RE::TESObjectREFR* destination,
            const RE::NiPoint3* drop, const RE::NiPoint3* rotation) {
            // Every unrelated operation is forwarded with all original arguments.
            if (IsWolfDeposit(source, destination)) {
                const double current = CountInventory(destination).PreciseValue();
                const float unitWeight = item ? item->GetWeight() : -1.0f;
                const auto capacity=Gathering::Read().Collection().capacity;
                const auto reserved=Gathering::CritterReservedWeight();
                const auto decision = CheckDepositWithReserve(current,unitWeight,count,capacity,reserved);
                if(decision != DepositDecision::allow || FlightDiagnostics::Details()) SKSE::log::info("Phase 4.2c deposit guard: item={:08X} count={} weight={:.5f} unit={:.5f} capacity={} critter_reserved={:.5f} decision={}",
                    item ? item->GetFormID() : RE::FormID{0}, count, current, unitWeight,
                    capacity,reserved, decision == DepositDecision::allow ? "allow" :
                    decision == DepositDecision::overweight ? "overweight" : "invalid");
                if (decision != DepositDecision::allow) {
                    // No original call, no removal, no reconstructed items.
                    // Initialize the caller's hidden result storage to an empty handle.
                    std::construct_at(result);
                    // Rejection is logged above; no optional HUD notification API required.
                    if (item) {
                        RE::SendUIMessage::SendInventoryUpdateMessage(source, item);
                        RE::SendUIMessage::SendInventoryUpdateMessage(destination, item);
                    }
                    return result;
                }
            }
            return previousRemoveItem(source, result, item, count, reason, extra, destination, drop, rotation);
        }
        // Read-only diagnostic for actual transfers. It also exposes a menu path
        // that bypasses the proposed hook; never tries to undo a transfer.
        class WeightAuditSink final : public RE::BSTEventSink<RE::TESContainerChangedEvent> {
        public:
            RE::BSEventNotifyControl ProcessEvent(const RE::TESContainerChangedEvent* event,
                RE::BSTEventSource<RE::TESContainerChangedEvent>*) override {
                const auto target = weightLimitRef.load();
                if (target && event && (event->oldContainer == target || event->newContainer == target)) {
                    gatherWeightRevision.fetch_add(1); // only our wolf, additions and removals
                    Gathering::RecordPlantTransfer(event->oldContainer,event->newContainer,event->baseObj,event->itemCount);
                    Gathering::RecordCritterTransfer(event->oldContainer,event->newContainer,event->baseObj,event->itemCount);
                    if(event->newContainer==target)Nutrition::StockChanged();
                    if(FlightDiagnostics::Details()) SKSE::log::info("Phase 4.2c transfer audit: from={:08X} to={:08X} item={:08X} count={}",
                        event->oldContainer, event->newContainer, event->baseObj, event->itemCount);
                }
                return RE::BSEventNotifyControl::kContinue;
            }
        };
        WeightAuditSink weightAuditSink;
        void ConfigureWeightAudit(RE::Actor* wolf) {
            if (!wolf) return;
            if (!weightAuditRegistered) {
                auto* events = RE::ScriptEventSourceHolder::GetSingleton();
                if (events) {
                    events->AddEventSink<RE::TESContainerChangedEvent>(&weightAuditSink);
                    weightAuditRegistered = true;
                }
            }
            weightLimitRef.store(wolf->GetFormID());
            Gathering::plantAuditAvailable.store(weightAuditRegistered);
            SKSE::log::info("Phase 4.2c weight guard target={:08X} hook={} audit={}",
                wolf->GetFormID(), weightHookInstalled, weightAuditRegistered);
        }
        // True means completed (including no need or a failed move already attempted).
        // False means no engine move attempted; may retry while safe and out of combat.
        bool ReturnAfterCombat(RE::Actor* wolf, RE::PlayerCharacter* player) {
            auto* cell = player->GetParentCell();
            const auto origin = player->GetPosition();
            if (!cell || !Finite(origin) || !player->Is3DLoaded() || player->IsInMidair() ||
                player->IsOnMount() || player->IsInWater() || player->IsInCombat() ||
                wolf->IsDisabled() || wolf->IsDead(false)) return false;
            if (wolf->GetParentCell() == cell && Finite(wolf->GetPosition()) &&
                origin.GetDistance(wolf->GetPosition()) <= 700.0f) {
                SKSE::log::info("Phase 3.7.4 combat return not needed: already within follow range");
                return true;
            }
            const auto pos = player->FindNearestVertex(100.0f);
            if (!pos || !Finite(*pos) || origin.GetDistance(*pos) > 300.0f ||
                std::abs(pos->z - origin.z) > 60.0f) return false;
            // Recheck combat and requested mode immediately before changing position.
            auto* wait = WaitMode();
            if (!wait || wait->value != 0.0f || player->IsInCombat() || !GameplayReady(player)) return false;
            if(FlightPreview::ResourceBusy())FlightPreview::Cancel("resource_combat_return_teleport");
            wolf->MoveTo(player);
            if (wolf->GetParentCell() != cell || wolf->IsDisabled()) {
                SKSE::log::warn("Phase 3.7.4 combat return: move not confirmed; no second move attempted");
                return true;
            }
            wolf->SetPosition(*pos, false);
            const auto confirmedPosition = wolf->GetPosition();
            const bool confirmed = Finite(confirmedPosition) && confirmedPosition.GetDistance(*pos) <= 10.0f;
            SKSE::log::info("Phase 3.7.4 combat return teleport: confirmed={} ref={:08X}", confirmed, wolf->GetFormID());
            if (wolf->Is3DLoaded()) wolf->EvaluatePackage(true, false);
            return true;
        }
        // Interior cells are separate coordinate spaces. Exterior cells in the
        // same worldspace share coordinates and must not trigger door teleports.
        RE::FormID AreaID(RE::TESObjectREFR* ref) {
            auto* cell = ref->GetParentCell();
            if (!cell) return 0;
            if (cell->IsInteriorCell()) return cell->GetFormID();
            auto* space = ref->GetWorldspace();
            return space ? space->GetFormID() : 0;
        }
        const char* TeleportName(TeleportReason reason) {
            switch (reason) {
            case TeleportReason::differentArea: return "different_area";
            case TeleportReason::distance: return "distance_300m";
            case TeleportReason::travelJump: return "travel_transition";
            case TeleportReason::blocked: return "no_progress";
            default: return "none";
            }
        }
        void AutoTeleportTick(RE::Actor* wolf, RE::PlayerCharacter* player, bool fighting) {
            if (!GameplayReady(player) || fighting || !player->Is3DLoaded() ||
                player->IsInMidair() || player->IsOnMount() || player->IsInWater()) {
                teleport.Interrupt(); haveTeleportSample = false; return;
            }
            const auto playerArea = AreaID(player);
            const auto wolfArea = AreaID(wolf);
            const auto origin = player->GetPosition();
            const auto wolfPosition = wolf->GetPosition();
            if (!playerArea || !wolfArea || !Finite(origin) || !Finite(wolfPosition)) {
                teleport.Interrupt(); haveTeleportSample = false; return;
            }
            const bool sameArea = playerArea == wolfArea;
            const bool comparable = haveTeleportSample && previousPlayerArea == playerArea && previousWolfArea == wolfArea;
            const auto reason = teleport.Observe(sameArea, sameArea ? origin.GetDistance(wolfPosition) : 0.0f,
                comparable, comparable ? origin.GetDistance(previousPlayer) : 0.0f,
                comparable ? wolfPosition.GetDistance(previousWolf) : 0.0f, NowMs());
            previousPlayer = origin; previousWolf = wolfPosition;
            previousPlayerArea = playerArea; previousWolfArea = wolfArea;
            haveTeleportSample = true;
            if (reason == TeleportReason::none) return;
            // Fresh combat check before expensive navmesh work; cached status is advisory only.
            if (player->IsInCombat()) { teleport.Interrupt(); haveTeleportSample = false; return; }
            // Same conservative vertex constraints as the accepted summon path.
            const auto pos = player->FindNearestVertex(100.0f);
            if (!pos || !Finite(*pos) || origin.GetDistance(*pos) > 300.0f ||
                std::abs(pos->z - origin.z) > 60.0f) {
                teleport.Defer(NowMs());
                SKSE::log::warn("Phase 3.7.7 auto teleport deferred: reason={} no suitable navmesh vertex", TeleportName(reason));
                return;
            }
            auto* wait = WaitMode();
            auto* cell = player->GetParentCell();
            if (!cell || !wait || wait->value != 0.0f || !GameplayReady(player) ||
                player->IsInCombat() || wolf->IsDisabled() || wolf->IsDead(false)) return;
            // Only our persistent actor, no inventory reset and no new reference.
            Gathering::CancelOrb(); FlightPreview::Cancel(); // never carry a visual job across a teleport
            teleport.Attempted(NowMs()); haveTeleportSample = false;
            wolf->MoveTo(player);
            if (wolf->GetParentCell() != cell || wolf->IsDisabled()) {
                SKSE::log::warn("Phase 3.7.7 auto teleport: reason={} move not confirmed", TeleportName(reason));
                return;
            }
            wolf->SetPosition(*pos, false);
            const auto confirmedPosition = wolf->GetPosition();
            const bool confirmed = Finite(confirmedPosition) && confirmedPosition.GetDistance(*pos) <= 10.0f;
            SKSE::log::info("Phase 3.7.7 auto teleport: reason={} confirmed={} ref={:08X}",
                TeleportName(reason), confirmed, wolf->GetFormID());
            if (wolf->Is3DLoaded()) wolf->EvaluatePackage(true, false);
        }
        bool ProcessDialogueInventory(RE::PlayerCharacter* player, RE::UI* ui) {
            using Decision = DialogueHandoff::Decision;
            const auto now = NowMs();
            Decision decision = Decision::idle;
            bool verify = false;
            // Never call engine UI methods while holding the callback mutex.
            {
                std::lock_guard lock(dialogueMutex);
                if (!dialogueHandoff.pending && !inventoryAwaiting) return false;
            }
            const bool containerOpen = ui && ui->IsMenuOpen("ContainerMenu");
            const bool dialogueOpen = ui && ui->IsMenuOpen("Dialogue Menu");
            const bool paused = !ui || ui->GameIsPaused();
            bool other = !ui || !player || player->IsDead();
            if (ui) {
                for (const auto* name : {"Main Menu", "Loading Menu", "TweenMenu", "MagelightFocus",
                     "InventoryMenu", "ContainerMenu", "BarterMenu", "GiftMenu", "MagicMenu", "MapMenu",
                     "Journal Menu", "Console", "Crafting Menu", "Book Menu", "Sleep/Wait Menu"})
                    if (ui->IsMenuOpen(name)) { other = true; break; }
            }
            {
                std::lock_guard lock(dialogueMutex);
                if (inventoryAwaiting) {
                    if (containerOpen) {
                        verify = true;
                        inventoryAwaiting = false;
                    } else if (now >= inventoryConfirmDeadline) {
                        inventoryAwaiting = false;
                        SKSE::log::warn("Phase 4.6d inventory request not confirmed by monitor (menu may have closed)");
                    }
                }
                decision = dialogueHandoff.Check(now, dialogueOpen, other, paused);
            }
            if (verify) {
                RE::NiPointer<RE::TESObjectREFR> menuTarget;
                auto* wolf = ResolveForTick();
                const bool confirmed = wolf && RE::LookupReferenceByHandle(RE::ContainerMenu::GetTargetRefHandle(), menuTarget)
                    && menuTarget.get() == wolf;
                SKSE::log::info("Phase 4.6d inventory menu confirmed={}", confirmed);
            }
            if (decision == Decision::expired || decision == Decision::cancelled) {
                SKSE::log::warn("Phase 4.6d dialogue handoff {}", decision == Decision::expired ? "expired" : "cancelled");
                return false;
            }
            if (decision == Decision::wait) return true;
            if (decision != Decision::open) return false;
            auto* wolf = ResolveForTick();
            if (!GameplayReady(player) || !wolf || wolf->IsDisabled() || wolf->IsDead(false) || !wolf->Is3DLoaded()) {
                SKSE::log::warn("Phase 4.6d handoff cancelled: wolf or gameplay no longer ready");
                return false;
            }
            const auto* playerCell = player->GetParentCell();
            const auto* wolfCell = wolf->GetParentCell();
            if (!playerCell || !wolfCell || (playerCell != wolfCell &&
                (playerCell->IsInteriorCell() || wolfCell->IsInteriorCell() || player->GetWorldspace() != wolf->GetWorldspace()))) {
                SKSE::log::warn("Phase 4.6d handoff cancelled: wolf or gameplay no longer ready");
                return false;
            }
            const auto playerPosition = player->GetPosition();
            const auto wolfPosition = wolf->GetPosition();
            if (!Finite(playerPosition) || !Finite(wolfPosition) || playerPosition.GetDistance(wolfPosition) > 1000.0f) {
                SKSE::log::warn("Phase 4.6d handoff cancelled: wolf or gameplay no longer ready");
                return false;
            }
            // Same native Actor.OpenInventory(true) dispatch as tested Phase 4.2a.
            auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
            auto* policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
            if (!policy) { SKSE::log::warn("Phase 4.6d VM unavailable"); return false; }
            const auto handle = policy->GetHandleForObject(RE::Actor::FORMTYPE, wolf);
            if (handle == policy->EmptyHandle()) { SKSE::log::warn("Phase 4.6d invalid handle"); return false; }
            {
                std::lock_guard lock(dialogueMutex);
                inventoryAwaiting = true;
                inventoryConfirmDeadline = now + DialogueHandoff::kTimeoutMs;
            }
            RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> callback;
            const bool accepted = vm->DispatchMethodCall(handle, RE::BSFixedString("Actor"),
                RE::BSFixedString("OpenInventory"), RE::MakeFunctionArguments(true), callback);
            if (!accepted) {
                std::lock_guard lock(dialogueMutex);
                inventoryAwaiting = false;
            }
            SKSE::log::info("Phase 4.6d native OpenInventory after dialogue close: accepted={} ref={:08X}",
                accepted, wolf->GetFormID());
            return true;
        }
        MonitorSchedule::Mode CombatTick() {
            if (!worldReady) {combatCadence.Reset();Gathering::CancelOrb(); FlightPreview::Cancel();return MonitorSchedule::Mode::unknown;}
            auto* player = RE::PlayerCharacter::GetSingleton();
            auto* ui = RE::UI::GetSingleton();
            if (ui && ui->IsMenuOpen("Main Menu")) { StopMonitor(); return MonitorSchedule::Mode::unknown; }
            if (player && player->IsDead()) { Gathering::CancelOrb(); FlightPreview::Cancel(); Gathering::Interrupt(Gathering::Gate::absent); Energy::Context(Energy::Mode::unavailable); Nutrition::CancelRest(); Bond::Interrupt(); CancelDialogueHandoff(); combat.Reset(); combatCadence.Reset(); ResetTeleport(); return MonitorSchedule::Mode::unknown; }
            if (ProcessDialogueInventory(player, ui)) { combatCadence.Reset(); Gathering::CancelOrb(); FlightPreview::Cancel(); Gathering::Interrupt(); Energy::Interrupt("dialogue_handoff"); Nutrition::Interrupt(); Bond::Interrupt(); teleport.Interrupt(); haveTeleportSample = false; return MonitorSchedule::Mode::unknown; }
            if (!GameplayReady(player)) {
                combatCadence.Reset();
                Gathering::CancelOrb(); FlightPreview::Cancel();
                Gathering::Interrupt();
                Energy::Interrupt("gameplay_not_ready");
                Nutrition::Interrupt();
                Bond::Interrupt();
                const bool loading = ui && ui->IsMenuOpen("Loading Menu");
                if (loading) teleport.MarkLoading();
                else teleport.Interrupt();
                // Keep the last spatial sample for a loading-screen transition only.
                if (!loading) haveTeleportSample = false;
                return MonitorSchedule::Mode::unknown;
            }
            auto* wolf = ResolveForTick();
            auto* wait = WaitMode();
            if (!wolf || !wait || wolf->IsDead(false)) { Gathering::CancelOrb(); FlightPreview::Cancel(); Gathering::Interrupt(Gathering::Gate::absent); Energy::Context(Energy::Mode::unavailable); Nutrition::CancelRest(); Bond::Interrupt(); combat.Reset(); combatCadence.Reset(); ResetTeleport(); return MonitorSchedule::Mode::unknown; }
            const bool following = wait->value == 0.0f;
            const bool energyEligible = !ui->IsMenuOpen("Sleep/Wait Menu") &&
                !ui->IsMenuOpen("Console") && !ui->IsMenuOpen("InventoryMenu") &&
                !ui->IsMenuOpen("MagicMenu") && !ui->IsMenuOpen("MapMenu") &&
                !ui->IsMenuOpen("Journal Menu") && !ui->IsMenuOpen("BarterMenu") &&
                !ui->IsMenuOpen("GiftMenu") && !ui->IsMenuOpen("Crafting Menu") && !ui->IsMenuOpen("Book Menu") &&
                !ui->IsMenuOpen("StatsMenu") && !ui->IsMenuOpen("MessageBoxMenu") &&
                !ui->IsMenuOpen("FavoritesMenu") && !ui->IsMenuOpen("Lockpicking Menu") &&
                !ui->IsMenuOpen("RaceSex Menu") && !ui->IsMenuOpen("Training Menu") &&
                !ui->IsMenuOpen("LevelUp Menu") && !ui->IsMenuOpen("Tutorial Menu");
            const bool realm=wolf->IsDisabled();
            Energy::Context(realm?Energy::Mode::realm:following?Energy::Mode::follow:Energy::Mode::wait);
            const auto now=NowMs(); const auto level=Bond::Read().level;
            const bool skipping=Energy::SkipActive();
            if(!skipping)Nutrition::CancelRestIfActive();
            const auto priorFood=Nutrition::Read();
            if(realm) Nutrition::Interrupt();
            else {
                auto* calendar=RE::Calendar::GetSingleton();
                Nutrition::Observe(now,calendar?calendar->GetHoursPassed():-1.0,following?Nutrition::Mode::follow:Nutrition::Mode::wait,energyEligible&&!skipping,calendar?calendar->GetTimescale():-1.0);
            }
            // Retry unavailable stock at most once per 30s; no extra timer and no scan when satisfied.
            const auto beforeFeeding=Nutrition::Read();
            bool autoFed=false;
            if(!realm&&energyEligible&&!skipping&&!FlightPreview::AwaitingNativeReceipt()&&beforeFeeding.WantsFood()&&Nutrition::AutoAttemptDue(now))autoFed=Nutrition::FeedFrom(wolf,level);
            if(!realm&&energyEligible&&!skipping){const auto notice=Nutrition::TakeNotice();
                if(notice&4)FoodNotification("Schattenwolf hat Hunger.","ShadowWolf is hungry.");
                else if(notice&2)FoodNotification("Schattenwolf: S\xC3\xA4" "ttigung bei 10 %.","ShadowWolf: Satiety at 10%.");
                else if(notice&1)FoodNotification("Schattenwolf: S\xC3\xA4" "ttigung bei 50 %.","ShadowWolf: Satiety at 50%.");
                if(autoFed)FoodNotification("Schattenwolf hat gefressen.","ShadowWolf has eaten.");
            }
            const bool hungry=Nutrition::Read().Hungry();
            if(priorFood.Hungry()!=hungry||beforeFeeding.Hungry()!=hungry){Bond::Interrupt();Energy::Interrupt("hunger_transition");SKSE::log::info("DEV hunger changed: hungry={} bond_and_regeneration_blocked={}",hungry,hungry);}
            Bond::Observe(now,following&&!realm&&energyEligible&&!skipping&&!hungry);
            Energy::Observe(now,energyEligible,Bond::Read().level,hungry);
            if(realm){Gathering::CancelOrb(); FlightPreview::Cancel(); Gathering::Interrupt(Gathering::Gate::absent);combat.Reset(); combatCadence.Reset();ResetTeleport();return MonitorSchedule::Mode::realm;}
            const bool fighting = combatCadence.Observe(now, FlightPreview::Busy(), [&]{return player->IsInCombat();});
            const auto edge = combat.Observe(fighting, following);
            // Only our actor is touched; not the player or other combatants.
            // Passive detection is requested at world initialization and summon only.
            // Preserve the existing defensive fallback; no enemy scan or extra timer.
            const auto* protectionParent=wolf->GetParentCell();
            const auto protectionCellID=protectionParent?protectionParent->GetFormID():0;
            if (protectionCellID!=protectionCell) { protectionCell=protectionCellID; protectionCadence.Reset(); }
            if (protectionCadence.Due(now, protectionEventsRegistered)) CheckWolfProtection(wolf);
            if (edge != CombatEdge::none) {
                SKSE::log::info("Phase 3.7.4 player combat {}: requested_mode={}",
                    fighting ? "entered" : "ended", following ? "follow" : "wait");
                if (wolf->Is3DLoaded()) wolf->EvaluatePackage(true, false);
            }
            if(FlightPreview::ResourceBusy()){
                auto settings=Gathering::Read().settings;settings.mask&=FlightPreview::ResourceMask();
                if(!FlightPreview::SameResourceSettings(settings))FlightPreview::Cancel("resource_settings_changed");
                else FlightPreview::Watchdog();
            }
            if (fighting) {
                Gathering::CancelOrb();
                // Combat prevents NEW launches, never cancels a committed natural flight.
                if(!FlightPreview::ResourceBusy())FlightPreview::Cancel();
                 Gathering::Interrupt(Gathering::Gate::combat); ResetTeleport(); return MonitorSchedule::Mode::combat;
            }
            if (!following) {
                // Waiting blocks collection.
                Gathering::CancelOrb(); Gathering::Interrupt(Gathering::Gate::not_following); ResetTeleport();
                if(FlightPreview::ResourceBusy())FlightPreview::Cancel("resource_waiting");
                return MonitorSchedule::Mode::waiting;
            }
            // Existing post-combat return takes priority; never move twice per tick.
            if (combat.Pending()) {
                Gathering::CancelOrb();
                if(!FlightPreview::ResourceBusy())FlightPreview::Cancel();
                Gathering::Interrupt(Gathering::Gate::context);
                ResetTeleport();
                if (ReturnAfterCombat(wolf, player)) { combat.Cancel(); teleport.Attempted(NowMs()); }
                else if (!combat.Retry()) SKSE::log::warn("Phase 3.7.4 combat return skipped: no suitable position; native follow resumes");
                return MonitorSchedule::Mode::unknown;
            }
            if (loadingObserved.exchange(false)) teleport.MarkLoading();
            AutoTeleportTick(wolf, player, fighting);
            // Gather only after the existing return/teleport logic, on stable loaded ground.
            // Do not advance scan cadence or enumerate world references while a job owns
            // the slot. A committed visual job skips the start-gate inventory sample.
            const auto* currentGatherCell=player->GetParentCell();
            const auto currentGatherCellID=currentGatherCell?currentGatherCell->GetFormID():0;
            if(!currentGatherCellID||(gatherPlayerCell&&gatherPlayerCell!=currentGatherCellID)){
                Gathering::CancelOrb();
                // An already active plant flight is checked by its main owner for a
                // continuous same-world exterior crossing. Pending commands remain cell-bound.
                if(FlightPreview::ResourceBusy()&&(!currentGatherCellID||!FlightPreview::active.load()))FlightPreview::Cancel("resource_cell_changed");
            }
            gatherPlayerCell=currentGatherCellID;
            const bool sprintBlocked=gatherSprintPause.Blocked(now,[&]{return player->IsSprinting();});
            if(!FlightPreview::ResourceBusy())FlightPreview::Watchdog();
            const bool resourceFlight=FlightPreview::ResourceBusy();
            if(!resourceFlight&&sprintBlocked){Gathering::Interrupt(Gathering::Gate::paused);return MonitorSchedule::Mode::sprinting;}
            // Active resource flights bypass the NEW-launch gates: combat,
            // hunger, energy, capacity and moving distances do not cancel them.
            // Settings/watchdog were handled above even when fighting.
            if(resourceFlight)return MonitorSchedule::Mode::collecting;
            const auto gathering=Gathering::Read();
            const auto& collection=gathering.Collection();
            if(appliedCollectionLevel!=collection.level)ConfigureCarryCapacity(wolf,collection);
            auto g=gathering.settings;
            if(!g.enabled){Gathering::Interrupt(Gathering::Gate::disabled);return MonitorSchedule::Mode::unknown;}
            const auto availableMask=FlightPreview::ResourceMask();
            g.mask&=availableMask; // No scan for unavailable creature-only settings.
            const auto b=Bond::Read().level;const auto e=Energy::Read(b);
            // One spatial sample per preliminary gate; the live scan guard below
            // deliberately rechecks the world before execution.
            const char* contextReason=nullptr;
            const bool context=[&]{
                const auto blocked=[&](const char* reason){contextReason=reason;return false;};
                if(!FlightPreview::PlayerAlive(player))return blocked("player_defeated");
                if(!haveTeleportSample)return blocked("teleport_sample_missing");
                if(!wolf->Is3DLoaded())return blocked("wolf_3d_unloaded");
                if(!player->Is3DLoaded())return blocked("player_3d_unloaded");
                if(player->IsInMidair())return blocked("player_midair");
                if(player->IsOnMount())return blocked("player_mounted");
                if(player->IsInWater())return blocked("player_in_water");
                if(wolf->IsInWater())return blocked("wolf_in_water");
                const auto area=AreaID(wolf);
                if(!area||area!=AreaID(player))return blocked("area_mismatch");
                const auto wolfPosition=wolf->GetPosition();
                if(!Finite(wolfPosition))return blocked("wolf_position_invalid");
                const auto playerPosition=player->GetPosition();
                if(!Finite(playerPosition))return blocked("player_position_invalid");
                return true;
            }();
            // Cheap global gates first: no inventory traversal or world scan while
            // hungry, energy-starved, paused, disabled or without scannable categories.
            const auto preliminary=Gathering::Check(g,true,true,false,energyEligible&&!skipping&&Gathering::MenusClear()&&Gathering::interactionRegistered,hungry,context,0,collection.capacity,e.current,e.unitCost);
            if(preliminary!=Gathering::Gate::ready){
                if(preliminary==Gathering::Gate::context&&contextReason&&Gathering::LastGate()!=Gathering::Gate::context)
                    SKSE::log::info("DEV gathering context blocked: reason={}",contextReason);
                Gathering::Interrupt(preliminary);return MonitorSchedule::Mode::unknown;
            }
            // Do not sample inventory, advance collection cadence or scan the world
            // when the common harvest/flight backend is already known to be blocked.
            if(!FlightPreview::ResourceBackendReady()){
                if(Gathering::LastGate()!=Gathering::Gate::validation_pending)SKSE::log::info("DEV gathering backend blocked: flight_enabled={} deposit_ready={} cleanup_failed={} receipt_fault={} hook_recent={} audit_available={}",FlightPreview::enabled.load(),Gathering::NativeDepositReady(),FlightPreview::cleanupFailed.load(),FlightPreview::receiptFault.load(),ProbeTrial::HookRecent(),Gathering::plantAuditAvailable.load());
                Gathering::Interrupt(Gathering::Gate::validation_pending);return MonitorSchedule::Mode::unknown;
            }
            const auto owner=wolf->GetFormID();
            auto revision=gatherWeightRevision.load();
            const auto readWeight=[&]{return CountInventory(wolf).PreciseValue();};
            double weight=gatherScanWeight.Read(now,owner,revision,false,readWeight);
            auto gate=Gathering::Check(g,true,true,false,true,false,true,weight,collection.capacity,e.current,e.unitCost);
            const auto* scanCell=wolf->GetParentCell();
            const auto* playerCell=player->GetParentCell();
            const auto scanPosition=wolf->GetPosition();
            const Gathering::ScanLocation scanLocation{owner,scanCell?scanCell->GetFormID():0,playerCell?playerCell->GetFormID():0,scanPosition.x,scanPosition.y,scanPosition.z};
            const bool collectDue=Gathering::Due(now,gate,scanLocation);
            if(collectDue&&FlightDiagnostics::Details())SKSE::log::info("DEV gathering due: scan_center=wolf available_mask={} active_mask={} weight={:.3f} capacity={} range_m={:.2f} interval_ms={} energy={:.3f} cost={:.3f} player_cell={:08X} wolf_cell={:08X}",availableMask,g.mask,weight,collection.capacity,Gathering::Range(g,collection.range),Gathering::Interval(g,collection.interval),e.current,e.unitCost,playerCell?playerCell->GetFormID():0,scanCell?scanCell->GetFormID():0);
            if(gate==Gathering::Gate::ready&&Gathering::Interval(g,collection.interval)!=0&&(collectDue||Gathering::WorldSearchDue(now))){
                // Discovery alone may reuse the bounded event-invalidated sample.
                // Collection and unavailable event registration retain fresh reads.
                revision=gatherWeightRevision.load();
                weight=gatherScanWeight.Read(now,owner,revision,Gathering::ScanWeight::RequireFresh(collectDue,weightAuditRegistered)&&!gatherScanWeight.SampledNow(now,owner,revision),readWeight);
                gate=Gathering::Check(g,true,true,false,true,false,true,weight,collection.capacity,e.current,e.unitCost);
                if(gate!=Gathering::Gate::ready){if(collectDue)SKSE::log::info("DEV gathering due aborted: reason={} weight={:.3f}",Gathering::GateName(gate),weight);Gathering::Interrupt(gate);return MonitorSchedule::Mode::unknown;}
                if(!FlightPreview::PlayerAlive(player)){FlightPreview::Cancel("resource_player_defeated");Gathering::Interrupt(Gathering::Gate::context);return MonitorSchedule::Mode::unknown;}
                if(player->IsInCombat()){Gathering::CancelOrb();Gathering::Interrupt(Gathering::Gate::combat);return MonitorSchedule::Mode::unknown;}
                bool searchedWorld=false;
                FlightPreview::ObstacleBudget obstacleBudget;
                const auto scanResult=Gathering::ScanNatural(wolf,player,[&]{
                    Gathering::LiveGatherContext live;
                    const auto freshGather=Gathering::Read();
                    live.settings=freshGather.settings;live.settings.mask&=availableMask;
                    live.capacity=freshGather.Collection().capacity;
                    live.baseRange=freshGather.Collection().range;
                    const auto freshEnergy=Energy::Read(Bond::Read().level);
                    live.energy=freshEnergy.current;live.unitCost=freshEnergy.unitCost;
                    const bool present=worldReady&&ResolveForTick()==wolf&&RE::PlayerCharacter::GetSingleton()==player&&
                        !wolf->IsDisabled()&&!wolf->IsDead(false)&&wolf->Is3DLoaded()&&player->Is3DLoaded()&&!player->IsDead();
                    if(!present){live.gate=Gathering::Gate::absent;return live;}
                    const auto* freshWait=WaitMode();
                    live.area=AreaID(wolf);
                    const bool stable=[&]{
                        if(!haveTeleportSample||loadingObserved.load()||combat.Pending()||!live.area||live.area!=AreaID(player)||
                            live.area!=previousWolfArea||live.area!=previousPlayerArea)return false;
                        const auto wolfPosition=wolf->GetPosition();
                        if(!Finite(wolfPosition))return false;
                        const auto playerPosition=player->GetPosition();
                        return Finite(playerPosition)&&!player->IsInMidair()&&!player->IsOnMount()&&
                            !player->IsInWater()&&!wolf->IsInWater();
                    }();
                    const bool eligible=!player->IsSprinting()&&GameplayReady(player)&&Gathering::MenusClear()&&Gathering::interactionRegistered&&!Energy::SkipActive();
                    // This pass is read-only and synchronous. Reuse its pre-scan
                    // sample unless a wolf inventory event invalidated it.
                    live.weight=gatherScanWeight.Read(now,owner,gatherWeightRevision.load(),false,readWeight);
                    live.gate=Gathering::Check(live.settings,present,freshWait&&freshWait->value==0.0f,
                        player->IsInCombat()||wolf->IsInCombat(),eligible,Nutrition::Read().Hungry(),stable,
                        live.weight,live.capacity,live.energy,live.unitCost);
                    return live;
                },searchedWorld,collectDue,[&](const Gathering::OrbLaunchTicket& ticket,const Gathering::LiveGatherContext& live,Gathering::SourceKind kind,
                    std::span<const Gathering::Candidate> remaining){
                    return FlightPreview::TryResource(wolf,player,ticket,live,kind,obstacleBudget,remaining);
                },availableMask);
                if(searchedWorld)Gathering::ReportScan(scanResult,scanLocation);
                if(collectDue&&scanResult==Gathering::ScanOutcome::search_deferred)Gathering::DeferWorldSearch(now);
                if(collectDue&&(scanResult==Gathering::ScanOutcome::incomplete||scanResult==Gathering::ScanOutcome::search_deferred||FlightDiagnostics::Details()))SKSE::log::info("DEV gathering due complete: searched_world={} outcome={}",searchedWorld,
                    scanResult==Gathering::ScanOutcome::candidate?"candidate":scanResult==Gathering::ScanOutcome::empty?"empty":
                    scanResult==Gathering::ScanOutcome::search_deferred?"search_deferred":"incomplete");
            }
            return FlightPreview::Busy()?MonitorSchedule::Mode::collecting:MonitorSchedule::Mode::following;
        }
    }
    void InstallWeightLimit() {
        Gathering::InstallNativeDepositGuard();
        Gathering::InstallYieldReplay();
        if (weightHookInstalled) return;
        // First test profile only. Other runtime layouts need validation before enabling.
        const auto version = REL::Module::get().version();
        if (version != REL::Version{1, 5, 97, 0}) {
            SKSE::log::warn("Phase 4.2c deposit hook disabled: runtime {} not yet verified", version);
            return;
        }
        REL::Relocation<std::uintptr_t> table{RE::VTABLE_PlayerCharacter[0]};
        constexpr std::size_t slot = 0x56; // TESObjectREFR/Actor::RemoveItem, flat SE
        const auto address = table.address() + slot * sizeof(std::uintptr_t);
        const auto old = *reinterpret_cast<const std::uintptr_t*>(address);
        if (!old || old == reinterpret_cast<std::uintptr_t>(&GuardPlayerRemoveItem)) {
            SKSE::log::error("Phase 4.2c deposit hook not installed: invalid previous entry");
            return;
        }
        // Preserve the existing hook chain (including any earlier plugin hook).
        previousRemoveItem = reinterpret_cast<RemoveItemABI>(old);
        const auto replaced = table.write_vfunc(slot, reinterpret_cast<std::uintptr_t>(&GuardPlayerRemoveItem));
        previousRemoveItem = reinterpret_cast<RemoveItemABI>(replaced);
        weightHookInstalled = true;
        SKSE::log::info("Phase 4.2c experimental deposit hook installed: player vtable 0x56; previous={:X}", replaced);
    }
    void BeforeSave(){FlightPreview::BeforeSave();}
    void NotifyLoadingScreen() noexcept {
        loadingObserved.store(true);
        FlightPreview::Loading();
    }
    State ReadState() {
        auto* wolf = worldReady ? Resolve() : nullptr;
        const auto* wait = wolf ? WaitMode() : nullptr;
        const auto presence = !wolf || !wait ? State::unknown :
            wolf->IsDisabled() ? State::realm : wait->value == 1.0f ? State::waiting : State::present;
        if (behavior.Observe(presence)) {
            SKSE::log::info("Phase 3.7.4 companion mode observed: {} (intent, not proof of movement)",
                ModeName(behavior.GetMode()));
        }
        // Optional read-only diagnostics, including two asynchronous VM queries.
        // Actual protection and presence tracking are independent of log mode.
        if (FlightDiagnostics::Details() && IsPresent(presence) && wolf->Is3DLoaded()) {
            auto* data = RE::TESDataHandler::GetSingleton();
            auto* expected = data ? data->LookupForm<RE::TESPackage>(0x803, "ShadowWolf.esp") : nullptr;
            const auto* current = wolf->GetCurrentPackage();
            auto* hold = data ? data->LookupForm<RE::BGSListForm>(0xA6853, "Skyrim.esm") : nullptr;
            auto* player = RE::PlayerCharacter::GetSingleton();
            const bool combatHold = player && player->IsInCombat();
            const bool selected = presence == State::waiting || combatHold ? hold && current && hold->HasForm(current) : expected && current == expected;
            SKSE::log::info("Phase 3.7.4 package check: mode={} current={:08X} selected={}",
                ModeName(behavior.GetMode()), current ? current->GetFormID() : RE::FormID{0}, selected);
            // Diagnostics only on UI open, not on every combat monitor tick.
            // These are read-only, asynchronous VM queries at existing UI state reads.
            // No detection dispatch from the periodic combat monitor.
            RequestDetection(wolf, "CanActorBeDetected", true);
            RequestDetection(wolf, "CanActorDetect", true);
            SKSE::log::info("Phase 3.7.6 teammate status: ref={:08X} player_teammate={}",
                wolf->GetFormID(), wolf->IsPlayerTeammate());
            const auto* values = wolf->AsActorValueOwner();
            SKSE::log::info("Phase 3.7.4d protection: ghost={} essential={} ai_enabled={} wolf_combat={} attacking={} hp={:.1f} base_hp={:.1f}",
                wolf->IsGhost(), wolf->IsEssential(), wolf->IsAIEnabled(), wolf->IsInCombat(), wolf->IsAttacking(),
                values ? values->GetActorValue(RE::ActorValue::kHealth) : -1.0f,
                values ? values->GetBaseActorValue(RE::ActorValue::kHealth) : -1.0f);
            if (player && player->GetParentCell() == wolf->GetParentCell()) {
                SKSE::log::info("Phase 3.7.4 distance at UI open: {:.1f} units (target follow 210-700)",
                    player->GetPosition().GetDistance(wolf->GetPosition()));
            }
        }
        return presence;
    }
    InventorySnapshot ReadInventory() {
        auto* wolf = worldReady ? Resolve() : nullptr;
        if (!wolf || wolf->IsDead(false)) return {};
        InventorySnapshot result;
        result.capacity = static_cast<float>(Gathering::Read().Collection().capacity); // Our design value, never an equipment modifier.
        // Count actual inventory forms rather than the engine's cached/adjusted
        // weight; includes equipped items and stack quantities. No item mutation.
        const bool details = FlightDiagnostics::Details();
        std::size_t forms = 0;
        result.weight = CountInventory(wolf, details ? &forms : nullptr).Value();
        if(details) {
            const auto* values = wolf->AsActorValueOwner();
            const float engineCapacity = values ? values->GetActorValue(RE::ActorValue::kCarryWeight) : -1.0f;
            SKSE::log::info("Phase 4.2a inventory snapshot: weight={:.2f} capacity={:.2f} engine_capacity={:.2f} forms={} disabled={}",
                result.weight, result.capacity, engineCapacity, forms, wolf->IsDisabled());
        }
        return result;
    }
    FoodStock ReadFoodStock(){auto s=Nutrition::ReadStock(worldReady?ResolveForTick():nullptr);return {s.items,s.points};}
    // UI callbacks may run off the game thread. Use the existing epoch-checked queue.
    void WakeForEnergySettings() noexcept {
        if constexpr (MonitorSchedule::wakeEventsEnabled) ReactivateMonitor();
    }
    void OnWorldReady(bool ready) {
        FlightPreview::Reset();
        appliedCollectionLevel=0;
        weightLimitRef.store(0);
        protectionRef.store(0);
        gatherScanWeight.Reset();
        StopMonitor();
        ResetDialogueHandoff();
        Gathering::ResetInteractions();
        worldReady = false;
        behavior.Reset();
        if (!ready) {
            SKSE::log::info("Phase 3.7.4 companion world state cleared");
            return;
        }
        // This prototype does not persist wait across save loads. Reset the private
        // switch only after a validated world has loaded; no other actor is touched.
        auto* wait = WaitMode();
        if (!wait) return;
        wait->value = 0.0f;
        worldReady = true;
        // Apply to our persistent reference after each new/load event, even when
        // disabled, so the first summon can already benefit from the suppression.
        if (auto* wolf = Resolve()) {
            if (!RequestPassiveProtection(wolf)) {
                SKSE::log::warn("Phase 3.7.4d passive protection request incomplete; check Papyrus Extender");
            }
            protectionRef.store(wolf->GetFormID());
            RegisterWolfCombatEvents();
            CheckWolfProtection(wolf);
            RequestNonTeammate(wolf);
            ConfigureCarryCapacity(wolf,Gathering::Read().Collection());
            ConfigureDialogue(wolf);
            ConfigureWeightAudit(wolf);
        }
        RegisterEnergyRestEvents();
        Gathering::RegisterInteractions();
        const auto state = ReadState();
        Energy::Context(state==State::realm?Energy::Mode::realm:state==State::waiting?Energy::Mode::wait:state==State::present?Energy::Mode::follow:Energy::Mode::unavailable);
        FlightPreview::Configure();
        if (state!=State::unknown) StartMonitor();
        SKSE::log::info("Phase 3.7.4 independent companion state initialized: {}",
            ModeName(behavior.GetMode()));
        if (state == State::unknown) {
            SKSE::log::warn("Companion presence unavailable; will recheck on next state read");
        }
    }
    void LoadFoodDefinitions(){
        Gathering::LoadNaturalDLC();
        std::wstring exe(32768,L'\0');const auto n=GetModuleFileNameW(nullptr,exe.data(),static_cast<DWORD>(exe.size()));
        if(!n||n>=exe.size()){SKSE::log::warn("Food definition directory unavailable");return;}exe.resize(n);
        const auto directory=std::filesystem::path(exe).parent_path()/L"Data"/L"SKSE"/L"Plugins"/L"ShadowWolf";
        Nutrition::LoadDefinitions(directory/L"Food");
        Gathering::LoadRules(directory/L"GatherExclusions");
    }
    void FoodNotification(const char* de,const char* en){
        auto* setting=RE::GetINISetting("sLanguage:General");const bool german=setting&&setting->GetType()==RE::Setting::Type::kString&&setting->GetString()&&(_stricmp(setting->GetString(),"GERMAN")==0||_stricmp(setting->GetString(),"de")==0);
        auto* vm=RE::BSScript::Internal::VirtualMachine::GetSingleton();if(!vm)return;RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> callback;
        const bool ok=vm->DispatchStaticCall(RE::BSFixedString("Debug"),RE::BSFixedString("Notification"),RE::MakeFunctionArguments(RE::BSFixedString(german?de:en)),callback);
        SKSE::log::info("DEV nutrition notification: accepted={} message={}",ok,en);
    }
    void Execute(Command command) {
        if (command == Command::none) return;
        if (!worldReady) {
            SKSE::log::warn("Companion command cancelled: world not ready");
            return;
        }
        auto* ui = RE::UI::GetSingleton();
        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!ui || !player || ui->GameIsPaused() || ui->IsMenuOpen("Main Menu") ||
            ui->IsMenuOpen("Loading Menu") || ui->IsMenuOpen("TweenMenu") || player->IsDead()) {
            SKSE::log::warn("Companion command cancelled: gameplay not ready");
            return;
        }
        auto* wolf = Resolve();
        if (!wolf) { SKSE::log::warn("Companion command cancelled: invalid wolf"); return; }
        auto* wait = WaitMode();
        if (!wait) return;
        if (command == Command::follow || command == Command::wait) {
            if (wolf->IsDisabled() || wolf->IsDead(false)) return;
            // No movement/teleport or global AI toggle. The engine selects an AI package.
            const auto target = command == Command::wait ? 1.0f : 0.0f;
            if (wait->value == target) return;
            Bond::Interrupt();
            Nutrition::Interrupt();
            Energy::Context(target==1.0f?Energy::Mode::wait:Energy::Mode::follow);
            wait->value = target;
            ResetTeleport();
            if (target == 1.0f) {Gathering::CancelOrb(); FlightPreview::Cancel();combat.Cancel();}
            StartMonitor();
            behavior.Observe(target == 1.0f ? State::waiting : State::present);
            if (wolf->Is3DLoaded()) wolf->EvaluatePackage(true, false);
            SKSE::log::info("Phase 3.7.4 mode requested: {} loaded={}", CommandName(command), wolf->Is3DLoaded());
            return;
        }
        if (command == Command::dismiss) {
            if (wolf->IsDisabled()) return;
            StopMonitor();
            wolf->Disable();
            Energy::Context(wolf->IsDisabled()?Energy::Mode::realm:Energy::Mode::follow);
            StartMonitor();
            SKSE::log::info("Dismiss requested, disabled={}", wolf->IsDisabled());
            return;
        }
        if (!wolf->IsDisabled() || wolf->IsDead(false)) return;
        auto* cell = player->GetParentCell();
        if (!cell || !player->Is3DLoaded() || player->IsInMidair() || player->IsOnMount() ||
            player->IsInWater() || !Finite(player->GetPosition())) {
            SKSE::log::warn("Summon cancelled: unsuitable player position"); return;
        }
        // Conservative prototype: choose a nearby vertex of the player's current cell.
        // A vertex alone does not guarantee clearance; only use in a safe test area.
        const auto pos = player->FindNearestVertex(100.0f);
        const auto origin = player->GetPosition();
        if (!pos || !Finite(*pos) || origin.GetDistance(*pos) > 300.0f ||
            std::abs(pos->z - origin.z) > 60.0f) {
            SKSE::log::warn("Summon cancelled: no suitable nearby navmesh vertex"); return;
        }
        // Reject new summons if the required public API cannot accept both requests.
        // A successful dispatch is asynchronous, so the UI diagnostics verify later.
        if (!RequestPassiveProtection(wolf)) {
            SKSE::log::error("Summon cancelled: passive detection requests unavailable");
            return;
        }
        wolf->MoveTo(player);
        if (wolf->GetParentCell() != cell || !wolf->IsDisabled()) {
            SKSE::log::warn("Summon cancelled: move not confirmed or unexpected enable state"); return;
        }
        wolf->SetPosition(*pos, false);
        if (!Finite(wolf->GetPosition()) || wolf->GetPosition().GetDistance(*pos) > 10.0f) {
            SKSE::log::warn("Summon cancelled: position not confirmed"); return;
        }
        // Never create a new actor, reset inventory, or delete the existing reference.
        wait->value = 0.0f; // Every actual summon starts in follow mode.
        wolf->Enable(false);
        CheckWolfProtection(wolf);
        Bond::Interrupt();
        Nutrition::Interrupt();
        Energy::Context(wolf->IsDisabled()?Energy::Mode::realm:Energy::Mode::follow);
        StartMonitor();
        if constexpr (MonitorSchedule::wakeEventsEnabled) ReactivateMonitor();
        SKSE::log::info("Summon requested, disabled={}, ref={:08X}", wolf->IsDisabled(), wolf->GetFormID());
    }
}
