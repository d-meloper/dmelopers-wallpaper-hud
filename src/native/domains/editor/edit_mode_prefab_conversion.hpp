#pragma once

#include "edit_mode_prefab.hpp"
#include "native/gallery_scene.hpp"

namespace hud::edit_mode {

struct PrefabConversionContent {
    SavedObject root;
    std::optional<PreparedSlotItem> item;
    Json rootLayer;
    Json itemLayer;
    // A destination Slot uses an Item recipe only when the source contributes content.
    bool itemIsFallback{};
};

inline PrefabConversionContent preparePrefabConversionContent(const InstancePolicy& policy,
    const PrefabDefinition& recipe,bool english) {
    std::wstring image;
    if (recipe.image) {
        const auto* path=policy.managedImagePath(recipe);
        if (!path) throw E_ACCESSDENIED;
        image=*path;
    }

    PrefabConversionContent result;
    result.root=instantiatePrefab(recipe,0,std::move(image),english,policy.galleryDefaults.get());
    if (const auto receiver=preparePrefabHoverTarget(result.root,recipe,policy.runtimeObjects))
        result.root.basic.hoverSend=HoverSendComponent{{*receiver}};
    if (result.root.custom.slot) {
        result.item=prepareBlankSlotItem(policy,english);
        if (!result.item) result.item=prepareDefaultSlotItem(policy,recipe,english);
        result.itemIsFallback=result.item.has_value();
    }
    return result;
}

namespace prefab_conversion_detail {

inline void copyRootPlacement(const Object& source,Object& destination) {
    destination.x=source.x;
    destination.y=source.y;
    destination.active=source.active;
    destination.position=source.position;
    destination.loadOrder=source.loadOrder;
    destination.dragEnabled=source.dragEnabled;
    destination.monitorId=source.monitorId;
    destination.sortingLayer=source.sortingLayer;
    destination.behindDesktopIcons=source.behindDesktopIcons;
}

inline void copyVisualPose(const Object& source,Object& destination) {
    destination.x=source.x;
    destination.y=source.y;
    destination.scale=source.scale;
    destination.rotation=source.rotation;
    destination.width=source.width;
    destination.height=source.height;
    destination.sizeExplicit=source.sizeExplicit;
    destination.resizePivotX=source.resizePivotX;
    destination.resizePivotY=source.resizePivotY;
}

inline void copyEnabledState(const SavedObject& source,SavedObject& destination,ComponentType type) {
    if (source.componentEnabled(type)) destination.disabledComponents.erase(type);
    else destination.disabledComponents.insert(type);
}

template<class Component>
inline void copyComponent(const SavedObject& source,SavedObject& destination,ComponentType type,
    std::optional<Component> SavedBasicComponents::* field,bool addMissing=false) {
    const auto& from=source.basic.*field;
    auto& to=destination.basic.*field;
    if (!from || (!to && !addMissing)) return;
    to=from;
    copyEnabledState(source,destination,type);
}

inline void copyVisualComponents(const SavedObject& source,SavedObject& destination,bool addMissing=false) {
    copyComponent(source,destination,ComponentType::Outline,&SavedBasicComponents::outline,addMissing);
    copyComponent(source,destination,ComponentType::HoverFeedback,&SavedBasicComponents::hoverFeedback,addMissing);
}

inline void copyClickAction(const SavedObject& source,SavedObject& destination) {
    if (!source.basic.clickAction) return;
    if (!validClickAction(*source.basic.clickAction)) throw E_INVALIDARG;
    destination.basic.clickAction=source.basic.clickAction;
    copyEnabledState(source,destination,ComponentType::ClickAction);
}

inline void copyItem(const SavedObject& source,SavedObject& destination) {
    if (!source.custom.item || !destination.custom.item) return;
    destination.name=source.name;
    destination.custom.item=source.custom.item;
    copyEnabledState(source,destination,ComponentType::Item);
    copyClickAction(source,destination);
}

inline bool hasVisualImage(const SavedObject& object) {
    return object.basic.image && !object.basic.image->path.empty();
}

inline void copyImage(const SavedObject& source,SavedObject& destination) {
    if (!source.basic.image) return;
    destination.basic.image=source.basic.image;
    copyEnabledState(source,destination,ComponentType::Image);
    destination.transform.updateMs=source.transform.updateMs;
}

inline void fitCarriedSlotItem(SavedObject& item,const Object& slot,const ImageVisualMap& imageVisuals,
    double surfaceScale) {
    auto& pose=item.transform;
    // The new Slot and the carried visual share a centre. Bound the saved
    // rotated Item and adjusted image at that centre, using the whole DIP
    // dimensions and angle that the normal scene writer uses.
    const auto rotation=wholeObjectUnit(pose.rotation);
    const auto axis=rotateScenePoint({1,0},rotation);
    const auto width=wholeObjectSize(pose.width)/2;
    const auto height=wholeObjectSize(pose.height)/2;
    const Point half{(std::abs(axis.x)*width+std::abs(axis.y)*height)*surfaceScale,
        (std::abs(axis.y)*width+std::abs(axis.x)*height)*surfaceScale};
    auto bounds=half;
    if (item.componentEnabled(ComponentType::Image)) {
        const auto visual=imageVisualFor(imageVisuals,item.basic.image->path);
        if (visual.scale>0) {
            // The surface multiplier affects the image size, not its offset.
            const auto offset=rotateScenePoint({visual.offsetX,visual.offsetY},rotation);
            bounds.x=std::max(bounds.x,std::abs(offset.x)+half.x*visual.scale);
            bounds.y=std::max(bounds.y,std::abs(offset.y)+half.y*visual.scale);
        }
    }
    constexpr double interiorHalf=0.45;
    pose.scale=std::min({pose.scale,wholeObjectSize(slot.width)*interiorHalf/bounds.x,
        wholeObjectSize(slot.height)*interiorHalf/bounds.y});
}

inline Json transferGalleryLayer(const Json& layer,const SavedObject& defaults,
    const SavedObject& converted,bool keepUnderlay) {
    if (layer.empty()) return layer;
    auto result=layer;
    if (const auto image=result.find("image");image!=result.end() && !keepUnderlay)
        gallery_scene::setImageUnderlay(*image,defaults);
    if (const auto geometry=result.find("geometry");geometry!=result.end()) {
        if (!keepUnderlay) (*geometry)["base"]=gallery_scene::shape(defaults);
        const auto& base=geometry->at("base");
        auto resetPose=converted.transform;
        if (!adjustCentreForResize(resetPose,resetPose.width,resetPose.height,
            base.at("width").get<double>(),base.at("height").get<double>())) throw E_BOUNDS;
        (*geometry)["applied"]=gallery_scene::shape(converted);
        (*geometry)["dx"]=converted.transform.x-resetPose.x;
        (*geometry)["dy"]=converted.transform.y-resetPose.y;
        if (!converted.custom.slot) geometry->erase("preserveLinkedItemSize");
    }
    return result;
}

} // namespace prefab_conversion_detail

// The roots share a parent frame. Slot Items carry their own local pose.
inline PrefabConversionContent convertPrefabContent(const PrefabConversionContent& source,
    PrefabConversionContent destination,const ImageVisualMap& imageVisuals={},double slotItemSurfaceScale=1,
    bool groupMemberDefaults=false) {
    using namespace prefab_conversion_detail;
    const auto& from=source.root;
    auto& to=destination.root;
    if (from.custom.objectGroup || to.custom.objectGroup) throw E_INVALIDARG;
    const auto carriesPose=[&](const SavedObject& object) {
        return hasVisualImage(object) || (groupMemberDefaults && (object.basic.image || object.custom.item));
    };

    const auto rootDefaults=to;
    copyRootPlacement(from.transform,to.transform);
    copyComponent(from,to,ComponentType::EditExposure,&SavedBasicComponents::editExposure);
    if (from.custom.slot.has_value()==to.custom.slot.has_value()) copyVisualComponents(from,to);

    if (from.custom.slot && to.custom.slot) {
        to.name=from.name;
        copyVisualPose(from.transform,to.transform);
        copyImage(from,to);
        copyClickAction(from,to);
        to.custom.slot=from.custom.slot;
        to.custom.slot->cell.reset();
        to.basic.childSize=from.basic.childSize;
        destination.rootLayer=transferGalleryLayer(source.rootLayer,rootDefaults,to,true);
        destination.item=source.item;
        destination.itemLayer=source.itemLayer;
    } else if (to.custom.slot) {
        if (carriesPose(from) || from.custom.item) {
            if (!destination.item) throw E_ACCESSDENIED;
            auto& item=destination.item->object;
            const auto itemDefaults=item;
            copyItem(from,item);
            copyVisualComponents(from,item,true);
            item.transform.sortingLayer=from.transform.sortingLayer;
            if (carriesPose(from)) {
                copyVisualPose(relativeTransform(from.transform,to.transform),item.transform);
                copyImage(from,item);
                if (hasVisualImage(item)) fitCarriedSlotItem(item,to.transform,imageVisuals,slotItemSurfaceScale);
                destination.itemLayer=transferGalleryLayer(source.rootLayer,itemDefaults,item,false);
            }
        } else if (destination.itemIsFallback) {
            destination.item.reset();
        }
    } else if (from.custom.slot) {
        to.transform.rotation=from.transform.rotation;
        if (source.item) {
            const auto& item=source.item->object;
            copyItem(item,to);
            copyVisualComponents(item,to);
            if (carriesPose(item)) {
                copyVisualPose(composeTransform(from.transform,item.transform),to.transform);
                copyImage(item,to);
                destination.rootLayer=transferGalleryLayer(source.itemLayer,rootDefaults,to,false);
            }
        }
    } else {
        const bool sameKind=from.custom.item.has_value()==to.custom.item.has_value();
        if (sameKind) to.name=from.name;
        copyVisualPose(from.transform,to.transform);
        copyImage(from,to);
        copyItem(from,to);
        destination.rootLayer=transferGalleryLayer(source.rootLayer,rootDefaults,to,sameKind);
    }
    destination.itemIsFallback=false;
    if (!validTransform(to.transform) || !validUpdateMsCombination(to) ||
        (destination.item && (!validTransform(destination.item->object.transform) ||
            !validUpdateMsCombination(destination.item->object)))) throw E_BOUNDS;
    return destination;
}

} // namespace hud::edit_mode
