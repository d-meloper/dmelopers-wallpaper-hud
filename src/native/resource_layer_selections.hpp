#pragma once

#include "native/domains/persistence/probe_state.hpp"
#include "native/json_wire_unsigned.hpp"
#include "third_party/nlohmann/json.hpp"
#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>

namespace hud::resource_layers {
inline constexpr auto selectionKey="resourceLayerSelections";

inline bool clearResourceImageSelections(nlohmann::json& metadata,const std::set<ObjectId>& targets) {
    if (targets.empty()) return false;
    const auto selection=metadata.find(selectionKey);
    if (selection==metadata.end()) return false;
    bool selectionChanged=false;
    auto& owners=selection->at("instances");
    if (const auto instances=metadata.find("instances");instances!=metadata.end()) {
        for (const auto& instance:*instances) {
            const auto owner=owners.find(instance.at("id").get_ref<const std::string&>());
            if (owner==owners.end() || owner->at("assetId")!=instance.at("assetId")) continue;
            auto& objects=owner->at("objects");
            const auto count=objects.size();
            for (const auto& [stable,runtime]:instance.at("elements").items()) {
                if (!targets.contains(stateUnsigned(runtime))) continue;
                const auto object=objects.find(stable);
                if (object==objects.end() || object->erase("image")==0) continue;
                selectionChanged=true;
                if (object->empty()) objects.erase(object);
            }
            if (count!=0 && objects.empty()) owners.erase(owner);
        }
    }
    if (const auto authored=selection->find("authoredObjects");authored!=selection->end()) {
        const auto count=authored->size();
        for (const auto id:targets) {
            const auto object=authored->find(std::to_string(id));
            if (object==authored->end() || object->erase("image")==0) continue;
            selectionChanged=true;
            if (object->empty() || (object->size()==1 && object->contains("assetId"))) authored->erase(object);
        }
        if (count!=0 && authored->empty()) selection->erase(authored);
    }
    if (selectionChanged && owners.empty() && selection->size()==2 && selection->contains("version"))
        metadata.erase(selection);
    return selectionChanged;
}

inline const nlohmann::json* imageSelectionForObject(const nlohmann::json& layers,
    const std::string& instanceId,const nlohmann::json& assetId,ObjectId id,const std::string* stable) {
    if (const auto authored=layers.find("authoredObjects");authored!=layers.end()) {
        const auto selection=authored->find(std::to_string(id));
        if (selection!=authored->end() && selection->at("assetId")==assetId) return &selection->at("image");
    }
    const auto& owners=layers.at("instances");
    const auto owner=owners.find(instanceId);
    if (!stable || owner==owners.end() || owner->at("assetId")!=assetId) return nullptr;
    const auto& objects=owner->at("objects");
    const auto selection=objects.find(*stable);
    return selection!=objects.end() && selection->contains("image")?&selection->at("image"):nullptr;
}

inline void transferImageSelections(const nlohmann::json& previous,nlohmann::json& metadata,
    const nlohmann::json* originalInstance,const nlohmann::json* targetInstance,const std::string& instanceId,
    const nlohmann::json& assetId,const std::set<ObjectId>& changed,const std::map<ObjectId,ObjectId>& sources) {
    using nlohmann::json;
    const auto stableFor=[](const json* instance,const auto& ids) {
        std::map<ObjectId,std::string> result;
        if (!instance) return result;
        for (const auto& [stable,wire]:instance->at("elements").items()) {
            const auto id=wire.get<ObjectId>();
            if (ids.contains(id)) result.emplace(id,stable);
        }
        return result;
    };
    std::set<ObjectId> oldIds=changed;
    for (const auto& [_,source]:sources) oldIds.insert(source);
    const auto oldStable=stableFor(originalInstance,oldIds),newStable=stableFor(targetInstance,changed);
    // A group can update the same metadata tree it reads. Copy source choices
    // before erasing destination rows, including when a source is also a target.
    std::map<ObjectId,json> selections;
    for (const auto& [id,source]:sources) {
        const auto stable=oldStable.find(source);
        if (const auto* selection=imageSelectionForObject(previous,instanceId,assetId,source,
            stable==oldStable.end()?nullptr:&stable->second)) selections.emplace(id,*selection);
    }
    auto& next=metadata[selectionKey];
    if (next.is_null()) next={{"version",1},{"instances",json::object()}};
    auto& owners=next.at("instances");
    for (const auto id:changed) {
        const auto idKey=std::to_string(id);
        if (const auto authored=next.find("authoredObjects");authored!=next.end()) {
            const auto row=authored->find(idKey);
            if (row!=authored->end() && row->at("assetId")==assetId) authored->erase(row);
        }
        if (const auto owner=owners.find(instanceId);owner!=owners.end() && owner->at("assetId")==assetId) {
            auto& objects=owner->at("objects");
            if (const auto stable=oldStable.find(id);stable!=oldStable.end()) {
                if (const auto record=objects.find(stable->second);record!=objects.end()) {
                    record->erase("image");
                    if (record->empty()) objects.erase(record);
                }
            }
        }
        const auto selection=selections.find(id);
        if (selection==selections.end()) continue;
        if (const auto stable=newStable.find(id);stable!=newStable.end()) {
            auto& owner=owners[instanceId];
            if (owner.is_null()) owner={{"assetId",assetId},{"devRevision",targetInstance->at("devRevision")},
                {"hash",targetInstance->at("hash")},{"objects",json::object()}};
            if (owner.at("assetId")!=assetId) throw E_ACCESSDENIED;
            owner.at("objects")[stable->second]["image"]=selection->second;
        } else next["authoredObjects"][idKey]={{"assetId",assetId},{"image",selection->second}};
    }
    if (const auto owner=owners.find(instanceId);owner!=owners.end() && owner->at("objects").empty()) owners.erase(owner);
    if (next.contains("authoredObjects") && next.at("authoredObjects").empty()) next.erase("authoredObjects");
    if (owners.empty() && !next.contains("authoredObjects")) metadata.erase(selectionKey);
}

inline void transferConvertedImageSelections(const ProbeState& before,ProbeState& after,std::string_view instanceId,
    const std::set<ObjectId>& changed,const std::map<ObjectId,ObjectId>& sources) {
    using nlohmann::json;
    if (before.libraryMetadata.find(selectionKey)==std::string::npos) return;
    const auto original=json::parse(before.libraryMetadata);
    auto metadata=json::parse(after.libraryMetadata);
    const auto findInstance=[&](const json& root) -> const json* {
        const auto& instances=root.at("instances");
        const auto found=std::ranges::find_if(instances,[&](const json& row) {
            return row.at("id").get_ref<const std::string&>()==instanceId;
        });
        return found==instances.end()?nullptr:&*found;
    };
    const auto* originalInstance=findInstance(original);
    const auto* targetInstance=findInstance(metadata);
    if (!originalInstance || !targetInstance) throw E_ACCESSDENIED;
    transferImageSelections(original.at(selectionKey),metadata,originalInstance,targetInstance,std::string(instanceId),
        originalInstance->at("assetId"),changed,sources);
    after.libraryMetadata=metadata.dump();
}

// A clone has no published binding for its new stable ID yet. Retain the
// original's explicit source intent with the new runtime ID until asset Save.
inline void cloneAuthoredImageSelections(ProbeState& scene,std::string_view instanceId,
    std::string_view assetId,const std::map<ObjectId,ObjectId>& copies) {
    using nlohmann::json;
    auto metadata=json::parse(scene.libraryMetadata);
    const auto layers=metadata.find(selectionKey);
    if (layers==metadata.end()) return;
    const auto& instances=metadata.at("instances");
    const auto instance=std::ranges::find_if(instances,[&](const json& value) {
        return value.at("id").get_ref<const std::string&>()==instanceId &&
            value.at("assetId").get_ref<const std::string&>()==assetId;
    });
    if (instance==instances.end()) return;
    const auto& stableOwners=layers->at("instances");
    const auto stableOwner=stableOwners.find(std::string(instanceId));
    const auto authored=layers->find("authoredObjects");
    std::map<ObjectId,json> selections;
    for (const auto& [stable,runtime]:instance->at("elements").items()) {
        const auto id=runtime.get<ObjectId>();
        const auto copy=copies.find(id);
        if (copy==copies.end()) continue;
        if (authored!=layers->end()) {
            const auto source=authored->find(std::to_string(id));
            if (source!=authored->end() && source->at("assetId").get_ref<const std::string&>()==assetId) {
                selections.emplace(copy->second,*source);
                continue;
            }
        }
        if (stableOwner==stableOwners.end() || stableOwner->at("assetId").get_ref<const std::string&>()!=assetId) continue;
        const auto& objects=stableOwner->at("objects");
        const auto source=objects.find(stable);
        if (source!=objects.end() && source->contains("image"))
            selections.emplace(copy->second,json{{"assetId",std::string(assetId)},{"image",source->at("image")}});
    }
    if (selections.empty()) return;
    auto& destination=(*layers)["authoredObjects"];
    for (auto& [id,selection]:selections) destination[std::to_string(id)]=std::move(selection);
    scene.libraryMetadata=metadata.dump();
}
}
