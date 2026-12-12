#pragma once

#include "native/domains/scene/detail_scene_launch.hpp"
#include "native/domains/scene/detail_scene_state.hpp"
#include "native/domains/editor/edit_mode_prefab.hpp"
#include <span>

namespace hud::detail_scene {
inline constexpr std::string_view legacyMoreActionId="more.open";

inline bool isLegacyMoreLaunch(const nlohmann::json& value) {
    return value.is_object() && value.size()==2 && value.contains("type") && value.at("type")=="specialAction" &&
        value.contains("actionId") && value.at("actionId").is_string() &&
        value.at("actionId").get_ref<const std::string&>()==legacyMoreActionId;
}

inline const edit_mode::SpecialAction* legacyMoreDeclaration(const edit_mode::InstancePolicy& policy) {
    const auto& actions=policy.declaration.specialActions;
    const auto found=std::ranges::find(actions,legacyMoreActionId,&edit_mode::SpecialAction::id);
    return found!=actions.end() && found->mode==ObjectActionMode::Enable?&*found:nullptr;
}

inline const edit_mode::SpecialAction* legacyMoreDetailDeclaration(const edit_mode::InstancePolicy& policy,
    std::span<const ObjectId> authoredDetails) {
    const auto* action=legacyMoreDeclaration(policy);
    return action && std::ranges::find(authoredDetails,action->targetObjectId)!=authoredDetails.end()?action:nullptr;
}

template<class VerifyTarget,class FindObject>
std::optional<LaunchAction> importLegacyMoreLaunch(const edit_mode::InstancePolicy* policy,const Registry& registry,
    const VerifyTarget& verifiedTarget,const FindObject& findObject,const LaunchAction* stored=nullptr) {
    if (!policy) return {};
    const auto* more=legacyMoreDeclaration(*policy);
    if (!more) return {};
    const auto target=edit_mode::resolveSpecialAction(*policy,*more);
    if (!target || !registry.isContent(target->id) || !verifiedTarget(more->targetObjectId,target->id)) return {};
    if (stored) {
        const auto current=isObjectAction(*stored)?parseObjectAction(stored->path):std::nullopt;
        if (!current || current->id!=target->id || current->mode!=target->mode) return {};
    }
    const auto* content=findObject(target->id);
    if (!content || !validName(content->name)) return {};
    auto result=makeLaunch(content->name);
    if (stored) result.confirmBeforeRun=stored->confirmBeforeRun;
    return result;
}
} // namespace hud::detail_scene
