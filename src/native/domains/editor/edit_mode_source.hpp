#pragma once

#include "core/object_graph.hpp"
#include <string>

namespace hud::edit_mode {

// Portable identity. The exact definition and its resources belong to the asset.
struct PrefabSource {
    std::string assetId;
    unsigned revision{};
    std::string prefabId;
    bool operator==(const PrefabSource&) const = default;
};

struct ObjectOrigin {
    // Runtime ownership is independent of parenthood and portable identity.
    std::string instanceId;
    PrefabSource source;
    bool operator==(const ObjectOrigin&) const = default;
};

struct ItemTooltipTargets {
    ObjectId display{},text{};
};

} // namespace hud::edit_mode
