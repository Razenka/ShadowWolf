// SPDX-License-Identifier: GPL-3.0-or-later
// Own adapter, project lead Razenka; AI-assisted development.
#include <RE/Skyrim.h>
#include <SKSE/SKSE.h>
#include "ShadowWolfUI.h"
#include "ShadowWolfFlightDiagnostics.h"
#include "ShadowWolfLog.h"
#include "ShadowWolfCompatibilityLog.h"
#include "ShadowWolfCompanion.h"
#include "ShadowWolfBondRuntime.h"
#include <mutex>
#include <chrono>
#include <cstdint>
#include <thread>
#include "MagelightUI_API.h"  // Official SDK header, supplied separately by its author.
#include <atomic>
#include <cstring>
#include <charconv>
#include <filesystem>
#include <string>
#include <exception>
#include <string_view>
#include <RE/M/Misc.h>
#include <RE/M/MenuOpenCloseEvent.h>
#include <RE/S/Setting.h>

namespace ShadowWolf::Forms { bool Validate(); }
namespace ShadowWolf::Companion { void WakeForEnergySettings() noexcept; }
namespace ShadowWolf::UI {
    namespace {
        namespace ML = MAGELIGHT_API;
        constexpr auto kMinHost = 11100u;
        const ML::MagelightApi4* api = nullptr;
        ML::ModId mod = 0;
        // Publish immutable API/mod to the JS callback via view's release/acquire.
        std::atomic<ML::ViewId> view{0};
        std::atomic_bool active{false};
        std::atomic_bool worldReady{false};
        std::atomic_bool opening{false};
        bool domReady = false;
        std::atomic_bool failed{false};
        // Observe TweenMenu's lifetime instead of trying to enter while it is closing.
        // Menu and ModEvent callbacks need not share a thread.
        std::mutex tweenMutex;
        bool tweenOpen = false;
        bool tweenPending = false;
        // Protect shared command state; no host API calls while holding this mutex.
        std::mutex commandMutex;
        Companion::State observed = Companion::State::unknown;
        Companion::State desired = Companion::State::unknown;
        bool explicitClose = false;
        // A release of UI mode does not imply the pausing engine menu is closed.
        // Menu callbacks can be on a different thread; protect the handoff.
        bool focusOpen = false;
        Companion::Command deferredCommand = Companion::Command::none;
        bool deferredQueued = false;
        std::uint64_t commandTicket = 0;
        std::chrono::steady_clock::time_point deferredDeadline{};
        void CancelDeferredLocked() {
            deferredCommand = Companion::Command::none;
            deferredQueued = false;
            ++commandTicket;
        }
        void CancelDeferred() {
            std::lock_guard lock(commandMutex);
            CancelDeferredLocked();
        }
        void ResetCommands() {
            std::lock_guard lock(commandMutex);
            observed = desired = Companion::State::unknown;
            explicitClose = false;
            CancelDeferredLocked();
        }

        bool Check(ML::Result result, const char* operation) {
            if (result == ML::Result::Ok) return true;
            SKSE::log::warn("Magelight {} failed: result {}", operation, static_cast<int>(result));
            return false;
        }
        void RunDeferred(std::uint64_t ticket) {
            // SKSE task: game thread only. No engine work in the menu callback.
            auto command = Companion::Command::none;
            bool expired = false;
            {
                std::lock_guard lock(commandMutex);
                if (ticket != commandTicket || !deferredQueued) return;
                command = deferredCommand;
                expired = std::chrono::steady_clock::now() > deferredDeadline;
                CancelDeferredLocked();
            }
            if (command == Companion::Command::none) return;
            if (expired || !worldReady || failed || active.load() || opening.load() ||
                !api || api->IsUIModeActive()) {
                SKSE::log::warn("Fix03 companion handoff cancelled: stale or UI/world state changed");
                return;
            }
            auto* gameUI = RE::UI::GetSingleton();
            const bool focus = gameUI && gameUI->IsMenuOpen("MagelightFocus");
            const bool paused = gameUI && gameUI->GameIsPaused();
            const bool main = gameUI && gameUI->IsMenuOpen("Main Menu");
            const bool loading = gameUI && gameUI->IsMenuOpen("Loading Menu");
            const bool tween = gameUI && gameUI->IsMenuOpen("TweenMenu");
            SKSE::log::info("Fix03 companion handoff: command={} ui={} focus={} paused={} main={} loading={} tween={}",
                Companion::CommandName(command),
                gameUI != nullptr, focus, paused, main, loading, tween);
            if (!gameUI || focus || paused || main || loading || tween) {
                SKSE::log::warn("Fix03 companion handoff cancelled: gameplay still not ready");
                return;
            }
            Companion::Execute(command); // retains all existing companion safety checks
        }
        void QueueDeferred() {
            std::uint64_t ticket = 0;
            {
                std::lock_guard lock(commandMutex);
                if (focusOpen || deferredQueued || deferredCommand == Companion::Command::none) return;
                if (std::chrono::steady_clock::now() > deferredDeadline) {
                    CancelDeferredLocked();
                    SKSE::log::warn("Fix03 companion handoff expired before focus close");
                    return;
                }
                deferredQueued = true;
                ticket = commandTicket;
            }
            // The public SDK warns against posting SKSE tasks from engine-menu
            // callbacks. A short-lived worker posts exactly one task, with no RE
            // access, polling, sleeps, or waits on the game thread.
            try {
                std::thread([ticket] {
                    try {
                        auto* tasks = SKSE::GetTaskInterface();
                        if (!tasks) {
                            SKSE::log::warn("Fix03 companion handoff: SKSE task interface unavailable");
                            std::lock_guard lock(commandMutex);
                            if (ticket == commandTicket) CancelDeferredLocked();
                            return;
                        }
                        tasks->AddTask([ticket] { RunDeferred(ticket); });
                    } catch (const std::exception& e) {
                        SKSE::log::error("Fix03 companion task post failed: {}", e.what());
                        std::lock_guard lock(commandMutex);
                        if (ticket == commandTicket) CancelDeferredLocked();
                    }
                }).detach();
            } catch (const std::exception& e) {
                SKSE::log::error("Fix03 companion worker start failed: {}", e.what());
                std::lock_guard lock(commandMutex);
                if (ticket == commandTicket) CancelDeferredLocked();
            }
        }
        void ArmDeferred(Companion::Command command) {
            if (command == Companion::Command::none) return;
            bool waiting = false;
            {
                std::lock_guard lock(commandMutex);
                CancelDeferredLocked();
                deferredCommand = command;
                deferredDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
                waiting = focusOpen;
            }
            SKSE::log::info("Fix03 companion command accepted: {}; waiting for focus close={}",
                Companion::CommandName(command), waiting);
            QueueDeferred();
        }
        std::string PagePath() {
            std::wstring exe(32768, L'\0');
            const auto length = GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size()));
            if (!length || length >= exe.size()) return {};
            exe.resize(length);
            auto path = std::filesystem::path(exe).parent_path() / L"Data" / L"Magelight" /
                L"ShadowWolf" / L"views" / L"panel" / L"index.html";
            std::error_code ec;
            if (!std::filesystem::is_regular_file(path, ec)) return {};
            const auto text = path.u8string();
            return {reinterpret_cast<const char*>(text.data()), text.size()};
        }
        const char* Language() {
            auto* setting = RE::GetINISetting("sLanguage:General");
            if (setting && setting->GetType() == RE::Setting::Type::kString) {
                const auto* name = setting->GetString();
                if (name && (_stricmp(name, "GERMAN") == 0 || _stricmp(name, "de") == 0)) return "de";
            }
            return "en";
        }
        // State reading and host events run on the game thread. The close and
        // external open callbacks use only atomic state and the host API.
        bool Owns(ML::ViewId id) {
            return api && id && api->GetUIModeOwner() == mod && api->GetUIModeView() == id;
        }
        void Close() {
            {
                std::lock_guard lock(tweenMutex);
                tweenPending = false;
            }
            ResetCommands();
            const auto id = view.load();
            active.store(false);
            opening = false;
            if (!id || !api) return;
            api->CancelUIModeRequest(mod); // may legitimately return Denied
            if (Owns(id) && !Check(api->ReleaseUIMode(mod), "release")) {
                active.store(true); // keep close available instead of hiding a focused page
                return;
            }
            api->ShowView(id, false);
        }
        void SendState() {
            const auto id = view.load();
            if (!active.load() || !domReady || !Owns(id)) return;
            if (!worldReady || !Forms::Validate()) { Close(); return; }
            const auto actual = Companion::ReadState();
            {
                std::lock_guard lock(commandMutex);
                if (observed == Companion::State::unknown) observed = desired = actual;
            }
            const char* state = actual == Companion::State::realm ? "realm" :
                actual == Companion::State::present ? "follow" :
                actual == Companion::State::waiting ? "wait" : "unknown";
            const auto inventory = Companion::ReadInventory();
            const auto weight = inventory.weight < 0.0f ? std::string("null") : std::to_string(inventory.weight);
            const auto capacity = inventory.capacity < 0.0f ? std::string("null") : std::to_string(inventory.capacity);
            Bond::Interrupt();
            const auto bond = Bond::Read();
            Energy::Interrupt("overview");
            auto energy=Energy::Read(bond.level);
            Nutrition::Interrupt(); const auto food=Nutrition::Read(); const auto stock=Companion::ReadFoodStock();
            if(food.Hungry())energy.modeRate=0;
            if(FlightDiagnostics::Details())SKSE::log::info("DEV nutrition overview: satiety={:.6f} hungry={} daily_np={:.4f} auto={} stock_items={} stock_np={} manual_feeds={} auto_feeds={} np={} hunger_ended={}",food.satiety,food.Hungry(),Nutrition::Need(bond.level),food.automatic,stock.items,stock.points,food.manualFeeds,food.autoFeeds,food.points,food.hungerEnded);
            if(FlightDiagnostics::Details())SKSE::log::info("DEV overview: mode={} bond_level={} xp={} active_ms={} energy={:.3f}/{:.3f} base_regen={:.6f} nominal_regen={:.6f} unit_cost={:.6f} settings={}/{}/{}",state,bond.level,bond.xp,bond.milliseconds,energy.current,energy.maximum,energy.baseRate,energy.modeRate,energy.unitCost,energy.settings.capacity,energy.settings.regeneration,energy.settings.consumption);
            Gathering::Interrupt(); const auto gather=Gathering::Read();
            if(FlightDiagnostics::Details())SKSE::log::info("DEV gathering overview: enabled={} total={} range={} interval_ms={}",gather.settings.enabled,gather.Total(),Gathering::Range(gather.settings,gather.Collection().range),Gathering::Interval(gather.settings,gather.Collection().interval));
            const auto initialPage="overview";
            const auto json = std::string("{\"version\":1,\"page\":\"") + initialPage + "\",\"language\":\"" + Language() +
                "\",\"state\":{\"status\":\"" + state + "\",\"inventoryWeight\":" + weight +
                ",\"carryCapacity\":" + capacity +
                ",\"verboseFlight\":" + (FlightDiagnostics::Verbose()?"true":"false") +
                ",\"bondLevel\":" + std::to_string(bond.level) +
                ",\"bondXP\":" + std::to_string(bond.xp) +
                ",\"bondCapacityBonus\":" + std::to_string(900.0*Energy::Progress(bond.level)) +
                ",\"bondRegenBonus\":" + std::to_string(150.0*Energy::Progress(bond.level)) +
                ",\"bondCostReduction\":" + std::to_string(45.0*Energy::Progress(bond.level)) +
                ",\"bondLevelXP\":" + std::to_string(bond.levelXP) +
                ",\"bondNextXP\":" + std::to_string(bond.nextXP) +
                ",\"bondActiveSeconds\":" + std::to_string(bond.milliseconds / 1000) + "," + Energy::Json(energy) + "," + Gathering::Json() + ",\"satiety\":" + std::to_string(food.satiety) + ",\"foodDailyNP\":" + std::to_string(Nutrition::Need(bond.level)) + ",\"foodStockNP\":" + std::to_string(stock.points) + ",\"foodStockItems\":" + std::to_string(stock.items) + ",\"foodAuto\":" + (food.automatic?"true":"false") + ",\"foodAutoThreshold\":" + std::to_string(food.autoThreshold) + ",\"foodHungry\":" + (food.Hungry()?"true":"false") + ",\"foodAutoFeeds\":" + std::to_string(food.autoFeeds) + ",\"foodPoints\":" + std::to_string(food.points) + ",\"foodHungerEnded\":" + std::to_string(food.hungerEnded) + "}}";
            api->InteropCall(id, "swOpen", json.c_str());
        }
        void OnJS(ML::ViewId id, const char* arg, void*) {
            // Page thread: fixed commands only; no RE objects or SKSE task queue.
            if (id != view.load(std::memory_order_acquire) || !id || !arg || !Owns(id)) return;
            const std::string_view raw(arg);
            if(const auto setting=FlightDiagnostics::Parse(raw);setting.has_value()){
                const bool enabled=*setting;
                {std::lock_guard lock(commandMutex);if(!worldReady||failed||!active.load()||explicitClose||observed==Companion::State::unknown)return;
                }
                if(!Logging::SetExtended(enabled)){api->InteropCall(id,"swFlightDiagnostics",FlightDiagnostics::Verbose()?"true":"false");return;}
                CompatibilityLog::Request(enabled);
                SKSE::log::info("Logging mode: extended={} (current Skyrim session)",enabled);
                api->InteropCall(id,"swFlightDiagnostics",enabled?"true":"false");return;
            }
            if(raw==R"({"version":1,"command":"food:auto:on"})" || raw==R"({"version":1,"command":"food:auto:off"})"){
                const bool enabled=raw==R"({"version":1,"command":"food:auto:on"})";
                {std::lock_guard lock(commandMutex);if(!worldReady||failed||!active.load()||explicitClose||observed==Companion::State::unknown)return;Nutrition::Auto(enabled);}
                api->InteropCall(id,"swFoodAuto",enabled?"true":"false");return;
            }
            constexpr std::string_view gatherPrefix=R"({"version":1,"command":"gather:)";
            if(raw.starts_with(gatherPrefix)&&raw.ends_with("\"}")&&raw.size()<=80){
                const auto payload=raw.substr(gatherPrefix.size(),raw.size()-gatherPrefix.size()-2);
                const auto sep=payload.find(':');if(sep==std::string_view::npos)return;
                const auto key=payload.substr(0,sep),number=payload.substr(sep+1);unsigned value=0;
                const auto result=std::from_chars(number.data(),number.data()+number.size(),value);
                if(result.ec!=std::errc{}||result.ptr!=number.data()+number.size())return;
                std::string reply;
                {std::lock_guard lock(commandMutex);if(!worldReady||failed||!active.load()||explicitClose||observed==Companion::State::unknown)return;
                if(!Gathering::Configure(key,value))return;reply="{"+Gathering::Json()+"}";}
                api->InteropCall(id,"swGatherUpdate",reply.c_str());return;
            }
            constexpr std::string_view foodPrefix=R"({"version":1,"command":"food:threshold:)";
            if(raw.starts_with(foodPrefix)&&raw.ends_with("\"}")&&raw.size()<=80){
                const auto number=raw.substr(foodPrefix.size(),raw.size()-foodPrefix.size()-2);unsigned value=0;
                const auto result=std::from_chars(number.data(),number.data()+number.size(),value);
                if(result.ec!=std::errc{}||result.ptr!=number.data()+number.size()||!Nutrition::State::ValidThreshold(value))return;
                {std::lock_guard lock(commandMutex);if(!worldReady||failed||!active.load()||explicitClose||observed==Companion::State::unknown)return;if(!Nutrition::SetAutoThreshold(value))return;}
                const auto reply=std::to_string(value);api->InteropCall(id,"swFoodThreshold",reply.c_str());return;
            }
            constexpr std::string_view prefix=R"({"version":1,"command":"energy:)";
            if(raw.starts_with(prefix) && raw.ends_with("\"}") && raw.size()<=80){
                const auto payload=raw.substr(prefix.size(),raw.size()-prefix.size()-2);
                const auto sep=payload.find(':');
                if(sep==std::string_view::npos)return;
                const auto key=payload.substr(0,sep), number=payload.substr(sep+1);
                Energy::Setting field;
                if(key=="capacity")field=Energy::Setting::capacity;
                else if(key=="regen")field=Energy::Setting::regeneration;
                else if(key=="cost")field=Energy::Setting::consumption;
                else return;
                std::uint32_t value=0;
                const auto result=std::from_chars(number.data(),number.data()+number.size(),value);
                if(result.ec!=std::errc{} || result.ptr!=number.data()+number.size() || !Energy::ValidPercent(value))return;
                std::string reply;
                {
                    std::lock_guard lock(commandMutex);
                    if(!worldReady || failed || !active.load() || explicitClose || observed==Companion::State::unknown)return;
                    const auto level=Bond::Read().level;
                    if(!Energy::Configure(field,value,level))return;
                    auto e=Energy::Read(level);if(Nutrition::Read().Hungry())e.modeRate=0;reply="{"+Energy::Json(e)+"}";
                }
                if(field != Energy::Setting::consumption) Companion::WakeForEnergySettings();
                api->InteropCall(id,"swEnergyUpdate",reply.c_str());
                return;
            }
            const bool escape = std::strcmp(arg, R"({"version":1,"command":"escape"})") == 0;
            const bool close = escape || std::strcmp(arg, R"({"version":1,"command":"close"})") == 0;
            const bool summon = std::strcmp(arg, R"({"version":1,"command":"summon"})") == 0;
            const bool dismiss = std::strcmp(arg, R"({"version":1,"command":"dismiss"})") == 0;
            const bool follow = std::strcmp(arg, R"({"version":1,"command":"follow"})") == 0;
            const bool wait = std::strcmp(arg, R"({"version":1,"command":"wait"})") == 0;
            if (!close && !summon && !dismiss && !follow && !wait) return;
            const char* reply = nullptr;
            {
                std::lock_guard lock(commandMutex);
                if (!worldReady || failed || !active.load() || explicitClose) return;
                if (close) {
                    explicitClose = true;
                    active.store(false);
                } else if (observed != Companion::State::unknown) {
                    const auto command = summon ? Companion::Command::summon : dismiss ? Companion::Command::dismiss :
                        follow ? Companion::Command::follow : Companion::Command::wait;
                    desired = Companion::SelectTarget(observed, desired, command);
                    reply = Companion::CommandName(Companion::PendingCommand(observed, desired));
                }
            }
            if (!close) {
                if (reply) api->InteropCall(id, "swPending", reply);
                return;
            }
            SKSE::log::info("Phase 3.7.1a close requested: {}", escape ? "Escape" : "Close button");
            if (!Check(api->ReleaseUIMode(mod), escape ? "Escape close" : "close button")) {
                std::lock_guard lock(commandMutex);
                explicitClose = false;
                if (worldReady && !failed) active.store(true);
            }
        }
        void OnEvent(const ML::EventData* ev, void*) {
            if (!ev) return;
            if (ev->type == ML::Event::RenderDead) {
                failed = true;
                Close();
                SKSE::log::error("Magelight renderer unavailable; UI disabled for this session");
                return;
            }
            const auto id = view.load();
            if (!id || ev->view != id) return;
            switch (ev->type) {
            case ML::Event::ViewDomReady:
                domReady = true;
                // The host normally closes UI mode itself on Escape. Let only our
                // focused page handle it, so it uses the same explicit close path.
                Check(api->SetEscapeCapture(id, true), "Escape capture");
                SendState();
                break;
            case ML::Event::UIModeEntered: {
                opening = false;
                auto* gameUI = RE::UI::GetSingleton();
                const bool ready = worldReady.load();
                const bool broken = failed.load();
                const bool owns = Owns(id);
                const bool forms = ready && !broken && Forms::Validate();
                const bool main = gameUI && gameUI->IsMenuOpen("Main Menu");
                const bool loading = gameUI && gameUI->IsMenuOpen("Loading Menu");
                const bool tween = gameUI && gameUI->IsMenuOpen("TweenMenu");
                if (!ready || broken || !owns || !forms || !gameUI || main || loading || tween) {
                    SKSE::log::warn("UI open rejected: worldReady={} failed={} owns={} forms={} ui={} main={} loading={} tween={}",
                        ready, broken, owns, forms, gameUI != nullptr, main, loading, tween);
                    Close(); break;
                }
                ResetCommands();
                active.store(true);
                SendState();
                SKSE::log::info("ShadowWolf UI entered (pause requested)");
                break;
            }
            case ML::Event::UIModeExited: {
                opening = false;
                active.store(false);
                auto command = Companion::Command::none;
                {
                    std::lock_guard lock(commandMutex);
                    if (explicitClose && observed != Companion::State::unknown) {
                        command = Companion::PendingCommand(observed, desired);
                    }
                    observed = desired = Companion::State::unknown;
                    explicitClose = false;
                }
                api->ShowView(id, false);
                SKSE::log::info("ShadowWolf UI exited");
                // Do not execute during the host's UI release: its focus hide is queued.
                if (worldReady && !failed && !api->IsUIModeActive()) ArmDeferred(command);
                break;
            }
            case ML::Event::UIModeRefused:
                ResetCommands();
                opening = false;
                active.store(false);
                api->ShowView(id, false);
                SKSE::log::warn("ShadowWolf UI mode refused");
                break;
            case ML::Event::ViewReloaded:
                domReady = false;
                ResetCommands();
                break;
            case ML::Event::ViewLoadFailed:
                domReady = false;
                failed = true;
                Close();
                SKSE::log::error("ShadowWolf UI page load failed");
                break;
            case ML::Event::ViewDestroyed:
                ResetCommands();
                active.store(false);
                opening = false;
                domReady = false;
                view.store(0);
                failed = true;
                break;
            default: break;
            }
        }
        // The host queues UI-mode entry. Do not read RE state in external callbacks.
        bool RequestOpen(ML::ViewId id) {
            if (!id || id != view.load(std::memory_order_acquire) || failed ||
                !worldReady || active.load()) return false;
            bool expected = false;
            if (!opening.compare_exchange_strong(expected, true)) return false;
            CancelDeferred(); // reopening invalidates an older unexecuted command
            if (!worldReady || failed || !api->IsViewValid(id) || api->IsUIModeActive() ||
                !Check(api->RequestUIMode(id, ML::kUIModeFlagPause), "open")) {
                opening.store(false);return false;
            }
            return true;
        }
        void OpenFromLauncher(ML::ViewId id, void*) {
            RequestOpen(id);
        }
        // Only a recorded request is consumed on a TweenMenu close event.
        // RequestOpen uses the host's queued entry API.
        class TweenMenuSink final : public RE::BSTEventSink<RE::MenuOpenCloseEvent> {
        public:
            RE::BSEventNotifyControl ProcessEvent(const RE::MenuOpenCloseEvent* event,
                RE::BSTEventSource<RE::MenuOpenCloseEvent>*) override {
                if (!event) return RE::BSEventNotifyControl::kContinue;
                const std::string_view name(event->menuName.c_str());
                if (event->opening && name == "Loading Menu") Companion::NotifyLoadingScreen();
                if (name == "MagelightFocus") {
                    {
                        std::lock_guard lock(commandMutex);
                        focusOpen = event->opening;
                        if (focusOpen) CancelDeferredLocked(); // a new focus session supersedes any old handoff
                    }
                    if (!event->opening) QueueDeferred();
                } else if (event->opening && (name == "Main Menu" || name == "Loading Menu")) {
                    CancelDeferred();
                }
                bool openAfterClose = false;
                {
                    std::lock_guard lock(tweenMutex);
                    if (name == "TweenMenu") {
                        tweenOpen = event->opening;
                        if (!tweenOpen) {
                            openAfterClose = tweenPending;
                            tweenPending = false;
                        }
                    } else if (event->opening && (name == "Main Menu" || name == "Loading Menu")) {
                        tweenPending = false;
                    }
                }
                if (openAfterClose && worldReady && !failed) {
                    SKSE::log::info("TweenMenu closed; forwarding deferred ShadowWolf request");
                    RequestOpen(view.load(std::memory_order_acquire));
                }
                return RE::BSEventNotifyControl::kContinue;
            }
        };
        // Optional documented Tween Menu Overhaul ModEvent. No TMO DLL or header linked.
        class ExternalMenuSink final : public RE::BSTEventSink<SKSE::ModCallbackEvent> {
        public:
            RE::BSEventNotifyControl ProcessEvent(const SKSE::ModCallbackEvent* event,
                RE::BSTEventSource<SKSE::ModCallbackEvent>*) override {
                if (event && std::string_view(event->eventName.c_str()) == "ShadowWolf_OpenUI") {
                    SKSE::log::info("External ShadowWolf menu request received");
                    if (!worldReady || failed || active.load() || opening.load())
                        return RE::BSEventNotifyControl::kContinue;
                    bool deferred = false;
                    {
                        std::lock_guard lock(tweenMutex);
                        if (tweenOpen && worldReady && !failed) {
                            tweenPending = true;
                            deferred = true;
                        }
                    }
                    if (deferred) {
                        SKSE::log::info("TweenMenu still open; waiting for its close event");
                    } else {
                        RequestOpen(view.load(std::memory_order_acquire));
                    }
                }
                return RE::BSEventNotifyControl::kContinue;
            }
        };
        void RegisterExternalMenu() {
            static ExternalMenuSink sink;
            static TweenMenuSink menuSink;
            static bool registered = false;
            if (registered) return;
            auto* events = SKSE::GetModCallbackEventSource();
            auto* gameUI = RE::UI::GetSingleton();
            if (!events || !gameUI) {
                SKSE::log::warn("ModEvent or menu event source unavailable; optional Tween access disabled");
                return;
            }
            {
                std::lock_guard lock(tweenMutex);
                tweenOpen = gameUI->IsMenuOpen("TweenMenu");
                tweenPending = false;
            }
            {
                std::lock_guard lock(commandMutex);
                focusOpen = gameUI->IsMenuOpen("MagelightFocus");
            }
            gameUI->AddEventSink<RE::MenuOpenCloseEvent>(&menuSink);
            events->AddEventSink(&sink);
            registered = true;
            SKSE::log::info("Optional menu event ShadowWolf_OpenUI registered (deferred Tween handoff Fix02; companion handoff Fix03)");
        }
        void SetupFailed() {
            failed = true;
            view.store(0);
            if (mod) api->UnregisterMod(mod);
        }
    }
    void Initialize() {
        if (failed || view.load()) return;
        try {
            api = ML::RequestApi4();
            if (!api || api->apiVersion != 4 || api->hostVersionNumber < kMinHost) {
                SKSE::log::warn("Magelight UI 1.11.0+ API 4 required; UI unavailable");
                failed = true;
                return;
            }
            const auto path = PagePath();
            if (path.empty()) { SKSE::log::error("ShadowWolf UI HTML missing"); failed = true; return; }
            ML::ModDesc desc{};
            desc.size = sizeof(desc);
            desc.modId = "ShadowWolf";
            desc.displayName = "ShadowWolf";
            const auto version = SKSE::GetPluginVersion();
            desc.modVersion = ML::PackVersion(version.major(), version.minor(), version.patch());
            desc.minHostVersion = kMinHost;
            desc.callbackThread = ML::CallbackThread::GameThread;
            desc.onEvent = OnEvent;
            if (!Check(api->RegisterMod(&desc, &mod), "register mod") || !mod) { failed = true; return; }
            if (!Check(api->SetNetworkPolicy(mod, ML::NetworkPolicy::FileOnly), "file-only policy")) { SetupFailed(); return; }
            ML::ViewDesc panel{};
            panel.size = sizeof(panel);
            panel.name = "panel";
            panel.htmlPath = path.c_str();
            panel.anchor = ML::Anchor::TopLeft;
            panel.fullscreen = true;
            panel.layer = ML::Layer::Panel;
            panel.uiScale = 1.0f;
            ML::ViewId id = 0;
            if (!Check(api->CreateViewEx(mod, &panel, &id), "create view") || !id) { SetupFailed(); return; }
            view.store(id, std::memory_order_release);
            if (!Check(api->RegisterJSListenerEx(id, "swCommand", OnJS, nullptr), "register bridge")) { SetupFailed(); return; }
            // View-local setting, not a global keyboard hook. Reapply on DOM ready.
            if (Check(api->SetEscapeCapture(id, true), "Escape capture")) {
                SKSE::log::info("Phase 3.7.1a Escape capture enabled for ShadowWolf view");
            }
            ML::LauncherEntryDesc entry{};
            entry.size = sizeof(entry);
            entry.title = "ShadowWolf";
            entry.open = OpenFromLauncher;
            if (!Check(api->SetViewLauncherEntry(id, &entry), "launcher entry")) { SetupFailed(); return; }
            RegisterExternalMenu();
            SKSE::log::info("Magelight {} registered; launcher view {}", api->hostVersion, id);
            if (!api->QueryCapability("launcher")) SKSE::log::warn("Magelight launcher is disabled in host settings");
        } catch (const std::exception& e) {
            SKSE::log::error("ShadowWolf UI setup failed: {}", e.what());
            if (api && mod) SetupFailed(); else failed = true;
        }
    }
    void OnWorldReady(bool ready) {
        worldReady.store(false);
        Close();
        worldReady.store(ready);
        if (ready && !failed && !view.load()) Initialize();
    }
}
