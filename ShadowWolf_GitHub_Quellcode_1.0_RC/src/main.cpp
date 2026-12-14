// SPDX-License-Identifier: GPL-3.0-or-later
// ShadowWolf | Project lead: Razenka | AI-assisted development
#include <RE/Skyrim.h>
#include <SKSE/SKSE.h>
#include <spdlog/spdlog.h>
#include "ShadowWolfUI.h"
#include "ShadowWolfLog.h"
#include "ShadowWolfCompanion.h"
#include "ShadowWolfBondRuntime.h"
#include "ShadowWolfUpdateDiagnostic.h"
#include "ShadowWolfEnvironmentLog.h"
#include "ShadowWolfMovementSite.h"

namespace ShadowWolf::ProbeTrial { bool HookRecent() noexcept {return UpdateDiagnostic::HookRecent();} bool CheckHook() noexcept {return UpdateDiagnostic::CheckPublishedSlot();} }

namespace ShadowWolf
{
    namespace Forms
    {
        constexpr auto kPlugin = "ShadowWolf.esp";
        constexpr RE::FormID kNPC = 0x800;
        constexpr RE::FormID kCell = 0x801;
        constexpr RE::FormID kWolf = 0x802;
        constexpr RE::FormID kFollowPackage = 0x803;
        constexpr RE::FormID kWaitMode = 0x804;

        // Read-only validation. No pointers retained across save loads.
        bool ValidateImpl(bool reportSuccess)
        {
            auto* data = RE::TESDataHandler::GetSingleton();
            if (!data || (!data->LookupLoadedModByName(kPlugin) &&
                          !data->LookupLoadedLightModByName(kPlugin))) {
                SKSE::log::error("ShadowWolf ESP unavailable; companion commands unavailable");
                return false;
            }
            auto* npc = data->LookupForm<RE::TESNPC>(kNPC, kPlugin);
            auto* cell = data->LookupForm<RE::TESObjectCELL>(kCell, kPlugin);
            auto* wolf = data->LookupForm<RE::Actor>(kWolf, kPlugin);
            auto* follow = data->LookupForm<RE::TESPackage>(kFollowPackage, kPlugin);
            auto* wait = data->LookupForm<RE::TESGlobal>(kWaitMode, kPlugin);
            auto* hold = data->LookupForm<RE::BGSListForm>(0xA6853, "Skyrim.esm");
            if (!npc || !cell || !wolf || !follow || !wait || !hold) {
                SKSE::log::error("ESP form validation failed: NPC={}, cell={}, actor={}, follow package={}, wait global={}, hold list={}",
                    npc != nullptr, cell != nullptr, wolf != nullptr, follow != nullptr, wait != nullptr, hold != nullptr);
                return false;
            }
            if (wolf->GetBaseObject() != npc) {
                SKSE::log::error("Wolf reference has unexpected base NPC");
                return false;
            }
            if(reportSuccess)SKSE::log::info("ESP validated: NPC={:08X}, cell={:08X}, wolf={:08X}, follow={:08X}, wait={:08X}",
                npc->GetFormID(), cell->GetFormID(), wolf->GetFormID(), follow->GetFormID(), wait->GetFormID());
            return true;
        }
        bool Validate(){return ValidateImpl(FlightDiagnostics::Details());}
    }

    // Observe lifecycle events and manage the independent UI.
    void OnMessage(SKSE::MessagingInterface::Message* message)
    {
        if (!message) {
            return;
        }
        using Messaging = SKSE::MessagingInterface;
        switch (message->type) {
        case Messaging::kDataLoaded:
            SKSE::log::info("Data loaded");
            Forms::ValidateImpl(true);
            EnvironmentLog::Startup(RE::TESDataHandler::GetSingleton(),REL::Module::get().version());
            Companion::InstallWeightLimit();
            Companion::LoadFoodDefinitions();
            UpdateDiagnostic::Install();
            MovementSite::Install();
            break;
        case Messaging::kNewGame: {
            SKSE::log::info("New game event received");
            MovementSite::WorldReady(false);
            UpdateDiagnostic::SetPhase(UpdateObservation::Phase::loading);
            Bond::Reset();
            const bool ready = Forms::ValidateImpl(true);
            Companion::OnWorldReady(ready);
            UI::OnWorldReady(ready);
            UpdateDiagnostic::SetPhase(ready?UpdateObservation::Phase::ready:UpdateObservation::Phase::unavailable);
            MovementSite::WorldReady(ready);
            break;
        }
        case Messaging::kPreLoadGame:
            SKSE::log::info("Pre-load game event received");
            MovementSite::WorldReady(false);
            UpdateDiagnostic::SetPhase(UpdateObservation::Phase::loading);
            UI::OnWorldReady(false);
            Companion::OnWorldReady(false);
            Bond::Reset();
            break;
        case Messaging::kPostLoadGame: {
            SKSE::log::info("Post-load game event received");
            const bool ready = message->data != nullptr && Forms::ValidateImpl(true);
            Companion::OnWorldReady(ready);
            UI::OnWorldReady(ready);
            UpdateDiagnostic::SetPhase(ready?UpdateObservation::Phase::ready:UpdateObservation::Phase::unavailable);
            MovementSite::WorldReady(ready);
            break;
        }
        case Messaging::kSaveGame:
            SKSE::log::info("Save game event received");
            Companion::BeforeSave();
            UpdateDiagnostic::Report();
            break;
        default:
            break;
        }
    }
}

SKSE_PLUGIN_LOAD(const SKSE::LoadInterface* skse)
{
    if (!skse || skse->IsEditor()) {
        return false;
    }

    SKSE::InitInfo options{};
    options.log = false; // Own bounded single-file sink; no second CommonLib file sink.
    SKSE::Init(skse, options);
    if (!ShadowWolf::Logging::Init()) SKSE::log::error("ShadowWolf bounded log unavailable; file logging disabled");
    const auto version=SKSE::GetSKSEVersion();
    SKSE::log::info("ShadowWolf | Phase 9m OPT09c13 | release cleanup 1; fixed 25 MB session log; UI asset build 8.4xi43 (expected) | version {}", SKSE::GetPluginVersion());
    SKSE::log::info("Runtime {} | SKSE {}.{}.{} (packed={:08X}) release={}", skse->RuntimeVersion(),version>>24,(version>>16)&255,(version>>4)&4095,version,SKSE::GetReleaseIndex());
    SKSE::log::info("Logging: standard or extended; maximum 25000000 bytes; single ShadowWolf.log; stop when full");
    SKSE::log::info("Save formats: BOND={} ENRG={} FOOD={} GATH={}",ShadowWolf::Bond::kVersion,ShadowWolf::Energy::kVersion,ShadowWolf::Nutrition::kVersion,ShadowWolf::Gathering::kVersion);
    SKSE::log::info("Dependencies: Address Library file presence reported after data load; CommonLibSSE-NG target API revision 94faaed0c60eddd8347767f2d4d29a97c93bde8c; actual external build revision not verified; Magelight version reported on UI registration; UI protocol=1");

    if (!ShadowWolf::Bond::Register()) return false;
    const auto* messaging = SKSE::GetMessagingInterface();
    if (!messaging || !messaging->RegisterListener(ShadowWolf::OnMessage)) {
        SKSE::log::error("Messaging registration failed");
        return false;
    }
    SKSE::log::info("Messaging listener registered");
    SKSE::log::info("Initialization complete; native follow/hold and combat return prototype; companion commands after UI close");
    return true;
}
