#pragma once

#include "component_contract.hpp"
#include "detail_scene_name.hpp"
#include "third_party/nlohmann/json.hpp"
#include <algorithm>
#include <set>

namespace hud::detail_scene {

inline constexpr char metadataKey[]="detailScenes";
inline constexpr char presetOriginsKey[]="presetDetailOrigins";
inline constexpr wchar_t rootDisplayName[]=L"하위 장면";
inline constexpr wchar_t backdropDisplayName[]=L"하위 장면 배경";
inline constexpr double backdropOpacity=0.7;
using Names=std::set<std::wstring,std::less<>>;

struct Registry {
    ObjectId root{},backdrop{};
    std::vector<ObjectId> contents;
    std::set<ObjectId> automaticEntrance;
    std::set<ObjectId> disabledOpenEffectIds;

    bool isContent(ObjectId id) const {
        return std::ranges::find(contents,id)!=contents.end();
    }

    bool isStructural(ObjectId id) const {
        return id && (id==root || id==backdrop || isContent(id));
    }

    bool openEffectEnabled(ObjectId id) const noexcept {
        return !disabledOpenEffectIds.contains(id);
    }
};

inline Registry readRegistry(const nlohmann::json& metadata) {
    const auto found=metadata.find(metadataKey);
    if (found==metadata.end()) return {};
    const auto& section=*found;
    if (!section.is_object()) throw E_INVALIDARG;
    const auto automatic=section.find("automaticEntranceIds");
    const auto effects=section.find("disabledOpenEffectIds");
    if (section.size()!=3u+(automatic!=section.end())+(effects!=section.end()) || !section.at("contentIds").is_array() ||
        section.at("contentIds").empty() || section.at("contentIds").size()>stateLimits::objects-2)
        throw E_INVALIDARG;
    const auto id=[](const nlohmann::json& value) {
        if (!value.is_number_unsigned()) throw E_INVALIDARG;
        const auto result=value.get<ObjectId>();
        if (!result || result>=UINT64_MAX-1) throw E_INVALIDARG;
        return result;
    };
    Registry result{id(section.at("rootId")),id(section.at("backdropId"))};
    if (result.root==result.backdrop) throw E_INVALIDARG;
    std::set<ObjectId> seen{result.root,result.backdrop};
    for (const auto& value:section.at("contentIds")) {
        const auto content=id(value);
        if (!seen.insert(content).second) throw E_INVALIDARG;
        result.contents.push_back(content);
    }
    const auto readContentSet=[&](const auto& field,std::set<ObjectId>& ids) {
        if (field==section.end()) return;
        if (!field->is_array() || field->size()>result.contents.size()) throw E_INVALIDARG;
        for (const auto& value:*field) {
            const auto content=id(value);
            if (content==result.root || content==result.backdrop || !seen.contains(content) ||
                !ids.insert(content).second) throw E_INVALIDARG;
        }
    };
    readContentSet(automatic,result.automaticEntrance);
    readContentSet(effects,result.disabledOpenEffectIds);
    return result;
}

inline Registry readRegistry(const ProbeState& state) {
    return state.libraryMetadata.empty()?Registry{}:readRegistry(nlohmann::json::parse(state.libraryMetadata));
}

inline std::optional<ObjectId> findContent(const Registry& registry,const ProbeState& state,std::wstring_view name) {
    const auto found=std::ranges::find_if(state.objects,[&](const auto& object) {
        return object.name==name && registry.isContent(object.id);
    });
    return found==state.objects.end()?std::nullopt:std::optional(found->id);
}

template<class ParentOf>
inline std::optional<ObjectId> contentAncestor(const Registry& registry,ObjectId id,ParentOf parentOf) {
    if (!registry.root || id==registry.backdrop || id==registry.root) return {};
    for (auto child=std::optional(id);child;) {
        const auto parent=parentOf(*child);
        if (parent==registry.root)
            return registry.isContent(*child)?child:std::nullopt;
        child=parent;
    }
    return {};
}

inline std::optional<ObjectId> contentAncestor(const Registry& registry,const ObjectGraph& graph,ObjectId id) {
    return contentAncestor(registry,id,[&](ObjectId child){return graph.parent(child);});
}

template<class FindObject>
inline Names validateRegistry(const Registry& registry,const ObjectGraph& graph,const FindObject& find) {
    if (!registry.root) return {};
    const auto* root=find(registry.root);
    const auto* backdrop=find(registry.backdrop);
    if (!root || !backdrop || graph.parent(registry.root) || graph.parent(registry.backdrop)!=registry.root ||
        !graph.children(registry.backdrop).empty() || graph.children(registry.root).size()!=registry.contents.size()+1)
        throw E_INVALIDARG;
    const auto& pose=root->transform;
    if (pose.x!=0 || pose.y!=0 || pose.rotation!=0 || pose.scale!=1 ||
        pose.leftClickAllowed || pose.rightClickAllowed || pose.dragAllowed ||
        std::ranges::any_of(componentDescriptors,[&](const auto& component) {
            return hasComponent(*root,component.type) ||
                (component.type!=ComponentType::Rectangle && hasComponent(*backdrop,component.type));
        })) throw E_INVALIDARG;
    const auto& rectangle=backdrop->basic.rectangle;
    if (!rectangle || !backdrop->componentEnabled(ComponentType::Rectangle) || !rectangle->fillViewport ||
        rectangle->color!=0 || rectangle->opacity!=backdropOpacity ||
        !backdrop->transform.leftClickAllowed || !backdrop->transform.rightClickAllowed || backdrop->transform.dragAllowed)
        throw E_INVALIDARG;

    Names names;
    for (const auto id:registry.contents) {
        const auto* object=find(id);
        if (!object || graph.parent(id)!=registry.root || !validName(object->name))
            throw E_INVALIDARG;
        if (!names.insert(object->name).second) throw HRESULT_FROM_WIN32(ERROR_DUP_NAME);
    }
    return names;
}

} // namespace hud::detail_scene
