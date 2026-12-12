#pragma once
#include "managers/highlight_manager.hpp"
#include <utility>
namespace hud {
inline SceneObject makeSlotHighlight(ObjectId id,std::wstring name,const std::wstring& imagePath) {
    return HighlightManager::makeSlotHighlight(id,std::move(name),imagePath);
}
inline SceneObject makeRectangleSlotHighlight(ObjectId id,std::wstring name) {
    return HighlightManager::makeRectangleSlotHighlight(id,std::move(name));
}
inline bool normalizeHoverCallReferences(std::vector<SceneObject>& objects) {
    return HighlightManager::normalizeHoverCallReferences(objects);
}
}
