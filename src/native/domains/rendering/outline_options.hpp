#pragma once
#include "core/outline.hpp"

namespace hud {
// An object's own style. Asset-local common options materialize into these
// scalars through native editing; this type contains no option references.
struct OutlineOptions {
    OutlineStyle value;
    bool explicitOptions{};
    bool operator==(const OutlineOptions&) const = default;
};
}
