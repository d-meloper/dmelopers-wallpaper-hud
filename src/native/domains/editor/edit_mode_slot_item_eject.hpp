#pragma once

#include "core/bounds.hpp"
#include "core/transforms.hpp"
#include "native/domains/scene/detail_scene_state.hpp"
#include "edit_mode_scene.hpp"
#include <array>

namespace hud::edit_mode {
namespace scene_detail {
inline std::optional<BoundsRect> objectBodyInPixels(const Object& pose,const Screen& screen) {
    return boundsInPixels({BoundsRect{-pose.width/2,-pose.height/2,pose.width/2,pose.height/2}},pose,screen);
}

inline Point slotItemEjectionPosition(const Object& slot,const Object& item,const Screen& screen) {
    const auto slotBounds=objectBodyInPixels(slot,screen),itemBounds=objectBodyInPixels(item,screen);
    const auto viewport=screen.forMonitor(slot.monitorId);
    const auto work=screen.workArea(slot.monitorId);
    if (!slotBounds || !itemBounds || work.width()<=0 || work.height()<=0) throw E_INVALIDARG;

    const auto gap=12.0*viewport.factor();
    const auto centre=viewport.toPixels({item.x,item.y});
    const auto alignX=(slotBounds->left+slotBounds->right-itemBounds->left-itemBounds->right)/2;
    const auto alignY=(slotBounds->top+slotBounds->bottom-itemBounds->top-itemBounds->bottom)/2;
    const auto moved=[&](Point offset) {
        return BoundsRect{itemBounds->left+offset.x,itemBounds->top+offset.y,
            itemBounds->right+offset.x,itemBounds->bottom+offset.y};
    };
    struct Exit { Point offset; bool vertical; };
    const std::array exits{
        Exit{{alignX,slotBounds->bottom+gap-itemBounds->top},true},
        Exit{{slotBounds->right+gap-itemBounds->left,alignY},false},
        Exit{{alignX,slotBounds->top-gap-itemBounds->bottom},true},
        Exit{{slotBounds->left-gap-itemBounds->right,alignY},false}};
    Point fallback;
    double mostVisible=-1;
    for (const auto& exit:exits) {
        auto offset=exit.offset;
        const auto crossAxis=clampBoundsOffset(moved(offset),work);
        if (exit.vertical) offset.x+=crossAxis.x;
        else offset.y+=crossAxis.y;
        const auto bounds=moved(offset);
        if (bounds.left>=work.left && bounds.top>=work.top && bounds.right<=work.right && bounds.bottom<=work.bottom)
            return viewport.toLogical({centre.x+offset.x,centre.y+offset.y});

        const auto shownWidth=std::max(0.0,std::min(bounds.right,double(work.right))-std::max(bounds.left,double(work.left)));
        const auto shownHeight=std::max(0.0,std::min(bounds.bottom,double(work.bottom))-std::max(bounds.top,double(work.top)));
        if (const auto visible=shownWidth*shownHeight;visible>mostVisible) {
            mostVisible=visible;
            const auto clamp=clampBoundsOffset(bounds,work);
            fallback={offset.x+clamp.x,offset.y+clamp.y};
        }
    }
    return viewport.toLogical({centre.x+fallback.x,centre.y+fallback.y});
}
}

inline std::optional<ObjectOrigin> standaloneLaunchOrigin(const UserEditBindingPlan& bindings,const std::string& owner) {
    const auto verified=bindings.verifiedInstances.find(owner);
    const auto definition=bindings.editModePolicies.find(owner);
    if (verified==bindings.verifiedInstances.end() || !verified->second ||
        definition==bindings.editModePolicies.end() || !definition->second) return {};

    const auto& instance=*verified->second;
    const auto& policy=*definition->second;
    if (instance.assetId!=policy.assetId || instance.revision!=policy.revision) return {};
    const auto* recipe=standaloneLaunchRecipe(policy.declaration);
    if (!recipe) return {};

    const auto source=instance.definitions.find({instance.revision,recipe->id});
    if (source==instance.definitions.end() || source->second.authoredSource) return {};
    return ObjectOrigin{owner,{instance.assetId,instance.revision,recipe->id}};
}

inline SceneChange ejectSlotItem(const ProbeState& before,const SceneScope& scope,const UserEditBindingPlan& bindings,
    ObjectId slotId,ObjectId itemId,const Object& slotDisplay,Object itemDisplay,double itemSurfaceScale,const Screen& screen,
    SceneCandidateEncoding encoding=SceneCandidateEncoding::Verify) {
    using namespace scene_detail;
    return attempt([&]() -> SceneChange {
        requireScope(before,scope);
        if (bindings.sceneId!=before.sceneId) throw E_ACCESSDENIED;
        const SceneIndex scene(before);
        requireExposed(scene,scope,slotId);
        const auto& owner=ownerFor(scope,itemId);
        const auto& slot=*scene.objects.at(slotId);
        if (!slot.custom.slot || !slot.componentEnabled(ComponentType::Slot) || scene.graph.parent(itemId)!=slotId ||
            !scope.members.contains(itemId)) throw E_ACCESSDENIED;
        const auto& item=*scene.objects.at(itemId);
        if (!item.custom.item || !item.componentEnabled(ComponentType::Item) || !slotItemEditExposure(item))
            throw E_ACCESSDENIED;

        // The Slot's presentation multiplier disappears with the Slot link.
        itemDisplay.scale*=itemSurfaceScale;
        if (!validTransform(slotDisplay) || !validTransform(itemDisplay)) throw E_INVALIDARG;
        const auto point=slotItemEjectionPosition(slotDisplay,itemDisplay,screen);
        auto candidate=before;
        auto detachedLinks=scene.graph.links();
        detachedLinks.erase({slotId,itemId});
        auto metadata=std::make_optional(readEditableSceneMetadata(before.libraryMetadata));
        const auto content=detail_scene::contentAncestor(detail_scene::readRegistry(*metadata),scene.graph,slotId);
        if (content) detachedLinks.insert({*content,itemId});
        candidate.links.assign(detachedLinks.begin(),detachedLinks.end());
        auto& vacated=*std::ranges::find(candidate.objects,slotId,&SavedObject::id);
        auto& ejected=*std::ranges::find(candidate.objects,itemId,&SavedObject::id);
        // An item editable through its Slot also needs a direct exposure when detached.
        if (!ejected.basic.editExposure) ejected.basic.editExposure.emplace();
        if (vacated.custom.slot->itemSizeLink && vacated.custom.slot->itemSizeLink->itemId==itemId)
            vacated.custom.slot->itemSizeLink.reset();
        if (vacated.basic.childSize && vacated.basic.childSize->childId==itemId)
            vacated.basic.childSize->childId=0;
        auto& pose=ejected.transform;
        itemDisplay.x=point.x; itemDisplay.y=point.y;
        if (content) {
            const auto world=resolveTransformPaths(scene.graph,std::array{*content},[&](ObjectId id,const Object*) {
                return std::optional(scene.objects.at(id)->transform);
            });
            if (!world) throw E_INVALIDARG;
            itemDisplay=relativeTransform(itemDisplay,world->at(*content));
            pose.position=world->at(*content).position;
        }
        pose.x=wholeObjectUnit(itemDisplay.x); pose.y=wholeObjectUnit(itemDisplay.y);
        pose.scale=itemDisplay.scale; pose.rotation=wholeObjectUnit(itemDisplay.rotation);
        pose.monitorId=slotDisplay.monitorId; pose.behindDesktopIcons=itemDisplay.behindDesktopIcons;
        pose.leftClickAllowed=pose.dragAllowed=pose.rightClickAllowed=pose.dragEnabled=true;
        const auto expected=pose;
        if (const auto origin=standaloneLaunchOrigin(bindings,owner)) {
            auto edits=readSceneEditsFromJson(*metadata);
            edits.objects.insert_or_assign(itemId,*origin);
            writeSceneEdits(candidate,edits,&*metadata);
        }
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
        if (metadata->contains(asset_script::workspaceKey)) {
            asset_script::reconcileWorkspace(candidate,&before,{});
            metadata.reset();
        }
#endif
        prepareWithMembers(candidate,encoding,std::move(metadata));
        validateGroupStructure(candidate,readSceneGroups(candidate.libraryMetadata));

        const SceneIndex result(candidate);
        if (result.graph.links()!=detachedLinks) throw E_ACCESSDENIED;
        const auto& actual=result.objects.at(itemId)->transform;
        if (actual.width!=expected.width || actual.height!=expected.height || actual.scale!=expected.scale ||
            actual.x!=expected.x || actual.y!=expected.y || actual.rotation!=expected.rotation) throw E_INVALIDARG;
        SceneChange change{S_OK,std::move(candidate),{slotId,itemId}};
        change.holdObjectEditor=true;
        return change;
    });
}
}
