#pragma once
#include "core/object_graph.hpp"
#include <cmath>
#include <cstdint>

namespace hud {
// A direct child drives only the selected dimensions of its parent. Offsets
// are signed DIP values; the resolved dimensions must remain positive.
struct ChildSizeComponent {
    ObjectId childId{};
    bool widthEnabled{},heightEnabled{};
    double widthOffset{},heightOffset{};

    bool valid() const {
        return childId<UINT64_MAX-1 &&
            std::isfinite(widthOffset) && std::isfinite(heightOffset);
    }
    bool operator==(const ChildSizeComponent&) const = default;
};
}
