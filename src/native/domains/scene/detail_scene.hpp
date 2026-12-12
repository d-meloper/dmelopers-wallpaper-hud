#pragma once

#include "detail_scene_state.hpp"
#include "native/domains/editor/edit_mode_scene.hpp"
#include "native/domains/persistence/profile_journal.hpp"
#include "native/domains/persistence/scene_snapshot.hpp"

#include <iterator>

namespace hud::detail_scene {

using NameMapping=std::map<std::wstring,std::wstring,std::less<>>;

inline Registry readRegistry(const SceneSnapshot& snapshot) {
    return readRegistry(snapshot.metadataRoot());
}

inline std::optional<ObjectId> findContent(const Registry& registry,const SceneSnapshot& snapshot,std::wstring_view name) {
    for (const auto id:registry.contents) {
        const auto* object=snapshot.object(id);
        if (object && object->name==name) return id;
    }
    return {};
}

inline std::vector<std::wstring> orderedNames(const Registry& registry,const SceneSnapshot& snapshot) {
    std::vector<std::wstring> names;
    for (const auto id:registry.contents)
        if (const auto* object=snapshot.object(id)) names.push_back(object->name);
    return names;
}

namespace model_detail {
using Json=nlohmann::json;
using edit_mode::scene_detail::SceneIndex;

struct NumberedName {
    std::wstring_view base;
    std::uint64_t next{2};
};

inline NumberedName numberedName(std::wstring_view name) {
    const auto prefix=name.rfind(L" (");
    if (prefix==name.npos || !prefix || name.back()!=L')') return {name};
    const auto number=name.substr(prefix+2,name.size()-prefix-3);
    if (number.empty() || number.front()==L'0') return {name};
    std::uint64_t ordinal{};
    for (const auto digit:number) {
        if (digit<L'0' || digit>L'9' || ordinal>(UINT64_MAX-1-(digit-L'0'))/10) return {name};
        ordinal=ordinal*10+(digit-L'0');
    }
    return ordinal>=2?NumberedName{name.substr(0,prefix),ordinal+1}:NumberedName{name};
}

inline std::wstring withOrdinal(std::wstring_view base,std::uint64_t ordinal) {
    const auto suffix=L" ("+std::to_wstring(ordinal)+L")";
    auto length=std::min(base.size(),stateLimits::stringUnits-suffix.size());
    // Keep a complete UTF-16 character if a maximal input needs a suffix.
    if (length<base.size() && base[length]>=0xdc00 && base[length]<=0xdfff) --length;
    return std::wstring(trimName(base.substr(0,length)))+suffix;
}

inline Json sceneMetadata(const ProbeState& scene) {
    return scene.libraryMetadata.empty()?Json{{"version",2},{"instances",Json::array()}}:
        Json::parse(scene.libraryMetadata);
}

inline bool updateRegistryMetadata(Json& metadata,const Registry& registry) {
    bool changed=false;
    if (const auto origins=metadata.find(presetOriginsKey);origins!=metadata.end()) {
        if (origins->is_object()) {
            const std::set<ObjectId> contents(registry.contents.begin(),registry.contents.end());
            for (auto preset=origins->begin();preset!=origins->end();) {
                if (preset->is_object()) for (auto section=preset->begin();section!=preset->end();) {
                    if (section->is_number_unsigned() && contents.contains(section->get<ObjectId>())) ++section;
                    else { section=preset->erase(section); changed=true; }
                }
                if (!preset->is_object() || preset->empty()) { preset=origins->erase(preset); changed=true; }
                else ++preset;
            }
        }
        if (!origins->is_object() || origins->empty()) { metadata.erase(origins); changed=true; }
    }
    if (registry.root) {
        auto& section=metadata[metadataKey];
        section={{"rootId",registry.root},{"backdropId",registry.backdrop},{"contentIds",registry.contents}};
        if (!registry.automaticEntrance.empty()) section["automaticEntranceIds"]=registry.automaticEntrance;
        if (!registry.disabledOpenEffectIds.empty()) {
            // Asset replacement can retire a content root before reattaching its successors.
            const std::set<ObjectId> contents(registry.contents.begin(),registry.contents.end());
            std::set<ObjectId> disabled;
            std::ranges::set_intersection(contents,registry.disabledOpenEffectIds,std::inserter(disabled,disabled.end()));
            if (!disabled.empty()) section["disabledOpenEffectIds"]=std::move(disabled);
        }
    } else if (!metadata.erase(metadataKey)) return changed;
    return true;
}

inline void writeMetadata(ProbeState& scene,const Json& metadata) {
    auto serialized=metadata.dump();
    if (serialized.size()>stateLimits::metadataBytes) throw HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
    scene.libraryMetadata=std::move(serialized);
}

inline void writeRegistry(ProbeState& scene,const Registry& registry) {
    if (!registry.root && scene.libraryMetadata.empty()) return;
    auto metadata=sceneMetadata(scene);
    if (updateRegistryMetadata(metadata,registry)) writeMetadata(scene,metadata);
}

inline void makeRoomForObjects(ProbeState& scene,std::size_t count,const Json* metadata=nullptr) {
    if (scene.objects.size()>stateLimits::objects || count>stateLimits::objects-scene.objects.size()) throw E_BOUNDS;
    initializeSceneIdentity(scene,metadata);
    requireObjectIdCapacity(scene.nextObjectId,count);
    scene.objects.reserve(scene.objects.size()+count);
}

inline SavedObject structuralObject(ProbeState& scene,std::wstring name) {
    SavedObject object;
    object.id=reserveObjectId(scene.nextObjectId);
    object.name=std::move(name);
    auto& pose=object.transform;
    pose.sortingLayer=SortingLayer::Inventory;
    pose.hoverEnabled=pose.dragEnabled=false;
    // These objects have no authored order. Give them an unused key without
    // renumbering any of the existing objects in that layer.
    std::set<std::int64_t> orders;
    for (const auto& existing:scene.objects)
        if (existing.transform.sortingLayer==pose.sortingLayer) orders.insert(existing.transform.loadOrder);
    while (orders.contains(pose.loadOrder)) ++pose.loadOrder;
    return object;
}

inline void addShell(ProbeState& scene,Registry& registry) {
    auto root=structuralObject(scene,rootDisplayName);
    registry.root=root.id;
    scene.objects.push_back(std::move(root));
    auto backdrop=structuralObject(scene,backdropDisplayName);
    registry.backdrop=backdrop.id;
    backdrop.transform.leftClickAllowed=backdrop.transform.rightClickAllowed=true;
    backdrop.transform.blockEditInput=true;
    backdrop.basic.rectangle=RectangleComponent{64,64,0,backdropOpacity,true};
    scene.objects.push_back(std::move(backdrop));
    scene.links.push_back({registry.root,registry.backdrop});
}

inline void removeObjects(ProbeState& scene,const std::set<ObjectId>& removed) {
    std::erase_if(scene.objects,[&](const auto& object){return removed.contains(object.id);});
    std::erase_if(scene.links,[&](const auto& link){return removed.contains(link.parent) || removed.contains(link.child);});
    if (removed.contains(scene.selectedId)) scene.selectedId=UINT64_MAX;
    if (scene.selectedHighlight && removed.contains(*scene.selectedHighlight)) scene.selectedHighlight.reset();
}

inline void rejectSurvivingReferences(const ProbeState& scene,const std::set<ObjectId>& removed) {
    for (const auto& object:scene.objects)
        if (!removed.contains(object.id) && edit_mode::scene_detail::referencesRemoval(object,removed)) throw E_ACCESSDENIED;
}

inline void requireSceneSettings(const Json& metadata) {
    // The authored asset workspace has its own script ownership transaction.
    // The general scene panel may display that workspace without changing its definition.
    if (metadata.contains(asset_script::workspaceKey)) throw E_ACCESSDENIED;
}

inline void dropExactMembership(Json& metadata,const std::set<ObjectId>& removed) {
    auto& instances=metadata.at("instances");
    const auto origins=edit_mode::readSceneEditsFromJson(metadata).objects;
    std::set<std::string> survivingInstanceOrigins;
    for (const auto& [_,origin]:origins) survivingInstanceOrigins.insert(origin.instanceId);
    for (auto instance=instances.begin();instance!=instances.end();) {
        auto& elements=instance->at("elements");
        bool dropped=false;
        auto next=instance->value("nextStableId",ObjectId{1});
        for (auto entry=elements.begin();entry!=elements.end();) {
            next=std::max(next,stateUnsigned(entry.key())+1);
            if (!removed.contains(stateUnsigned(entry.value()))) { ++entry; continue; }
            // The scene loses this membership without an asset-deletion
            // tombstone. Keep the same stable allocator high-water.
            entry=elements.erase(entry);
            dropped=true;
        }
        if (dropped && elements.empty() && !survivingInstanceOrigins.contains(instance->at("id").get<std::string>())) {
            instance=instances.erase(instance);
        } else {
            if (dropped) (*instance)["nextStableId"]=next;
            ++instance;
        }
    }
}
} // namespace model_detail

inline std::wstring allocateName(Names& used,std::wstring_view requested) {
    requested=trimName(requested);
    if (!validName(requested)) throw E_INVALIDARG;
    auto [plain,inserted]=used.emplace(requested);
    if (inserted) return *plain;

    const auto [base,first]=model_detail::numberedName(requested);
    for (auto ordinal=first;ordinal!=UINT64_MAX;++ordinal) {
        auto [entry,available]=used.insert(model_detail::withOrdinal(base,ordinal));
        if (available) return *entry;
    }
    throw HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);
}

inline NameMapping allocateIncomingNames(Names& used,std::span<const std::wstring> requested) {
    Names originals;
    for (const auto& name:requested)
        if (!validName(name) || !originals.insert(name).second) throw E_INVALIDARG;

    auto next=used;
    NameMapping mapping;
    // Reserve the free incoming names before adding suffixes. A clash on
    // "Tools" must not consume a free "Tools (2)" from the same source.
    for (const auto& name:requested)
        if (next.insert(name).second) mapping.emplace(name,name);
    for (const auto& name:requested)
        if (!mapping.contains(name)) mapping.emplace(name,allocateName(next,name));
    used=std::move(next);
    return mapping;
}

inline bool rewriteIncomingLaunch(SavedObject& object,const NameMapping& mapping) {
    auto& action=object.basic.clickAction;
    if (!action || action->type!=LaunchType::DetailScene) return false;
    const auto found=mapping.find(action->path);
    if (found==mapping.end() || found->second==action->path) return false;
    if (found->second.empty()) *action=LaunchAction{};
    else action->path=found->second;
    return true;
}

inline void rewriteIncomingLaunchOverrides(nlohmann::json& instance,const NameMapping& mapping) {
    using nlohmann::json;
    std::map<std::string,std::string,std::less<>> names;
    for (const auto& [source,target]:mapping)
        if (source!=target) names.emplace(profile_detail::utf8(source),profile_detail::utf8(target));
    if (names.empty()) return;
    const auto rewrite=[&](json& value) {
        if (!value.is_object() || value.value("type",std::string{})!="detailScene") return;
        const auto found=names.find(value.at("name").get_ref<const std::string&>());
        if (found==names.end()) return;
        if (found->second.empty()) value=nullptr;
        else value["name"]=found->second;
    };
    if (const auto controls=instance.find("userOverrides");controls!=instance.end())
        for (auto& value:*controls) rewrite(value);
    if (const auto controls=instance.find("controlOverrides");controls!=instance.end())
        for (auto& control:*controls)
            if (const auto value=control.find("defaultValue");value!=control.end()) rewrite(*value);
}

// Clear the outgoing namespace in existing rows only. The caller identifies
// the old content IDs retired by one source and excludes all incoming rows
// and instance overrides, which have already been resolved in their own scope.
inline std::set<ObjectId> clearRetiredLaunches(ProbeState& candidate,const ProbeState& before,
    std::span<const ObjectId> retiredContents,std::span<const ObjectId> incomingObjects={},
    std::span<const std::string> incomingInstances={}) {
    using namespace model_detail;
    if (retiredContents.empty()) return {};
    if (candidate.sceneId!=before.sceneId) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    const auto oldRegistry=readRegistry(before);
    const auto nextRegistry=readRegistry(candidate);
    const SceneIndex previous(before);
    NameMapping clear;
    for (const auto id:retiredContents) {
        if (!oldRegistry.isContent(id)) throw E_INVALIDARG;
        const auto& name=previous.objects.at(id)->name;
        if (findContent(nextRegistry,candidate,name)!=id) clear.emplace(name,std::wstring{});
    }
    if (clear.empty()) return {};
    const std::set<ObjectId> replaced(incomingObjects.begin(),incomingObjects.end());
    std::set<ObjectId> changed;
    for (auto& object:candidate.objects)
        if (previous.objects.contains(object.id) && !replaced.contains(object.id) && rewriteIncomingLaunch(object,clear))
            changed.insert(object.id);
    const auto oldMetadata=sceneMetadata(before);
    std::set<std::string,std::less<>> previousInstances;
    for (const auto& instance:oldMetadata.at("instances")) previousInstances.insert(instance.at("id").get<std::string>());
    for (const auto& id:incomingInstances) previousInstances.erase(id);
    auto metadata=sceneMetadata(candidate);
    for (auto& instance:metadata.at("instances"))
        if (previousInstances.contains(instance.at("id").get_ref<const std::string&>()))
            rewriteIncomingLaunchOverrides(instance,clear);
    candidate.libraryMetadata=metadata.dump();
    return changed;
}

// Import passes the IDs already converted to this private scene candidate's
// runtime namespace. Source membership determines which openers may be remapped.
inline NameMapping attachIncoming(ProbeState& scene,std::span<const ObjectId> orderedContents,
    std::span<const ObjectId> incomingSourceObjects,std::span<const ObjectId> automaticContents={},
    std::span<const ObjectId> disabledOpenEffectContents={}) {
    using namespace model_detail;
    if (orderedContents.size()>stateLimits::objects-2 || incomingSourceObjects.size()>stateLimits::objects)
        throw E_BOUNDS;
    auto registry=readRegistry(scene);
    const SceneIndex index(scene);
    const std::set<ObjectId> source(incomingSourceObjects.begin(),incomingSourceObjects.end());
    const std::set<ObjectId> contents(orderedContents.begin(),orderedContents.end());
    if (source.size()!=incomingSourceObjects.size() || contents.size()!=orderedContents.size() ||
        std::ranges::any_of(source,[&](ObjectId id){return !index.graph.contains(id) || id==registry.root || id==registry.backdrop;}) ||
        !std::ranges::includes(source,contents) ||
        std::ranges::any_of(automaticContents,[&](ObjectId id){return !contents.contains(id);}) ||
        std::ranges::any_of(disabledOpenEffectContents,[&](ObjectId id){return !contents.contains(id);}))
        throw E_INVALIDARG;

    // An update candidate may already have removed old asset rows.
    std::erase_if(registry.contents,[&](ObjectId id){return !index.graph.contains(id);});
    std::erase_if(registry.automaticEntrance,[&](ObjectId id){return !index.graph.contains(id);});
    std::erase_if(registry.disabledOpenEffectIds,[&](ObjectId id){return !index.graph.contains(id);});
    if (registry.root && !index.graph.contains(registry.root) && !index.graph.contains(registry.backdrop) &&
        registry.contents.empty()) registry={};
    if (registry.root && (!index.graph.contains(registry.root) || !index.graph.contains(registry.backdrop)))
        throw E_INVALIDARG;
    Names used;
    for (const auto id:registry.contents)
        if (!contents.contains(id) && !used.insert(index.objects.at(id)->name).second) throw E_INVALIDARG;
    std::vector<std::wstring> incoming;
    for (const auto id:orderedContents) {
        const auto parent=index.graph.parent(id);
        if (parent && *parent!=registry.root) throw E_INVALIDARG;
        incoming.push_back(index.objects.at(id)->name);
    }
    auto mapping=allocateIncomingNames(used,incoming);

    if (registry.contents.empty() && orderedContents.empty()) {
        if (registry.root) {
            if (index.graph.children(registry.root)!=std::vector<ObjectId>{registry.backdrop}) throw E_INVALIDARG;
            const std::set<ObjectId> shell{registry.root,registry.backdrop};
            rejectSurvivingReferences(scene,shell);
            removeObjects(scene,shell);
        }
        writeRegistry(scene,{});
        return mapping;
    }
    if (!registry.root) {
        makeRoomForObjects(scene,2);
        addShell(scene,registry);
    }
    for (const auto id:orderedContents) {
        if (!registry.isContent(id)) registry.contents.push_back(id);
        if (index.graph.parent(id)!=registry.root) scene.links.push_back({registry.root,id});
    }
    registry.automaticEntrance.insert(automaticContents.begin(),automaticContents.end());
    registry.disabledOpenEffectIds.insert(disabledOpenEffectContents.begin(),disabledOpenEffectContents.end());
    for (auto& object:scene.objects) {
        if (contents.contains(object.id)) object.name=mapping.at(object.name);
        if (source.contains(object.id)) rewriteIncomingLaunch(object,mapping);
    }
    writeRegistry(scene,registry);
    return mapping;
}

inline edit_mode::SceneChange create(const ProbeState& before,std::wstring_view requested,
    SceneCandidateEncoding encoding=SceneCandidateEncoding::Verify) {
    using namespace model_detail;
    return edit_mode::scene_detail::attempt([&]() -> edit_mode::SceneChange {
        auto metadata=sceneMetadata(before);
        requireSceneSettings(metadata);
        auto registry=readRegistry(metadata);
        const SceneIndex index(before);
        auto names=validateRegistry(registry,index.graph,[&](ObjectId id){return index.objects.at(id);});
        auto name=allocateName(names,requested);
        const bool needsShell=!registry.root;
        auto candidate=before;
        makeRoomForObjects(candidate,needsShell?3:1,&metadata);
        if (needsShell) addShell(candidate,registry);
        auto content=structuralObject(candidate,std::move(name));
        const auto id=content.id;
        registry.contents.push_back(id);
        registry.automaticEntrance.insert(id);
        candidate.links.push_back({registry.root,id});
        candidate.objects.push_back(std::move(content));
        updateRegistryMetadata(metadata,registry);
        writeMetadata(candidate,metadata);
        edit_mode::scene_detail::prepareWithMembers(candidate,encoding,std::move(metadata));
        std::set<ObjectId> affected{id};
        if (needsShell) affected.insert({registry.root,registry.backdrop});
        return {S_OK,std::move(candidate),std::move(affected)};
    });
}

inline edit_mode::SceneChange rename(const ProbeState& before,ObjectId id,std::wstring_view requested,
    SceneCandidateEncoding encoding=SceneCandidateEncoding::Verify) {
    using namespace model_detail;
    return edit_mode::scene_detail::attempt([&]() -> edit_mode::SceneChange {
        auto metadata=sceneMetadata(before);
        requireSceneSettings(metadata);
        const auto registry=readRegistry(metadata);
        if (!registry.isContent(id)) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        const SceneIndex index(before);
        auto names=validateRegistry(registry,index.graph,[&](ObjectId value){return index.objects.at(value);});
        const auto& previous=index.objects.at(id)->name;
        names.erase(previous);
        auto next=allocateName(names,requested);
        if (next==previous) return {S_FALSE};
        auto candidate=before;
        const NameMapping mapping{{previous,next}};
        std::set<ObjectId> affected{id};
        for (auto& object:candidate.objects) {
            if (object.id==id) object.name=next;
            if (rewriteIncomingLaunch(object,mapping)) affected.insert(object.id);
        }
        for (auto& instance:metadata.at("instances")) rewriteIncomingLaunchOverrides(instance,mapping);
        candidate.libraryMetadata=metadata.dump();
        edit_mode::scene_detail::prepareWithMembers(candidate,encoding,std::move(metadata));
        return {S_OK,std::move(candidate),std::move(affected)};
    });
}

inline edit_mode::SceneChange setOpenEffect(const ProbeState& before,ObjectId id,bool enabled,
    SceneCandidateEncoding encoding=SceneCandidateEncoding::Verify) {
    using namespace model_detail;
    return edit_mode::scene_detail::attempt([&]() -> edit_mode::SceneChange {
        auto metadata=sceneMetadata(before);
        requireSceneSettings(metadata);
        auto registry=readRegistry(metadata);
        if (!registry.isContent(id)) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        if (registry.openEffectEnabled(id)==enabled) return {S_FALSE};
        if (enabled) registry.disabledOpenEffectIds.erase(id);
        else registry.disabledOpenEffectIds.insert(id);
        auto candidate=before;
        updateRegistryMetadata(metadata,registry);
        writeMetadata(candidate,metadata);
        edit_mode::scene_detail::prepareWithMembers(candidate,encoding,std::move(metadata));
        return {S_OK,std::move(candidate),{id}};
    });
}

inline edit_mode::SceneChange erase(const ProbeState& before,ObjectId id,
    SceneCandidateEncoding encoding=SceneCandidateEncoding::Verify) {
    using namespace model_detail;
    return edit_mode::scene_detail::attempt([&]() -> edit_mode::SceneChange {
        auto metadata=sceneMetadata(before);
        requireSceneSettings(metadata);
        auto registry=readRegistry(metadata);
        if (!registry.isContent(id)) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        const SceneIndex index(before);
        (void)validateRegistry(registry,index.graph,[&](ObjectId value){return index.objects.at(value);});
        auto removed=SlotManager::sceneSubtree(index.graph,id);
        std::erase(registry.contents,id);
        registry.automaticEntrance.erase(id);
        registry.disabledOpenEffectIds.erase(id);
        if (registry.contents.empty()) {
            removed.insert({registry.root,registry.backdrop});
            registry={};
        }
        rejectSurvivingReferences(before,removed);

        auto candidate=before;
        removeObjects(candidate,removed);
        updateRegistryMetadata(metadata,registry);
        const NameMapping clear{{index.objects.at(id)->name,std::wstring{}}};
        auto affected=removed;
        for (auto& object:candidate.objects)
            if (rewriteIncomingLaunch(object,clear)) affected.insert(object.id);
        for (auto& instance:metadata.at("instances")) rewriteIncomingLaunchOverrides(instance,clear);
        edit_mode::pruneSceneEdits(candidate,&metadata);
        dropExactMembership(metadata,removed);
        reconcileSceneOwnership(candidate,removed,&metadata);
        edit_mode::scene_detail::prepareWithMembers(candidate,encoding,std::move(metadata));
        edit_mode::validateGroupStructure(candidate,edit_mode::readSceneGroups(candidate.libraryMetadata));
        return {S_OK,std::move(candidate),std::move(affected)};
    });
}

} // namespace hud::detail_scene
