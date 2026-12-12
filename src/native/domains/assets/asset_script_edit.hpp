#pragma once

#include "asset_script_state.hpp"
#include "native/domains/editor/edit_mode_prefab.hpp"
#include "native/domains/persistence/state_core.hpp"
#include <iterator>
#include <limits>
#include <optional>

namespace hud {
enum class AssetScriptOperation { Add, Rename, Reorder, Remove, Move, SetUserControls, SetComponentControls, SetCommonOptions, RenamePrefab };
struct AssetScriptEdit {
    AssetScriptOperation operation{AssetScriptOperation::Add};
    std::string scriptId,path;
    std::string prefabId;
    nlohmann::json prefabName;
    std::vector<std::string> order;
    std::set<ObjectId> objects;
    nlohmann::json userControls=nlohmann::json::array();
    nlohmann::json componentControls=nlohmann::json::array();
    nlohmann::json commonOptions=nlohmann::json::array();
};

namespace asset_script {
inline const Json* descriptor(const Json& workspace,const std::string& id) {
    if (workspace.is_object()) for (const auto& script:workspace.at("scripts"))
        if (script.at("id")==id) return &script;
    return nullptr;
}
inline std::string objectOwner(const Json& workspace,ObjectId id) {
    if (workspace.is_object()) for (const auto& script:workspace.at("scripts"))
        for (const auto& value:script.at("objectIds")) if (value.get<ObjectId>()==id) return script.at("id").get<std::string>();
    return {};
}
enum class ObjectRemovalReferenceKind { UserControl, CommonOption, SpecialAction, ItemTooltip };
struct ObjectRemovalReference {
    ObjectRemovalReferenceKind kind;
    std::string scriptId,controlId;
    ObjectId objectId{};
};
inline std::wstring objectRemovalReferenceLabel(const ObjectRemovalReference& reference) {
    const auto id=wide(reference.controlId);
    switch (reference.kind) {
    case ObjectRemovalReferenceKind::UserControl: return L"공개 옵션 '"+id+L"'";
    case ObjectRemovalReferenceKind::CommonOption: return L"내부 공통 옵션 '"+id+L"'";
    case ObjectRemovalReferenceKind::SpecialAction: return L"특수 동작 '"+id+L"'";
    case ObjectRemovalReferenceKind::ItemTooltip: return L"실행 객체 툴팁 '"+id+L"'";
    }
    return id;
}
// The caller supplies the complete removal subtree. Report authored references
// before changing the live scene; reconciliation remains the validation backstop.
inline std::vector<ObjectRemovalReference> objectRemovalReferences(const Json& workspace,const std::set<ObjectId>& removed) {
    std::vector<ObjectRemovalReference> references;
    if (workspace.is_null() || removed.empty()) return references;
    for (const auto& script:workspace.at("scripts")) {
        const auto scriptId=script.at("id").get<std::string>();
        for (const auto& control:script.at("userControls")) {
            const auto& target=control.at("target");
            if (!target.contains("objectId")) continue;
            const auto id=stateUnsigned(target.at("objectId"));
            if (removed.contains(id)) references.push_back({ObjectRemovalReferenceKind::UserControl,scriptId,
                control.at("id").get<std::string>(),id});
        }
        for (const auto& option:asset_common::options(script)) for (const auto& target:option.at("targets")) {
            const auto id=asset_common::targetKey(target).first;
            if (removed.contains(id)) references.push_back({ObjectRemovalReferenceKind::CommonOption,scriptId,
                option.at("id").get<std::string>(),id});
        }
        const auto menu=script.find("editMode");
        if (menu!=script.end()) if (const auto targets=menu->find("itemTooltipTargets");targets!=menu->end())
            for (const auto& [surface,pair]:targets->items()) for (const auto* key:{"displayObjectId","textObjectId"}) {
                const auto id=stateUnsigned(pair.at(key));
                if (removed.contains(id)) references.push_back({ObjectRemovalReferenceKind::ItemTooltip,scriptId,surface,id});
            }
        if (menu!=script.end() && menu->contains("specialActions"))
            for (const auto& action:edit_mode::detail::parseSpecialActions(menu->at("specialActions"))) {
                if (removed.contains(action.targetObjectId))
                    references.push_back({ObjectRemovalReferenceKind::SpecialAction,scriptId,action.id,action.targetObjectId});
                for (const auto id:action.menuObjects) if (id!=action.targetObjectId && removed.contains(id))
                    references.push_back({ObjectRemovalReferenceKind::SpecialAction,scriptId,action.id,id});
            }
    }
    return references;
}
// Only an explicit deletion can retire common-option targets with the objects.
inline std::vector<ObjectRemovalReference> objectDeletionBlockers(const Json& workspace,
    const std::set<ObjectId>& deletedObjects) {
    auto references=objectRemovalReferences(workspace,deletedObjects);
    std::erase_if(references,[](const auto& reference) {return reference.kind==ObjectRemovalReferenceKind::CommonOption;});
    return references;
}
inline void validateEditableOptions(const ProbeState& scene,const Json& workspace) {
    validateWorkspace(scene,workspace);

}
// A history traversal may restore older membership, but never an older ID
// allocator. This is the same monotonic rule as scene runtime object IDs.
inline void retainHighwater(ProbeState& restored,const ProbeState& current) {
    if (restored.libraryMetadata.empty() || current.libraryMetadata.empty()) return;
    auto next=Json::parse(restored.libraryMetadata);
    const auto previous=Json::parse(current.libraryMetadata);
    for (auto& instance:next.at("instances")) for (const auto& old:previous.at("instances"))
        if (instance.at("id")==old.at("id") && instance.at("assetId")==old.at("assetId")) {
            instance["nextStableId"]=std::max(instance.value("nextStableId",ObjectId{1}),old.value("nextStableId",ObjectId{1}));
        }
    restored.libraryMetadata=next.dump();
}
// Reconcile only membership, not a second copy of the mutable object values.
// New nodes need an explicit operation scope; clones carry their source owner.
inline void reconcileWorkspace(ProbeState& scene,const ProbeState* previous,const std::string& creationScript,
    const std::map<ObjectId,std::string>& clonedOwners={},const std::set<ObjectId>& deletedObjects={}) {
    auto workspace=readWorkspace(scene);
    if (workspace.is_null()) return;
    if (!creationScript.empty() && !descriptor(workspace,creationScript)) throw E_INVALIDARG;
    std::set<ObjectId> liveObjects;
    const auto registry=detail_scene::readRegistry(scene);
    for (const auto& object:scene.objects)
        if (object.id!=registry.root && object.id!=registry.backdrop) liveObjects.insert(object.id);
    asset_common::pruneDeletedTargets(workspace.at("scripts"),deletedObjects);
    std::set<ObjectId> ownedObjects;
    for (auto& script:workspace.at("scripts")) {
        for (const auto& control:script.at("userControls")) {
            const auto& target=control.at("target");
            if (!target.contains("objectId") || !liveObjects.contains(target.at("objectId").get<ObjectId>())) throw E_INVALIDARG;
        }
        auto& objects=script.at("objectIds");
        objects.erase(std::remove_if(objects.begin(),objects.end(),[&](const Json& id){return !liveObjects.contains(id.get<ObjectId>());}),objects.end());
        for (const auto& id:objects) if (!ownedObjects.insert(id.get<ObjectId>()).second) throw E_INVALIDARG;
    }
    const auto append=[&](const std::string& owner,const char* field,std::uint64_t id) {
        if (owner.empty()) throw E_INVALIDARG;
        for (auto& script:workspace.at("scripts")) if (script.at("id")==owner) {script[field].push_back(id);return;}
        throw E_INVALIDARG;
    };
    for (const auto id:liveObjects) if (!ownedObjects.contains(id)) {
        const auto clone=clonedOwners.find(id);
        append(clone==clonedOwners.end()?creationScript:clone->second,"objectIds",id);
    }
    projectDetailSceneDeclarations(workspace.at("scripts"),registry);
    validateEditableOptions(scene,workspace);
    writeWorkspace(scene,workspace);
    if (previous) retainHighwater(scene,*previous);
    auto metadata=Json::parse(scene.libraryMetadata);Json* owner=nullptr;
    for (auto& instance:metadata.at("instances")) if (instance.at("assetId")==workspace.at("assetId")) {
        if (owner) throw E_INVALIDARG;owner=&instance;
    }
    if (!owner) throw E_INVALIDARG;
    auto& elements=owner->at("elements");
    auto next=owner->value("nextStableId",ObjectId{1});
    std::set<ObjectId> mapped;
    auto tombstones=owner->value("tombstones",Json::array());
    for (auto it=elements.begin();it!=elements.end();) {
        const auto stable=std::stoull(it.key());
        if (stable>=UINT64_MAX-1) throw E_INVALIDARG;
        next=std::max(next,stable+1);
        if (!liveObjects.contains(it.value().get<ObjectId>())) {
            if (std::find(tombstones.begin(),tombstones.end(),Json(stable))==tombstones.end()) tombstones.push_back(stable);
            it=elements.erase(it);
        } else {if (!mapped.insert(it.value().get<ObjectId>()).second) throw E_INVALIDARG;++it;}
    }
    for (const auto id:liveObjects) if (!mapped.contains(id)) {
        if (next>=UINT64_MAX-1) throw E_INVALIDARG;
        elements[std::to_string(next++)]=id;
    }
    (*owner)["nextStableId"]=next;(*owner)["tombstones"]=std::move(tombstones);
    scene.libraryMetadata=metadata.dump();
}
inline ProbeState editWorkspace(const ProbeState& current,const AssetScriptEdit& edit) {
    auto candidate=current;auto workspace=readWorkspace(candidate);
    if (workspace.is_null()) throw E_ACCESSDENIED;
    validateEditableOptions(current,workspace);
    if ((edit.operation==AssetScriptOperation::Add || edit.operation==AssetScriptOperation::Rename) && !isAscrtPath(edit.path)) throw E_INVALIDARG;
    auto& scripts=workspace.at("scripts");
    auto found=std::find_if(scripts.begin(),scripts.end(),[&](const Json& script){return script.at("id")==edit.scriptId;});
    if (edit.operation==AssetScriptOperation::Add) {
        if (found!=scripts.end() || !safeId(edit.scriptId) || scripts.size()>=maxScripts ||
            edit.scriptId=="component" || pathKey(edit.path)==pathKey("scripts/component.ascrt")) throw E_INVALIDARG;
        unsigned order=0;
        for (const auto& script:scripts) {
            const auto previous=script.at("order").get<unsigned>();
            if (previous==(std::numeric_limits<unsigned>::max)()) throw HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);
            order=std::max(order,previous+1);
        }
        scripts.push_back({{"id",edit.scriptId},{"path",edit.path},{"order",order},{"objectIds",Json::array()},
            {"userControls",Json::array()}});
    } else if (edit.operation==AssetScriptOperation::Reorder) {
        if (edit.order.size()!=scripts.size()) throw E_INVALIDARG;
        std::set<std::string> seen;
        for (std::size_t index=0;index<edit.order.size();++index) {
            if (!seen.insert(edit.order[index]).second) throw E_INVALIDARG;
            auto row=std::find_if(scripts.begin(),scripts.end(),[&](const Json& script){return script.at("id")==edit.order[index];});
            if (row==scripts.end()) throw E_INVALIDARG;(*row)["order"]=static_cast<unsigned>(index);
        }
    } else if (edit.operation==AssetScriptOperation::SetComponentControls) {
        if (edit.scriptId!="component" || !edit.componentControls.is_array()) throw E_INVALIDARG;
        if (found==scripts.end()) {
            if (edit.componentControls.empty()) return candidate;
            if (scripts.size()>=maxScripts) throw E_INVALIDARG;
            unsigned order=0;
            for (const auto& script:scripts) {
                const auto previous=script.at("order").get<unsigned>();
                if (previous==(std::numeric_limits<unsigned>::max)()) throw HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);
                order=std::max(order,previous+1);
            }
            scripts.push_back({{"id","component"},{"path","scripts/component.ascrt"},{"order",order},
                {"objectIds",Json::array()},{"userControls",Json::array()}});
            found=std::prev(scripts.end());
        }
        if (found->at("path")!="scripts/component.ascrt" || !found->at("objectIds").empty() ||
            !found->at("userControls").empty() ||
            !asset_common::options(*found).empty()) throw E_INVALIDARG;
        (*found)["componentControls"]=edit.componentControls;
    } else {
        if (found==scripts.end()) throw E_INVALIDARG;
        if (edit.operation==AssetScriptOperation::Rename) {
            if ((edit.scriptId=="component" && found->contains("componentControls")) ||
                pathKey(edit.path)==pathKey("scripts/component.ascrt")) throw E_INVALIDARG;
            (*found)["path"]=edit.path;
        }
        else if (edit.operation==AssetScriptOperation::Remove) {
            const auto menu=found->find("editMode");
            if (scripts.size()==1 || !found->at("objectIds").empty() || !asset_common::options(*found).empty() ||
                !found->at("userControls").empty() ||
                (menu!=found->end() && menu->contains("specialActions") && !menu->at("specialActions").empty()) ||
                (found->contains("componentControls") && !found->at("componentControls").empty())) throw E_INVALIDARG;
            if (std::any_of(candidate.particleDefinitions.begin(),candidate.particleDefinitions.end(),
                [&](const auto& definition) { return definition.scriptId==edit.scriptId; })) throw E_INVALIDARG;
            if (std::any_of(candidate.audio.playlists.begin(),candidate.audio.playlists.end(),
                [&](const auto& value) { return value.scriptId==edit.scriptId; })) throw E_INVALIDARG;
            scripts.erase(found);
        } else if (edit.operation==AssetScriptOperation::SetUserControls) {
            (*found)["userControls"]=edit.userControls;
        } else if (edit.operation==AssetScriptOperation::SetCommonOptions) {
            if (!edit.commonOptions.is_array()) throw E_INVALIDARG;
            (*found)["commonOptions"]=edit.commonOptions;
        } else if (edit.operation==AssetScriptOperation::RenamePrefab) {
            if (!found->contains("editMode") || !found->at("editMode").contains("prefabs"))
                throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
            auto& prefabs=found->at("editMode").at("prefabs");
            auto prefab=std::find_if(prefabs.begin(),prefabs.end(),[&](const Json& value){return value.at("id")==edit.prefabId;});
            if (prefab==prefabs.end()) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
            (*prefab)["name"]=edit.prefabName;
            (void)edit_mode::detail::parsePrefab(*prefab);
        } else if (edit.operation==AssetScriptOperation::Move) {
            Json controls=Json::array();std::set<ObjectId> movedObjects;
            for (auto& script:scripts) {
                auto& objects=script.at("objectIds");
                objects.erase(std::remove_if(objects.begin(),objects.end(),[&](const Json& id){
                    if (!edit.objects.contains(id.get<ObjectId>())) return false;movedObjects.insert(id.get<ObjectId>());return true;
                }),objects.end());
                auto& user=script.at("userControls");
                user.erase(std::remove_if(user.begin(),user.end(),[&](const Json& control){const auto& target=control.at("target");
                    if (!(target.contains("objectId") && edit.objects.contains(target.at("objectId").get<ObjectId>()))) return false;
                    controls.push_back(control);return true;
                }),user.end());
            }
            if (movedObjects!=edit.objects) throw E_INVALIDARG;
            for (const auto id:movedObjects) (*found)["objectIds"].push_back(id);
            for (const auto& control:controls) (*found)["userControls"].push_back(control);
        } else throw E_INVALIDARG;
    }
    projectDetailSceneDeclarations(scripts,detail_scene::readRegistry(candidate));
    validateEditableOptions(candidate,workspace);writeWorkspace(candidate,workspace);return candidate;
}
inline AssetScriptEdit commandEdit(const Json& command) {
    AssetScriptEdit edit;const auto action=command.at("action").get<std::string>();
    if (action=="asset.script.add") edit.operation=AssetScriptOperation::Add;
    else if (action=="asset.script.rename") edit.operation=AssetScriptOperation::Rename;
    else if (action=="asset.script.reorder") edit.operation=AssetScriptOperation::Reorder;
    else if (action=="asset.script.remove") edit.operation=AssetScriptOperation::Remove;
    else if (action=="asset.script.move") edit.operation=AssetScriptOperation::Move;
    else if (action=="asset.script.setUserControls") edit.operation=AssetScriptOperation::SetUserControls;
    else if (action=="asset.script.setComponentControls") edit.operation=AssetScriptOperation::SetComponentControls;
    else if (action=="asset.script.setCommonOptions") edit.operation=AssetScriptOperation::SetCommonOptions;
    else if (action=="asset.script.renamePrefab") edit.operation=AssetScriptOperation::RenamePrefab;
    else throw E_INVALIDARG;
    if (edit.operation==AssetScriptOperation::Reorder) edit.order=command.at("scriptIds").get<std::vector<std::string>>();
    else edit.scriptId=command.at("scriptId").get<std::string>();
    if (edit.operation==AssetScriptOperation::Add || edit.operation==AssetScriptOperation::Rename) edit.path=command.at("path").get<std::string>();
    if (edit.operation==AssetScriptOperation::Move) {
        const auto wireIds=[](const Json& input) {
            if (!input.is_array()) throw E_INVALIDARG;
            Json normalized=Json::array();
            for (const auto& value:input) normalized.push_back(stateUnsigned(value));
            return ids(normalized);
        };
        edit.objects=wireIds(command.value("objectIds",Json::array()));
        if (command.contains("variableIds") || edit.objects.empty()) throw E_INVALIDARG;
    }
    if (edit.operation==AssetScriptOperation::SetUserControls) {
        if (command.contains("studioOptions")) throw E_INVALIDARG;
        edit.userControls=command.at("userControls");
    }
    if (edit.operation==AssetScriptOperation::SetComponentControls)
        edit.componentControls=command.at("componentControls");
    if (edit.operation==AssetScriptOperation::RenamePrefab) {
        edit.prefabId=command.at("prefabId").get<std::string>();
        edit.prefabName=command.at("prefabName");
    }
    if (edit.operation==AssetScriptOperation::SetCommonOptions) {
        edit.commonOptions=command.at("commonOptions");
        if (!edit.commonOptions.is_array()) throw E_INVALIDARG;
        for (auto& option:edit.commonOptions) for (const auto* key:{"targets","excludedTargets"})
            if (option.contains(key)) for (auto& target:option.at(key))
                target["objectId"]=stateUnsigned(target.at("objectId"));
    }
    return edit;
}
} // namespace asset_script
} // namespace hud
