// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <RE/Skyrim.h>
#include <RE/B/bhkCharacterController.h>
#include <RE/H/hkpRigidBody.h>
#include <RE/T/TESHavokUtilities.h>
#include <SKSE/SKSE.h>
#include <Windows.h>
#include <array>
#include <atomic>
#include <cstdint>
#include "ShadowWolfMovementSitePolicy.h"
#include "ShadowWolfMovementChainPolicy.h"
#include "ShadowWolfMovementScopePolicy.h"

namespace ShadowWolf::MovementSite {
    using MoveFn = void(*)(RE::Actor*, float);
    inline std::atomic<MoveFn> predecessor{nullptr};
    inline std::atomic_uint32_t wolfID{0};
    inline std::atomic<DWORD> worldThread{0};
    inline std::atomic_bool installed{false};
    inline std::atomic_bool seenPlayer{false}, seenBusy{false}, seenUnknown{false}, seenApplied{false}, seenNoContact{false}, seenOther{false};
    inline std::atomic_flag ownInvocation=ATOMIC_FLAG_INIT;
    inline SKSE::Trampoline movementTrampoline;
    inline bool attempted=false;

    inline void Move(RE::Actor* mover, float delta) {
        const auto next=predecessor.load(std::memory_order_acquire);
        const auto wolf=wolfID.load(std::memory_order_acquire);
        // Predecessor is initialized before publishing the branch. All unrelated
        // movement and lifecycle-inactive calls are ordinary pass-through calls.
        if (!installed.load(std::memory_order_acquire) || !wolf || !mover || mover->GetFormID()!=0x14 ||
            mover!=RE::PlayerCharacter::GetSingleton()) { next(mover,delta); return; }
        // The native player movement callback can execute on a worker thread.
        // Use its current controller/body, not main-thread tasks or cached pointers.
        // This gate prevents overlapping *ShadowWolf* filter leases, not engine races.
        MovementScopePolicy::InvocationLease invocation(ownInvocation);
        if (!invocation.Held()) {
            if (!seenBusy.exchange(true)) SKSE::log::info("Phase 9l overlapping player callback; pass-through");
            next(mover,delta); return;
        }
        if (wolfID.load(std::memory_order_acquire)!=wolf) { next(mover,delta); return; }
        if (!seenPlayer.exchange(true)) SKSE::log::info("Phase 9l native player movement reached: thread={} world_thread={}",GetCurrentThreadId(),worldThread.load(std::memory_order_acquire));
        auto* controller=mover->GetCharController();
        if (!controller || !controller->bumpedCharCollisionObject) {
            if (!seenNoContact.exchange(true)) SKSE::log::info("Phase 9l no bumped body yet; pass-through");
            next(mover,delta); return;
        }
        // Strong local reference survives the predecessor updating its bumped body.
        const auto body=controller->bumpedCharCollisionObject;
        const auto* hit=RE::TESHavokUtilities::FindCollidableRef(body->collidable);
        if (!hit) {
            if (!seenUnknown.exchange(true)) SKSE::log::info("Phase 9l bumped body has no reference; pass-through");
            next(mover,delta); return;
        }
        if (!MovementScopePolicy::IsPair(mover->GetFormID(),0x14,hit->GetFormID(),wolf)) {
            if (!seenOther.exchange(true)) SKSE::log::info("Phase 9l first other contact: ref={:08X}; pass-through",hit->GetFormID());
            next(mover,delta); return;
        }
        if (wolfID.load(std::memory_order_acquire)!=wolf) { next(mover,delta); return; }
        auto& word=body->collidable.broadPhaseHandle.collisionFilterInfo.filter;
        const auto before=word;
        bool owned=false;
        {
            MovementScopePolicy::BitLease lease(word);
            owned=lease.Owns();
            next(mover,delta);
        }
        // No logging while a modified filter is live; only first application.
        if (owned && !seenApplied.exchange(true))
            SKSE::log::info("Phase 9l wolf contact scoped: ref={:08X} before={:08X} after={:08X} restored_bit={}",wolf,before,word,(word&MovementScopePolicy::noCollision)==(before&MovementScopePolicy::noCollision));
    }

    inline bool Page(std::uintptr_t address,MEMORY_BASIC_INFORMATION& m) noexcept {
        return address && VirtualQuery(reinterpret_cast<const void*>(address),&m,sizeof(m)) &&
            m.State==MEM_COMMIT && !(m.Protect&(PAGE_GUARD|PAGE_NOACCESS));
    }
    inline bool Executable(const MEMORY_BASIC_INFORMATION& m) noexcept {
        const auto p=m.Protect&0xff;
        return p==PAGE_EXECUTE || p==PAGE_EXECUTE_READ || p==PAGE_EXECUTE_READWRITE || p==PAGE_EXECUTE_WRITECOPY;
    }
    inline bool Read(std::uintptr_t address,void* out,std::size_t size) noexcept {
        MEMORY_BASIC_INFORMATION m{};
        if (!size || !Page(address,m)) return false;
        const auto p=m.Protect&0xff;
        if (p!=PAGE_READONLY && p!=PAGE_READWRITE && p!=PAGE_WRITECOPY && p!=PAGE_EXECUTE_READ &&
            p!=PAGE_EXECUTE_READWRITE && p!=PAGE_EXECUTE_WRITECOPY) return false;
        const auto start=reinterpret_cast<std::uintptr_t>(m.BaseAddress);
        if (address<start || address-start>=m.RegionSize || size>m.RegionSize-(address-start)) return false;
        SIZE_T read=0;
        return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<const void*>(address),out,size,&read) && read==size;
    }
    inline bool KnownPredecessor(std::uintptr_t address) noexcept {
        // 9j observed a private FF25 trampoline -> po3_Tweaks + 0x464F0.
        // Confirm exact installed implementation, not just module name.
        const auto po3=reinterpret_cast<std::uintptr_t>(GetModuleHandleW(L"po3_Tweaks.dll"));
        MEMORY_BASIC_INFORMATION m{};
        if (!po3 || !Page(address,m) || m.Type!=MEM_PRIVATE || !Executable(m)) return false;
        std::array<std::uint8_t,12> code{};
        if (!Read(address,code.data(),6)) return false;
        const auto step=MovementChainPolicy::Decode(address,code,6);
        std::uintptr_t terminal=0;
        if (step.kind!=MovementChainPolicy::Kind::indirect || !Read(step.address,&terminal,sizeof(terminal)) || terminal!=po3+0x464F0) return false;
        if (!Page(terminal,m) || m.Type!=MEM_IMAGE || reinterpret_cast<std::uintptr_t>(m.AllocationBase)!=po3 || !Executable(m)) return false;
        std::array<std::uint8_t,280> fingerprint{};
        if (!Read(terminal,fingerprint.data(),fingerprint.size())) return false;
        std::uint64_t hash=14695981039346656037ull;
        for (auto byte:fingerprint) hash=(hash^byte)*1099511628211ull;
        return hash==0x699e29ba19804217ull;
    }
    inline void Install() {
        if (attempted) return;
        attempted=true;
        auto skip=[](const char* reason){SKSE::log::warn("Phase 9l movement hook installed=false reason={}",reason);};
        if (REL::Module::get().version()!=REL::Version{1,5,97,0}) {skip("unsupported_runtime");return;}
        const auto base=reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
        REL::Relocation<std::uintptr_t> entry{REL::ID(36359)};
        if (!base || entry.address()!=base+0x5D8170) {skip("address_mismatch");return;}
        const auto site=base+0x5D8260;
        MEMORY_BASIC_INFORMATION m{};
        std::array<std::uint8_t,5> bytes{};
        if (!Page(site,m) || m.Type!=MEM_IMAGE || reinterpret_cast<std::uintptr_t>(m.AllocationBase)!=base || !Executable(m) || !Read(site,bytes.data(),bytes.size())) {skip("callsite_unreadable");return;}
        const auto decoded=MovementSitePolicy::Decode(site,bytes);
        if (decoded.kind!=MovementSitePolicy::Kind::call || !KnownPredecessor(decoded.target)) {skip("unverified_predecessor");return;}
        const auto* pool=SKSE::GetTrampolineInterface();
        if (!pool) {skip("no_branch_pool");return;}
        constexpr std::size_t reserve=32;
        auto* memory=pool->AllocateFromBranchPool(reserve);
        if (!memory) {skip("branch_pool_unavailable");return;}
        const auto stub=reinterpret_cast<std::uintptr_t>(memory);
        const auto origin=site+5;
        if ((stub>=origin && stub-origin>0x7fffffffull) || (stub<origin && origin-stub>0x80000000ull) || !Page(stub,m) || !Executable(m)) {skip("branch_pool_range");return;}
        std::array<std::uint8_t,5> current{};
        if (!Read(site,current.data(),current.size()) || current!=bytes || !KnownPredecessor(decoded.target)) {skip("chain_changed");return;}
        // The preexisting trampoline is retained as predecessor. Install before
        // world-ready on the existing DataLoaded event, never re-patch in play.
        predecessor.store(reinterpret_cast<MoveFn>(decoded.target),std::memory_order_release);
        movementTrampoline.set_trampoline(memory,reserve);
        const auto previous=movementTrampoline.write_call<5>(site,&Move);
        const bool flushed=FlushInstructionCache(GetCurrentProcess(),memory,reserve) && FlushInstructionCache(GetCurrentProcess(),reinterpret_cast<const void*>(site),5);
        std::array<std::uint8_t,5> patched{};
        const bool readable=Read(site,patched.data(),patched.size());
        const auto now=MovementSitePolicy::Decode(site,patched);
        // A valid SKSE-generated near stub must target our own callback.
        std::array<std::uint8_t,12> stubCode{};
        bool stubVerified=false;
        if (readable && now.kind==MovementSitePolicy::Kind::call && now.target>=stub && now.target-stub<reserve && Read(now.target,stubCode.data(),6)) {
            const auto jump=MovementChainPolicy::Decode(now.target,stubCode,6);
            std::uintptr_t callback=0;
            stubVerified=jump.kind==MovementChainPolicy::Kind::indirect && Read(jump.address,&callback,sizeof(callback)) && callback==reinterpret_cast<std::uintptr_t>(&Move);
        }
        const bool good=previous==decoded.target && flushed && stubVerified;
        installed.store(good,std::memory_order_release);
        SKSE::log::info("Phase 9l movement hook installed={} predecessor=verified_po3 preserve_chain=true stub_verified={}",good,stubVerified);
        // Even if post-validation fails, the forwarding pointer remains valid;
        // no filter writes can occur while installed is false.
    }
    inline void WorldReady(bool ready) {
        wolfID.store(0,std::memory_order_release);
        if (!ready || !installed.load(std::memory_order_acquire)) return;
        auto* data=RE::TESDataHandler::GetSingleton();
        auto* wolf=data?data->LookupForm<RE::Actor>(0x802,"ShadowWolf.esp"):nullptr;
        auto* base=data?data->LookupForm<RE::TESNPC>(0x800,"ShadowWolf.esp"):nullptr;
        if (!wolf || !base || wolf->GetBaseObject()!=base || !wolf->IsPersistent()) return;
        worldThread.store(GetCurrentThreadId(),std::memory_order_release);
        seenPlayer.store(false);seenBusy.store(false);seenUnknown.store(false);seenApplied.store(false);seenNoContact.store(false);seenOther.store(false);
        wolfID.store(wolf->GetFormID(),std::memory_order_release);
        SKSE::log::info("Phase 9l scoped movement ready: ref={:08X}",wolf->GetFormID());
    }
}
