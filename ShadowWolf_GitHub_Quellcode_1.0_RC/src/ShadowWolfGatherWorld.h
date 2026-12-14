// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <RE/Skyrim.h>
#include <RE/B/BSAtomic.h>
#include <RE/V/VirtualMachine.h>
#include <RE/O/Object.h>
#include <RE/O/ObjectTypeInfo.h>
#include <RE/P/PackUnpack.h>
#include <RE/B/BGSListForm.h>
#include <RE/T/TESObjectACTI.h>
#include <RE/A/AlchemyItem.h>
#include <string_view>
#include <algorithm>
#include <array>
#include <span>
#include <utility>
#include <RE/E/ExtraDataList.h>
#include <RE/E/ExtraDataTypes.h>
#include <RE/I/InventoryEntryData.h>
#include <RE/T/TES.h>
#include <RE/C/CrosshairPickData.h>
#include <RE/T/TESActivateEvent.h>
#include <RE/S/ScriptEventSourceHolder.h>
#include "ShadowWolfGatherProtection.h"
#include "ShadowWolfFlightDiagnostics.h"
#include "ShadowWolfCompatibilityLog.h"
#include "ShadowWolfCritterEvidence.h"
#include <RE/T/TESFlora.h>
#include <RE/T/TESObjectTREE.h>
#include <chrono>
#include <vector>
#include <filesystem>
#include <fstream>
#include <charconv>
#include <unordered_set>
#include <sstream>
#include "ShadowWolfGatheringRuntime.h"
#include "ShadowWolfScanCandidates.h"
#include "ShadowWolfResourceCache.h"
#include "ShadowWolfNaturalDLC.h"
#include "ShadowWolfHarvestPlan.h"
#include "ShadowWolfPlantReceiptAudit.h"
#include "ShadowWolfTargetGuard.h"
#include "ShadowWolfOrbSession.h"
#include <memory>
#include <optional>
#include "ShadowWolfNaturalExclusions.h"
#include "ShadowWolfEnergyRuntime.h"
// Windows GDI defines GetObject as GetObjectA/W; CommonLib uses GetObject().
#ifdef GetObject
#undef GetObject
#endif
namespace ShadowWolf::Gathering {
    // Exclusions are resolved once on DataLoaded; rules can only deny, never bypass protection.
    inline std::unordered_set<RE::FormID> excluded;
    inline DLCRegistry naturalDLC;
    inline void LoadNaturalDLC(){
        auto* data=RE::TESDataHandler::GetSingleton();
        const auto count=naturalDLC.Load([&](std::string_view plugin,std::uint32_t local)->std::uint32_t{
            auto* form=data?data->LookupForm(local,plugin):nullptr;
            if(!form||form->IsDynamicForm()||!form->As<RE::IngredientItem>())return 0;
            return form->GetFormID();
        });
        SKSE::log::info("DEV natural DLC ingredient identities: resolved={} expected={} (classification only)",count,kNaturalDLC.size());
    }
    inline void LoadRules(const std::filesystem::path& directory){
        excluded.clear();auto* data=RE::TESDataHandler::GetSingleton();if(!data)return;
        std::error_code ec;std::vector<std::filesystem::path> paths;
        for(std::filesystem::directory_iterator it(directory,ec),end;!ec&&it!=end;it.increment(ec))if(it->path().extension()==L".tsv"&&it->is_regular_file(ec))paths.push_back(it->path());
        std::sort(paths.begin(),paths.end());
        for(const auto& path:paths){std::ifstream in(path);std::string line;unsigned row=0;while(std::getline(in,line)){
            ++row;if(line.empty()||line[0]=='#')continue;if(line.back()=='\r')line.pop_back();
            std::istringstream input(line);std::string plugin,idText;if(!std::getline(input,plugin,'\t')||!std::getline(input,idText)||plugin.empty()||idText.find('\t')!=std::string::npos){SKSE::log::warn("DEV gather exclusion malformed: row={}",row);continue;}
            unsigned id=0;auto result=std::from_chars(idText.data(),idText.data()+idText.size(),id,16);
            if(!id||id>0xFFFFFF||result.ec!=std::errc{}||result.ptr!=idText.data()+idText.size()){SKSE::log::warn("DEV gather exclusion invalid: plugin={} row={}",plugin,row);continue;}
            if(auto* form=data->LookupForm(id,plugin)){excluded.insert(form->GetFormID());SKSE::log::info("DEV gather exclusion: plugin={} local={:06X} resolved={:08X}",plugin,id,form->GetFormID());}
            else SKSE::log::info("DEV gather exclusion unavailable: plugin={} local={:06X}",plugin,id);
        }}
        SKSE::log::info("DEV gather exclusions loaded: forms={} files={}",excluded.size(),paths.size());
    }
    inline std::mutex interactionMutex;
    inline RecentUses recentUses;
    inline bool interactionRegistered=false;
    inline std::uint64_t InteractionNow(){return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());}
    inline void ResetInteractions(){std::lock_guard lock(interactionMutex);recentUses={};}
    class InteractionObserver final:public RE::BSTEventSink<RE::TESActivateEvent>{
    public:
        RE::BSEventNotifyControl ProcessEvent(const RE::TESActivateEvent* event,RE::BSTEventSource<RE::TESActivateEvent>*) override {
            if(event&&event->objectActivated){
                const auto id=event->objectActivated->GetFormID();
                std::lock_guard lock(interactionMutex);recentUses.Note(id,InteractionNow());
            }
            return RE::BSEventNotifyControl::kContinue;
        }
    };
    inline InteractionObserver interactionObserver;
    inline void RegisterInteractions(){
        if(interactionRegistered)return;
        auto* events=RE::ScriptEventSourceHolder::GetSingleton();
        if(!events){SKSE::log::warn("DEV gather activation observer unavailable; gathering suspended");return;}
        events->AddEventSink<RE::TESActivateEvent>(&interactionObserver);
        interactionRegistered=true;
        SKSE::log::info("DEV gather compatibility: passive activation observer registered; recent-use protection=8000ms; QuickLoot target-only via crosshair; no external API or hooks");
    }
    inline bool MenusClear(){
        auto* ui=RE::UI::GetSingleton();
        if(!ui||ui->GameIsPaused())return false;
        // QuickLoot is a non-pausing overlay: protect its target, not the entire world.
        for(const auto* name:{"ContainerMenu","InventoryMenu","BarterMenu","GiftMenu","Dialogue Menu","Lockpicking Menu","Crafting Menu","MagicMenu","MapMenu","Journal Menu","Console","FavoritesMenu","Book Menu","MessageBoxMenu","Sleep/Wait Menu","StatsMenu","Training Menu","LevelUp Menu","RaceSex Menu","TweenMenu","Loading Menu","Main Menu","MagelightFocus"})if(ui->IsMenuOpen(name))return false;
        return true;
    }
    inline const char* InteractionBlock(RE::FormID id){
        if(!interactionRegistered)return "observer_unavailable";
        if(!MenusClear())return "menu";
        auto* pick=RE::CrosshairPickData::GetSingleton();if(!pick)return "crosshair_unavailable";
        const auto aimed=pick->target.get();const auto grabbed=pick->grabPickRef.get();
        if(PlayerTarget(id,aimed?aimed->GetFormID():0,grabbed?grabbed->GetFormID():0))return "player_target";
        std::lock_guard lock(interactionMutex);
        return recentUses.Blocked(id,InteractionNow())?"recent_activation":nullptr;
    }
    // Natural sources only: inspect the source's native produce field, never loose items.
    struct NaturalSource { SourceKind kind=SourceKind::other; RE::TESBoundObject* produce=nullptr; Category category=Category::count; };
    inline NaturalSource DescribeSource(RE::TESBoundObject* base){
        NaturalSource out;
        if(!base||base->IsDynamicForm())return out;
        const auto baseID=base->GetFormID();
        if(PermanentlyExcludedSource(baseID)||excluded.contains(baseID))return out;
        if(auto* flora=base->As<RE::TESFlora>()){out.kind=SourceKind::flora;out.produce=flora->produceItem;}
        else if(auto* tree=base->As<RE::TESObjectTREE>()){out.kind=SourceKind::tree;out.produce=tree->produceItem;}
        auto* item=out.produce;
        if(item&&!item->IsDynamicForm()){
            const auto itemID=item->GetFormID();
            if(!excluded.contains(itemID))out.category=naturalDLC.Classify(out.kind,item->As<RE::IngredientItem>()!=nullptr,itemID);
        }
        return out;
    }
    inline bool Harvested(RE::TESObjectREFR* ref,SourceKind kind){
        // Bit has harvest semantics only for FLOR/TREE, not for arbitrary references.
        return (kind!=SourceKind::flora&&kind!=SourceKind::tree)||(ref->formFlags&RE::TESObjectREFR::RecordFlags::kHarvested)!=0;
    }
    inline bool Unbound(RE::TESForm* form,const char* nativeClass=nullptr){
        const auto reject=[&](const char* reason){
            SKSE::log::info("DEV gather script check: form={:08X} reason={}",form?form->GetFormID():0,reason);
            return false;
        };
        if(!form)return reject("script_form_missing");
        auto* vm=RE::BSScript::Internal::VirtualMachine::GetSingleton();
        if(!vm)return reject("script_vm_unavailable");
        auto* policy=vm->GetObjectHandlePolicy();
        if(!policy)return reject("script_handle_policy_unavailable");
        const auto handle=policy->GetHandleForObject(form->GetFormType(),form);
        if(handle==policy->EmptyHandle())return reject("script_empty_handle");
        std::size_t bindingCount=0;
        // Retain a bounded sample under the same lock as the binding map.
        // Do not invoke foreign code or format/log while holding the VM lock.
        std::array<RE::BSTSmartPointer<RE::BSScript::Object>,4> samples{};
        {
            RE::BSSpinLockGuard lock(vm->attachedScriptsLock);
            const auto entry=vm->attachedScripts.find(handle);
            if(entry==vm->attachedScripts.end())return true;
            bindingCount=entry->second.size();
            std::size_t i=0;
            for(const auto& binding:entry->second){
                if(i==samples.size())break;
                if(binding.get())samples[i]=RE::BSTSmartPointer<RE::BSScript::Object>(binding.get());
                ++i;
            }
        }
        // A static plant may have distinct native wrappers for the same handle.
        // Every binding must be a valid exact class for this role; no custom,
        // duplicate, null, oversized or generic/Critter opt-in.
        if(nativeClass&&bindingCount>0&&bindingCount<=2){
            const std::string_view expected{nativeClass};
            const bool formRole=expected=="Flora"||expected=="TreeObject"||expected=="Ingredient"||expected=="Activator"||expected=="FormList"||expected=="Potion";
            bool seenExact=false,seenForm=false,valid=true;
            for(std::size_t i=0;i<bindingCount;++i){
                const auto& script=samples[i];
                if(!script||!script->IsInitialized()||!script->IsValid()||script->GetHandle()!=handle){valid=false;break;}
                const auto* type=script->GetTypeInfo();
                const auto* name=type?type->GetName():nullptr;
                if(!name){valid=false;break;}
                const std::string_view actual{name};
                if(actual==expected&&!seenExact)seenExact=true;
                else if(formRole&&actual=="Form"&&!seenForm)seenForm=true;
                else {valid=false;break;}
            }
            // Ingredient and Activator require the exact specialized class.
            // Allow their observed Form+specialized pair in either order.
            if(valid&&(seenExact||(seenForm&&expected!="Ingredient"&&expected!="Activator"&&expected!="FormList"&&expected!="Potion"))){
                if(FlightDiagnostics::Details())SKSE::log::info("DEV gather script check: form={:08X} result=native_base_bindings role={} count={}",form->GetFormID(),nativeClass,bindingCount);
                return true;
            }
        }
        // A map entry alone is not a script binding. All other nonempty
        // entries, including unresolved/null bindings, remain rejected.
        if(bindingCount!=0){
            SKSE::log::info("DEV gather script check: form={:08X} reason=script_bindings_present count={}",form->GetFormID(),bindingCount);
            for(std::size_t i=0;i<bindingCount&&i<samples.size();++i){
                const auto& script=samples[i];
                if(!script){
                    SKSE::log::info("DEV gather script binding: form={:08X} index={} class={}",form->GetFormID(),i,"<null_binding>");
                    continue;
                }
                const bool initialized=script->IsInitialized(),valid=script->IsValid();
                const auto* type=initialized&&valid?script->GetTypeInfo():nullptr;
                const auto* name=type?type->GetName():nullptr;
                SKSE::log::info("DEV gather script binding: form={:08X} index={} class={} initialized={} valid={} handle_match={}",form->GetFormID(),i,name?name:"<unresolved_type>",initialized,valid,initialized&&valid&&script->GetHandle()==handle);
            }
            return false;
        }
        if(FlightDiagnostics::Details())SKSE::log::info("DEV gather script check: form={:08X} result=empty_binding_list",form->GetFormID());
        return true;
    }
    inline bool SafeWorldReference(RE::TESObjectREFR* ref,RE::Actor* wolf,bool allowDynamic,const char** reason=nullptr,bool allowPersistentPlant=false){
        const auto reject=[&](const char* why){if(reason)*reason=why;return false;};
        if(!ref||ref==wolf)return reject("reference_invalid");
        if(!ref->Is3DLoaded())return reject("reference_3d_unloaded");
        if(ref->IsDisabled())return reject("reference_disabled");
        if(ref->IsMarkedForDeletion())return reject("reference_deleted");
        if(!allowDynamic&&ref->IsDynamicForm())return reject("reference_dynamic");
        // Persistence is not a quest/ownership classification. The moving
        // Critter route may accept a dynamic reference even when persistent;
        // all live script, identity, ownership and alias checks still apply.
        // Static persistent references remain restricted to the plant route.
        if(ref->IsPersistent()&&!(allowDynamic?ref->IsDynamicForm():allowPersistentPlant))return reject("reference_persistent");
        if(ref->IsInitiallyDisabled()&&!(allowDynamic&&ref->IsDynamicForm()))return reject("reference_initially_disabled");
        if(ref->IsActivationBlocked())return reject("activation_blocked");
        if(ref->IsLocked())return reject("reference_locked");
        if(ref->IsOffLimits())return reject("reference_off_limits");
        if(ref->IsCrimeToActivate())return reject("activation_crime");
        if(ref->GetOwner())return reject("reference_owned");
        auto* base=ref->GetBaseObject();
        if(!base)return reject("base_missing");
        const auto baseID=base->GetFormID();
        if(PermanentlyExcludedSource(baseID)||excluded.contains(baseID))return reject("base_excluded");
        auto* cell=ref->GetParentCell();
        if(excluded.contains(ref->GetFormID()))return reject("reference_excluded");
        if(!cell)return reject("cell_missing");
        if(excluded.contains(cell->GetFormID()))return reject("cell_excluded");
        if(cell->GetOwner())return reject("cell_owned");
        auto& extra=ref->extraList; // CommonLib HasQuestObjectAlias is non-const.
        // Preserve the original order and all eight protections; report the
        // actual flag instead of the former undifferentiated reason.
        using Extra=RE::ExtraDataType;
        constexpr std::pair<Extra,const char*> protectedFlags[]{
            {Extra::kAliasInstanceArray,"protected_alias_instance_array"},
            {Extra::kFromAlias,"protected_from_alias"},
            {Extra::kLinkedRef,"protected_linked_ref"},
            {Extra::kEnableStateParent,"protected_enable_state_parent"},
            {Extra::kEnableStateChildren,"protected_enable_state_children"},
            {Extra::kActivateRef,"protected_activate_ref"},
            {Extra::kItemDropper,"protected_item_dropper"},
            {Extra::kOwnership,"protected_ownership"}};
        for(const auto& [flag,why]:protectedFlags)if(extra.HasType(flag))return reject(why);
        if(extra.HasQuestObjectAlias())return reject("quest_alias");
        return true;
    }
    // Called only after SafeWorldReference has passed; defer the VM work until
    // cheap geometry/interaction checks pass. Committed arrival still uses both.
    inline bool SafeScriptReference(RE::TESObjectREFR* ref,const char** reason=nullptr){
        if(!Unbound(ref)){if(reason)*reason="reference_script_or_vm_unavailable";return false;}
        if(!Unbound(ref->GetBaseObject())){if(reason)*reason="base_script_or_vm_unavailable";return false;}
        return true;
    }
    inline bool SafeReference(RE::TESObjectREFR* ref,RE::Actor* wolf,const char** reason=nullptr){
        return SafeWorldReference(ref,wolf,false,reason)&&SafeScriptReference(ref,reason);
    }
    // Read-only main-owner native critter metadata. This is NOT a receipt.
    // The test adapter must independently verify capacity and delivery.
    // A reference can be dynamic, but its source/produce forms must be stable.
    struct CritterSource {
        HarvestIdentity identity{};
        RE::TESBoundObject* produce=nullptr;
        unsigned declaredUnits=0;
        RE::BSTSmartPointer<RE::BSScript::Object> script; // only the committed receipt retains this instance
        bool Valid() const noexcept {return identity.ValidDeferred()&&produce&&declaredUnits;}
    };
    inline bool EqualScriptName(std::string_view a,std::string_view b) noexcept {
        if(a.size()!=b.size())return false;
        const auto lower=[](char c){return c>='A'&&c<='Z'?static_cast<char>(c-'A'+'a'):c;};
        for(std::size_t i=0;i<a.size();++i)if(lower(a[i])!=lower(b[i]))return false;
        return true;
    }
    inline Category CritterCategory(const RE::BSScript::ObjectTypeInfo* type){
        if(!type||!type->GetName())return Category::count;
        const std::string_view name=type->GetName();
        Category kind=Category::count;
        if(EqualScriptName(name,"CritterFish"))kind=Category::fish;
        else if(EqualScriptName(name,"CritterMoth")||EqualScriptName(name,"CritterDragonFly")||EqualScriptName(name,"Firefly"))kind=Category::insect;
        if(kind==Category::count)return kind;
        // Bounded ancestry; a matching name alone is not enough.
        for(unsigned depth=0;type&&depth<16;++depth,type=type->GetParent()){
            if(type->GetName()&&EqualScriptName(type->GetName(),"Critter"))return kind;
        }
        return Category::count;
    }
    // Read immutable script-type identity on the scan worker. Live lootable,
    // count and lifecycle properties are inspected only by the main owner.
    struct InsectBindingEvidence {const char* kind=nullptr;unsigned bindings=0;Category category=Category::count;};
    inline InsectBindingEvidence InspectInsectBindingEvidence(RE::TESObjectREFR* ref){
        if(!ref)return {};
        auto* vm=RE::BSScript::Internal::VirtualMachine::GetSingleton();
        auto* policy=vm?vm->GetObjectHandlePolicy():nullptr;
        if(!policy)return {};
        const auto handle=policy->GetHandleForObject(ref->GetFormType(),ref);
        if(handle==policy->EmptyHandle())return {};
        InsectBindingEvidence out{};
        RE::BSSpinLockGuard lock(vm->attachedScriptsLock);
        const auto entry=vm->attachedScripts.find(handle);
        if(entry==vm->attachedScripts.end())return {};
        for(const auto& binding:entry->second){
            // Bounded even for unexpected modded attachments. Neither store
            // a VM pointer outside the lock nor query an object's variables.
            if(++out.bindings>8)return {};
            auto* object=binding.get();
            const auto* type=object?object->GetTypeInfo():nullptr;
            const auto category=CritterCategory(type);
            if(category!=Category::insect&&category!=Category::fish)continue;
            const auto* name=type->GetName();
            const char* kind=EqualScriptName(name,"CritterMoth")?"CritterMoth":
                EqualScriptName(name,"CritterDragonFly")?"CritterDragonFly":category==Category::fish?"CritterFish":"Firefly";
            if(out.kind)return {}; // ambiguous critter bindings
            out.kind=kind;out.category=category;
        }
        return out;
    }
    inline RE::TESForm* CritterFormValue(const RE::BSScript::Variable* value,bool& valid){
        valid=false;
        if(!value)return nullptr;
        if(value->IsNoneObject()){valid=true;return nullptr;}
        if(!value->IsObject())return nullptr;
        if(!value->GetObject()){valid=true;return nullptr;}
        auto* form=value->Unpack<RE::TESForm*>();
        valid=form!=nullptr;return form;
    }
    inline CritterSource ReadCritterSource(RE::TESObjectREFR* ref,RE::Actor* wolf,RE::PlayerCharacter* player,const Settings& settings,const char** reason=nullptr){
        if(reason)*reason=nullptr;
        const auto reject=[&](const char* why)->CritterSource{if(reason)*reason=why;return {};};
        if(!ref||!wolf||!player||ref==player||!settings.enabled)return reject("critter_context");
        const char* protection=nullptr;
        if(!SafeWorldReference(ref,wolf,true,&protection))return reject(protection?protection:"reference_protection");
        auto* base=ref->GetBaseObject();
        if(FlightDiagnostics::Details())CompatibilityLog::Resource("critter_inspection",ref,base,nullptr,false);
        if(!base||base->IsDynamicForm()||!base->As<RE::TESObjectACTI>())return reject("critter_base");
        auto* cell=ref->GetParentCell();
        if(!cell||cell!=wolf->GetParentCell()||cell!=player->GetParentCell())return reject("critter_shared_cell");
        // A live Critter script belongs to the reference, not its ACTI base.
        // Accept exact native base wrappers (Form + Activator), not custom scripts.
        if(const auto* block=InteractionBlock(ref->GetFormID()))return reject(block);
        if(!Unbound(base,"Activator"))return reject("critter_base_bindings");
        auto* vm=RE::BSScript::Internal::VirtualMachine::GetSingleton();
        auto* policy=vm?vm->GetObjectHandlePolicy():nullptr;
        if(!policy)return reject("critter_vm_policy");
        const auto handle=policy->GetHandleForObject(ref->GetFormType(),ref);
        if(handle==policy->EmptyHandle())return reject("critter_empty_handle");
        RE::BSTSmartPointer<RE::BSScript::Object> script;
        {
            RE::BSSpinLockGuard lock(vm->attachedScriptsLock);
            const auto entry=vm->attachedScripts.find(handle);
            if(entry==vm->attachedScripts.end())return reject("critter_script_missing");
            // Exactly one attached script: do not opt other quest/activator
            // scripts into gathering simply because a Critter is also present.
            for(const auto& binding:entry->second){
                if(script||!binding.get())return reject("critter_script_count");
                script=RE::BSTSmartPointer<RE::BSScript::Object>(binding.get());
            }
        }
        if(!script||!script->IsInitialized()||!script->IsValid()||script->GetHandle()!=handle)return reject("critter_script_invalid");
        const auto* scriptType=script->GetTypeInfo();
        const auto kind=CritterCategory(scriptType);
        if(FlightDiagnostics::Details())SKSE::log::info("COMPAT critter ref={:08X} base={:08X} script={} category={}",ref->GetFormID(),base->GetFormID(),scriptType&&scriptType->GetName()?scriptType->GetName():"unknown",static_cast<unsigned>(kind));
        if((kind!=Category::insect&&kind!=Category::fish)||!Enabled(settings,kind))return reject("critter_category");
        // Use the VM's inherited variable lookup for stored auto-property
        // backing variables. Never invoke a property getter or foreign script.
        const auto* count=script->GetVariable(RE::BSFixedString("::lootableCount_var"));
        const auto* killed=script->GetVariable(RE::BSFixedString("bKilled"));
        if(!count||!count->IsInt()||count->GetSInt()<=0)return reject("critter_count");
        if(!killed||!killed->IsBool()||killed->GetBool())return reject("critter_killed_or_invalid");
        // Respect existing Skyrim critter reservation / deletion state, without
        // claiming or writing its AI variables. Missing optional deletion flags
        // are tolerated; an existing unknown or busy flag is not.
        const auto* reserved=script->GetVariable(RE::BSFixedString("::reserved_var"));
        const auto* deleting=script->GetVariable(RE::BSFixedString("bDeleting"));
        if(!reserved||!reserved->IsBool()||reserved->GetBool())return reject("critter_reserved_or_invalid");
        if(deleting&&(!deleting->IsBool()||deleting->GetBool()))return reject("critter_deleting_or_invalid");
        const auto units=static_cast<unsigned>(count->GetSInt());
        bool valid=false;
        auto* alternative=CritterFormValue(script->GetVariable(RE::BSFixedString("::nonIngredientLootable_var")),valid);
        if(!valid)return reject("critter_yield_property");
        RE::TESForm* item=nullptr;
        if(alternative){
            if(FlightDiagnostics::Details())CompatibilityLog::Form("critter_metadata",ref->GetFormID(),"yield_list",alternative);
            // Swimming fish may deliver raw food via a single-entry FormList.
            // Reject multi-item, nested, dynamic or script-extended lists: the
            // existing receipt tracks exactly one item identity and quantity.
            auto* list=alternative->As<RE::BGSListForm>();
            if(kind!=Category::fish||!list||list->IsDynamicForm()||excluded.contains(list->GetFormID())||
                list->scriptAddedFormCount||list->scriptAddedTempForms||list->forms.size()!=1||!Unbound(list,"FormList"))return reject("critter_yield_list");
            item=list->forms[0];
        }else{
            item=CritterFormValue(script->GetVariable(RE::BSFixedString("::lootable_var")),valid);
            if(!valid)return reject("critter_yield_property");
        }
        if(FlightDiagnostics::Details()){
            CompatibilityLog::Form("critter_metadata",ref->GetFormID(),"produce",item);
            if(item){
                if(auto* ingredient=item->As<RE::IngredientItem>())CompatibilityLog::Keywords(ref->GetFormID(),item->GetFormID(),*ingredient);
                else if(auto* food=item->As<RE::AlchemyItem>())CompatibilityLog::Keywords(ref->GetFormID(),item->GetFormID(),*food);
            }
        }
        if(!item||item->IsDynamicForm()||excluded.contains(item->GetFormID()))return reject("critter_yield_item");
        RE::TESBoundObject* produce=nullptr;
        if(auto* ingredient=item->As<RE::IngredientItem>();ingredient&&Unbound(item,"Ingredient"))produce=ingredient;
        else if(kind==Category::fish&&alternative){
            if(auto* food=item->As<RE::AlchemyItem>();food&&food->IsFood()&&Unbound(item,"Potion"))produce=food;
        }
        if(!produce||!std::isfinite(produce->GetWeight())||produce->GetWeight()<0)return reject("critter_yield_type_or_weight");
        const CritterSource result{{ref->GetFormID(),base->GetFormID(),produce->GetFormID(),wolf->GetFormID(),kind},produce,units,script};
        return result.Valid()?result:reject("critter_identity_invalid");
    }
    inline bool FinitePosition(const RE::NiPoint3& p){return std::isfinite(p.x)&&std::isfinite(p.y)&&std::isfinite(p.z);}
    inline void AuditInsectBinding(RE::TESObjectREFR* ref,RE::TESBoundObject* base,const RE::NiPoint3& origin,
        double actualRange,InsectEvidenceBudget& budget,std::array<RE::FormID,InsectEvidenceBudget::maxInspected>& refs){
        if(!ref||!base||!base->As<RE::TESObjectACTI>()||base->IsDynamicForm()||
            budget.inspected>=InsectEvidenceBudget::maxInspected||!std::isfinite(actualRange)||actualRange<=0)return;
        const auto refID=ref->GetFormID();
        const auto pos=ref->GetPosition();
        const auto distance=FinitePosition(pos)?origin.GetDistance(pos):-1.0f;
        const auto inspectedEnd=refs.begin()+budget.inspected;
        if(!refID||!std::isfinite(distance)||distance<0||distance>actualRange*70.0||
            std::find(refs.begin(),inspectedEnd,refID)!=inspectedEnd||!budget.TryInspect())return;
        refs[budget.inspected-1]=refID;
        const auto evidence=InspectInsectBindingEvidence(ref);
        if(evidence.kind&&evidence.category==Category::insect&&budget.Recognized())SKSE::log::info("DEV insect binding evidence: ref={:08X} base={:08X} script={} bindings={} distance_m={:.3f} activation=false",refID,base->GetFormID(),evidence.kind,evidence.bindings,distance/70.0);
    }
    struct Candidate {HarvestIdentity identity{};float distance=0;SourceKind kind=SourceKind::other;ResourcePoint position{};RE::ObjectRefHandle movingHandle{};};
    inline ResourceCache<Candidate> resourceCache;
    // Engine-facing launch data only. Handles do not keep raw references alive
    // between ticks. All lookups and future visual operations are on game thread.
    struct OrbLaunchTicket {
        RE::ObjectRefHandle wolf,source;
        OrbTarget target;
        unsigned declaredUnits=0; // Critter metadata only, never actual receipt evidence.
    };
    // The main-thread FlightPreview owner manages live flight cancellation.
    // This existing lifecycle entry point invalidates only the discovery cache.
    inline void CancelOrb() noexcept {resourceCache.Reset();}
    inline RE::FormID OrbArea(RE::TESObjectREFR* ref){
        auto* cell=ref?ref->GetParentCell():nullptr;
        if(!cell)return 0;
        if(cell->IsInteriorCell())return cell->GetFormID();
        auto* space=ref->GetWorldspace();return space?space->GetFormID():0;
    }
    // Static plants may use separately attached exterior cells for player and source.
    // Loaded 3D is checked by the callers; require attached cells and identical
    // worldspace for the relaxed case. Interiors still require the same cell.
    inline bool SameLoadedGatherArea(RE::TESObjectREFR* a,RE::TESObjectREFR* b){
        if(!a||!b)return false;
        const auto* ac=a->GetParentCell();const auto* bc=b->GetParentCell();
        if(!ac||!bc)return false;
        if(ac==bc)return true;
        if(ac->IsInteriorCell()||bc->IsInteriorCell()||!ac->IsAttached()||!bc->IsAttached())return false;
        const auto* space=a->GetWorldspace();return space&&space==b->GetWorldspace();
    }
    // A persistent reference can be stored in its world's persistent cell,
    // not in the attached grid cell that contains its actual position.
    // This is a *provisional* discovery predicate, not harvest permission.
    // No native position-to-cell lookup while the engine cell iterator is locked.
    inline bool PersistentPlantParent(RE::TESObjectREFR* source,RE::Actor* wolf){
        if(!source||!wolf||!source->IsPersistent()||source->IsDynamicForm())return false;
        auto* parent=source->GetParentCell();auto* wc=wolf->GetParentCell();
        if(!parent||!wc||parent->IsInteriorCell()||wc->IsInteriorCell()||!wc->IsAttached())return false;
        auto* space=wolf->GetWorldspace();
        return space&&source->GetWorldspace()==space&&parent==space->persistentCell&&parent!=wc;
    }
    inline bool PlantAreaCandidate(RE::TESObjectREFR* source,RE::Actor* wolf){
        return SameLoadedGatherArea(wolf,source)||PersistentPlantParent(source,wolf);
    }
    // Only the special persistent parent needs coordinate validation. Never
    // load a cell, move a reference, or accept a different worldspace.
    inline bool PhysicalPlantCellValid(RE::TESObjectREFR* source,RE::Actor* wolf,RE::TESObjectCELL* physical){
        if(!PersistentPlantParent(source,wolf)||!physical||physical==source->GetParentCell()||
            physical->IsInteriorCell()||!physical->IsAttached()||physical->GetRuntimeData().worldSpace!=wolf->GetWorldspace())return false;
        const auto pos=source->GetPosition();const auto* coords=physical->GetCoordinates();
        if(!coords||!FinitePosition(pos)||!std::isfinite(coords->worldX)||!std::isfinite(coords->worldY))return false;
        return pos.x>=coords->worldX&&pos.x<coords->worldX+4096.0f&&pos.y>=coords->worldY&&pos.y<coords->worldY+4096.0f;
    }
    // Called outside the cell iterator, at selected-target checks and arrival.
    // SafeWorldReference still checks the original parent; check the real
    // grid cell's ownership/exclusion as well before granting eligibility.
    inline RE::TESObjectCELL* ResolvePlantCell(RE::TESObjectREFR* source,RE::Actor* wolf){
        if(!source||!wolf)return nullptr;
        if(!PersistentPlantParent(source,wolf))return SameLoadedGatherArea(wolf,source)?source->GetParentCell():nullptr;
        const auto pos=source->GetPosition();auto* tes=RE::TES::GetSingleton();
        auto* physical=tes&&FinitePosition(pos)?tes->GetCell(pos):nullptr;
        const char* reason=!PhysicalPlantCellValid(source,wolf,physical)?"physical_cell_invalid":
            excluded.contains(physical->GetFormID())?"physical_cell_excluded":physical->GetOwner()?"physical_cell_owned":nullptr;
        if(reason){SKSE::log::info("DEV persistent plant cell blocked: ref={:08X} parent={:08X} physical={:08X} reason={}",
            source->GetFormID(),source->GetParentCell()->GetFormID(),physical?physical->GetFormID():0,reason);return nullptr;}
        return physical;
    }
    inline bool PlantCellAllowed(RE::TESObjectREFR* source,RE::Actor* wolf,RE::PlayerCharacter* player,double distance){
        return source&&wolf&&player&&std::isfinite(distance)&&distance>=0&&
            SameLoadedGatherArea(wolf,player)&&ResolvePlantCell(source,wolf);
    }
    inline OrbPoint OrbPosition(RE::TESObjectREFR* ref){
        const auto p=ref->GetPosition();return {p.x,p.y,p.z};
    }
    inline std::optional<OrbLaunchTicket> PrepareOrbLaunch(HarvestIdentity id,RE::Actor* wolf,RE::FormID area,double range){
        const auto reject=[&](const char* reason)->std::optional<OrbLaunchTicket>{SKSE::log::info("DEV gather reject: ref={:08X} stage=ticket reason={}",id.reference,reason);return std::nullopt;};
        if(!id.Valid()||!wolf||wolf->GetFormID()!=id.wolf||!area||OrbArea(wolf)!=area)return reject("wolf_identity_or_area");
        auto* source=RE::TESForm::LookupByID<RE::TESObjectREFR>(id.reference);
        if(!source||source==wolf||!source->Is3DLoaded()||source->IsDisabled()||source->IsMarkedForDeletion()||OrbArea(source)!=area)return reject("source_lifecycle_or_area");
        auto* base=source->GetBaseObject();const auto description=DescribeSource(base);
        if(!base||base->GetFormID()!=id.base||!description.produce||description.produce->GetFormID()!=id.produce||description.category!=id.category)return reject("source_identity_changed");
        const OrbTarget target{id,area,OrbPosition(wolf),OrbPosition(source)};
        // Validate geometry without starting a real flight or attaching graphics.
        OrbFlight probe;if(!probe.Begin(target,0,range)){
            const auto distance=target.origin.Distance(target.destination);
            SKSE::log::info("DEV gather geometry: ref={:08X} wolf_m={:.3f} limit_m={:.3f}",id.reference,distance/70.0,range/70.0);
            return reject(std::isfinite(distance)&&distance>range?"wolf_range":"invalid_orb_geometry");
        }
        auto wh=static_cast<RE::TESObjectREFR*>(wolf)->GetHandle(),sh=source->GetHandle();
        const auto w=wh.get(),r=sh.get();
        if(!w||!r||w.get()!=wolf||r.get()!=source)return reject("handle_identity");
        return OrbLaunchTicket{wh,sh,target};
    }
    // Fresh moving-source inspection produces an identity-bound handle and
    // launch snapshot together. No raw reference survives the scan pass.
    // This is geometry and eligibility, never permission to activate.
    inline std::optional<OrbLaunchTicket> PrepareCritterLaunch(const Candidate& candidate,RE::Actor* wolf,
        RE::PlayerCharacter* player,const LiveGatherContext& live){
        if(candidate.kind!=SourceKind::critter||(candidate.identity.category!=Category::insect&&candidate.identity.category!=Category::fish)||candidate.identity.produce||!candidate.identity.reference||!candidate.identity.base||!wolf||!player||
            !live.area||live.gate!=Gate::ready||!live.settings.enabled||!Enabled(live.settings,candidate.identity.category)||
            wolf->GetFormID()!=candidate.identity.wolf||OrbArea(wolf)!=live.area)return std::nullopt;
        const auto ref=candidate.movingHandle.get();
        if(!ref||ref->GetFormID()!=candidate.identity.reference||ref.get()==player||OrbArea(ref.get())!=live.area)return std::nullopt;
        const auto binding=InspectInsectBindingEvidence(ref.get());
        if(!binding.kind||binding.category!=candidate.identity.category||binding.bindings!=1)return std::nullopt;
        const auto* base=ref->GetBaseObject();
        if(!base||base->GetFormID()!=candidate.identity.base||!SafeWorldReference(ref.get(),wolf,true))return std::nullopt;
        const auto destination=OrbPosition(ref.get()),start=OrbPosition(wolf);
        const double range=Range(live.settings,live.baseRange)*70.0;
        if(!destination.Finite()||!start.Finite()||!std::isfinite(range)||range<=0||range>OrbFlight::maxRange||
            start.Distance(destination)>range)return std::nullopt;
        auto wh=static_cast<RE::TESObjectREFR*>(wolf)->GetHandle();const auto w=wh.get();
        if(!w||w.get()!=wolf)return std::nullopt;
        return OrbLaunchTicket{wh,candidate.movingHandle,{candidate.identity,live.area,start,destination},0};
    }
    // At committed arrival use the same handle and a fresh metadata snapshot.
    // No launch range, hunger, or combat check here. No mutation of scripts.
    inline CritterSource InspectCommittedCritter(const OrbLaunchTicket& ticket,RE::Actor* wolf,
        RE::PlayerCharacter* player,const Settings& settings,RE::FormID launchPlayerCell){
        const auto& id=ticket.target.identity;
        const auto reject=[&](const char* why)->CritterSource{
            SKSE::log::info("DEV committed critter rejected: ref={:08X} reason={}",id.reference,why);return {};
        };
        if(!id.ValidDeferred()||!ticket.declaredUnits||!wolf||!player||wolf->GetFormID()!=id.wolf||
            !ticket.target.area||OrbArea(wolf)!=ticket.target.area||!launchPlayerCell)return reject("ticket_or_wolf_area");
        const auto* cell=player->GetParentCell();
        if(!cell||cell->GetFormID()!=launchPlayerCell)return reject("player_cell_changed");
        const auto w=ticket.wolf.get(),ref=ticket.source.get();
        if(!w||w.get()!=wolf||!ref||ref.get()==player||ref->GetFormID()!=id.reference||OrbArea(ref.get())!=ticket.target.area)return reject("source_handle_or_area");
        const char* reason=nullptr;
        const auto metadata=ReadCritterSource(ref.get(),wolf,player,settings,&reason);
        if(!metadata.Valid())return reject(reason?reason:"metadata_invalid");
        if(metadata.identity!=id||metadata.declaredUnits!=ticket.declaredUnits)return reject("metadata_identity_or_yield_changed");
        return metadata;
    }
    // Lightweight lifecycle snapshot for a future active visual session. No
    // inventory, quest, script or ownership inspection here; that belongs once
    // at arrival. External caller must supply fresh gameplay eligibility.
    inline OrbObservation ObserveOrb(const OrbLaunchTicket& ticket,bool eligible){
        OrbObservation out{};
        const auto wolf=ticket.wolf.get(),source=ticket.source.get();
        if(!eligible||!wolf||!source||!wolf->Is3DLoaded()||!source->Is3DLoaded()||
            wolf->IsDisabled()||source->IsDisabled()||source->IsMarkedForDeletion())return out;
        const auto area=OrbArea(wolf.get());
        if(!area||OrbArea(source.get())!=area)return out;
        // Cheap flight observation only: the source/base/wolf identity is live.
        // Produce and category are the launch snapshot, NOT new safety evidence.
        // InspectTarget resolves and validates both afresh at actual arrival.
        auto* base=source->GetBaseObject();
        if(!base||base->GetFormID()!=ticket.target.identity.base||
            source->GetFormID()!=ticket.target.identity.reference||wolf->GetFormID()!=ticket.target.identity.wolf)return out;
        out.identity=ticket.target.identity;
        out.context={wolf->GetFormID(),area,source->GetFormID(),true,false};
        out.destination=OrbPosition(source.get());
        return out;
    }

    // Cheap produce classification shared by launch and committed arrival.
    // The complete script guard runs only after identity/capacity checks.
    // This is classification/eligibility only, NOT native yield/receiver evidence.
    inline NaturalSource InspectNaturalProduce(RE::TESObjectREFR* ref,const Settings& settings,const char** reason=nullptr){
        const auto reject=[&](const char* why)->NaturalSource{if(reason)*reason=why;return {};};
        if(!ref)return reject("reference_missing");
        const auto source=DescribeSource(ref->GetBaseObject());
        if(!Enabled(settings,source.category)||!source.produce)return reject("produce_or_category");
        if(Harvested(ref,source.kind))return reject("already_harvested");
        return source;
    }
    inline bool SafePlantScripts(RE::TESObjectREFR* ref,const NaturalSource& source,const char** reason=nullptr){
        const char* scriptReason=nullptr;
        // Called only for a classified native FLOR/TREE source after the
        // independent world/quest/ownership and produce checks. The base
        // role is derived from DescribeSource's actual FLOR/TREE type.
        // Generic and Critter paths never opt in.
        const char* baseClass=source.kind==SourceKind::flora?"Flora":source.kind==SourceKind::tree?"TreeObject":nullptr;
        if(!Unbound(ref,"ObjectReference"))scriptReason="reference_script_or_vm_unavailable";
        else if(!Unbound(ref->GetBaseObject(),baseClass))scriptReason="base_script_or_vm_unavailable";
        else if(!Unbound(source.produce,source.produce->As<RE::IngredientItem>()?"Ingredient":nullptr))scriptReason="produce_script_or_vm_unavailable";
        else return true;
        if(reason)*reason=scriptReason;
        SKSE::log::info("DEV gather plant script blocked: ref={:08X} base={:08X} produce={:08X} category={} reason={}",ref->GetFormID(),ref->GetBaseObject()->GetFormID(),source.produce->GetFormID(),Names[static_cast<unsigned>(source.category)],scriptReason?scriptReason:"script_protection");
        return false;
    }
    // Full source identity/protection recheck once at the visual endpoint.
    // The existing committed job, not the current moving radius, owns the target.
    // Current capacity and reserved energy are checked by the common actual
    // harvest transaction. This read-only check never mutates the source.
    inline bool InspectCommittedSource(const OrbLaunchTicket& ticket,RE::Actor* wolf,RE::PlayerCharacter* player,const Settings& settings){
        const auto& id=ticket.target.identity;
        const auto reject=[&](const char* reason){SKSE::log::info("DEV gather reject: ref={:08X} stage=arrival reason={}",id.reference,reason);return false;};
        if(!wolf||!player||!settings.enabled||!id.Valid()||wolf->GetFormID()!=id.wolf)return reject("committed_context_or_identity");
        const auto w=ticket.wolf.get(),ref=ticket.source.get();
        if(!w||w.get()!=wolf||!ref||ref.get()==player||ref->GetFormID()!=id.reference)return reject("committed_handle_or_identity");
        // Visual jobs retain their three original cell identities in the flight
        // lifecycle guard. Committed arrival requires a live shared area.
        const auto launchDistance=ticket.target.origin.Distance(ticket.target.destination);
        const auto currentDistance=OrbPosition(wolf).Distance(OrbPosition(ref.get()));
        if(!std::isfinite(launchDistance)||launchDistance<0||!PlantCellAllowed(ref.get(),wolf,player,currentDistance)||
            OrbArea(ref.get())!=ticket.target.area||OrbArea(wolf)!=ticket.target.area||OrbArea(player)!=ticket.target.area)return reject("committed_cell_or_area");
        const auto* base=ref->GetBaseObject();
        if(!base||base->GetFormID()!=id.base)return reject("committed_base_changed");
        const char* reason=nullptr;
        if(!SafeWorldReference(ref.get(),wolf,false,&reason,true))return reject(reason?reason:"reference_protection");
        if(const auto* block=InteractionBlock(id.reference))return reject(block);
        const auto source=InspectNaturalProduce(ref.get(),settings,&reason);
        if(!source.produce)return reject(reason?reason:"produce_missing");
        if(source.produce->GetFormID()!=id.produce||source.category!=id.category)return reject("committed_produce_or_category_changed");
        if(!SafePlantScripts(ref.get(),source,&reason))return reject(reason?reason:"plant_script_protection");
        return true;
    }

    // One complete target inspection after lightweight candidate selection.
    // The result is launch eligibility only, never permission to mutate a source.
    inline TargetSample InspectTarget(RE::FormID id,RE::Actor* wolf,RE::PlayerCharacter* player,const LiveGatherContext& live,const char*& block){
        TargetSample out{};out.area=live.area;out.gate=live.gate;
        const auto reject=[&](const char* reason){SKSE::log::info("DEV gather reject: ref={:08X} stage=inspect reason={}",id,reason);return out;};
        if(!wolf||!player||live.gate!=Gate::ready||!live.area)return reject("context");
        auto* ref=RE::TESForm::LookupByID<RE::TESObjectREFR>(id);
        if(!ref||ref==player)return reject("reference_missing_or_player");
        if(FlightDiagnostics::Details()){
            auto* base=ref->GetBaseObject();RE::TESBoundObject* rawProduce=nullptr;
            if(base){if(auto* flora=base->As<RE::TESFlora>())rawProduce=flora->produceItem;
                else if(auto* tree=base->As<RE::TESObjectTREE>())rawProduce=tree->produceItem;}
            CompatibilityLog::Resource("plant_inspection",ref,base,rawProduce);
        }
        auto* cell=ref->GetParentCell();auto* wolfCell=wolf->GetParentCell();
        if(!SameLoadedGatherArea(wolf,player)||!PlantAreaCandidate(ref,wolf))return reject("cell_or_area_mismatch");
        const char* reason=nullptr;
        if(!SafeWorldReference(ref,wolf,false,&reason,true))return reject(reason?reason:"reference_protection");
        if((block=InteractionBlock(id)))return reject(block);
        if(wolfCell->IsInteriorCell()){
            if(cell!=wolfCell)return reject("interior_cell_mismatch");
        }else{
            if(cell->IsInteriorCell())return reject("interior_exterior_mismatch");
            const auto* wolfSpace=wolf->GetWorldspace();
            if(!wolfSpace||ref->GetWorldspace()!=wolfSpace)return reject("worldspace_mismatch");
        }
        const auto origin=wolf->GetPosition(),pos=ref->GetPosition();
        if(!FinitePosition(origin)||!FinitePosition(pos))return reject("nonfinite_position");
        // Three-dimensional range is sufficient; only the wolf needs LOS,
        // checked by the common direct/flight dispatcher.
        out.distance=origin.GetDistance(pos);
        if(!std::isfinite(out.distance)||out.distance>Range(live.settings,live.baseRange)*70.0){
            SKSE::log::info("DEV gather geometry: ref={:08X} wolf_m={:.3f} limit_m={:.3f}",id,out.distance/70.0,Range(live.settings,live.baseRange));
            return reject("wolf_range");
        }
        if(!PlantCellAllowed(ref,wolf,player,out.distance))return reject("plant_cell_or_area_invalid");
        const auto source=InspectNaturalProduce(ref,live.settings,&reason);
        if(!source.produce)return reject(reason?reason:"produce_protection");
        if(!Fits(live.weight,live.capacity,source.produce->GetWeight(),kPlantTestHeadroom,live.energy,live.unitCost))return reject("test_headroom_or_energy");
        if(!SafePlantScripts(ref,source,&reason))return reject(reason?reason:"plant_script_protection");
        out.identity={id,ref->GetBaseObject()->GetFormID(),source.produce->GetFormID(),wolf->GetFormID(),source.category};
        out.safe=true;return out;
    }
    enum class ResourceDispatch { target_rejected, pending, direct_harvested, flight_started };
    // Candidate discovery and inspection remain read-only. Only the final
    // selected ticket may be handed to the guarded route backend.
    template<class RefreshContext,class RouteResource>
    inline ScanOutcome ScanNatural(RE::Actor* wolf,RE::PlayerCharacter* player,RefreshContext&& refresh, bool& searchedWorld,bool collectDue,RouteResource&& routeResource,unsigned availableMask=kScannable){
        searchedWorld=false;
        const auto incomplete=[&](const char* reason){if(collectDue)SKSE::log::info("DEV gather scan blocked: reason={}",reason);return ScanOutcome::incomplete;};
        const auto snapshot=Read();auto s=snapshot.settings;s.mask&=availableMask&kAll;const auto actualRange=Range(s,snapshot.Collection().range);
        auto* tes=RE::TES::GetSingleton();auto* cell=player?player->GetParentCell():nullptr;
        if(!tes)return incomplete("world_unavailable");
        if(!cell)return incomplete("player_cell_missing");
        if(!wolf)return incomplete("wolf_missing");
        if(!player)return incomplete("player_missing");
        if(player->IsSprinting())return incomplete("player_sprinting");
        if(!s.enabled)return incomplete("disabled");
        if(!s.mask)return incomplete("no_available_categories");
        if(actualRange<=0)return incomplete("range_zero");
        if(!interactionRegistered)return incomplete("interaction_observer_missing");
        if(!MenusClear())return incomplete("menu_blocked");
        const auto origin=wolf->GetPosition();if(!FinitePosition(origin))return incomplete("wolf_position_invalid");
        const bool interior=cell->IsInteriorCell();
        const auto* space=interior?nullptr:player->GetWorldspace();
        const auto playerCellID=cell->GetFormID();
        const auto initialArea=interior?playerCellID:(space?space->GetFormID():0);
        if(!initialArea)return incomplete("area_missing");
        const auto* wc=wolf->GetParentCell();if(!wc||!SameLoadedGatherArea(wolf,player))return incomplete("wolf_cell_or_area_mismatch");
        const ResourceCacheKey cacheKey{wolf->GetFormID(),playerCellID,wc->GetFormID(),s.mask,actualRange};
        const ResourcePoint point{origin.x,origin.y,origin.z};
        const auto now=static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
        const auto cacheQuery=resourceCache.Evaluate(cacheKey,now,point);
        if(!collectDue&&resourceCache.HasReachable(cacheKey,point,cacheQuery))return ScanOutcome::incomplete;
        // Moving references cannot be reused from the static 60-second cache.
        // Only a collect-due pass with an available deferred backend may inspect them.
        const bool discoverMoving=collectDue&&(s.mask&(kAll&~kScannable));
        ScanCandidates<Candidate,64> candidates;
        // A permitted moving scan replaces the cached list. Materialize it
        // only if it can actually be used (static selection or throttled scan).
        if(collectDue&&!discoverMoving) resourceCache.FillReachable(cacheKey,point,cacheQuery,candidates);
        bool reused=!candidates.empty();
        const auto radius=static_cast<float>(cacheQuery.discoveryRange*70.0);
        unsigned visited=0,eligible=0,rejected=0,interactionRejected=0,unknown=0,harvested=0;
        // Detailed discovery sampling is optional, independent of selection.
#if defined(SHADOWWOLF_VERBOSE_GATHER) && SHADOWWOLF_VERBOSE_GATHER
        const bool detailedScan=FlightDiagnostics::writable.load(std::memory_order_relaxed);
#else
        const bool detailedScan=FlightDiagnostics::Details();
#endif
        // Bounded development-only samples, emitted after the world iterator.
        // Prefetch does not populate them or log; no extra scan or VM lookup.
        struct UnknownProduceSample {RE::FormID ref=0,base=0,produce=0;SourceKind kind=SourceKind::other;const char* reason=nullptr;bool lowPriority=false;};
        std::array<UnknownProduceSample,8> unknownSamples{};
        std::size_t unknownSampleCount=0;
        // Bounded explanations for plants that never reach InspectTarget.
        // Only a real due scan samples these; no extra world iteration or VM lookup.
        struct PlantFilterSample {RE::FormID ref,base,cell;double distance;const char* reason;bool persistent,attached,lowPriority;};
        std::array<PlantFilterSample,8> plantFilterSamples{};
        std::size_t plantFilterCount=0;
        unsigned plantFiltered=0;
        const auto notePlantFilter=[&](RE::TESObjectREFR* ref,const char* why){
            if(!detailedScan||!collectDue||!ref)return;
            auto* base=ref->GetBaseObject();
            if(!base)return;
            // Native type and produce metadata only. Never inspect a script
            // just to explain an early rejection. Prefer real produce samples
            // over the ordinary trees which otherwise dominate the log.
            if(!base->As<RE::TESFlora>()&&!base->As<RE::TESObjectTREE>())return;
            ++plantFiltered;
            const bool low=!DescribeSource(base).produce;
            auto slot=plantFilterCount;
            if(slot==plantFilterSamples.size()&&!low){
                for(std::size_t i=0;i<plantFilterCount;++i){
                    if(plantFilterSamples[i].lowPriority){slot=i;break;}
                }
            }
            if(slot==plantFilterSamples.size())return;
            const auto* sourceCell=ref->GetParentCell();
            const auto pos=ref->GetPosition();
            const auto distance=FinitePosition(pos)?static_cast<double>(origin.GetDistance(pos))/70.0:-1.0;
            plantFilterSamples[slot]={ref->GetFormID(),base->GetFormID(),sourceCell?sourceCell->GetFormID():0,
                std::isfinite(distance)?distance:-1.0,why,ref->IsPersistent(),sourceCell&&sourceCell->IsAttached(),low};
            if(slot==plantFilterCount)++plantFilterCount;
        };
        // Only collect-due scans emit the diagnostic summary below.
        const auto start=collectDue?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
        auto* scanUI=collectDue?RE::UI::GetSingleton():nullptr;
        const bool quickLootOpen=scanUI&&scanUI->IsMenuOpen("LootMenu");
        if(!reused||discoverMoving){
        if(!PermitWorldSearch(now)){
            if(discoverMoving){
                resourceCache.FillReachable(cacheKey,point,cacheQuery,candidates);
                reused=!candidates.empty();
            }
            if(!reused){
                if(collectDue){SKSE::log::info("DEV gather scan blocked: reason={}","world_search_throttled_no_cached_target");return ScanOutcome::search_deferred;}
                return ScanOutcome::incomplete;
            }
        }else{
        searchedWorld=true;
        if(reused)candidates.Clear();
        reused=false;
        // Allocate the second bounded list only on an explicitly enabled moving pass.
        auto moving=discoverMoving?std::make_unique<ScanCandidates<Candidate,64>>():nullptr;
        std::unordered_set<RE::FormID> seen;
        unsigned exteriorPlantCandidates=0;
        InsectEvidenceBudget insectEvidence;
        std::array<RE::FormID,InsectEvidenceBudget::maxInspected> insectEvidenceRefs{};
        const bool auditInsects=collectDue&&Enabled(snapshot.settings,Category::insect)&&!(availableMask&(1u<<static_cast<unsigned>(Category::insect)));
        tes->ForEachReferenceInRange(wolf,radius,[&](RE::TESObjectREFR* ref){
            // No mutation in the cell iterator; callback work is bounded.
            if(++visited>2048)return RE::BSContainer::ForEachResult::kStop;
            if(!ref||ref==wolf||ref==player)return RE::BSContainer::ForEachResult::kContinue;
            if(ref->IsDisabled()){notePlantFilter(ref,"discovery_disabled");return RE::BSContainer::ForEachResult::kContinue;}
            if(!ref->Is3DLoaded()){notePlantFilter(ref,"discovery_3d_unloaded");return RE::BSContainer::ForEachResult::kContinue;}
            // Static plants may span attached cells in the same exterior area.
            // Critter still requires all three references in one cell.
            const bool wolfSourceCell=ref->GetParentCell()==wc;
            const bool sharedCell=wolfSourceCell&&wc==cell;
            if(!wolfSourceCell&&!PlantAreaCandidate(ref,wolf)){
                notePlantFilter(ref,"discovery_cell_or_area");return RE::BSContainer::ForEachResult::kContinue;
            }
            auto* base=ref->GetBaseObject();
            const auto source=DescribeSource(base);
            if(auditInsects&&sharedCell&&source.kind==SourceKind::other)
                AuditInsectBinding(ref,base,origin,actualRange,insectEvidence,insectEvidenceRefs);
            if(source.kind!=SourceKind::other&&source.category==Category::count){
                ++unknown;
                if(detailedScan&&collectDue){
                    // Ordinary TREE records without produce can dominate the
                    // sample budget. Keep counting them, but let any other
                    // unknown-yield reason displace a low-priority sample.
                    // No classification or selection changes, no extra scan.
                    const bool low=source.kind==SourceKind::tree&&!source.produce;
                    auto slot=unknownSampleCount;
                    if(slot==unknownSamples.size()&&!low){
                        for(std::size_t i=0;i<unknownSampleCount;++i){
                            if(unknownSamples[i].lowPriority){slot=i;break;}
                        }
                    }
                    if(slot<unknownSamples.size()){
                        const auto* why=!source.produce?"missing_produce":source.produce->IsDynamicForm()?"dynamic_produce":excluded.contains(source.produce->GetFormID())?"excluded_produce":!source.produce->As<RE::IngredientItem>()?"not_ingredient":"ingredient_not_classified";
                        unknownSamples[slot]={ref->GetFormID(),base->GetFormID(),source.produce?source.produce->GetFormID():0,source.kind,why,low};
                        if(slot==unknownSampleCount)++unknownSampleCount;
                    }
                }
            }
            if(sharedCell&&moving&&source.kind==SourceKind::other&&base&&base->As<RE::TESObjectACTI>()){
                const auto pos=ref->GetPosition();
                if(!FinitePosition(pos))return RE::BSContainer::ForEachResult::kContinue;
                const auto d=origin.GetDistance(pos);
                if(!std::isfinite(d)||d>actualRange*70.0)return RE::BSContainer::ForEachResult::kContinue;
                const auto binding=InspectInsectBindingEvidence(ref);
                if(!binding.kind||binding.bindings!=1||!SafeWorldReference(ref,wolf,true)||!Enabled(s,binding.category))return RE::BSContainer::ForEachResult::kContinue;
                auto handle=ref->GetHandle();const auto resolved=handle.get();
                if(!resolved||resolved.get()!=ref)return RE::BSContainer::ForEachResult::kContinue;
                const auto referenceID=ref->GetFormID();
                if(!seen.insert(referenceID).second)return RE::BSContainer::ForEachResult::kContinue;
                ++eligible;
                // FillReachable returns squared distances for static candidates.
                // Compare both lists in that same unit when they are merged.
                const ResourcePoint position{pos.x,pos.y,pos.z};
                const auto distance2=static_cast<float>(position.Distance2(point));
                moving->Add(Candidate{{referenceID,base->GetFormID(),0,cacheKey.owner,binding.category},distance2,SourceKind::critter,position,handle});
                return RE::BSContainer::ForEachResult::kContinue;
            }
            if(!Enabled(s,source.category)||!source.produce){
                // Unknown produce already has a separate bounded diagnostic.
                if(source.produce&&source.category!=Category::count)notePlantFilter(ref,"discovery_category_disabled");
                else if(source.kind==SourceKind::other)notePlantFilter(ref,"discovery_base_excluded_or_dynamic");
                return RE::BSContainer::ForEachResult::kContinue;
            }
            if(Harvested(ref,source.kind)){++harvested;notePlantFilter(ref,"discovery_already_harvested");return RE::BSContainer::ForEachResult::kContinue;}
            const auto pos=ref->GetPosition();if(!FinitePosition(pos)){notePlantFilter(ref,"discovery_position_invalid");return RE::BSContainer::ForEachResult::kContinue;}
            const auto d=origin.GetDistance(pos);if(!std::isfinite(d)||d>radius){notePlantFilter(ref,"discovery_outside_search_radius");return RE::BSContainer::ForEachResult::kContinue;}
            const auto referenceID=ref->GetFormID();
            if(!seen.insert(referenceID).second)return RE::BSContainer::ForEachResult::kContinue;
            ++eligible;
            if(detailedScan&&!wolfSourceCell)++exteriorPlantCandidates;
            const Candidate candidate{{referenceID,base->GetFormID(),source.produce->GetFormID(),cacheKey.owner,source.category},d,source.kind,{pos.x,pos.y,pos.z}};
            candidates.Add(candidate);
            return RE::BSContainer::ForEachResult::kContinue;
        });
        if(auditInsects)SKSE::log::info("DEV insect discovery evidence: inspected={} recognized={} reported={} cap={} activation=false",insectEvidence.inspected,insectEvidence.recognized,insectEvidence.reported,InsectEvidenceBudget::maxInspected);
        if(detailedScan&&collectDue&&exteriorPlantCandidates)SKSE::log::info("DEV gather exterior candidates: count={} wolf_cell={:08X} player_cell={:08X}",exteriorPlantCandidates,wc->GetFormID(),playerCellID);
        if(detailedScan)for(std::size_t i=0;i<unknownSampleCount;++i){
            const auto& sample=unknownSamples[i];
            SKSE::log::info("DEV gather unknown produce: ref={:08X} base={:08X} produce={:08X} type={} reason={}",sample.ref,sample.base,sample.produce,sample.kind==SourceKind::flora?"FLOR":"TREE",sample.reason);
            CompatibilityLog::Sample("unknown_produce",sample.ref,sample.base,sample.produce);
        }
        if(detailedScan&&collectDue&&plantFiltered){
            SKSE::log::info("DEV gather plant prefilter: count={} samples={} wolf_cell={:08X} player_cell={:08X} search_m={:.2f} collect_m={:.2f}",plantFiltered,plantFilterCount,wc->GetFormID(),playerCellID,radius/70.0,actualRange);
            for(std::size_t i=0;i<plantFilterCount;++i){
                const auto& sample=plantFilterSamples[i];
                SKSE::log::info("DEV gather plant prefilter reject: ref={:08X} base={:08X} cell={:08X} wolf_m={:.3f} reason={} persistent={} cell_attached={}",sample.ref,sample.base,sample.cell,sample.distance,sample.reason,sample.persistent,sample.attached);
                CompatibilityLog::Sample("plant_prefilter",sample.ref,sample.base,0);
            }
        }
        resourceCache.Store(cacheKey,now,point,candidates);
        if(collectDue) resourceCache.FillReachable(cacheKey,point,resourceCache.Evaluate(cacheKey,now,point),candidates);
        if(moving)for(const auto& candidate:*moving)candidates.Add(candidate); // after caching, never persist moving positions
        }}
        if(!collectDue)return visited>2048?ScanOutcome::incomplete:(eligible?ScanOutcome::candidate:ScanOutcome::empty);
        candidates.Sort([](const auto& a,const auto& b){return a.distance<b.distance||(a.distance==b.distance&&a.identity.reference<b.identity.reference);});
        const auto summary=[&](const char* result){SKSE::log::info("DEV natural scan: result={} cached={} radius_m={:.2f} visited={} discovered={} selected={} rejected={} interaction_rejected={} unknown_produce={} already_harvested={} quickloot_open={} ms={:.3f}",result,reused,radius/70.0,visited,eligible,candidates.end()-candidates.begin(),rejected,interactionRejected,unknown,harvested,quickLootOpen,std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count());};
        if(candidates.empty()){summary("no_safe_target");return visited>2048||eligible>0?ScanOutcome::incomplete:ScanOutcome::empty;}
        // Refresh global eligibility and inventory once for this synchronous,
        // read-only pass. No approach, activation or other mutation in the loop.
        const auto live=refresh();
        if(live.gate!=Gate::ready){Interrupt(live.gate);summary("gate_closed");return incomplete(GateName(live.gate));}
        if(live.area!=initialArea){Interrupt(Gate::context);summary("context_changed");return ScanOutcome::incomplete;}
        for(auto it=candidates.begin();it!=candidates.end();++it){
            const auto& candidate=*it;
            // One fresh inspection for the selected route. Movement is not
            // cached across passes; the common dispatch is used exactly once.
            std::optional<OrbLaunchTicket> ticket;
            if(candidate.kind==SourceKind::critter){
                ticket=PrepareCritterLaunch(candidate,wolf,player,live);
            }else{
                resourceCache.Remove(candidate.identity.reference);
                const char* block=nullptr;
                const auto checked=InspectTarget(candidate.identity.reference,wolf,player,live,block);
                if(!checked.Valid()||checked.identity!=candidate.identity){
                    ++rejected;
                    if(block)++interactionRejected;
                    if(checked.Valid())SKSE::log::info("DEV gather reject: ref={:08X} stage=inspect reason=cached_identity_changed",candidate.identity.reference);
                    continue;
                }
                if(FlightDiagnostics::Details())SKSE::log::info("DEV natural candidate: ref={:08X} base={:08X} produce={:08X} category={} type={} harvested=false weight_before={:.5f} energy_before={:.5f} unit_cost={:.5f} result=eligible_native_plant_target",checked.identity.reference,checked.identity.base,checked.identity.produce,Names[static_cast<unsigned>(checked.identity.category)],candidate.kind==SourceKind::flora?"FLOR":"TREE",live.weight,live.energy,live.unitCost);
                ticket=PrepareOrbLaunch(checked.identity,wolf,live.area,Range(live.settings,live.baseRange)*70.0);
                if(ticket&&FlightDiagnostics::Details())SKSE::log::info("DEV gather geometry: ref={:08X} wolf_m={:.3f} limit_m={:.3f}",checked.identity.reference,ticket->target.origin.Distance(ticket->target.destination)/70.0,Range(live.settings,live.baseRange));
            }
            if(!ticket){++rejected;SKSE::log::info("DEV orb resource ticket unavailable: ref={:08X}",candidate.identity.reference);continue;}
            // Exactly one visual spawn attempt per due scan, outside iteration.
            const auto routed=routeResource(*ticket,live,candidate.kind,
                std::span<const Candidate>(it+1,candidates.end()));
            // Geometry/target rejection may select the next existing candidate.
            // A pending backend or any spawn attempt consumes this due cycle;
            // never retry a visual spawn with a different target in this pass.
            if(routed==ResourceDispatch::target_rejected){++rejected;SKSE::log::info("DEV gather reject: ref={:08X} stage=dispatch reason=route_rejected",candidate.identity.reference);continue;}
            if(Read().settings.enabled)Interrupt(routed==ResourceDispatch::pending?Gate::validation_pending:Gate::ready);
            summary(routed==ResourceDispatch::flight_started?"resource_flight_started":
                routed==ResourceDispatch::direct_harvested?"resource_direct_harvested":"validation_pending");return ScanOutcome::candidate;
        }
        summary("no_safe_target");
        // Every cached static candidate was rejected and removed. No world
        // iterator ran in this attempt: preserve due credit until the normal
        // cadence allows a fresh search, rather than charging another interval.
        // Gate closures and pending/started routes return above; real scans
        // still consume the attempt, even if every discovered target fails.
        if(reused&&!searchedWorld){
            SKSE::log::info("DEV gather scan deferred: reason={} rejected={}","cached_targets_exhausted",rejected);
            return ScanOutcome::search_deferred;
        }
        return ScanOutcome::incomplete; // candidates existed; rejection may be transient
    }
}
