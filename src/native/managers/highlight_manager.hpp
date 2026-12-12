#pragma once
#include "native/domains/scene/scene_object.hpp"
#include "native/domains/scene/hover_call_runtime.hpp"
#include <set>

namespace hud {
// Generic receiver contexts and text layouts belong to HoverCallRuntime.
class HighlightManager {
public:
    using Clock=HoverCallRuntime::Clock;
    std::optional<ObjectId> selected() const { return selected_; }
    void select(std::optional<ObjectId> id) { selected_=id; }
static SceneObject makeSlotHighlight(ObjectId id,std::wstring name,const std::wstring& imagePath) {
    auto object=SceneObject::createImage(id);
    object.basic.hoverReceive=HoverReceiveComponent{HoverReceiveKind::HoverDisplay,HoverDisplayMode::FollowHoveredObject};
    object.name=std::move(name);
    object.object.active=false; object.object.leftClickAllowed=false;object.object.dragAllowed=false;object.object.rightClickAllowed=false; object.object.dragEnabled=false;
    object.object.hoverEnabled=false; object.object.loadOrder=3;
    object.basic.image->width=object.basic.image->height=60;
    object.basic.image->path=imagePath; object.basic.image->label=L"slot-highlight.png";
    object.basic.image->animation.emplace();
    return object;
}
static SceneObject makeRectangleSlotHighlight(ObjectId id,std::wstring name) {
    // Keep the shared-highlight image component empty, as after Clear Image.
    // Its existing 60-DIP geometry is also the rectangle's initial size.
    auto object=makeSlotHighlight(id,std::move(name),{});
    object.basic.image->label.clear(); object.basic.image->animation.reset();
    object.basic.rectangle=RectangleComponent{object.basic.image->width,object.basic.image->height,0x808080,0.5,false};
    return object;
}
static bool normalizeHoverCallReferences(std::vector<SceneObject>& objects) {
    std::set<ObjectId> available;
    bool changed=false;
    for (const auto& object:objects) available.insert(object.id);
    for (auto& object:objects) if (object.basic.hoverSend) {
        auto& refs=object.basic.hoverSend->targetIds;
        const auto size=refs.size();
        std::set<ObjectId> seen;
        std::erase_if(refs,[&](ObjectId id) { return !available.contains(id) || !seen.insert(id).second; });
        changed=changed || refs.size()!=size;
    }
    for (auto& object:objects) if (object.custom.item && object.custom.item->tooltip) {
        auto& tooltip=*object.custom.item->tooltip;
        for (auto* id:{&tooltip.displayObjectId,&tooltip.textObjectId})
            if (*id && !available.contains(*id)) {*id=0;changed=true;}
    }
    return changed;
}
private:
    std::optional<ObjectId> selected_;
};
}
