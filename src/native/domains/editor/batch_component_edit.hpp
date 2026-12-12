#pragma once
#include "native/domains/scene/child_size.hpp"
#include "copy_image_component_edit.hpp"
#include "project_property.hpp"
#include "object_component_edit.hpp"
#include "native/domains/rendering/text_runtime.hpp"
#include "native/resource_layer_custom.hpp"
#include "native/domains/animation/animation_presets.hpp"
#include "native/domains/scene/slot_item_order.hpp"
#include "core/transforms.hpp"
#include <new>
#include <span>
#include <variant>

namespace hud {
enum class BatchComponentKind {
    Object,Image,Rectangle,Text,Slot,Item,Outline,ClickAction,
    EditExposure,HoverSend,HoverReceive,Animation,ObjectGroup,Clock,IndicatorBar,HoverFeedback,
    ChildSize,ClockText,AudioPlayback,ParticlePlayback
};
struct BatchCopyComponent {
    BatchComponentKind component{BatchComponentKind::Image};
    ObjectId sourceId{};
    bool includeCommonSize{};
    std::optional<ObjectId> containerId;
    bool requireCompleteSiblingScope{};
};
struct BatchPatchField { ProjectPatchProperty patch; };
struct BatchPatchImageShadow { ImageShadowPatch patch; };
struct BatchPatchImageNineSlice { ImageNineSlicePatch patch; };
struct BatchSetImageFilterMode { ImageFilterMode value{ImageFilterMode::Smooth}; };
struct BatchPatchText { TextPatch patch; };
struct BatchSetAnimationClip { AnimationTrigger trigger; AnimationClip clip; };
struct BatchApplyAnimationPreset { AnimationTrigger trigger; std::string presetId; };
struct BatchSetPresence {
    BatchComponentKind component{BatchComponentKind::Image};
    bool enabled{};
    std::optional<std::int32_t> updateMs;
};
struct BatchPasteComponentProperties {
    ComponentType type;
    ComponentValue value;
    std::optional<std::int32_t> minimumUpdateMs;
};
using BatchFieldPatch=std::variant<BatchPatchField,BatchPatchImageShadow,
    BatchPatchImageNineSlice,BatchSetImageFilterMode,BatchPatchText,BatchSetAnimationClip>;
struct BatchPatchFields { std::vector<BatchFieldPatch> patches; };
using BatchComponentOperation=std::variant<BatchCopyComponent,BatchPatchField,
    BatchPatchImageShadow,BatchPatchImageNineSlice,BatchSetImageFilterMode,BatchPatchText,BatchPatchFields,BatchSetPresence,BatchSetAnimationClip,BatchApplyAnimationPreset,BatchPasteComponentProperties>;
struct ProjectBatchComponentEdit { BatchComponentOperation operation; };
struct BatchComponentEditResult {
    HRESULT code{E_FAIL};
    std::wstring message;
    ProbeState candidate;
    std::set<ObjectId> targetIds,changedIds;
};
// Visit one patch type in both the single-patch and ordered patch-list forms.
// Edit may be const for inspection or mutable for resource canonicalization.
template<class Patch,class Edit,class Visitor>
inline void forEachBatchPatchOf(Edit& edit,Visitor&& visit) {
    if (auto* single=std::get_if<Patch>(&edit.operation)) visit(*single);
    else if (auto* many=std::get_if<BatchPatchFields>(&edit.operation))
        for (auto& entry:many->patches)
            if (auto* patch=std::get_if<Patch>(&entry)) visit(*patch);
}
inline std::size_t batchImagePathPatchCount(const ProjectBatchComponentEdit& edit) {
    if (const auto* paste=std::get_if<BatchPasteComponentProperties>(&edit.operation))
        return paste->type==ComponentType::Image && std::holds_alternative<SavedImage>(paste->value)?1:0;
    std::size_t count{};
    forEachBatchPatchOf<BatchPatchField>(edit,[&](const BatchPatchField& field) {
        if (field.patch.property==ProjectProperty::ImagePath) ++count;
    });
    return count;
}
// Font files are imported at the application boundary before a candidate is
// displayed. The saved component then contains the canonical managed path.
inline bool batchHasFileFont(const ProjectBatchComponentEdit& edit) {
    bool found{};
    forEachBatchPatchOf<BatchPatchText>(edit,[&](const BatchPatchText& text) {
        if (found || text.patch.property!=TextProperty::Font) return;
        const auto* font=std::get_if<TextFont>(&text.patch.value);
        found=font && !font->path.empty();
    });
    return found;
}
inline void importBatchTextFonts(const std::filesystem::path& root,ProjectBatchComponentEdit& edit) {
    forEachBatchPatchOf<BatchPatchText>(edit,[&](BatchPatchText& text) {
        if (text.patch.property!=TextProperty::Font) return;
        auto* font=std::get_if<TextFont>(&text.patch.value);
        if (!font) throw E_INVALIDARG;
        if (!font->path.empty()) *font=custom_resources::importSelectedTextFont(root,*font);
    });
}
inline void batchSetSize(SavedObject& object,double width,double height) {
    if (!std::isfinite(width) || !std::isfinite(height) || width<=0 || height<=0) throw E_INVALIDARG;
    width=wholeObjectSize(width);height=wholeObjectSize(height);
    if (childSizeBlocksResize(object,object.transform,width,height)) throw E_ACCESSDENIED;
    if (!adjustCentreForResize(object.transform,object.transform.width,object.transform.height,width,height)) throw E_INVALIDARG;
    setObjectSizeFields(object.transform,object.basic,width,height,true,true);
    normalizeObjectTransform(object.transform);
}
inline void batchPatchProperty(ProbeState& candidate,SavedObject& object,ObjectGraph& graph,
    const ProjectPatchProperty& patch) {
    const auto& value=patch.value;
    const auto boolean=[&]{return std::get<bool>(value);};
    const auto number=[&]{return std::get<double>(value);};
    const auto unsignedId=[&]{return std::get<std::uint64_t>(value);};
    const auto text=[&]() -> const std::wstring& {return std::get<std::wstring>(value);};
    const auto group=object.custom.objectGroup?&*object.custom.objectGroup:nullptr;
    const auto findObject=[&](ObjectId id) -> SavedObject* {
        const auto found=std::ranges::find(candidate.objects,id,&SavedObject::id);
        return found==candidate.objects.end()?nullptr:&*found;
    };
    const auto managedSlot=[&] {return objectGroupOwnsChild(graph,object.id,findObject);};
    switch (patch.property) {
    case ProjectProperty::Name: object.name=text();break;
    case ProjectProperty::ItemName:
        if (!object.custom.item) throw E_INVALIDARG;
        object.custom.item->name=text();
        if (!object.custom.item->valid()) throw E_INVALIDARG;
        break;
    case ProjectProperty::HoverFeedbackScaleEnabled: case ProjectProperty::HoverFeedbackScale:
    case ProjectProperty::HoverFeedbackPressEnabled: case ProjectProperty::HoverFeedbackPressScale:
    case ProjectProperty::HoverFeedbackPressEase: case ProjectProperty::HoverFeedbackPressDelay: case ProjectProperty::HoverFeedbackPressDuration:
    case ProjectProperty::HoverFeedbackClickEnabled: case ProjectProperty::HoverFeedbackClickScale:
    case ProjectProperty::HoverFeedbackClickExpandEase: case ProjectProperty::HoverFeedbackClickExpandDelay: case ProjectProperty::HoverFeedbackClickExpandDuration:
    case ProjectProperty::HoverFeedbackClickReturnEase: case ProjectProperty::HoverFeedbackClickReturnDelay: case ProjectProperty::HoverFeedbackClickReturnDuration:
    case ProjectProperty::HoverFeedbackEnterEase: case ProjectProperty::HoverFeedbackEnterDelay: case ProjectProperty::HoverFeedbackEnterDuration:
    case ProjectProperty::HoverFeedbackExitEase: case ProjectProperty::HoverFeedbackExitDelay: case ProjectProperty::HoverFeedbackExitDuration:
    case ProjectProperty::HoverFeedbackPivotX: case ProjectProperty::HoverFeedbackPivotY: case ProjectProperty::HoverFeedbackOutlineEnabled:
    case ProjectProperty::HoverFeedbackOutlineColor: case ProjectProperty::HoverFeedbackOutlineWidth:
        if (!object.basic.hoverFeedback || !patchHoverFeedback(*object.basic.hoverFeedback,patch)) throw E_INVALIDARG;
        break;
    case ProjectProperty::ItemTooltipEnabled: case ProjectProperty::ItemTooltipDisplayId: case ProjectProperty::ItemTooltipTextId:
    case ProjectProperty::ItemTooltipOffsetX: case ProjectProperty::ItemTooltipOffsetY: case ProjectProperty::ItemTooltipMargin: {
        if (!object.custom.item) throw E_INVALIDARG;
        auto tooltip=object.custom.item->tooltip.value_or(ItemTooltipOptions{});
        if (!patchItemTooltip(tooltip,patch)) throw E_INVALIDARG;
        object.custom.item->tooltip=tooltip;break;
    }
    case ProjectProperty::Width: case ProjectProperty::Height: {
        const bool horizontal=patch.property==ProjectProperty::Width;
        const auto requested=number();
        if (requested>0 && wholeObjectSize(requested)==(horizontal?object.transform.width:object.transform.height)) break;
        const auto x=object.transform.x,y=object.transform.y;
        batchSetSize(object,horizontal?requested:object.transform.width,horizontal?object.transform.height:requested);
        if (managedSlot()) {object.transform.x=x;object.transform.y=y;}
        break;
    }
    case ProjectProperty::RectangleWidth: if (!object.basic.rectangle) throw E_INVALIDARG;
        batchSetSize(object,number(),object.transform.height);break;
    case ProjectProperty::RectangleHeight: if (!object.basic.rectangle) throw E_INVALIDARG;
        batchSetSize(object,object.transform.width,number());break;
    case ProjectProperty::X: case ProjectProperty::Y: {
        if (managedSlot()) throw E_ACCESSDENIED;
        const auto previous=object.transform;
        auto& axis=patch.property==ProjectProperty::X?object.transform.x:object.transform.y;
        const auto requested=wholeObjectUnit(number());
        if (axis==requested) break;
        axis=requested;
        if (const auto parent=graph.parent(object.id)) {
            if (const auto* link=activeSlotItemSizeBinding(graph,*parent,findObject);link && link->itemId==object.id) {
                auto& slot=*findObject(*parent);
                if (!rebaseEditedSlotItemPosition(*slot.custom.slot->itemSizeLink,slot.transform,previous,object.transform))
                    throw E_INVALIDARG;
            }
        }
        break;
    }
    case ProjectProperty::Scale: if (managedSlot()) throw E_ACCESSDENIED;object.transform.scale=number();break;
    case ProjectProperty::Rotation: {
        const auto angle=wholeObjectUnit(number());
        if (!sameAngleDirection(object.transform.rotation,angle)) object.transform.rotation=angle;
        break;
    }
    case ProjectProperty::PivotX: {
        const auto pivot=std::get<ResizePivotX>(value);
        if (!validResizePivot(pivot)) throw E_INVALIDARG;
        object.transform.resizePivotX=pivot;break;
    }
    case ProjectProperty::PivotY: {
        const auto pivot=std::get<ResizePivotY>(value);
        if (!validResizePivot(pivot)) throw E_INVALIDARG;
        object.transform.resizePivotY=pivot;break;
    }
    case ProjectProperty::Active: object.transform.active=boolean();break;
    case ProjectProperty::UpdateMs: {
        const auto interval=std::get<std::int64_t>(value);
        if (!validObjectUpdateMs(interval)) throw E_INVALIDARG;
        object.transform.updateMs=static_cast<std::int32_t>(interval);break;
    }
    case ProjectProperty::DragEnabled: object.transform.dragEnabled=boolean();break;
    case ProjectProperty::DragSnapAlways: object.transform.dragSnapAlways=boolean();break;
    case ProjectProperty::LeftClickAllowed:
        object.transform.leftClickAllowed=boolean();
        if (!object.transform.leftClickAllowed) object.transform.dragAllowed=false;
        break;
    case ProjectProperty::DragAllowed:
        if (boolean() && !object.transform.leftClickAllowed) throw E_ACCESSDENIED;
        object.transform.dragAllowed=boolean();break;
    case ProjectProperty::RightClickAllowed: object.transform.rightClickAllowed=boolean();break;
    case ProjectProperty::TransparentClickThrough: object.transform.transparentClickThrough=boolean();break;
    case ProjectProperty::Hover: object.transform.hoverEnabled=boolean();break;
    case ProjectProperty::BehindDesktopIcons:
        if (graph.parent(object.id) || object.transform.position!=ObjectPosition::Desktop) throw E_ACCESSDENIED;
        object.transform.behindDesktopIcons=boolean();break;
    case ProjectProperty::Position: object.transform.position=std::get<ObjectPosition>(value);break;
    case ProjectProperty::Sorting: object.transform.sortingLayer=std::get<SortingLayer>(value);break;
    case ProjectProperty::Order: throw E_ACCESSDENIED; // ORDER_MANAGED; no numeric edit bypass.
    case ProjectProperty::Outline:
        if (!object.basic.outline) object.basic.outline.emplace();
        object.basic.outline->enabled=boolean();break;
    case ProjectProperty::AnimationShowStartScale:
    case ProjectProperty::AnimationReleaseEndScale:
        if (!object.basic.animation) throw E_INVALIDARG;
        if (patch.property==ProjectProperty::AnimationShowStartScale) object.basic.animation->showStartScale=number();
        else object.basic.animation->releaseEndScale=number();
        if (!object.basic.animation->valid()) throw E_INVALIDARG;
        break;
    case ProjectProperty::AnimationShowEase: case ProjectProperty::AnimationShowDelay: case ProjectProperty::AnimationShowDuration:
    case ProjectProperty::AnimationValueEase: case ProjectProperty::AnimationValueDelay: case ProjectProperty::AnimationValueDuration:
    case ProjectProperty::AnimationReleaseEase: case ProjectProperty::AnimationReleaseDelay: case ProjectProperty::AnimationReleaseDuration: {
        if (!object.basic.animation) throw E_INVALIDARG;
        auto& profile=patch.property<=ProjectProperty::AnimationShowDuration?object.basic.animation->show:
            patch.property<=ProjectProperty::AnimationValueDuration?object.basic.animation->value:object.basic.animation->release;
        if (patch.property==ProjectProperty::AnimationShowEase || patch.property==ProjectProperty::AnimationValueEase ||
            patch.property==ProjectProperty::AnimationReleaseEase)
            profile.ease=std::get<Ease>(value);
        else if (patch.property==ProjectProperty::AnimationShowDelay || patch.property==ProjectProperty::AnimationValueDelay ||
            patch.property==ProjectProperty::AnimationReleaseDelay)
            profile.delayMs=number();
        else profile.durationMs=number();
        if (!object.basic.animation->valid() || (object.custom.indicatorBar &&
            object.custom.indicatorBar->kind==IndicatorBarKind::Air && object.basic.animation->value.animated())) throw E_INVALIDARG;
        break;
    }
    case ProjectProperty::OutlineColor: if (unsignedId()>0xffffff) throw E_INVALIDARG;
        if (!object.basic.outline) object.basic.outline.emplace();
        object.basic.outline->options.value.color=static_cast<std::uint32_t>(unsignedId());
        object.basic.outline->options.explicitOptions=true;break;
    case ProjectProperty::OutlineWidth:
        if (!validOutlineWidthInput(number())) throw E_INVALIDARG;
        if (!object.basic.outline) object.basic.outline.emplace();
        object.basic.outline->options.value.width=number();
        object.basic.outline->options.explicitOptions=true;break;
    case ProjectProperty::Color: if (!object.basic.rectangle || unsignedId()>0xffffff) throw E_INVALIDARG;
        object.basic.rectangle->color=static_cast<std::uint32_t>(unsignedId());break;
    case ProjectProperty::Opacity: if (!object.basic.rectangle) throw E_INVALIDARG;object.basic.rectangle->opacity=number();break;
    case ProjectProperty::FillViewport: if (!object.basic.rectangle) throw E_INVALIDARG;
        object.basic.rectangle->fillViewport=boolean();break;
    case ProjectProperty::ClickPath: {
        if (!object.basic.clickAction) throw E_INVALIDARG;
        auto action=*object.basic.clickAction;
        if (action.type==LaunchType::Application && text()!=action.path) throw E_ACCESSDENIED;
        action.path=text();
        if (action.type==LaunchType::DetailScene && action.path.empty()) action.type=LaunchType::Text;
        if (action.type==LaunchType::Object) {
            const auto target=parseObjectAction(action.path);
            if (!target || !graph.contains(target->id)) throw E_INVALIDARG;
            const auto found=std::find_if(candidate.objects.begin(),candidate.objects.end(),
                [&](const SavedObject& entry){return entry.id==target->id;});
            if (found==candidate.objects.end())
                throw E_INVALIDARG;
        }
        object.basic.clickAction=std::move(action);
        break;
    }
    case ProjectProperty::ClickType:
        if (!object.basic.clickAction || unsignedId()>static_cast<unsigned>(LaunchType::DetailScene)) throw E_INVALIDARG;
        object.basic.clickAction->type=static_cast<LaunchType>(unsignedId());
        if (object.basic.clickAction->type==LaunchType::DetailScene) object.basic.clickAction->shellId.clear();
        break;
    case ProjectProperty::ClickConfirm:
        if (!object.basic.clickAction) throw E_INVALIDARG;
        object.basic.clickAction->confirmBeforeRun=boolean();
        break;
    case ProjectProperty::ImagePath:
        if (!object.basic.image || text().find(L'\0')!=std::wstring::npos ||
            (!text().empty() && !std::filesystem::path(text()).is_absolute())) throw E_INVALIDARG;
        object.basic.image->path=text();break;
    case ProjectProperty::Dynamic: if (!object.basic.image) throw E_INVALIDARG;
        object.basic.image->animationSpeed=boolean()?std::optional<double>(object.basic.image->animationSpeed.value_or(1.0)):std::nullopt;break;
    case ProjectProperty::Playback: if (!object.basic.image || !object.basic.image->animationSpeed) throw E_INVALIDARG;
        object.basic.image->animationSpeed=number();break;
    case ProjectProperty::ImageFlipX: if (!object.basic.image) throw E_INVALIDARG;object.basic.image->flipX=boolean();break;
    case ProjectProperty::ImageFlipY: if (!object.basic.image) throw E_INVALIDARG;object.basic.image->flipY=boolean();break;
    case ProjectProperty::ImageCropTop: if (!object.basic.image) throw E_INVALIDARG;object.basic.image->cropTop=number();break;
    case ProjectProperty::ImageCropBottom: if (!object.basic.image) throw E_INVALIDARG;object.basic.image->cropBottom=number();break;
    case ProjectProperty::ImageCropLeft: if (!object.basic.image) throw E_INVALIDARG;object.basic.image->cropLeft=number();break;
    case ProjectProperty::ImageCropRight: if (!object.basic.image) throw E_INVALIDARG;object.basic.image->cropRight=number();break;
    case ProjectProperty::ImageOffsetX: case ProjectProperty::ImageOffsetY: case ProjectProperty::ImageScale: {
        if (!object.basic.image || object.basic.image->path.empty()) throw E_INVALIDARG;
        const auto key=imageVisualIdentity(object.basic.image->path);
        if (key.empty()) throw E_INVALIDARG;
        auto visual=candidate.imageVisuals.contains(key)?candidate.imageVisuals.at(key):ImageVisualTransform{};
        auto& field=patch.property==ProjectProperty::ImageOffsetX?visual.offsetX:
            patch.property==ProjectProperty::ImageOffsetY?visual.offsetY:visual.scale;
        field=number();
        if (!visual.valid()) throw E_INVALIDARG;
        if (visual.isDefault()) candidate.imageVisuals.erase(key);
        else candidate.imageVisuals.insert_or_assign(key,visual);
        break;
    }
    case ProjectProperty::HoverTargets: if (!object.basic.hoverSend) throw E_INVALIDARG;
        object.basic.hoverSend->targetIds=std::get<std::vector<ObjectId>>(value);break;
    case ProjectProperty::HoverReceiveKind: {
        if (!object.basic.hoverReceive || unsignedId()>static_cast<unsigned>(HoverReceiveKind::SlotItemTextDisplay)) throw E_INVALIDARG;
        const auto kind=static_cast<HoverReceiveKind>(unsignedId());
        if (hoverReceiveDisplays(kind) && object.basic.hoverReceive->kind!=kind) object.transform.active=false;
        object.basic.hoverReceive->kind=kind;break;
    }
    case ProjectProperty::HoverDisplayMode:
        if (!object.basic.hoverReceive || unsignedId()>static_cast<unsigned>(HoverDisplayMode::FollowHoveredX)) throw E_INVALIDARG;
        object.basic.hoverReceive->mode=static_cast<HoverDisplayMode>(unsignedId());break;
    case ProjectProperty::GroupTemplate: if (!group) throw E_INVALIDARG;
        if (group->fixedCells) throw E_ACCESSDENIED;
        group->templateId=unsignedId();break;
    case ProjectProperty::CountX: case ProjectProperty::CountY:
        if (!group || unsignedId()>std::numeric_limits<unsigned>::max()) throw E_INVALIDARG;
        if (group->fixedCells) throw E_ACCESSDENIED;
        (patch.property==ProjectProperty::CountX?group->countX:group->countY)=static_cast<unsigned>(unsignedId());
        group->normalizePublicHighlight();break;
    case ProjectProperty::SpaceX: case ProjectProperty::SpaceY: if (!group) throw E_INVALIDARG;
        if (group->fixedCells) throw E_ACCESSDENIED;
        (patch.property==ProjectProperty::SpaceX?group->spaceX:group->spaceY)=number();break;
    case ProjectProperty::GroupHoverExtraSpacing: {
        if (!group || !group->hoverLayout) throw E_INVALIDARG;
        if (group->hasAuthoredCells()) throw E_ACCESSDENIED;
        group->hoverLayout->extraSpacing=number();
        break;
    }
    case ProjectProperty::GroupHoverRadius:
        if (!group || !group->hoverLayout || unsignedId()>std::numeric_limits<unsigned>::max()) throw E_INVALIDARG;
        if (group->hasAuthoredCells()) throw E_ACCESSDENIED;
        group->hoverLayout->radius=static_cast<unsigned>(unsignedId());break;
    case ProjectProperty::BarSource: if (!object.custom.indicatorBar) throw E_INVALIDARG;
        object.custom.indicatorBar->source=std::get<IndicatorBarSource>(value);break;
    case ProjectProperty::BarValueMode: if (!object.custom.indicatorBar) throw E_INVALIDARG;
        object.custom.indicatorBar->valueMode=std::get<IndicatorBarValueMode>(value);break;
    case ProjectProperty::BarDirection: if (!object.custom.indicatorBar) throw E_INVALIDARG;
        object.custom.indicatorBar->direction=std::get<IndicatorBarDirection>(value);break;
    case ProjectProperty::BarDrive: if (!object.custom.indicatorBar) throw E_INVALIDARG;
        object.custom.indicatorBar->drive=text();break;
    case ProjectProperty::BarManualPercent: if (!object.custom.indicatorBar) throw E_INVALIDARG;
        object.custom.indicatorBar->manualPercent=number();break;
    case ProjectProperty::ChildSizeChildId:
        if (!object.basic.childSize) throw E_INVALIDARG;
        object.basic.childSize->childId=unsignedId()==UINT64_MAX?0:unsignedId();break;
    case ProjectProperty::ChildSizeWidthEnabled:
        if (!object.basic.childSize) throw E_INVALIDARG;
        object.basic.childSize->widthEnabled=boolean();break;
    case ProjectProperty::ChildSizeHeightEnabled:
        if (!object.basic.childSize) throw E_INVALIDARG;
        object.basic.childSize->heightEnabled=boolean();break;
    case ProjectProperty::ChildSizeWidthOffset:
        if (!object.basic.childSize) throw E_INVALIDARG;
        object.basic.childSize->widthOffset=number();break;
    case ProjectProperty::ChildSizeHeightOffset:
        if (!object.basic.childSize) throw E_INVALIDARG;
        object.basic.childSize->heightOffset=number();break;
    case ProjectProperty::BlockEditInput: object.transform.blockEditInput=boolean();break;
    case ProjectProperty::Parents: {
        const auto& parents=std::get<std::vector<ObjectId>>(value);
        if (parents.size()>1) throw E_INVALIDARG;
        if (const auto old=graph.parent(object.id)) graph.disconnect(*old,object.id);
        if (!parents.empty() && !graph.connect(parents.front(),object.id)) throw E_INVALIDARG;
        break;
    }
    case ProjectProperty::Children: {
        const auto& children=std::get<std::vector<ObjectId>>(value);
        for (const auto id:graph.children(object.id)) graph.disconnect(object.id,id);
        for (const auto id:children) {
            if (const auto old=graph.parent(id)) graph.disconnect(*old,id);
            if (!graph.connect(object.id,id)) throw E_INVALIDARG;
        }
        break;
    }
    }
}
inline bool batchSameImage(const std::optional<SavedImage>& left,const std::optional<SavedImage>& right) {
    if (left.has_value()!=right.has_value()) return false;
    return !left || (left->width==right->width && left->height==right->height &&
        sameImageComponent(*left,*right));
}
inline bool batchSameObject(const SavedObject& left,const SavedObject& right) {
    return left.id==right.id && left.transform==right.transform &&
        left.disabledComponents==right.disabledComponents &&
        batchSameImage(left.basic.image,right.basic.image) &&
        left.custom.slot==right.custom.slot && left.custom.item==right.custom.item &&
        left.custom.objectGroup==right.custom.objectGroup && left.custom.slotPresentation==right.custom.slotPresentation &&
        left.basic.hoverSend==right.basic.hoverSend &&
        left.basic.hoverReceive==right.basic.hoverReceive &&
        left.basic.animation==right.basic.animation &&
        left.basic.hoverFeedback==right.basic.hoverFeedback &&
        left.basic.audioPlayback==right.basic.audioPlayback &&
        left.basic.particlePlayback==right.basic.particlePlayback &&
        left.custom.indicatorBar==right.custom.indicatorBar && left.custom.clock==right.custom.clock &&
        left.custom.clockText==right.custom.clockText &&
        left.name==right.name && left.basic.outline==right.basic.outline && left.basic.rectangle==right.basic.rectangle &&
        left.basic.editExposure==right.basic.editExposure && left.basic.text==right.basic.text &&
        left.basic.childSize==right.basic.childSize &&
        left.basic.clickAction==right.basic.clickAction;
}
inline ObjectGraph batchGraph(const ProbeState& state) {
    ObjectGraph graph;
    for (const auto& object:state.objects) if (!graph.add(object.id)) throw E_INVALIDARG;
    for (const auto& link:state.links) if (!graph.connect(link.parent,link.child)) throw E_INVALIDARG;
    return graph;
}
inline bool batchImageOnly(const BatchFieldPatch& patch) {
    if (const auto* field=std::get_if<BatchPatchField>(&patch)) {
        switch (field->patch.property) {
        case ProjectProperty::ImagePath:case ProjectProperty::Dynamic:case ProjectProperty::Playback:
        case ProjectProperty::ImageFlipX:case ProjectProperty::ImageFlipY:
        case ProjectProperty::ImageCropTop:case ProjectProperty::ImageCropBottom:
        case ProjectProperty::ImageCropLeft:case ProjectProperty::ImageCropRight:
        case ProjectProperty::ImageOffsetX:case ProjectProperty::ImageOffsetY:case ProjectProperty::ImageScale:return true;
        default:return false;
        }
    }
    return std::holds_alternative<BatchPatchImageShadow>(patch) ||
        std::holds_alternative<BatchPatchImageNineSlice>(patch) ||
        std::holds_alternative<BatchSetImageFilterMode>(patch);
}
inline bool batchImageOnly(const ProjectBatchComponentEdit& edit) {
    if (const auto* paste=std::get_if<BatchPasteComponentProperties>(&edit.operation)) return paste->type==ComponentType::Image;
    if (const auto* copy=std::get_if<BatchCopyComponent>(&edit.operation))
        return copy->component==BatchComponentKind::Image && !copy->includeCommonSize;
    if (const auto* fields=std::get_if<BatchPatchFields>(&edit.operation))
        return !fields->patches.empty() && std::all_of(fields->patches.begin(),fields->patches.end(),
            [](const BatchFieldPatch& patch){return batchImageOnly(patch);});
    if (const auto* field=std::get_if<BatchPatchField>(&edit.operation))
        return batchImageOnly(BatchFieldPatch{*field});
    return std::holds_alternative<BatchPatchImageShadow>(edit.operation) ||
        std::holds_alternative<BatchPatchImageNineSlice>(edit.operation) ||
        std::holds_alternative<BatchSetImageFilterMode>(edit.operation);
}
template<class FindObject>
inline bool batchManagedIndicatorChild(const ObjectGraph& graph,ObjectId id,FindObject&& findObject) {
    for (auto owner=graph.parent(id);owner;owner=graph.parent(*owner)) {
        const auto* object=findObject(*owner);
        if (!object) throw E_INVALIDARG;
        if (const auto& bar=object->custom.indicatorBar)
            return bar->kind!=IndicatorBarKind::Experience;
    }
    return false;
}
inline TransformMap batchWorldTransforms(const ProbeState& state,const ObjectGraph& graph) {
    TransformMap local;
    for (const auto& object:state.objects)
        local.emplace(object.id,object.transform);
    const auto world=resolveTransforms(graph,local);
    if (!world) throw E_INVALIDARG;
    return *world;
}
inline void batchRebaseGraphEdit(ProbeState& candidate,const ObjectGraph& before,
    const ObjectGraph& after,const TransformMap& previousWorld) {
    const auto display=sceneParentDisplayChanges(candidate.objects,before,after,
        [](const SavedObject& object)->const Object& {return object.transform;});
    if (!display) throw E_INVALIDARG;
    for (auto& object:candidate.objects) {
        if (const auto found=display->find(object.id);found!=display->end())
            applyParentDisplay(object.transform,found->second);
        if (before.parent(object.id)==after.parent(object.id)) continue;
        if (!previousWorld.contains(object.id)) throw E_INVALIDARG;
        const auto& world=previousWorld.at(object.id);
        auto rebased=world;
        if (const auto parent=after.parent(object.id)) {
            if (!previousWorld.contains(*parent)) throw E_INVALIDARG;
            const auto& parentWorld=previousWorld.at(*parent);
            // Screen conversion requires live monitor geometry. Reject a cross-monitor
            // move here instead of silently changing its physical placement.
            if (world.monitorId!=parentWorld.monitorId) throw E_NOTIMPL;
            rebased=relativeTransform(world,parentWorld);
        } else {
            object.transform.monitorId=world.monitorId;
        }
        object.transform.x=rebased.x;object.transform.y=rebased.y;
        object.transform.scale=rebased.scale;object.transform.rotation=rebased.rotation;
    }
}
inline void batchPresence(ProbeState& candidate,ObjectId id,BatchComponentKind component,bool enabled,
    std::optional<std::int32_t> updateMs=std::nullopt) {
    const auto found=std::find_if(candidate.objects.begin(),candidate.objects.end(),
        [&](const SavedObject& object){return object.id==id;});
    if (found==candidate.objects.end()) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    ComponentType type;
    switch (component) {
    case BatchComponentKind::Image:type=ComponentType::Image;break;
    case BatchComponentKind::Rectangle:type=ComponentType::Rectangle;break;
    case BatchComponentKind::Text:type=ComponentType::Text;break;
    case BatchComponentKind::Slot:type=ComponentType::Slot;break;
    case BatchComponentKind::Item:type=ComponentType::Item;break;
    case BatchComponentKind::Outline:type=ComponentType::Outline;break;
    case BatchComponentKind::ClickAction:type=ComponentType::ClickAction;break;
    case BatchComponentKind::EditExposure:type=ComponentType::EditExposure;break;
    case BatchComponentKind::ObjectGroup:type=ComponentType::ObjectGroup;break;
    case BatchComponentKind::HoverSend:type=ComponentType::HoverSend;break;
    case BatchComponentKind::HoverReceive:type=ComponentType::HoverReceive;break;
    case BatchComponentKind::Animation:type=ComponentType::Animation;break;
    case BatchComponentKind::HoverFeedback:type=ComponentType::HoverFeedback;break;
    case BatchComponentKind::Clock:type=ComponentType::Clock;break;
    case BatchComponentKind::IndicatorBar:type=ComponentType::IndicatorBar;break;
    case BatchComponentKind::ChildSize:type=ComponentType::ChildSize;break;
    case BatchComponentKind::ClockText:type=ComponentType::ClockText;break;
    case BatchComponentKind::AudioPlayback:type=ComponentType::AudioPlayback;break;
    case BatchComponentKind::ParticlePlayback:type=ComponentType::ParticlePlayback;break;
    default:throw E_INVALIDARG;
    }
    if (hasComponent(*found,type)==enabled) return;
    const auto edited=editObjectComponent(candidate,id,type,
        enabled?ComponentOperation::Add:ComponentOperation::Remove,{},
        found->transform.updateMs<=0?updateMs:std::nullopt);
    if (FAILED(edited.code)) throw edited.code;
    candidate=edited.candidate;
}
inline BatchComponentEditResult editComponentsBatch(const ProbeState& before,
    std::span<const ObjectId> targetIds,const ProjectBatchComponentEdit& edit) {
    BatchComponentEditResult result;
    try {
        if (const auto code=validateSceneCandidate(before);FAILED(code)) throw code;
        if (targetIds.empty() || targetIds.size()>stateLimits::objects) throw E_INVALIDARG;
        std::map<ObjectId,std::size_t> indices;
        for (std::size_t i=0;i<before.objects.size();++i) indices.emplace(before.objects[i].id,i);
        for (const auto id:targetIds) {
            if (!id || !result.targetIds.insert(id).second) throw E_INVALIDARG;
            if (!indices.contains(id)) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        }
        const auto originalGraph=batchGraph(before);
        const auto originalObject=[&](ObjectId id) -> const SavedObject* {
            const auto found=indices.find(id);
            return found==indices.end()?nullptr:&before.objects[found->second];
        };
        if (const auto* copy=std::get_if<BatchCopyComponent>(&edit.operation)) {
            if (copy->component!=BatchComponentKind::Image) throw E_NOTIMPL;
            if (copy->includeCommonSize) for (const auto id:targetIds)
                if (batchManagedIndicatorChild(originalGraph,id,originalObject)) throw E_ACCESSDENIED;
            auto copied=copyImageComponent(before,copy->sourceId,targetIds,copy->containerId,
                copy->requireCompleteSiblingScope,copy->includeCommonSize);
            result.code=copied.code;result.message=std::move(copied.message);
            result.candidate=std::move(copied.candidate);result.changedIds=std::move(copied.changedIds);
            return result;
        }
        auto candidate=before;
        auto graph=batchGraph(candidate);
        std::vector<BatchFieldPatch> patches;
        if (const auto* many=std::get_if<BatchPatchFields>(&edit.operation)) patches=many->patches;
        else if (const auto* fieldEdit=std::get_if<BatchPatchField>(&edit.operation)) patches.push_back(*fieldEdit);
        else if (const auto* shadowEdit=std::get_if<BatchPatchImageShadow>(&edit.operation)) patches.push_back(*shadowEdit);
        else if (const auto* nineSliceEdit=std::get_if<BatchPatchImageNineSlice>(&edit.operation)) patches.push_back(*nineSliceEdit);
        else if (const auto* filterEdit=std::get_if<BatchSetImageFilterMode>(&edit.operation)) patches.push_back(*filterEdit);
        else if (const auto* textEdit=std::get_if<BatchPatchText>(&edit.operation)) patches.push_back(*textEdit);
        else if (const auto* clipEdit=std::get_if<BatchSetAnimationClip>(&edit.operation)) patches.push_back(*clipEdit);
        else if (const auto* preset=std::get_if<BatchApplyAnimationPreset>(&edit.operation)) {
            if (static_cast<unsigned>(preset->trigger)>=static_cast<unsigned>(AnimationTrigger::Count)) throw E_INVALIDARG;
            const auto* selected=findAnimationPreset(preset->trigger,preset->presetId);
            if (!selected && preset->presetId!="none") throw E_INVALIDARG;
            patches.push_back(BatchSetAnimationClip{preset->trigger,selected?selected->clip:animationDisabledClip()});
        }
        else if (const auto* presence=std::get_if<BatchSetPresence>(&edit.operation)) {
            if (presence->updateMs && (!presence->enabled || !validObjectUpdateMs(*presence->updateMs) || *presence->updateMs<=0 ||
                (presence->component!=BatchComponentKind::Clock && presence->component!=BatchComponentKind::ClockText))) throw E_INVALIDARG;
            for (const auto id:targetIds) batchPresence(candidate,id,presence->component,presence->enabled,presence->updateMs);
            graph=batchGraph(candidate);
        } else if (const auto* paste=std::get_if<BatchPasteComponentProperties>(&edit.operation)) {
            if (paste->minimumUpdateMs && (paste->type!=ComponentType::IndicatorBar ||
                !validObjectUpdateMs(*paste->minimumUpdateMs) || *paste->minimumUpdateMs<=0)) throw E_INVALIDARG;
            bool stageRemaining=false;
            for (const auto id:targetIds) {
                if (stageRemaining) {
                    auto& destination=candidate.objects[indices.at(id)];
                    if (!hasComponent(destination,paste->type)) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
                    assignItemOrAnimationComponent(destination,paste->type,ComponentOperation::Update,paste->value);
                    if (!validUpdateMsCombination(destination)) throw E_INVALIDARG;
                    continue;
                }
                const auto found=std::find_if(candidate.objects.begin(),candidate.objects.end(),[&](const auto& object){return object.id==id;});
                if (found==candidate.objects.end()) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
                const auto& destination=*found;
                auto value=paste->value;
                if (auto* image=std::get_if<SavedImage>(&value)) {image->width=destination.transform.width;image->height=destination.transform.height;}
                if (auto* rectangle=std::get_if<RectangleComponent>(&value)) {rectangle->width=destination.transform.width;rectangle->height=destination.transform.height;}
                if (auto* text=std::get_if<TextComponent>(&value)) {text->width=destination.transform.width;text->height=destination.transform.height;}
                const auto update=paste->minimumUpdateMs && destination.transform.updateMs<*paste->minimumUpdateMs?
                    paste->minimumUpdateMs:std::nullopt;
                auto pasted=editObjectComponent(candidate,id,paste->type,ComponentOperation::Update,value,update);
                if (FAILED(pasted.code)) {result.message=pasted.message;throw pasted.code;}
                if (pasted.changed) candidate=std::move(pasted.candidate);
                // Keep topology normalization at the first edit. Property-only
                // replacements can share final validation once object indices
                // and parentage remain stable.
                stageRemaining=id==targetIds.front() &&
                    (paste->type==ComponentType::Item || paste->type==ComponentType::Animation) &&
                    candidate.nextObjectId==before.nextObjectId && candidate.links==before.links &&
                    std::equal(candidate.objects.begin(),candidate.objects.end(),before.objects.begin(),before.objects.end(),
                        [](const auto& current,const auto& original) { return current.id==original.id; });
            }
            graph=batchGraph(candidate);
        } else throw E_INVALIDARG;
        const auto* pastedProperties=std::get_if<BatchPasteComponentProperties>(&edit.operation);
        if (patches.empty() && !std::holds_alternative<BatchSetPresence>(edit.operation) && !pastedProperties) throw E_INVALIDARG;
        if (batchImagePathPatchCount(edit)>1) {
            result.message=L"한 요청에는 이미지 경로를 한 번만 지정하세요.";
            throw E_INVALIDARG;
        }
        const bool animationOnly=(pastedProperties && pastedProperties->type==ComponentType::Animation) ||
            (!patches.empty() && std::all_of(patches.begin(),patches.end(),
                [](const auto& patch) {return std::holds_alternative<BatchSetAnimationClip>(patch);}));
        const bool imageOnly=batchImageOnly(edit);
        if (!imageOnly && !animationOnly) for (const auto id:targetIds)
            if (batchManagedIndicatorChild(originalGraph,id,originalObject)) throw E_ACCESSDENIED;
        const bool hasSizeBinding=std::any_of(candidate.objects.begin(),candidate.objects.end(),
            [](const SavedObject& object){return hasObjectSizeBinding(object);});
        bool allowNormalization=std::holds_alternative<BatchSetPresence>(edit.operation) || pastedProperties;
        const bool hoverLayoutOnly=!patches.empty() && std::all_of(patches.begin(),patches.end(),[](const auto& patch) {
            const auto* field=std::get_if<BatchPatchField>(&patch);
            if (!field) return false;
            switch (field->patch.property) {
            case ProjectProperty::GroupHoverRadius: case ProjectProperty::GroupHoverExtraSpacing:return true;
            default:return false;
            }
        });
        for (const auto& patch:patches) if (const auto* field=std::get_if<BatchPatchField>(&patch)) {
            switch (field->patch.property) {
            case ProjectProperty::Order:
                result.message=L"ORDER_MANAGED: 표시 순서는 자동 관리합니다. 앞으로·뒤로 이동 명령을 사용하세요.";
                throw E_ACCESSDENIED;
            case ProjectProperty::Parents: case ProjectProperty::Children:
            case ProjectProperty::GroupTemplate: case ProjectProperty::CountX: case ProjectProperty::CountY:
            case ProjectProperty::SpaceX: case ProjectProperty::SpaceY:
                allowNormalization=true;break;
            case ProjectProperty::Width: case ProjectProperty::Height:
            case ProjectProperty::RectangleWidth: case ProjectProperty::RectangleHeight:
                allowNormalization=allowNormalization || hasSizeBinding;break;
            default:break;
            }
        } else if (hasSizeBinding && std::holds_alternative<BatchPatchText>(patch)) allowNormalization=true;
        const auto findCandidate=[&](ObjectId id)->const SavedObject* {
            const auto found=std::ranges::find(candidate.objects,id,&SavedObject::id);
            return found==candidate.objects.end()?nullptr:&*found;
        };
        for (const auto& patch:patches) {
            const auto* field=std::get_if<BatchPatchField>(&patch);
            const bool graphEdit=field && (field->patch.property==ProjectProperty::Parents ||
                field->patch.property==ProjectProperty::Children);
            if (field && field->patch.property==ProjectProperty::Children && targetIds.size()>1 &&
                !std::get<std::vector<ObjectId>>(field->patch.value).empty()) {
                result.message=L"여러 객체의 자식 목록을 동시에 지정할 수 없습니다.";
                throw E_INVALIDARG;
            }
            const auto previousGraph=graphEdit?std::optional<ObjectGraph>(graph):std::nullopt;
            const auto previousWorld=graphEdit?std::optional<TransformMap>(batchWorldTransforms(candidate,graph)):std::nullopt;
            for (const auto id:targetIds) {
                const auto found=std::find_if(candidate.objects.begin(),candidate.objects.end(),
                    [&](const SavedObject& object){return object.id==id;});
                if (found==candidate.objects.end()) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
                const auto originalWidth=found->transform.width,originalHeight=found->transform.height;
                if (const auto* animation=std::get_if<BatchSetAnimationClip>(&patch)) {
                    if (!found->basic.animation || static_cast<unsigned>(animation->trigger)>=static_cast<unsigned>(AnimationTrigger::Count) ||
                        !animation->clip.valid()) throw E_INVALIDARG;
                    found->basic.animation->clips.insert_or_assign(animation->trigger,animation->clip);
                } else if (field) {
                    batchPatchProperty(candidate,*found,graph,field->patch);
                    const char* commonField=nullptr;
                    switch (field->patch.property) {
                    case ProjectProperty::OutlineColor:commonField="outline.color";break;
                    case ProjectProperty::OutlineWidth:commonField="outline.width";break;
                    case ProjectProperty::HoverFeedbackOutlineColor:commonField="hoverFeedback.outlineColor";break;
                    case ProjectProperty::HoverFeedbackOutlineWidth:commonField="hoverFeedback.outlineWidth";break;
                    default:break;
                    }
                    if (commonField) asset_common::excludeFields(candidate,{{id,commonField}});
                } else if (const auto* shadow=std::get_if<BatchPatchImageShadow>(&patch)) {
                    if (!found->basic.image || !applyImageShadowPatch(found->basic.image->shadow,shadow->patch)) throw E_INVALIDARG;
                } else if (const auto* slice=std::get_if<BatchPatchImageNineSlice>(&patch)) {
                    if (!found->basic.image || !applyImageNineSlicePatch(found->basic.image->nineSlice,slice->patch)) throw E_INVALIDARG;
                } else if (const auto* filter=std::get_if<BatchSetImageFilterMode>(&patch)) {
                    if (!found->basic.image || !validImageFilterMode(filter->value)) throw E_INVALIDARG;
                    found->basic.image->filterMode=filter->value;
                } else if (const auto* text=std::get_if<BatchPatchText>(&patch)) {
                    if (!found->basic.text || !applyTextPatch(*found->basic.text,text->patch)) throw E_INVALIDARG;
                    if (found->basic.childSize && found->basic.text->sizeMode==TextSizeMode::Automatic) throw E_ACCESSDENIED;
                    if (text->patch.property==TextProperty::Width || text->patch.property==TextProperty::Height)
                        found->basic.text->sizeMode=TextSizeMode::Fixed;
                    if (found->basic.text->sizeMode==TextSizeMode::Fixed)
                        batchSetSize(*found,found->basic.text->width,found->basic.text->height);
                }
                if ((found->transform.width!=originalWidth || found->transform.height!=originalHeight) &&
                    hasSlotLinkedSize(graph,id,findCandidate)) throw E_ACCESSDENIED;
            }
            if (graphEdit) batchRebaseGraphEdit(candidate,*previousGraph,graph,*previousWorld);
        }
        if (std::ranges::any_of(patches,[](const BatchFieldPatch& patch) {
            const auto* field=std::get_if<BatchPatchField>(&patch);
            return field && (field->patch.property==ProjectProperty::ClickType || field->patch.property==ProjectProperty::ClickPath);
        })) {
            std::optional<detail_scene::Registry> registry;
            for (const auto id:targetIds) {
                const auto* object=findCandidate(id);
                if (!object || !object->basic.clickAction || object->basic.clickAction->type!=LaunchType::DetailScene) continue;
                if (!registry) registry=detail_scene::readRegistry(candidate);
                if (!detail_scene::findContent(*registry,candidate,object->basic.clickAction->path))
                    throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
            }
        }
        if (const auto* copied=std::get_if<BatchCopyComponent>(&edit.operation)) {
            std::vector<asset_common::TargetKey> fields;
            for (const auto id:targetIds) {
                if (copied->component==BatchComponentKind::Outline) {
                    fields.emplace_back(id,"outline.color");fields.emplace_back(id,"outline.width");
                } else if (copied->component==BatchComponentKind::HoverFeedback) {
                    fields.emplace_back(id,"hoverFeedback.outlineColor");fields.emplace_back(id,"hoverFeedback.outlineWidth");
                }
            }
            asset_common::excludeFields(candidate,fields);
        }
        candidate.links.assign(graph.links().begin(),graph.links().end());
        reconcileSceneSlotItemSizeLinks(candidate);
        if (const auto code=finalizePointerPolicy(before,candidate);FAILED(code)) throw code;
        asset_common::validateTargets(candidate);
        if (graph.links()!=originalGraph.links()) for (auto& object:candidate.objects)
            if (object.basic.childSize && object.basic.childSize->childId &&
                graph.parent(object.basic.childSize->childId)!=object.id)
                object.basic.childSize->childId=0;
        if (!allowNormalization || hoverLayoutOnly || animationOnly) if (const auto code=validateSceneCandidate(candidate);FAILED(code)) throw code;
        // Presentation tuning never regenerates the group's cloned cells.
        // Mixed requests retain the existing graph/layout normalization path.
        if (!hoverLayoutOnly && !animationOnly) {
            auto normalized=candidate;
            if (const auto code=prepareSceneCandidate(normalized);FAILED(code)) throw code;
            if (!allowNormalization && (normalized.nextObjectId!=candidate.nextObjectId ||
                !SceneEditTransaction::sameSnapshot(candidate,normalized))) {
                result.message=L"명시한 필드 외의 장면 정규화가 필요하여 원래 장면을 유지했습니다.";
                throw E_INVALIDARG;
            }
            candidate=std::move(normalized);
        }
        std::set<ObjectId> candidateIds;
        for (const auto& object:candidate.objects) {
            candidateIds.insert(object.id);
            const auto original=indices.find(object.id);
            if (original==indices.end() || !batchSameObject(before.objects[original->second],object))
                result.changedIds.insert(object.id);
            if (object.basic.image && !object.basic.image->path.empty()) {
                const auto key=imageVisualIdentity(object.basic.image->path);
                const auto old=before.imageVisuals.contains(key)?before.imageVisuals.at(key):ImageVisualTransform{};
                const auto next=candidate.imageVisuals.contains(key)?candidate.imageVisuals.at(key):ImageVisualTransform{};
                if (old!=next) result.changedIds.insert(object.id);
            }
        }
        for (const auto& object:before.objects)
            if (!candidateIds.contains(object.id)) result.changedIds.insert(object.id);
        const std::set<ObjectLink> beforeLinks(before.links.begin(),before.links.end());
        const std::set<ObjectLink> candidateLinks(candidate.links.begin(),candidate.links.end());
        for (const auto& edge:beforeLinks)
            if (!candidateLinks.contains(edge)) {
                result.changedIds.insert(edge.parent);result.changedIds.insert(edge.child);
            }
        for (const auto& edge:candidateLinks)
            if (!beforeLinks.contains(edge)) {
                result.changedIds.insert(edge.parent);result.changedIds.insert(edge.child);
            }
        if (SceneEditTransaction::sameSnapshot(before,candidate)) result.changedIds.clear();
        else if (result.changedIds.empty()) result.changedIds=result.targetIds;
        result.candidate=std::move(candidate);result.code=S_OK;
        result.message=result.changedIds.empty()?L"선택한 객체의 값이 이미 같습니다.":
            L"선택한 객체의 공통 필드를 한 장면 후보에 적용했습니다.";
    } catch (HRESULT code) {
        result.code=code;
        if (result.message.empty()) result.message=L"대상 컴포넌트나 필드 값이 맞지 않아 장면을 변경하지 않았습니다.";
    } catch (const std::bad_alloc&) {
        result.code=E_OUTOFMEMORY; result.message=L"일괄 편집 후보를 준비할 메모리가 부족합니다.";
    } catch (...) {
        result.code=E_INVALIDARG; result.message=L"일괄 편집 후보를 준비하지 못해 장면을 변경하지 않았습니다.";
    }
    return result;
}
}
