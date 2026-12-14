// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <atomic>
#include <optional>
#include <string_view>
namespace ShadowWolf::FlightDiagnostics {
    // Troubleshooting preference, intentionally scoped to the process, not a save.
    // Shared by the UI callback and flight processing; no engine access or timers.
    inline std::atomic_bool verbose{false};
    inline std::atomic_bool writable{true};
    inline bool Verbose() noexcept { return verbose.load(std::memory_order_relaxed); }
    inline bool Details() noexcept { return Verbose() && writable.load(std::memory_order_relaxed); }
    inline void SetWritable(bool value) noexcept { writable.store(value,std::memory_order_relaxed); }
    inline void SetVerbose(bool value) noexcept { verbose.store(value,std::memory_order_relaxed); }
    inline constexpr std::optional<bool> Parse(std::string_view raw) noexcept {
        if(raw==R"({"version":1,"command":"diagnostics:flight:on"})")return true;
        if(raw==R"({"version":1,"command":"diagnostics:flight:off"})")return false;
        return std::nullopt;
    }
}
