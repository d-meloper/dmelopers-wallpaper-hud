#pragma once
#include "native/domains/scene/slot_group_scene.hpp"
#include "native/domains/scene/component_contract.hpp"
#include <algorithm>
#include <array>
#include <span>

namespace hud {
enum class ObjectMenuCommand : unsigned { Deactivate=1, DragEnabled=3, BehindDesktopIcons=5, EditMode=7 };
enum class ObjectMenuScope { Selection, Application };
enum class ObjectMenuVisibility { Editing, Always };
inline constexpr const wchar_t* editModeActionLabel(bool enable,bool english) {
    if (english) return enable?L"Turn on edit mode":L"Turn off edit mode";
    return enable?L"편집 모드 켜기":L"편집 모드 끄기";
}
inline constexpr const wchar_t* dragLockActionLabel(bool locked,bool english) {
    if (english) return locked?L"Unlock dragging":L"Lock dragging";
    return locked?L"드래그 잠금 해제":L"드래그 잠금";
}
inline constexpr const wchar_t* settingsActionLabel(bool english) { return english?L"App Settings":L"앱 환경 설정"; }
inline constexpr std::array slotItemMenuExclusions{ComponentType::Slot,ComponentType::Item};
struct ObjectMenuDefinition {
    ObjectMenuCommand command;
    const wchar_t* label;
    ObjectMenuScope scope;
    ObjectMenuVisibility visibility{ObjectMenuVisibility::Editing};
    std::span<const ComponentType> excludedComponents{};
};
inline constexpr std::array objectMenuDefinitions{
    ObjectMenuDefinition{ObjectMenuCommand::Deactivate,L"비활성화",ObjectMenuScope::Selection},
    ObjectMenuDefinition{ObjectMenuCommand::DragEnabled,dragLockActionLabel(false,false),ObjectMenuScope::Selection,ObjectMenuVisibility::Editing,slotItemMenuExclusions},
    ObjectMenuDefinition{ObjectMenuCommand::EditMode,editModeActionLabel(true,false),ObjectMenuScope::Application,ObjectMenuVisibility::Always}
};
struct ObjectMenuBinding {
    ObjectMenuDefinition definition;
    std::optional<ObjectId> valueOwner;
    std::set<ObjectId> targets;
    bool stateActive{},enabled{};
    bool visible{true};
};

inline std::optional<ObjectId> menuOwner(const ObjectGraph& graph,ObjectId id) {
    if (!graph.contains(id)) return {};
    while (const auto parent=graph.parent(id)) id=*parent;
    return id;
}
inline std::set<ObjectId> menuRoots(const ObjectGraph& graph,const std::set<ObjectId>& ids) {
    std::set<ObjectId> result;
    for (auto id:ids) if (const auto root=menuOwner(graph,id)) result.insert(*root);
    return result;
}

// Bind each command once, after selection is resolved. The menu label and
// execution derive from the same captured state and targets.
inline ObjectMenuBinding bindObjectMenu(const ObjectMenuDefinition& definition,
    std::span<const SceneObject> objects,const ObjectGraph& graph,
    const std::map<ObjectId,std::size_t>& indices,ObjectId clicked,
    const std::set<ObjectId>& selection,std::optional<ObjectId>,bool editMode) {
    const auto owner=graph.contains(clicked) && indices.contains(clicked)?std::optional(clicked):std::nullopt;
    auto targets=selection;
    if (owner && !targets.contains(*owner)) targets={*owner};
    ObjectMenuBinding binding{definition,owner,std::move(targets)};
    binding.visible=owner && (definition.visibility==ObjectMenuVisibility::Always || editMode) &&
        std::none_of(definition.excludedComponents.begin(),definition.excludedComponents.end(),[&](ComponentType type) {
            return hasComponent(objects[indices.at(*owner)],type);
        });
    if (!binding.visible) return binding;
    if (definition.scope==ObjectMenuScope::Selection && binding.targets.size()>1) {
        binding.visible=std::all_of(binding.targets.begin(),binding.targets.end(),[&](auto id) {
            return indices.contains(id) && std::none_of(definition.excludedComponents.begin(),definition.excludedComponents.end(),
                [&](ComponentType type) { return hasComponent(objects[indices.at(id)],type); });
        });
        if (!binding.visible) return binding;
    }
    switch (definition.scope) {
    case ObjectMenuScope::Application:
        binding.valueOwner.reset(); binding.targets.clear(); binding.enabled=true;
        break;
    case ObjectMenuScope::Selection:
        binding.enabled=binding.valueOwner && binding.targets.contains(*binding.valueOwner) &&
            !binding.targets.empty() && std::all_of(binding.targets.begin(),binding.targets.end(),
                [&](auto id) { return indices.contains(id); });
        break;
    }
    if (binding.enabled) switch (definition.command) {
    case ObjectMenuCommand::DragEnabled:
        if (!binding.valueOwner || !indices.contains(*binding.valueOwner)) { binding.enabled=false; break; }
        binding.stateActive=!objects[indices.at(*binding.valueOwner)].object.dragEnabled;
        break;
    case ObjectMenuCommand::BehindDesktopIcons:
        binding.visible=binding.visible && binding.valueOwner && indices.contains(*binding.valueOwner) &&
            std::all_of(binding.targets.begin(),binding.targets.end(),[&](auto id) {
                return indices.contains(id) && objects[indices.at(id)].object.position==ObjectPosition::Desktop;
            });
        binding.enabled=binding.visible;
        if (binding.enabled) binding.stateActive=objects[indices.at(*binding.valueOwner)].object.behindDesktopIcons;
        break;
    case ObjectMenuCommand::EditMode: break;
    case ObjectMenuCommand::Deactivate: break;
    }
    return binding;
}
}
