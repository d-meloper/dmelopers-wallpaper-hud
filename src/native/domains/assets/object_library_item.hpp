#pragma once

#include "native/domains/persistence/probe_state.hpp"
#include "third_party/nlohmann/json.hpp"

namespace hud::object_library {
// The component graph is materialized only for native editing and validation.
struct StoredItem {
    ProbeState scene;
    nlohmann::json context;
};

nlohmann::json encodeItem(const ProbeState& scene,const nlohmann::json& context);
StoredItem decodeItem(const nlohmann::json& item);
}
