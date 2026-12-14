// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <string>
namespace ShadowWolf::Companion {
    enum class State { unknown, realm, present, waiting };
    enum class Command { none, summon, dismiss, follow, wait };
    constexpr bool IsPresent(State s) noexcept { return s == State::present || s == State::waiting; }
    constexpr const char* CommandName(Command c) noexcept {
        switch (c) {
        case Command::summon: return "summon";
        case Command::dismiss: return "dismiss";
        case Command::follow: return "follow";
        case Command::wait: return "wait";
        default: return "none";
        }
    }
    // Last valid choice wins; invalid choices leave a pending valid request intact.
    constexpr State SelectTarget(State observed, State desired, Command c) noexcept {
        if (observed == State::unknown) return desired;
        switch (c) {
        case Command::summon: return observed == State::realm ? State::present : observed;
        case Command::dismiss: return IsPresent(observed) ? State::realm : observed;
        case Command::follow: return IsPresent(observed) ? State::present : desired;
        case Command::wait: return IsPresent(observed) ? State::waiting : desired;
        default: return desired;
        }
    }
    constexpr Command PendingCommand(State observed, State desired) noexcept {
        if (observed == State::unknown || desired == State::unknown || observed == desired) return Command::none;
        if (desired == State::realm) return IsPresent(observed) ? Command::dismiss : Command::none;
        if (observed == State::realm) return desired == State::present ? Command::summon : Command::none;
        return desired == State::waiting ? Command::wait : Command::follow;
    }
    // Menu callback may be off-thread; only records an atomic notification.
    void NotifyLoadingScreen() noexcept;
    // All methods below must run on the game thread.
    void BeforeSave();
    void InstallWeightLimit();
    void OnWorldReady(bool ready);
    State ReadState();
    // Snapshot only on menu open. Negative weight means unavailable.
    struct InventorySnapshot { float weight = -1.0f; float capacity = -1.0f; };
    InventorySnapshot ReadInventory();
    struct FoodStock {std::uint64_t items=0,points=0;};
    FoodStock ReadFoodStock();
    void Execute(Command command);
    void LoadFoodDefinitions();
}
