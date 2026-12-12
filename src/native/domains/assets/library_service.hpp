#pragma once
#include "asset_library.hpp"
#include "native/setting_fields.hpp"
#include <condition_variable>
#include <deque>
#include <thread>
#include <chrono>
#include <set>

namespace hud {
struct UserEditBindingPlan;
class SceneSnapshot;
struct PreparedText;
using LibraryPreparedTexts=std::map<ObjectId,std::shared_ptr<const PreparedText>>;
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
inline void omitStudioPanelDetails(nlohmann::json& workspace) {
    if (!workspace.is_object() || !workspace.contains("scriptSummary")) return;
    for (const auto* field:{"dirty","currentFingerprint","scripts","instances","scriptSummary"}) workspace.erase(field);
}
#endif
struct LibraryWorkResult {
    LibraryResult result;
    nlohmann::json command, model, settings, navigation;
    nlohmann::json galleryState;
    std::shared_ptr<const nlohmann::json> galleryLayoutBefore,galleryLayoutAfter;
    std::vector<std::wstring> pins;
    std::vector<std::filesystem::path> resourceRoots;
    std::map<std::wstring,std::shared_ptr<const DecodedImage>> images;
    LibraryPreparedTexts preparedTexts;
    std::string requestId;
    std::string phase{"terminal"};
    bool terminal{true},durable{},rollback{},internal{},objectLibraryCatalogOnly{},environmentOnly{};
    std::uint64_t committedRevision{};
    std::shared_ptr<const SceneSnapshot> preparedSceneSnapshot;
    std::shared_ptr<const UserEditBindingPlan> userEditBindings;
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
    std::shared_ptr<StudioWorkspaceDirtyProjection> studioWorkspaceDirty;
#endif
};
class LibraryOperationSystem;
using LibraryService=LibraryOperationSystem;
}

#include "native/systems/library_operation_system.hpp"
