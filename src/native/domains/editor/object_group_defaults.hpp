#pragma once
#include "native/domains/persistence/probe_state.hpp"
#include "third_party/nlohmann/json.hpp"

namespace hud {
inline constexpr std::size_t maxPublicGroupDefaultsBytes=2*1024*1024;

inline bool validPublicGroupDefaultObject(const nlohmann::json& value) {
    return value.is_object() && value.size()==3 && value.contains("name") && value.at("name").is_string() &&
        value.contains("transform") && value.at("transform").is_object() &&
        value.contains("components") && value.at("components").is_object();
}

inline bool discardRetiredPlacementFields(nlohmann::json& object) {
    bool changed=false;
    if (auto transform=object.find("transform");transform!=object.end() && transform->is_object())
        changed=transform->erase("keepOnScreen")!=0;
    auto components=object.find("components");
    if (components==object.end() || !components->is_object()) return changed;
    auto custom=components->find("custom");
    if (custom==components->end() || !custom->is_object()) return changed;
    if (auto item=custom->find("item");item!=custom->end() && item->is_object())
        if (auto tooltip=item->find("tooltip");tooltip!=item->end() && tooltip->is_object())
            changed|=tooltip->erase("keepOnScreen")!=0;
    if (auto group=custom->find("objectGroup");group!=custom->end() && group->is_object())
        if (auto prefab=group->find("publicPrefab");prefab!=group->end() && prefab->is_object())
            if (auto defaults=prefab->find("appliedDefaults");defaults!=prefab->end() && defaults->is_array())
                for (auto& baseline:*defaults) if (baseline.is_object())
                    for (const auto* key:{"member","item"})
                        if (auto entry=baseline.find(key);entry!=baseline.end() && entry->is_object())
                            changed|=discardRetiredPlacementFields(*entry);
    return changed;
}

inline PublicObjectGroupBaseline jsonPublicObjectGroupBaseline(const nlohmann::json& value,ObjectId itemId) {
    if (!value.is_object() || value.size()!=2) throw E_INVALIDARG;
    auto member=value.at("member");
    auto item=value.at("item");
    if (!validPublicGroupDefaultObject(member) ||
        (itemId==0?!item.is_null():!validPublicGroupDefaultObject(item)) ||
        itemId==UINT64_MAX-1) throw E_INVALIDARG;
    discardRetiredPlacementFields(member);
    if (!item.is_null()) discardRetiredPlacementFields(item);
    auto baseline=PublicObjectGroupBaseline{member.dump(),item.is_null()?std::string{}:item.dump(),itemId};
    if (baseline.member.size()+baseline.item.size()>maxPublicGroupDefaultsBytes) throw E_INVALIDARG;
    return baseline;
}

inline nlohmann::json publicObjectGroupBaselineJson(const PublicObjectGroupBaseline& baseline) {
    if (baseline.member.empty() || baseline.member.size()+baseline.item.size()>maxPublicGroupDefaultsBytes)
        throw E_INVALIDARG;
    auto value=nlohmann::json{{"member",nlohmann::json::parse(baseline.member)},
        {"item",baseline.item.empty()?nlohmann::json(nullptr):nlohmann::json::parse(baseline.item)}};
    (void)jsonPublicObjectGroupBaseline(value,baseline.itemId);
    return value;
}

std::string capturePublicGroupDefaults(const SavedObject& object,bool member);
SavedObject applyPublicGroupDefaults(const SavedObject& original,const SavedObject& configured,
    bool groupMember,std::optional<ObjectId> itemLinkTarget={});
void rebasePublicGroupItemLink(SavedObject& slot,const SavedObject& item);
}
