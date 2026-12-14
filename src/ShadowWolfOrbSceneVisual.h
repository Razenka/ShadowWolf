// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <RE/Skyrim.h>
#include "ShadowWolfOrbSession.h"
#include <limits>
#include <array>
#include <algorithm>
#include <utility>

namespace ShadowWolf::Gathering {
    // Staged Skyrim renderer. NOT registered or instantiated by the plugin yet.
    // All operations (including destruction) must run on the game thread in a
    // verified scene-mutation window, before the engine tears down the scene.
    // root(): current verified world parent, not the player/wolf skeleton or UI.
    // make(): fresh, detached, exclusively owned instance of an audited vanilla effect.
    // No shared cached model, foreign node, collision, light or gameplay object.
    // audit(): fail-closed per-object approval of types, shaders, controllers,
    // light/ENB flags and other non-tree references; not supplied yet.
    // The providers are intentionally absent until the real NIF and lifecycle
    // have been verified. A caller must cancel before scene teardown.
    struct OrbModelSource {
        virtual ~OrbModelSource()=default;
        virtual bool Ready() const noexcept=0;
        virtual RE::NiPointer<RE::NiAVObject> Create() noexcept=0;
    };
    class OrbSceneVisual final : public OrbVisual {
    public:
        using RootProvider = RE::NiNode* (*)() noexcept;
        using ModelFactory = RE::NiPointer<RE::NiAVObject> (*)() noexcept;
        using NodeAudit = bool (*)(RE::NiAVObject&) noexcept;
        explicit OrbSceneVisual(RootProvider root, ModelFactory make, NodeAudit audit = nullptr) noexcept
            : rootProvider(root), modelFactory(make), nodeAudit(audit) {}
        // Source must outlive the visual. It must return a fresh, isolated model.
        OrbSceneVisual(RootProvider root, OrbModelSource& source, NodeAudit audit) noexcept
            : rootProvider(root), modelSource(&source), nodeAudit(audit) {}
        OrbSceneVisual(const OrbSceneVisual&) = delete;
        OrbSceneVisual& operator=(const OrbSceneVisual&) = delete;
        ~OrbSceneVisual() override { Remove(); }

        bool Ready() const noexcept override {
            if (!rootProvider || !nodeAudit || (!modelFactory && (!modelSource || !modelSource->Ready()))) return false;
            auto* root = rootProvider();
            return root && (!node || (root == parent.get() && node->parent == root));
        }
        bool Spawn(OrbPoint p) noexcept override {
            if (node || !Ready() || !Representable(p)) return false;
            auto* root = rootProvider();
            if (!root) return false;
            auto fresh = modelSource ? modelSource->Create() : modelFactory();
            // Never mutate an object that is already attached or is the root.
            if (!fresh || fresh.get() == root || !AuditTree(fresh.get(), root)) return false;
            parent.reset(root);
            node = std::move(fresh);
            if (rootProvider() != root || !SetLocal(p)) { Remove(); return false; }
            root->AttachChild(node.get(), true);
            if (node->parent != root) { Remove(); return false; }
            if (!Move(p)) { Remove(); return false; }
            return true;
        }
        bool Move(OrbPoint p) noexcept override {
            if (!node || !Ready() || !SetLocal(p)) return false;
            RE::NiUpdateData update{};
            node->Update(update);
            return node->parent == parent.get();
        }
        void Remove() noexcept override {
            if (node) {
                // Only the exclusively owned model instance is ever detached.
                // Never clear all children, global effects, or the parent itself.
                node->SetAppCulled(true);
                if (auto* actual = node->parent) actual->DetachChild2(node.get());
                node.reset();
            }
            parent.reset();
        }
    private:
        RootProvider rootProvider = nullptr;
        ModelFactory modelFactory = nullptr;
        OrbModelSource* modelSource = nullptr;
        NodeAudit nodeAudit = nullptr;
        RE::NiPointer<RE::NiNode> parent;
        RE::NiPointer<RE::NiAVObject> node;
        // Bounded pre-attach validation. Unknown nodes/flags must be rejected
        // by the provider audit; a tree walk alone cannot certify a NIF.
        static constexpr std::size_t maxNodes=256, maxDepth=32, maxSlots=4096;
        struct TreeAudit {
            std::array<RE::NiAVObject*,maxNodes> seen{};
            std::size_t count=0, slots=0;
        };
        bool AuditBranch(RE::NiAVObject* object, RE::NiNode* expectedParent,
                         RE::NiNode* worldRoot, std::size_t depth, TreeAudit& state) const noexcept {
            if (!object || object==worldRoot || depth>maxDepth || state.count>=maxNodes ||
                object->parent!=expectedParent || object->collisionObject || object->GetUserData() ||
                std::find(state.seen.begin(),state.seen.begin()+state.count,object)!=state.seen.begin()+state.count ||
                !nodeAudit(*object)) return false;
            state.seen[state.count++]=object;
            if(auto* branch=object->AsNode()) {
                for(const auto& child:branch->GetChildren()) {
                    if(++state.slots>maxSlots) return false;
                    if(child && !AuditBranch(child.get(),branch,worldRoot,depth+1,state)) return false;
                }
            }
            return true;
        }
        bool AuditTree(RE::NiAVObject* object, RE::NiNode* root) const noexcept {
            TreeAudit state;
            return nodeAudit && AuditBranch(object,nullptr,root,0,state);
        }
        static bool Representable(OrbPoint p) noexcept {
            constexpr auto max = static_cast<double>((std::numeric_limits<float>::max)());
            return p.Finite() && std::abs(p.x)<=max && std::abs(p.y)<=max && std::abs(p.z)<=max;
        }
        bool SetLocal(OrbPoint p) noexcept {
            if (!node || !parent || !Representable(p)) return false;
            const auto& transform = parent->world;
            if (!std::isfinite(transform.scale) || transform.scale <= 0.0001f) return false;
            const RE::NiPoint3 world{static_cast<float>(p.x),static_cast<float>(p.y),static_cast<float>(p.z)};
            const auto local = transform.Invert()*world;
            if (!std::isfinite(local.x)||!std::isfinite(local.y)||!std::isfinite(local.z)) return false;
            node->local.translate = local;
            return true;
        }
    };
}
