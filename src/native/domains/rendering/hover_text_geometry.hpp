#pragma once
#include "native/managers/highlight_manager.hpp"
#include "text_scene.hpp"
#include <deque>
#include <map>
#include <set>
#include <span>

namespace hud {
struct HoverTextGeometry {
    std::map<ObjectId,SceneObject> objects;
    std::set<ObjectId> dependencies;
};

// Hover names are presentation data. Resize only their runtime copies and the
// connected ChildSize ancestors; saved text, object sizes and Undo stay intact.
inline HoverTextGeometry prepareHoverTextGeometry(std::span<const SceneObject> objects,const ObjectGraph& graph,
    const std::map<ObjectId,std::size_t>& indices,std::span<const HoverCallBinding> bindings) {
    HoverTextGeometry result;
    std::deque<ObjectId> changed;
    for (const auto& binding:bindings) {
        if (!binding.textLayout || binding.mode==HoverDisplayMode::FollowHoveredObject) continue;
        const auto found=indices.find(binding.receiver);
        if (found==indices.end()) continue;
        const auto& source=objects[found->second];
        const bool legacy=source.basic.hoverReceive && source.basic.hoverReceive->kind==HoverReceiveKind::SlotItemTextDisplay &&
            source.componentEnabled(ComponentType::HoverReceive);
        if ((!binding.itemText && !legacy) || !source.basic.text ||
            !source.componentEnabled(ComponentType::Text) || source.basic.text->sizeMode!=TextSizeMode::Automatic) continue;
        result.dependencies.insert(source.id);
        auto resized=source;
        const auto& text=*binding.textLayout;
        if (!adjustCentreForResize(resized.object,source.object.width,source.object.height,text.width,text.height)) continue;
        if (const auto parent=graph.parent(source.id);parent && indices.contains(*parent)) {
            // The caption stays aligned inside a shell that resizes with it.
            if (const auto* link=hoverTextSizeLink(objects[indices.at(*parent)],source.id)) {
                if (link->widthEnabled) resized.object.x=source.object.x;
                if (link->heightEnabled) resized.object.y=source.object.y;
            }
        }
        resized.basic.text=text.value;
        resized.preparedText=binding.textLayout;
        resized.textWidth=text.width;resized.textHeight=text.height;
        setObjectSize(resized,text.width,text.height,false);
        if (!validTransform(resized.object)) continue;
        result.objects.insert_or_assign(source.id,std::move(resized));
        changed.push_back(source.id);
    }
    while (!changed.empty()) {
        const auto childId=changed.front();changed.pop_front();
        const auto parentId=graph.parent(childId);
        if (!parentId) continue;
        result.dependencies.insert(*parentId);
        const auto parentIndex=indices.find(*parentId);
        if (parentIndex==indices.end()) continue;
        const auto child=result.objects.find(childId);
        if (child==result.objects.end()) continue;
        const auto& parent=objects[parentIndex->second];
        const auto* link=hoverTextSizeLink(parent,childId);
        if (!link) continue;
        const auto& childObject=child->second.object;
        const BoundsRect childBox{-childObject.width/2,-childObject.height/2,childObject.width/2,childObject.height/2};
        const auto childPaint=transformBounds(textPaintBounds(child->second).value_or(childBox),childObject);
        const auto extent=[](double size,double offset,double low,double high) {
            // Positive padding should enclose the glyphs even when the child
            // has a different scale, alignment, rotation or visible outline.
            const auto authored=size+offset;
            return offset<0?authored:std::max(authored,2*std::max(-low,high));
        };
        const auto width=link->widthEnabled?extent(childObject.width,link->widthOffset,childPaint.left,childPaint.right):parent.object.width;
        const auto height=link->heightEnabled?extent(childObject.height,link->heightOffset,childPaint.top,childPaint.bottom):parent.object.height;
        auto resized=parent;
        if (!adjustCentreForResize(resized.object,parent.object.width,parent.object.height,width,height)) continue;
        if (const auto owner=graph.parent(parent.id);owner && indices.contains(*owner)) {
            if (const auto* enclosing=hoverTextSizeLink(objects[indices.at(*owner)],parent.id)) {
                if (enclosing->widthEnabled) resized.object.x=parent.object.x;
                if (enclosing->heightEnabled) resized.object.y=parent.object.y;
            }
        }
        setObjectSize(resized,width,height,true);
        if (!validTransform(resized.object)) continue;
        if (resized.basic.text) {
            std::wstring error;
            if (FAILED(prepareObjectText(resized,error,true))) continue;
        }
        result.objects.insert_or_assign(parent.id,std::move(resized));
        changed.push_back(parent.id);
    }
    return result;
}
}
