// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <SKSE/SKSE.h>
#include <mutex>
#include "ShadowWolfBond.h"
#include "ShadowWolfEnergyRuntime.h"
#include "ShadowWolfNutritionRuntime.h"
#include "ShadowWolfGatheringRuntime.h"
namespace ShadowWolf::Bond {
    inline std::mutex mutex;
    inline Clock clock;
    inline constexpr std::uint32_t kID = 0x53574244; // SWBD, plugin co-save namespace
    inline constexpr std::uint32_t kRecord = 0x424F4E44; // BOND
    inline constexpr std::uint32_t kVersion = 1;
    inline void Interrupt() { std::lock_guard lock(mutex); clock.Interrupt(); }
    inline void Reset() { std::lock_guard lock(mutex); clock.Restore(0); Energy::Reset(); Nutrition::Reset(); Gathering::Reset(); }
    inline Snapshot Read() { std::lock_guard lock(mutex); return Describe(clock.total); }
    inline void Observe(std::uint64_t now, bool eligible, std::uint64_t permittedGapMs = kMaxSampleGapMs) {
        std::lock_guard lock(mutex);
        const auto before = clock.total;
        clock.Observe(now, eligible, permittedGapMs);
        // Observe only increases total; level thresholds are whole XP (seconds).
        // No threshold can be crossed without a change of capped whole XP.
        if (before >= kMaxMs || before / 1000 == clock.total / 1000) return;
        const auto after = Describe(clock.total);
        if (before < static_cast<std::uint64_t>(after.levelXP) * 1000)
            SKSE::log::info("Phase 5.1 bond level gained: level={} xp={}", after.level, after.xp);
    }
    inline void Save(SKSE::SerializationInterface* api) {
        const auto snap = Read();
        if (!api->WriteRecord(kRecord, kVersion, &snap.milliseconds, sizeof(snap.milliseconds))) {
            SKSE::log::error("Phase 5.1 bond save failed"); return;
        }
        SKSE::log::info("Phase 5.1 bond saved: level={} xp={} active_ms={}", snap.level, snap.xp, snap.milliseconds);
        Energy::Save(api,snap.level);
        Nutrition::Save(api);
        Gathering::Save(api);
    }
    inline void Load(SKSE::SerializationInterface* api) {
        std::uint64_t ms = 0;
        bool found = false, invalid = false;
        Energy::Record energy{}; bool energyFound=false, energyInvalid=false;
        Nutrition::Record food{}; bool foodFound=false,foodInvalid=false;
        Gathering::Record gathering{}; bool gatherFound=false,gatherInvalid=false;
        std::uint32_t type, version, length;
        while (api->GetNextRecordInfo(type, version, length)) {
            if(type==Gathering::kRecord){
                if(gatherFound||gatherInvalid){gatherInvalid=true;continue;}
                gatherFound=true;
                if(version==Gathering::kVersion&&length==sizeof(gathering)){
                    if(api->ReadRecordData(gathering.data(),sizeof(gathering))!=sizeof(gathering)||!Gathering::ValidRecord(gathering))gatherInvalid=true;
                }else if(version==2&&length==sizeof(Gathering::UnitRecord)){
                    Gathering::UnitRecord old{};
                    if(api->ReadRecordData(old.data(),sizeof(old))!=sizeof(old)||!Gathering::MigrateUnits(old,gathering))gatherInvalid=true;
                    else SKSE::log::info("DEV GATH v2 migrated to v3: item statistics retained; operation count starts at zero");
                }else if(version==1&&length==sizeof(Gathering::LegacyRecord)){
                    Gathering::LegacyRecord old{};
                    if(api->ReadRecordData(old.data(),sizeof(old))!=sizeof(old)||!Gathering::MigrateLegacy(old,gathering))gatherInvalid=true;
                    else SKSE::log::info("DEV GATH v1 migrated to v3: old loose counters removed; natural scan disabled; mask={}",gathering[1]);
                }else gatherInvalid=true;
                continue;
            }
            if(type==Nutrition::kRecord){
                if(foodFound||foodInvalid){foodInvalid=true;continue;}
                foodFound=true;
                if(version==Nutrition::kVersion&&length==sizeof(food)){
                    if(api->ReadRecordData(food.data(),sizeof(food))!=sizeof(food)||!Nutrition::ValidRecord(food))foodInvalid=true;
                }else if(version==1&&length==sizeof(Nutrition::LegacyRecord)){
                    Nutrition::LegacyRecord old{};
                    if(api->ReadRecordData(old.data(),sizeof(old))!=sizeof(old)||!Nutrition::MigrateLegacy(old,food))foodInvalid=true;
                }else foodInvalid=true;
                continue;
            }
            if (type == Energy::kRecord) {
                if (energyFound || version != Energy::kVersion || length != sizeof(energy)) { energyInvalid=true; continue; }
                energyFound=true;
                if (api->ReadRecordData(energy.data(),sizeof(energy)) != sizeof(energy) || !Energy::ValidRecord(energy)) energyInvalid=true;
                continue;
            }
            if (type != kRecord) continue;
            if (found || version != kVersion || length != sizeof(ms)) { invalid = true; continue; }
            found = true;
            if (api->ReadRecordData(&ms, sizeof(ms)) != sizeof(ms) || ms > kMaxActiveMs) invalid = true;
        }
        { std::lock_guard lock(mutex); clock.Restore(found && !invalid ? ms : 0); }
        const auto snap = Read();
        if(energyInvalid) SKSE::log::warn("Phase 6.1 invalid energy record; reset to defaults");
        Energy::Load(energy,energyFound&&!energyInvalid,snap.level);
        if(foodInvalid)SKSE::log::warn("Invalid FOOD record; reset to defaults");
        Nutrition::Load(food,foodFound&&!foodInvalid);
        if(gatherInvalid)SKSE::log::warn("Invalid gathering record; reset to defaults");
        Gathering::Load(gathering,gatherFound&&!gatherInvalid);
        if (invalid) SKSE::log::warn("Phase 5.1 invalid bond record; reset to level 1");
        SKSE::log::info("Phase 5.1 bond loaded: record={} level={} xp={} active_ms={}", found && !invalid, snap.level, snap.xp, snap.milliseconds);
    }
    inline void Revert(SKSE::SerializationInterface*) { Reset(); }
    inline bool Register() {
        auto* api = SKSE::GetSerializationInterface();
        if (!api) { SKSE::log::error("Phase 5.1 serialization unavailable"); return false; }
        api->SetUniqueID(kID);
        api->SetSaveCallback(Save);
        api->SetLoadCallback(Load);
        api->SetRevertCallback(Revert);
        SKSE::log::info("Phase 5.1 bond serialization registered");
        return true;
    }
}
