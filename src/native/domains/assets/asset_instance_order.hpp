#pragma once

#include <utility>

namespace hud {

inline auto assetInstanceOrder(unsigned revision,bool installedDevelopmentHead) {
    return std::pair{revision,installedDevelopmentHead};
}

} // namespace hud
