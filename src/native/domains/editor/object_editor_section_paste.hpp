#pragma once

#include "edit_mode_scene.hpp"

namespace hud {
struct ObjectEditorSectionChangePlan {
    edit_mode::SceneChange change{S_OK};
    std::size_t applicable{}, skipped{};
    nlohmann::json matches;
    std::function<void()> publishSizes;
    std::string rejectionReason;
    bool needsImageGeometry{};

    bool canApply() const { return applicable != 0; }
};
}
