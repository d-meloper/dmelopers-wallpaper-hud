#pragma once

#include "object.hpp"
#include <span>

namespace hud {
inline std::optional<PixelRect> sceneBounds(std::span<const Geometry> items) {
    if (items.empty()) return {};
    auto result = items.front().window;
    for (const auto& item : items) {
        result.left = std::min(result.left, item.window.left);
        result.top = std::min(result.top, item.window.top);
        result.right = std::max(result.right, item.window.right);
        result.bottom = std::max(result.bottom, item.window.bottom);
    }
    return result;
}
inline bool contains(const PixelRect& bounds, Point point) {
    return point.x >= bounds.left && point.x < bounds.right &&
           point.y >= bounds.top && point.y < bounds.bottom;
}
} // namespace hud
