#pragma once

#include "third_party/nlohmann/json.hpp"
#include <set>
#include <string>
#include <string_view>

namespace hud::library_detail {

// Conflict diagnostics disclose field names only. Never copy a user value or a
// dynamic JSON key (which may itself contain private content) into a log.
inline std::string conflictFieldSegment(std::string_view key) {
    constexpr std::string_view known[]{
        "id", "name", "transform", "components", "basic", "custom", "disabled",
        "image", "text", "rectangle", "outline", "clickAction", "childSize",
        "editExposure", "blockEditInput", "hoverSend", "hoverReceive", "animation",
        "slot", "item", "objectGroup", "slotPresentation", "indicatorBar",
        "clock", "clockText", "path", "packagePath", "shellId", "font",
        "hash", "assetId", "instanceId", "devRevision", "revision",
        "x", "y", "scale", "rotation", "active", "position", "loadOrder",
        "sortingLayer", "behindDesktopIcons", "sizeExplicit", "width", "height",
        "monitorId", "leftClickAllowed", "dragAllowed", "rightClickAllowed", "hoverEnabled", "dragEnabled",
        "dragSnapAlways", "resizePivotX", "resizePivotY", "updateMs",
        "animationSpeed", "crop", "pixelGrid", "shadow", "filterMode",
        "nineSlice", "offsetX", "offsetY", "top", "bottom", "left", "right",
        "enabled", "color", "explicitOptions",
        "childId", "widthEnabled", "heightEnabled", "widthOffset", "heightOffset",
        "targetIds", "kind", "mode", "show", "value", "release", "emphasis", "hoverLayout", "cell",
        "maxScale", "radius", "extraSpacing", "ease", "delayMs", "durationMs",
        "countX", "countY", "spaceX", "spaceY", "templateId",
        "cellWidth", "cellHeight", "legacySlots", "cells", "objectId",
        "sourceGroupId", "sourceEnabled", "itemScale", "emptyImagePath",
        "direction", "drive", "manualPercent", "cellId", "emptyImageId",
        "filledImageId", "use24Hour", "showAmPm", "source", "valueMode",
        "target", "type", "number", "links", "objects",
        "commonOptions", "defaultValue", "targets", "field", "excludedTargets",
        "commonOptionOverrides", "commonOptionExclusions",
        "baseline", "elements", "assetPins", "instances", "layoutId"
    };
    for (const auto allowed : known) if (key == allowed) return std::string(allowed);
    return "*";
}

inline nlohmann::json conflictFieldPaths(const nlohmann::json& before,
                                        const nlohmann::json& current) {
    using Json = nlohmann::json;
    std::set<std::string> paths;
    const auto walk = [&](const auto& self, const Json& left, const Json& right,
                          const std::string& path, unsigned depth) -> void {
        if (paths.size() >= 24) return;
        if (depth >= 12) {
            if (left != right) paths.insert(path.empty() ? "/" : path);
            return;
        }
        if (left.is_object() && right.is_object()) {
            for (const auto& entry : left.items()) {
                const auto child = path + "/" + conflictFieldSegment(entry.key());
                const auto found = right.find(entry.key());
                if (found == right.end()) paths.insert(child);
                else self(self, entry.value(), *found, child, depth + 1);
                if (paths.size() >= 24) return;
            }
            for (const auto& entry : right.items()) {
                if (!left.contains(entry.key()))
                    paths.insert(path + "/" + conflictFieldSegment(entry.key()));
                if (paths.size() >= 24) return;
            }
        } else if (left.is_array() && right.is_array()) {
            if (left.size() != right.size()) paths.insert(path.empty() ? "/" : path);
            else for (std::size_t index = 0; index < left.size(); ++index) {
                self(self, left[index], right[index], path + "/[]", depth + 1);
                if (paths.size() >= 24) return;
            }
        } else if (left != right) paths.insert(path.empty() ? "/" : path);
    };
    walk(walk, before, current, "", 0);
    Json result = Json::array();
    for (const auto& path : paths) result.push_back(path);
    return result;
}

} // namespace hud::library_detail
