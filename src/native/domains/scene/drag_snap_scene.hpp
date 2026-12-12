#pragma once
#include "drag_snap.hpp"
#include "native/resource_fallback.hpp"
#include "scene_layout_system.hpp"
#include <numbers>
#include <set>

namespace hud {
inline std::set<ObjectId> dragSnapMovingHierarchy(std::span<const SceneObject> objects,const SceneHierarchy& hierarchy,
    std::span<const ObjectId> roots) {
    std::set<ObjectId> moving;
    for (const auto id:roots) {
        const auto found=hierarchy.indices.find(id);
        if (found==hierarchy.indices.end()) continue;
        const auto root=found->second;
        for (auto at=hierarchy.start[root];at<hierarchy.end[root];++at)
            moving.insert(objects[hierarchy.traversal[at]].id);
    }
    return moving;
}

struct DragSnapCandidateKey {
    std::uint64_t displayRevision{},slotRevision{};
    std::optional<ObjectId> detail;
    Screen viewport;
    bool operator==(const DragSnapCandidateKey&) const = default;
};

class DragSnapCandidateCache {
public:
    template<class Builder>
    const DragSnapCandidates& get(DragSnapCandidateKey key,Builder&& build) {
        if (key_!=key) {
            const auto candidates=build();
            DragSnapCandidates next;
            next.replace(candidates);
            lines_=std::move(next);
            key_=std::move(key);
        }
        return lines_;
    }
private:
    std::optional<DragSnapCandidateKey> key_;
    DragSnapCandidates lines_;
};

namespace drag_snap_detail {
inline std::optional<BoundsRect> visiblePaintBounds(const Geometry& geometry,const Screen& screen,PixelRect viewport) {
    const auto factor=screen.renderFactor();
    const auto origin=geometry.pivotPixels;
    const BoundsRect bounds{geometry.window.left+geometry.left*factor-origin.x,
        geometry.window.top+geometry.top*factor-origin.y,geometry.window.left+geometry.right*factor-origin.x,
        geometry.window.top+geometry.bottom*factor-origin.y};
    const auto paint=transformBounds(bounds,Object{.x=origin.x,.y=origin.y,.rotation=-geometry.rotation});
    if (!dragSnapVisibleOn(paint,viewport)) return {};
    const auto angle=std::remainder(geometry.rotation,360.0)*std::numbers::pi/180;
    if (angle==0) return paint;
    // An AABB can cross a monitor corner even when the rotated body does not.
    const auto cosine=std::cos(angle),sine=std::sin(angle);
    const auto centre=dragSnapCentre(bounds);
    const auto x=std::midpoint(double(viewport.left),double(viewport.right))-origin.x;
    const auto y=std::midpoint(double(viewport.top),double(viewport.bottom))-origin.y;
    const auto width=viewport.width()/2.0,height=viewport.height()/2.0;
    if (std::abs(cosine*x+sine*y-centre.x)>=
            bounds.width()/2+std::abs(cosine)*width+std::abs(sine)*height ||
        std::abs(-sine*x+cosine*y-centre.y)>=
            bounds.height()/2+std::abs(sine)*width+std::abs(cosine)*height) return {};
    return paint;
}

inline std::optional<BoundsRect> snapPaintBounds(const SceneObject& object,const Object& pose,
    const Screen& screen,const Screen& viewport,double factor,ImageFit fit) {
    std::optional<BoundsRect> bounds;
    const auto include=[&](const std::optional<Geometry>& visual) {
        if (!visual) return;
        bounds=unionBounds(bounds,visiblePaintBounds(*visual,screen,viewport.pixels));
    };
    if (const auto& rectangle=object.basic.rectangle;rectangle && object.componentEnabled(ComponentType::Rectangle)) {
        if (rectangle->fillViewport) return {};
        if (rectangle->opacity>0) include(rectangleGeometry(*rectangle,pose,screen));
    }
    if (const auto& image=object.basic.image;image && object.componentEnabled(ComponentType::Image) && object.image() &&
        image->scale>0 && image->cropLeft+image->cropRight<1 && image->cropTop+image->cropBottom<1) {
        if (isMissingResourceImage(*object.image())) include(objectGeometry(object,pose,screen));
        else include(imageVisualGeometry(object,pose,screen,factor,{},fit));
    }
    if (object.basic.text && object.componentEnabled(ComponentType::Text))
        include(textVisualGeometry(object,pose,screen));
    const auto* group=object.slotGroup();
    const auto& outline=object.basic.outline;
    if (group && group->templateId && !group->cells.empty() && object.componentEnabled(ComponentType::ObjectGroup) &&
        outline && outline->enabled && outline->resolved.width>0 && object.componentEnabled(ComponentType::Outline)) {
        if (const auto local=objectGroupCellBounds(*group)) {
            const auto physical=boundsInPixels({*local,{},0},pose,screen);
            if (physical && dragSnapVisibleOn(*physical,viewport.pixels)) bounds=unionBounds(bounds,physical);
        }
    }
    return bounds;
}
}

// Use the real output surface for scope and stable ID. Linked Slots draw an
// Item from another owner without giving that source a second screen position.
inline std::vector<DragSnapCandidate> sceneDragSnapCandidates(std::span<const SceneObject> objects,const ObjectGraph& graph,
    SceneLayoutSystem& layout,const TransformMap& world,const SlotPresentationView& slots,const Screen& screen,
    const Screen& viewport,std::optional<ObjectId> detail,const std::set<ObjectId>& moving) {
    const auto& hierarchy=layout.hierarchy(objects,graph);
    const auto activeDetail=detail?hierarchy.indices.find(*detail):hierarchy.indices.end();
    if (detail && activeDetail==hierarchy.indices.end()) return {};
    const auto excludedOutput=[&](std::size_t index) {
        const auto& object=objects[index];
        const bool system=object.custom.indicatorBar && object.componentEnabled(ComponentType::IndicatorBar);
        return system || layout.managedTooltipTarget(object.id) || layout.hoverBinding(object.id);
    };
    const auto placed=[&](std::size_t index) {
        const auto id=objects[index].id;
        const auto pose=world.find(id);
        return !moving.contains(id) && pose!=world.end() && pose->second.active;
    };
    std::vector<DragSnapCandidate> candidates;
    const auto add=[&](ObjectId surface,const SceneObject& body,const Object& pose,double factor,ImageFit fit) {
        if (const auto bounds=drag_snap_detail::snapPaintBounds(body,pose,screen,viewport,factor,fit))
            candidates.push_back({surface,*bounds,body.id});
    };
    const auto first=detail?hierarchy.start[activeDetail->second]:0;
    const auto end=detail?hierarchy.end[activeDetail->second]:hierarchy.traversal.size();
    for (auto at=first;at<end;) {
        const auto index=hierarchy.traversal[at];
        if ((!detail && detailPaintTier(hierarchy,index)!=DetailPaintTier::Scene) ||
            excludedOutput(index) || moving.contains(objects[index].id)) {
            at=hierarchy.end[index];
            continue;
        }
        ++at;
        if (!placed(index)) continue;
        const auto& object=layout.presentationObject(objects[index]);
        auto pose=world.at(object.id);
        const auto fit=objectImageFit(object);
        if (const auto owner=activeItemSlot(objects,graph,hierarchy.indices,object.id)) {
            if (slots.sourceSlot(*owner)) continue; // Only the aliased Item paints on this Slot.
            const auto scale=slots.itemScale(*owner);
            pose.scale*=scale;
            add(object.id,object,pose,scale,fit);
        } else {
            add(object.id,object,pose,1,fit);
            if (const auto sourceSlot=slots.sourceSlot(object.id)) {
                const auto sourcePose=world.find(*sourceSlot);
                const auto item=sourcePose!=world.end()?activeSlotItem(objects,graph,hierarchy.indices,*sourceSlot):std::nullopt;
                if (!item) continue;
                const auto source=hierarchy.indices.at(*item);
                if (!placed(source)) continue;
                auto ancestor=source;
                while (ancestor!=SceneHierarchy::none && !excludedOutput(ancestor)) ancestor=hierarchy.parents[ancestor];
                if (ancestor!=SceneHierarchy::none) continue;
                const auto scale=slots.itemScale(object.id);
                const auto& itemObject=layout.presentationObject(objects[source]);
                add(object.id,itemObject,
                    linkedItemSurfaceDisplay(pose,sourcePose->second,world.at(*item),scale),scale,objectImageFit(itemObject));
            }
        }
    }
    return candidates;
}

// Opacity and retained presentation can change while the indexed bounds stay
// valid. An alias needs the actual surface and its source's local visibility.
template<class IsPresented>
bool dragSnapCandidatePresented(const SceneHierarchy& hierarchy,ObjectId surface,ObjectId source,
    const IsPresented& isPresented) {
    const auto displayed=hierarchy.indices.find(surface);
    if (displayed==hierarchy.indices.end() || !isPresented(displayed->second,false)) return false;
    if (surface==source) return true;
    const auto alias=hierarchy.indices.find(source);
    return alias!=hierarchy.indices.end() && isPresented(alias->second,true);
}
}
