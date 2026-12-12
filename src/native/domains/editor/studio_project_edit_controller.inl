// Included after Probe and common controllers, inside namespace hud.
#if !defined(WALLPAPER_HUD_STUDIO) || !WALLPAPER_HUD_STUDIO || \
    (defined(HUD_USER_BUILD) && HUD_USER_BUILD)
#error "This file requires the Wallpaper HUD Studio host."
#endif

ProjectEditResult Probe::projectEditCompletion(const FieldTarget& receipt) const {
    return sceneHistory_.completion(receipt,workspaceSceneId_,workspaceEpoch_,sceneManager_.objects(),
        closing_,generation_,projectSaveError_);
}
bool Probe::applyProjectProperty(const ProjectPatchProperty& patch,std::optional<ObjectId> targetId) {
    if (!targetId && !hasSelection()) return false;
    const auto& indices=sceneCache_.hierarchy(sceneManager_.objects(),sceneManager_.graph()).indices;
    if (targetId && !indices.contains(*targetId)) return false;
    const auto& current=targetId?sceneManager_.objects()[indices.at(*targetId)]:selected();
    if (patch.property==ProjectProperty::BarSource || patch.property==ProjectProperty::BarValueMode ||
        patch.property==ProjectProperty::BarDirection || patch.property==ProjectProperty::BarDrive ||
        patch.property==ProjectProperty::BarManualPercent) {
        if (!current.custom.indicatorBar) return false;
        auto config=*current.custom.indicatorBar;
        if (patch.property==ProjectProperty::BarManualPercent) {
            const auto* value=std::get_if<double>(&patch.value);
            return value && applyIndicatorBarManualPercent(*value);
        }
        if (patch.property==ProjectProperty::BarSource) {
            const auto* value=std::get_if<IndicatorBarSource>(&patch.value);if (!value) return false;config.source=*value;
        } else if (patch.property==ProjectProperty::BarValueMode) {
            const auto* value=std::get_if<IndicatorBarValueMode>(&patch.value);if (!value) return false;config.valueMode=*value;
        } else if (patch.property==ProjectProperty::BarDirection) {
            const auto* value=std::get_if<IndicatorBarDirection>(&patch.value);if (!value) return false;config.direction=*value;
        } else {
            const auto* value=std::get_if<std::wstring>(&patch.value);if (!value) return false;config.drive=*value;
        }
        return applyIndicatorBarConfig(config);
    }
    const auto& pose=current.object;
    auto configuration=ObjectEdit{};
    configuration.active=pose.active; configuration.leftClickAllowed=pose.leftClickAllowed;
    configuration.dragAllowed=pose.dragAllowed; configuration.rightClickAllowed=pose.rightClickAllowed;
    configuration.hover=pose.hoverEnabled; configuration.dragEnabled=pose.dragEnabled;
    configuration.position=pose.position; configuration.loadOrder=pose.loadOrder; configuration.sortingLayer=pose.sortingLayer;
    configuration.width=pose.width;configuration.height=pose.height;
    if (const auto parent=sceneManager_.graph().parent(current.id)) configuration.parents.push_back(*parent);
    configuration.children=sceneManager_.graph().children(current.id);
    if (current.basic.image) {
        configuration.width=current.basic.image->displayWidth(); configuration.height=current.basic.image->displayHeight();
        configuration.dynamic=current.basic.image->animation.has_value();
    }
    const auto set=[&](auto& destination)->bool {
        using T=std::decay_t<decltype(destination)>;
        const auto* value=std::get_if<T>(&patch.value); if (!value) throw E_INVALIDARG;
        if (destination==*value) return false; destination=*value;
        sceneHistory_.markPreviewChanged();
        return true;
    };
    if (patch.property==ProjectProperty::ImagePixelGrid) {
        const auto* grid=std::get_if<std::uint64_t>(&patch.value);
        if (!grid || (*grid!=0 && *grid!=16 && *grid!=64) || !current.basic.image) return false;
        auto saved=saveObject(current);
        if (saved.basic.image->pixelGrid==*grid) return true;
        saved.basic.image->pixelGrid=static_cast<unsigned>(*grid);
        return setObjectComponent(ComponentType::Image,ComponentOperation::Update,*saved.basic.image);
    }
    if (patch.property==ProjectProperty::Width || patch.property==ProjectProperty::Height ||
        patch.property==ProjectProperty::RectangleWidth || patch.property==ProjectProperty::RectangleHeight) {
        const auto* value=std::get_if<double>(&patch.value);
        if (!value || !std::isfinite(*value) || *value<=0) return false;
        const bool horizontal=patch.property==ProjectProperty::Width || patch.property==ProjectProperty::RectangleWidth;
        return applyObjectSize(current.id,horizontal?*value:pose.width,horizontal?pose.height:*value);
    }
    if (patch.property==ProjectProperty::PivotX || patch.property==ProjectProperty::PivotY) {
        auto next=current;
        if (patch.property==ProjectProperty::PivotX) {
            const auto* value=std::get_if<ResizePivotX>(&patch.value);
            if (!value || !validResizePivot(*value)) return false;
            next.object.resizePivotX=*value;
        } else {
            const auto* value=std::get_if<ResizePivotY>(&patch.value);
            if (!value || !validResizePivot(*value)) return false;
            next.object.resizePivotY=*value;
        }
        if (next.object==current.object) return true;
        if (!sceneManager_.replaceObject(current.id,std::move(next))) return false;
        sceneHistory_.markPreviewChanged();
        fields(); saveState(); return true;
    }
    if (patch.property==ProjectProperty::ChildSizeChildId ||
        patch.property==ProjectProperty::ChildSizeWidthEnabled ||
        patch.property==ProjectProperty::ChildSizeHeightEnabled ||
        patch.property==ProjectProperty::ChildSizeWidthOffset ||
        patch.property==ProjectProperty::ChildSizeHeightOffset) {
        auto next=current.basic.childSize;
        if (patch.property==ProjectProperty::ChildSizeChildId) {
            const auto* child=std::get_if<std::uint64_t>(&patch.value);
            if (!child) return false;
            if (*child==UINT64_MAX || !*child) {
                if (next) next->childId=0;
            }
            else {
                if (!next) next=ChildSizeComponent{*child,true,true,0,0};
                else next->childId=*child;
            }
        } else {
            if (!next) return false;
            if (patch.property==ProjectProperty::ChildSizeWidthEnabled ||
                patch.property==ProjectProperty::ChildSizeHeightEnabled) {
                const auto* enabled=std::get_if<bool>(&patch.value);
                if (!enabled) return false;
                if (patch.property==ProjectProperty::ChildSizeWidthEnabled) next->widthEnabled=*enabled;
                else next->heightEnabled=*enabled;
            } else {
                const auto* offset=std::get_if<double>(&patch.value);
                if (!offset || !std::isfinite(*offset)) return false;
                if (patch.property==ProjectProperty::ChildSizeWidthOffset) next->widthOffset=*offset;
                else next->heightOffset=*offset;
            }
        }
        return applyChildSize(next);
    }
    if (patch.property==ProjectProperty::OutlineColor || patch.property==ProjectProperty::OutlineWidth ||
        patch.property==ProjectProperty::HoverFeedbackOutlineColor || patch.property==ProjectProperty::HoverFeedbackOutlineWidth) {
        // The existing batch candidate preserves an explicit field edit even
        // when its scalar value is unchanged, including common-option opt-outs.
        return applyBatchComponentEdit({current.id},ProjectBatchComponentEdit{BatchPatchField{patch}});
    }
    if (patch.property==ProjectProperty::ImageOffsetX || patch.property==ProjectProperty::ImageOffsetY ||
        patch.property==ProjectProperty::ImageScale) {
        const auto* value=std::get_if<double>(&patch.value);
        if (!current.basic.image || current.basic.image->path.empty() || !value || !std::isfinite(*value)) return false;
        const auto path=current.basic.image->path;
        const ImageVisualTransform previous{current.basic.image->offsetX,current.basic.image->offsetY,current.basic.image->scale};
        auto next=previous;
        auto& field=patch.property==ProjectProperty::ImageOffsetX?next.offsetX:
            patch.property==ProjectProperty::ImageOffsetY?next.offsetY:next.scale;
        if (field==*value) return true;
        field=*value;
        if (!next.valid()) return false;
        const auto key=imageVisualIdentity(path);
        const auto invalidate=[&] {
            for (const auto& object:sceneManager_.objects())
                if (object.basic.image && imageVisualIdentity(object.basic.image->path)==key)
                    sceneCache_.invalidateGeometry(object.id);
            presentation_.invalidate();editorRenderCache_.clear();
        };
        if (!sceneManager_.setImageVisual(path,next)) return false;
        invalidate();
        if (!synchronizeScene()) {
            sceneManager_.setImageVisual(path,previous);invalidate();synchronizeScene();
            return false;
        }
        sceneHistory_.markPreviewChanged();fields();saveState();return true;
    }
    if (patch.property==ProjectProperty::ImageFlipX || patch.property==ProjectProperty::ImageFlipY) {
        const auto* value=std::get_if<bool>(&patch.value);
        if (!current.basic.image || !value) return false;
        auto next=*current.basic.image;
        auto& flip=patch.property==ProjectProperty::ImageFlipX?next.flipX:next.flipY;
        if (flip==*value) return true;
        flip=*value;
        const auto previous=*current.basic.image;
        const auto id=current.id;
        const auto invalidate=[&] {
            sceneCache_.invalidateObject(id);sceneCache_.invalidateGeometry(id);
            presentation_.invalidate();editorRenderCache_.clear();
        };
        sceneManager_.setVisual(id,std::move(next));invalidate();
        if (!synchronizeScene()) {
            sceneManager_.setVisual(id,previous);invalidate();synchronizeScene();return false;
        }
        sceneHistory_.markPreviewChanged();fields();saveState();return true;
    }
    if (patch.property==ProjectProperty::ImageCropTop || patch.property==ProjectProperty::ImageCropBottom ||
        patch.property==ProjectProperty::ImageCropLeft || patch.property==ProjectProperty::ImageCropRight) {
        const auto* value=std::get_if<double>(&patch.value);
        if (!current.basic.image || !value || !std::isfinite(*value) || *value<0 || *value>1) return false;
        auto next=*current.basic.image;
        auto& edge=patch.property==ProjectProperty::ImageCropTop?next.cropTop:
            patch.property==ProjectProperty::ImageCropBottom?next.cropBottom:
            patch.property==ProjectProperty::ImageCropLeft?next.cropLeft:next.cropRight;
        if (edge==*value) return true;
        edge=*value;
        const auto previous=*current.basic.image;
        const auto id=current.id;
        sceneManager_.setVisual(id,std::move(next));
        sceneCache_.invalidateObject(id); presentation_.invalidate();
        if (!synchronizeScene()) {
            sceneManager_.setVisual(id,previous); sceneCache_.invalidateObject(id); presentation_.invalidate(); synchronizeScene();
            return false;
        }
        sceneHistory_.markPreviewChanged();
        fields(); saveState(); return true;
    }
    switch (patch.property) {
    case ProjectProperty::Width: if (!set(configuration.width)) return true; break;
    case ProjectProperty::Height: if (!set(configuration.height)) return true; break;
    case ProjectProperty::Dynamic:
        if (!current.basic.image) { status(L"이미지 컴포넌트를 먼저 켜세요."); return false; }
        if (!set(configuration.dynamic)) return true; break;
    case ProjectProperty::LeftClickAllowed: if (!set(configuration.leftClickAllowed)) return true; break;
    case ProjectProperty::DragAllowed: if (!set(configuration.dragAllowed)) return true; break;
    case ProjectProperty::RightClickAllowed: if (!set(configuration.rightClickAllowed)) return true; break;
    case ProjectProperty::BlockEditInput: case ProjectProperty::TransparentClickThrough:
        return applyBatchComponentEdit({current.id},ProjectBatchComponentEdit{BatchPatchField{patch}});
    case ProjectProperty::Hover: if (!set(configuration.hover)) return true; break;
    case ProjectProperty::Parents: if (!set(configuration.parents)) return true; break;
    case ProjectProperty::Children: if (!set(configuration.children)) return true; break;
    case ProjectProperty::Name: {
        auto name=current.name; if (!set(name)) return true;
        if (name.find(L'\0')!=name.npos) return false;
        sceneManager_.setName(current.id,std::move(name)); fields(); saveState(); return true;
    }
    case ProjectProperty::ItemName: {
        if (!current.custom.item) return false;
        auto item=*current.custom.item;
        if (!set(item.name)) return true;
        if (!item.valid()) return false;
        return setObjectComponent(ComponentType::Item,ComponentOperation::Update,item);
    }
    case ProjectProperty::HoverFeedbackScaleEnabled: case ProjectProperty::HoverFeedbackScale:
    case ProjectProperty::HoverFeedbackPressEnabled: case ProjectProperty::HoverFeedbackPressScale:
    case ProjectProperty::HoverFeedbackPressEase: case ProjectProperty::HoverFeedbackPressDelay: case ProjectProperty::HoverFeedbackPressDuration:
    case ProjectProperty::HoverFeedbackClickEnabled: case ProjectProperty::HoverFeedbackClickScale:
    case ProjectProperty::HoverFeedbackClickExpandEase: case ProjectProperty::HoverFeedbackClickExpandDelay: case ProjectProperty::HoverFeedbackClickExpandDuration:
    case ProjectProperty::HoverFeedbackClickReturnEase: case ProjectProperty::HoverFeedbackClickReturnDelay: case ProjectProperty::HoverFeedbackClickReturnDuration:
    case ProjectProperty::HoverFeedbackEnterEase: case ProjectProperty::HoverFeedbackEnterDelay: case ProjectProperty::HoverFeedbackEnterDuration:
    case ProjectProperty::HoverFeedbackExitEase: case ProjectProperty::HoverFeedbackExitDelay: case ProjectProperty::HoverFeedbackExitDuration:
    case ProjectProperty::HoverFeedbackPivotX: case ProjectProperty::HoverFeedbackPivotY: case ProjectProperty::HoverFeedbackOutlineEnabled:
    case ProjectProperty::HoverFeedbackOutlineColor: case ProjectProperty::HoverFeedbackOutlineWidth: {
        if (!current.basic.hoverFeedback) return false;
        // A scalar feedback edit must not opt unrelated style fields out of
        // their asset defaults through the full-component update adapter.
        return applyBatchComponentEdit({current.id},ProjectBatchComponentEdit{BatchPatchField{patch}});
    }
    case ProjectProperty::ItemTooltipEnabled: case ProjectProperty::ItemTooltipDisplayId: case ProjectProperty::ItemTooltipTextId:
    case ProjectProperty::ItemTooltipOffsetX: case ProjectProperty::ItemTooltipOffsetY: case ProjectProperty::ItemTooltipMargin: {
        if (!current.custom.item) return false;
        auto item=*current.custom.item;
        auto tooltip=item.tooltip.value_or(ItemTooltipOptions{});
        if (!patchItemTooltip(tooltip,patch)) return false;
        item.tooltip=tooltip;
        return item==*current.custom.item || setObjectComponent(ComponentType::Item,ComponentOperation::Update,item,std::nullopt,current.id);
    }
    case ProjectProperty::X: case ProjectProperty::Y: case ProjectProperty::Scale: {
        auto value=ProjectSetTransform{pose.x,pose.y,pose.scale};
        auto& field=patch.property==ProjectProperty::X?value.x:patch.property==ProjectProperty::Y?value.y:value.scale;
        if (!set(field)) return true; return applyFields(value);
    }
    case ProjectProperty::Rotation: {
        const auto* requested=std::get_if<double>(&patch.value);
        if (!requested) throw E_INVALIDARG;
        const auto rotation=wholeObjectUnit(*requested);
        if (sameAngleDirection(pose.rotation,rotation)) return true;
        sceneHistory_.markPreviewChanged();
        return applyFields(ProjectSetTransform{pose.x,pose.y,pose.scale,rotation});
    }
    case ProjectProperty::Active: { auto value=pose.active; return !set(value) || setObjectsActive({current.id},value); }
    case ProjectProperty::UpdateMs: {
        const auto* interval=std::get_if<std::int64_t>(&patch.value);
        if (!interval || !validObjectUpdateMs(*interval)) return false;
        if (current.object.updateMs==*interval) return true;
        const auto previous=current.object.updateMs;
        if (!sceneManager_.setUpdateMs(current.id,static_cast<std::int32_t>(*interval))) return false;
        sceneCache_.invalidateObject(current.id);clock_.invalidateSet();
        if (!synchronizeScene()) {
            sceneManager_.setUpdateMs(current.id,previous);
            sceneCache_.invalidateObject(current.id);clock_.invalidateSet();synchronizeScene();
            return false;
        }
        sceneHistory_.markPreviewChanged();fields();saveState();return true;
    }
    case ProjectProperty::DragEnabled: { auto value=pose.dragEnabled; return !set(value) || setObjectsDragEnabled({current.id},value); }
    case ProjectProperty::DragSnapAlways: { auto value=pose.dragSnapAlways; return !set(value) || setObjectsDragSnapAlways({current.id},value); }
    case ProjectProperty::BehindDesktopIcons: { const auto* value=std::get_if<bool>(&patch.value); return value && setObjectsBehindDesktopIcons({current.id},*value); }
    case ProjectProperty::Outline: { auto value=current.basic.outline && current.basic.outline->enabled; return !set(value) || applyOutlineToggle(value); }
    case ProjectProperty::Position: { auto value=pose.position; return !set(value) || applyObjectPosition(value); }
    case ProjectProperty::Sorting: { auto value=pose.sortingLayer; return !set(value) || applySortingLayer(value); }
    case ProjectProperty::Order: { auto value=pose.loadOrder; return !set(value) || applyLoadOrder(value); }
    case ProjectProperty::AnimationShowStartScale: case ProjectProperty::AnimationReleaseEndScale: {
        const auto* scale=std::get_if<double>(&patch.value);
        if (!scale || !current.basic.animation) return false;
        auto animation=*current.basic.animation;
        if (patch.property==ProjectProperty::AnimationShowStartScale) animation.showStartScale=*scale;
        else animation.releaseEndScale=*scale;
        return animation.valid() && (animation==*current.basic.animation ||
            setObjectComponent(ComponentType::Animation,ComponentOperation::Update,animation,std::nullopt,current.id));
    }
    case ProjectProperty::AnimationShowEase: case ProjectProperty::AnimationShowDelay: case ProjectProperty::AnimationShowDuration:
    case ProjectProperty::AnimationValueEase: case ProjectProperty::AnimationValueDelay: case ProjectProperty::AnimationValueDuration:
    case ProjectProperty::AnimationReleaseEase: case ProjectProperty::AnimationReleaseDelay: case ProjectProperty::AnimationReleaseDuration: {
        if (!current.basic.animation) return false;
        auto animation=*current.basic.animation;
        auto& profile=patch.property<=ProjectProperty::AnimationShowDuration?animation.show:
            patch.property<=ProjectProperty::AnimationValueDuration?animation.value:animation.release;
        if (patch.property==ProjectProperty::AnimationShowEase || patch.property==ProjectProperty::AnimationValueEase ||
            patch.property==ProjectProperty::AnimationReleaseEase) {
            const auto* ease=std::get_if<Ease>(&patch.value);if (!ease) return false;profile.ease=*ease;
        } else {
            const auto* number=std::get_if<double>(&patch.value);if (!number) return false;
            if (patch.property==ProjectProperty::AnimationShowDelay || patch.property==ProjectProperty::AnimationValueDelay ||
                patch.property==ProjectProperty::AnimationReleaseDelay)
                profile.delayMs=*number;
            else profile.durationMs=*number;
        }
        if (!animation.valid() || (current.custom.indicatorBar && current.custom.indicatorBar->kind==IndicatorBarKind::Air &&
            animation.value.animated())) return false;
        return animation==*current.basic.animation || setObjectComponent(ComponentType::Animation,ComponentOperation::Update,animation,std::nullopt,current.id);
    }
    case ProjectProperty::RectangleWidth: case ProjectProperty::RectangleHeight: case ProjectProperty::Color:
    case ProjectProperty::Opacity: case ProjectProperty::FillViewport: {
        if (!current.basic.rectangle) return false; auto value=*current.basic.rectangle;
        switch (patch.property) {
        case ProjectProperty::RectangleWidth: if (!set(value.width)) return true; break;
        case ProjectProperty::RectangleHeight: if (!set(value.height)) return true; break;
        case ProjectProperty::Opacity: if (!set(value.opacity)) return true; break;
        case ProjectProperty::FillViewport: if (!set(value.fillViewport)) return true; break;
        default: {
            const auto* colour=std::get_if<std::uint64_t>(&patch.value); if (!colour || *colour>0xffffff) return false;
            if (value.color==*colour) return true; value.color=static_cast<std::uint32_t>(*colour); break;
        }
        }
        return applyRectangle(value);
    }
    case ProjectProperty::ClickPath: {
        if (!current.basic.clickAction) return false;
        auto value=*current.basic.clickAction; if (!set(value.path)) return true;
        if (value.path.empty() && (value.type==LaunchType::Object || value.type==LaunchType::DetailScene))
            value.type=LaunchType::Text;
        return setObjectComponent(ComponentType::ClickAction,ComponentOperation::Update,value);
    }
    case ProjectProperty::ClickConfirm: {
        if (!current.basic.clickAction) return false;
        auto value=*current.basic.clickAction; if (!set(value.confirmBeforeRun)) return true;
        return setObjectComponent(ComponentType::ClickAction,ComponentOperation::Update,value);
    }
    case ProjectProperty::ClickType: {
        const auto* type=std::get_if<std::uint64_t>(&patch.value);
        if (!type || *type>static_cast<unsigned>(LaunchType::DetailScene) || !current.basic.clickAction) return false;
        auto value=*current.basic.clickAction;
        value.type=static_cast<LaunchType>(*type);
        if (value.type==LaunchType::DetailScene) value.shellId.clear();
        if (value==*current.basic.clickAction) return true;
        return setObjectComponent(ComponentType::ClickAction,ComponentOperation::Update,value);
    }
    case ProjectProperty::ImagePath: {
        auto path=current.basic.image?current.basic.image->path:std::wstring{}; if (!set(path)) return true;
        if (path.empty()) return clearImage();
        if (!editableImageObject() || path.find(L'\0')!=path.npos || !std::filesystem::path(path).is_absolute()) return false;
        load(std::move(path),current.id); return loading_;
    }
    case ProjectProperty::Playback: {
        auto value=current.basic.image && current.basic.image->animation?current.basic.image->animation->playback.speed:1.0;
        return !set(value) || setPlaybackSpeed(value);
    }
    case ProjectProperty::GroupTemplate: case ProjectProperty::CountX: case ProjectProperty::CountY: case ProjectProperty::SpaceX: case ProjectProperty::SpaceY: {
        if (!current.slotGroup()) return false; auto value=*current.slotGroup();
        if (patch.property==ProjectProperty::GroupTemplate) { if (!set(value.templateId)) return true; }
        else if (patch.property==ProjectProperty::SpaceX) { if (!set(value.spaceX)) return true; }
        else if (patch.property==ProjectProperty::SpaceY) { if (!set(value.spaceY)) return true; }
        else {
            const auto* count=std::get_if<std::uint64_t>(&patch.value); if (!count || *count>std::numeric_limits<unsigned>::max()) return false;
            auto& field=patch.property==ProjectProperty::CountX?value.countX:value.countY;
            if (field==*count) return true; field=static_cast<unsigned>(*count);
            sceneHistory_.markPreviewChanged();
        }
        return applySlotGrid(value);
    }
    case ProjectProperty::GroupHoverRadius: case ProjectProperty::GroupHoverExtraSpacing: {
        const auto* group=current.slotGroup();
        if (!group || !group->hoverLayout || group->publicPrefab) return false;
        auto value=*group;
        if (patch.property==ProjectProperty::GroupHoverRadius) {
            const auto* radius=std::get_if<std::uint64_t>(&patch.value);
            if (!radius || *radius>std::numeric_limits<unsigned>::max()) return false;
            value.hoverLayout->radius=static_cast<unsigned>(*radius);
        } else {
            const auto* number=std::get_if<double>(&patch.value);if (!number) return false;
            value.hoverLayout->extraSpacing=*number;
        }
        if (!value.valid()) return false;
        return value==*group || setObjectComponent(ComponentType::ObjectGroup,ComponentOperation::Update,value,std::nullopt,current.id);
    }

    case ProjectProperty::HoverTargets: {
        const auto* targets=std::get_if<std::vector<ObjectId>>(&patch.value); if (!targets || !current.basic.hoverSend) return false;
        return current.basic.hoverSend->targetIds==*targets || applyHoverTargets(*targets);
    }
    case ProjectProperty::HoverReceiveKind: {
        const auto* kind=std::get_if<std::uint64_t>(&patch.value);
        if (!kind || *kind>static_cast<std::uint64_t>(HoverReceiveKind::SlotItemTextDisplay) || !current.basic.hoverReceive) return false;
        auto next=*current.basic.hoverReceive;next.kind=static_cast<HoverReceiveKind>(*kind);
        return next==*current.basic.hoverReceive || setObjectComponent(ComponentType::HoverReceive,ComponentOperation::Update,next);
    }
    case ProjectProperty::HoverDisplayMode: {
        const auto* mode=std::get_if<std::uint64_t>(&patch.value);
        if (!mode || *mode>static_cast<std::uint64_t>(HoverDisplayMode::FollowHoveredX) || !current.basic.hoverReceive) return false;
        auto next=*current.basic.hoverReceive;next.mode=static_cast<HoverDisplayMode>(*mode);
        return next==*current.basic.hoverReceive || setObjectComponent(ComponentType::HoverReceive,ComponentOperation::Update,next);
    }
    case ProjectProperty::ClockUse24Hour: case ProjectProperty::ClockShowAmPm: {
        const auto* enabled=std::get_if<bool>(&patch.value);
        if (!enabled || !current.custom.clockText) return false;
        auto next=*current.custom.clockText;
        if (patch.property==ProjectProperty::ClockUse24Hour) next.use24Hour=*enabled;
        else next.showAmPm=*enabled;
        return next==*current.custom.clockText || setObjectComponent(ComponentType::ClockText,ComponentOperation::Update,next);
    }
    }
    return configureObject(configuration);
}

bool Probe::installSizedObject(SceneObject object) {
    const auto id=object.id;
    const auto& indices=sceneCache_.hierarchy(sceneManager_.objects(),sceneManager_.graph()).indices;
    const auto found=indices.find(id);
    if (found==indices.end()) return false;
    const auto& original=sceneManager_.objects()[found->second];
    if ((object.object.width!=original.object.width || object.object.height!=original.object.height) &&
        hasSlotLinkedSize(sceneManager_.graph(),id,[this](ObjectId target) {return sceneManager_.find(target);})) {
        status(L"실행 객체에 연동된 슬롯 크기는 직접 편집할 수 없습니다.");return false;
    }
    const auto invalidate=[&] {
        sceneCache_.invalidateObjects();sceneCache_.invalidateOutlines();
        presentation_.invalidate();editorRenderCache_.clear();
    };
    const bool linked=hasObjectSizeBinding(object) || std::any_of(sceneManager_.objects().begin(),sceneManager_.objects().end(),
        [](const auto& entry){return hasObjectSizeBinding(entry);});
    if (!linked) {
        const auto previous=sceneManager_.objects()[found->second];
        if (!sceneManager_.replaceObject(id,std::move(object))) return false;
        invalidate();
        if (!synchronizeScene()) {
            sceneManager_.replaceObject(id,previous);invalidate();synchronizeScene();return false;
        }
        if (textEditorObject_==id) refreshTextEditor();
        return true;
    }
    auto previous=sceneManager_.copyObjects();
    auto candidate=previous;
    const auto graph=sceneManager_.copyGraph();
    candidate[found->second]=std::move(object);
    std::set<ObjectId> changed;
    if (!resolveChildSizes(candidate,graph,ChildSizeLinkPolicy::RejectInvalid,&changed)) {
        status(L"자식 크기 연결의 대상 또는 결과 크기가 올바르지 않습니다.");return false;
    }
    for (auto& entry:candidate) if (changed.contains(entry.id) && entry.basic.text &&
        entry.basic.text->sizeMode==TextSizeMode::Fixed) {
        std::wstring error;
        if (FAILED(prepareObjectText(entry,error))) { status(error); return false; }
    }
    sceneManager_.replaceScene(std::move(candidate),graph);
    invalidate();
    if (!synchronizeScene()) {
        sceneManager_.replaceScene(std::move(previous),graph);invalidate();synchronizeScene();return false;
    }
    if (textEditorObject_ && (*textEditorObject_==id || changed.contains(*textEditorObject_))) refreshTextEditor();
    return true;
}
bool Probe::applyObjectSize(ObjectId id,double width,double height) {
    if (!std::isfinite(width) || !std::isfinite(height) || width<=0 || height<=0) return false;
    width=wholeObjectSize(width);height=wholeObjectSize(height);
    const auto& indices=sceneCache_.hierarchy(sceneManager_.objects(),sceneManager_.graph()).indices;
    const auto found=indices.find(id);if (found==indices.end()) return false;
    const auto previous=sceneManager_.objects()[found->second];
    if (childSizeBlocksResize(previous,previous.object,width,height)) {
        status(L"자식 크기에 연결된 축은 직접 편집할 수 없습니다.");return false;
    }
    if (previous.object.width==width && previous.object.height==height && previous.object.sizeExplicit) return true;
    auto candidate=previous;
    if (!adjustCentreForResize(candidate.object,previous.object.width,previous.object.height,width,height)) return false;
    setObjectSize(candidate,width,height,true,true);
    if (candidate.basic.text) { std::wstring error;if (FAILED(prepareObjectText(candidate,error))) { status(error);return false; } }
    if (!installSizedObject(std::move(candidate))) return false;
    sceneHistory_.markPreviewChanged();
    fields();saveState();refreshTextEditor();return true;
}
bool Probe::applyChildSize(const std::optional<ChildSizeComponent>& value) {
    if (!hasSelection() || (value && !value->valid())) return false;
    if (value && selected().basic.text && selected().basic.text->sizeMode==TextSizeMode::Automatic) {
        status(L"자동 텍스트에는 자식 크기 연결을 설정할 수 없습니다.");return false;
    }
    if (selected().basic.childSize==value) return true;
    auto candidate=selected();candidate.basic.childSize=value;
    if (!installSizedObject(std::move(candidate))) return false;
    sceneHistory_.markPreviewChanged();
    fields();saveState();refreshTextEditor();status(L"자식 크기 연결을 적용했습니다.");return true;
}
bool Probe::applySlotItemComponents(ObjectId containerId,std::span<const SlotItemComponentPair> pairs) {
    const auto before=workspaceSnapshot(); const auto wasDirty=stateDirty_;
    auto edit=setSlotItemComponents(before,containerId,pairs);
    if (FAILED(edit.code)) { status(edit.message); throw edit.code; }
    if (edit.changedSlotIds.empty() && edit.changedItemIds.empty()) { status(edit.message); return true; }
    std::map<std::wstring,std::shared_ptr<const DecodedImage>> images;
    for (const auto& object:sceneManager_.objects()) if (object.basic.image && !object.basic.image->path.empty()) images[object.basic.image->path]=object.image();
    PreviewObjectPatch patch;
    const auto prepared=patch.prepare(edit.candidate,sceneManager_.objects(),sceneManager_.graph(),images,sceneManager_.imageVisuals());
    if (FAILED(prepared)) { status(L"슬롯·실행 객체 표시 자원을 준비하지 못했습니다."); throw prepared; }
    auto metadata=edit.candidate.libraryMetadata;
    const auto selection=selectionManager_.ids(); const auto primary=hasSelection()?std::optional(selected().id):std::nullopt;
    sceneManager_.observeNextObjectId(edit.candidate.nextObjectId);
    const auto invalidate=[&] {
        if (patch.structural()) { sceneCache_.invalidateStructure(); editorRenderCache_.clear(); }
        else for (const auto& [index,_]:patch.changed) {
            sceneCache_.invalidateObject(sceneManager_.objects()[index].id); sceneCache_.invalidateGeometry(sceneManager_.objects()[index].id);
        }
        sceneCache_.invalidateOutlines();
        clock_.invalidateSet(); presentation_.invalidate();
        const auto& indices=sceneCache_.hierarchy(sceneManager_.objects(),sceneManager_.graph()).indices;
        selectionManager_.setIds(selection);
        selectionManager_.setPrimaryIndex(primary && indices.contains(*primary)?indices.at(*primary):noSelection);
        projectStatusDirty_=true;
    };
    const auto rollback=[&] {
        patch.swapWith(sceneManager_); workspaceLibraryMetadata_.swap(metadata);
        bool restored=false;
        try { invalidate(); restored=synchronizeScene(); } catch (...) {}
        if (!restored) stateWritable_=false;
    };
    patch.swapWith(sceneManager_); workspaceLibraryMetadata_.swap(metadata);
    try {
        invalidate();
        if (!synchronizeScene()) { rollback(); status(L"슬롯·실행 객체 표시를 적용하지 못해 원래 장면을 유지했습니다."); return false; }
        selectionInformation(); fields(); actionFields(); highlightFields();
        projectEditSaveError_=S_OK; saveState();
        if (FAILED(projectEditSaveError_)) return false;
        status(edit.message); return true;
    } catch (...) {
        if (sceneHistory_.hasAdmittedSaveAfter(before.sceneId,before.generation)) {
            status(L"슬롯·실행 객체 변경을 접수했습니다. 저장 완료 결과를 확인하세요."); return true;
        }
        rollback(); workspaceGeneration_=before.generation;
        sceneHistory_.setAccepted(before,images); stateDirty_=wasDirty;
        projectEditSaveError_=E_FAIL; status(L"슬롯·실행 객체 변경을 준비하지 못해 원래 장면을 유지했습니다."); return false;
    }
}
bool Probe::applyCopyImageComponent(ObjectId sourceId,const std::set<ObjectId>& targetIds,
    std::optional<ObjectId> containerId,bool requireCompleteSiblingScope) {
    const auto before=workspaceSnapshot(); const auto wasDirty=stateDirty_;
    const std::vector<ObjectId> explicitTargets(targetIds.begin(),targetIds.end());
    auto edit=copyImageComponent(before,sourceId,explicitTargets,containerId,requireCompleteSiblingScope);
    if (FAILED(edit.code)) { status(edit.message); throw edit.code; }
    if (edit.changedIds.empty()) { status(edit.message); return true; }
    const auto source=std::find_if(sceneManager_.objects().begin(),sceneManager_.objects().end(),
        [&](const SceneObject& object){return object.id==sourceId;});
    if (source==sceneManager_.objects().end() || !source->basic.image || !source->image()) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    if (source->basic.image->nineSlice.enabled &&
        (!source->image()->atlas.empty() ||
         !validImageNineSlice(source->basic.image->nineSlice,source->image()->width,source->image()->height))) throw E_INVALIDARG;
    std::map<std::wstring,std::shared_ptr<const DecodedImage>> images;
    for (const auto& object:sceneManager_.objects()) if (object.basic.image && !object.basic.image->path.empty()) images[object.basic.image->path]=object.image();
    images[source->basic.image->path]=source->image();
    PreviewObjectPatch patch;
    const auto prepared=patch.prepare(edit.candidate,sceneManager_.objects(),sceneManager_.graph(),images,sceneManager_.imageVisuals());
    if (FAILED(prepared)) { status(L"이미지 표시 자원을 준비하지 못했습니다."); throw prepared; }
    const auto selection=selectionManager_.ids(); const auto primary=hasSelection()?std::optional(selected().id):std::nullopt;
    const auto invalidate=[&] {
        for (const auto& [index,_]:patch.changed) {
            sceneCache_.invalidateObject(sceneManager_.objects()[index].id);
            sceneCache_.invalidateGeometry(sceneManager_.objects()[index].id);
        }
        sceneCache_.invalidateOutlines(); clock_.invalidateSet(); presentation_.invalidate();
        const auto& indices=sceneCache_.hierarchy(sceneManager_.objects(),sceneManager_.graph()).indices;
        selectionManager_.setIds(selection);
        selectionManager_.setPrimaryIndex(primary && indices.contains(*primary)?indices.at(*primary):noSelection);
        projectStatusDirty_=true;
    };
    const auto rollback=[&] {
        patch.swapWith(sceneManager_);
        bool restored=false; try { invalidate(); restored=synchronizeScene(); } catch (...) {}
        if (!restored) stateWritable_=false;
    };
    patch.swapWith(sceneManager_);
    try {
        invalidate();
        if (!synchronizeScene()) { rollback(); status(L"이미지 표시를 적용하지 못해 원래 장면을 유지했습니다."); return false; }
        selectionInformation(); fields(); actionFields(); highlightFields();
        projectEditSaveError_=S_OK; saveState();
        if (FAILED(projectEditSaveError_)) return false;
        status(edit.message); return true;
    } catch (...) {
        if (sceneHistory_.hasAdmittedSaveAfter(before.sceneId,before.generation)) {
            status(L"이미지 복사를 접수했습니다. 저장 완료 결과를 확인하세요."); return true;
        }
        rollback(); workspaceGeneration_=before.generation;
        sceneHistory_.setAccepted(before,images); stateDirty_=wasDirty;
        projectEditSaveError_=E_FAIL; status(L"이미지 복사를 준비하지 못해 원래 장면을 유지했습니다."); return false;
    }
}
bool Probe::applyBatchComponentEdit(const std::set<ObjectId>& targetIds,const ProjectBatchComponentEdit& request,
    std::shared_ptr<const DecodedImage> decodedImage) {
    const auto before=workspaceSnapshot(); const auto wasDirty=stateDirty_;
    const std::vector<ObjectId> ids(targetIds.begin(),targetIds.end());
    auto normalized=request;
    std::shared_ptr<std::recursive_mutex> fontMutex;
    std::unique_lock<std::recursive_mutex> fontLock;
    if (batchHasFileFont(normalized)) try {
        const auto root=stateFile_.empty()?favoritesPath().parent_path():std::filesystem::path(stateFile_).parent_path();
        fontMutex=profileMutex(root);
        fontLock=std::unique_lock(*fontMutex);
        importBatchTextFonts(root,normalized);
    } catch (HRESULT code) {
        status(L"폰트 리소스를 가져오지 못했습니다. 기존 텍스트를 유지합니다. "+hresultText(code));return false;
    } catch (const std::wstring& message) {
        status(message);return false;
    } catch (...) {
        status(L"폰트 파일을 읽거나 가져오지 못했습니다. 기존 텍스트를 유지합니다.");return false;
    }
    std::map<std::wstring,std::shared_ptr<const DecodedImage>> images;
    for (const auto& object:sceneManager_.objects()) if (object.basic.image && !object.basic.image->path.empty() && object.image())
        images[object.basic.image->path]=object.image();
    if (decodedImage && !decodedImage->storagePath.empty())
        images[decodedImage->storagePath]=decodedImage;
    const auto imageRoot=(stateFile_.empty()?favoritesPath().parent_path():std::filesystem::path(stateFile_).parent_path())/L"images";
    const auto canonicalKnownImage=[&](BatchPatchField& field) {
        if (field.patch.property!=ProjectProperty::ImagePath) return;
        auto* path=std::get_if<std::wstring>(&field.patch.value);
        if (!path) return;
        if (const auto found=images.find(*path);found!=images.end() && found->second &&
            !found->second->storagePath.empty() && managedImageKey(imageRoot,found->second->storagePath)) {
            *path=found->second->storagePath;
            images[*path]=found->second;
        }
    };
    forEachBatchPatchOf<BatchPatchField>(normalized,canonicalKnownImage);
    if (auto* paste=std::get_if<BatchPasteComponentProperties>(&normalized.operation))
        if (paste->type==ComponentType::Image) if (auto* image=std::get_if<SavedImage>(&paste->value);image && !image->path.empty()) {
            if (decodedImage && !decodedImage->storagePath.empty()) image->path=decodedImage->storagePath;
            else {
                BatchPatchField path{ProjectPatchProperty{ProjectProperty::ImagePath,image->path}};
                canonicalKnownImage(path);image->path=std::get<std::wstring>(path.patch.value);
            }
        }
    auto edit=editComponentsBatch(before,ids,normalized);
    if (FAILED(edit.code)) { status(edit.message); throw edit.code; }
    bool sourceIntentChanged=false;
    if (assetSceneActive()) {
        std::optional<std::wstring> selectedPath;
        const auto sourceIntent=[&](const BatchPatchField& field) {
            if (field.patch.property==ProjectProperty::ImagePath)
                if (const auto path=std::get_if<std::wstring>(&field.patch.value)) selectedPath=*path;
        };
        forEachBatchPatchOf<BatchPatchField>(normalized,sourceIntent);
        auto imageTargets=targetIds;
        if (const auto* paste=std::get_if<BatchPasteComponentProperties>(&normalized.operation))
            if (paste->type==ComponentType::Image) if (const auto* image=std::get_if<SavedImage>(&paste->value)) {
                selectedPath=image->path;
                for (const auto& object:before.objects) if (object.basic.image && object.basic.image->path==image->path) imageTargets.erase(object.id);
            }
        if (selectedPath && !imageTargets.empty() && (selectedPath->empty() ||
            (images.contains(*selectedPath) && images.at(*selectedPath) && managedImageKey(imageRoot,*selectedPath)))) {
            auto selectedMetadata=nlohmann::json::parse(edit.candidate.libraryMetadata);
            nlohmann::json sourceCommand={{"value",libraryUtf8(*selectedPath)}};
            if (!selectedPath->empty()) sourceCommand["sourceImage"]=resource_layers::deferredImageSource(*selectedPath,images.at(*selectedPath)->originalName);
            sourceIntentChanged=resource_layers::recordImageSelection(selectedMetadata,imageTargets,sourceCommand,true);
            if (sourceIntentChanged) edit.candidate.libraryMetadata=selectedMetadata.dump();
        }
    }
    if (edit.changedIds.empty() && !sourceIntentChanged) { status(edit.message); return true; }
    std::set<std::wstring> missingImages;
    for (const auto& object:edit.candidate.objects) if (object.basic.image && !object.basic.image->path.empty()) {
        const auto previous=std::find_if(before.objects.begin(),before.objects.end(),
            [&](const SavedObject& value){return value.id==object.id;});
        if ((previous==before.objects.end() || !previous->basic.image ||
             previous->basic.image->path!=object.basic.image->path) &&
            (!images.contains(object.basic.image->path) || !images.at(object.basic.image->path))) {
            missingImages.insert(object.basic.image->path);
        }
    }
    if (!missingImages.empty()) {
        if (decodedImage || batchImagePathPatchCount(normalized)!=1 || missingImages.size()!=1) {
            status(L"한 번에 적용할 새 이미지 경로는 하나여야 하며 모든 대상에 같은 이미지를 사용해야 합니다.");
            return false;
        }
        PendingBatchImage pending{targetIds,normalized,
            FieldTarget{workspaceSceneId_,workspaceGeneration_,workspaceEpoch_,0},*missingImages.begin()};
        const auto holdFont=[&](const BatchPatchText& text) {
            if (text.patch.property!=TextProperty::Font) return;
            const auto* font=std::get_if<TextFont>(&text.patch.value);
            if (font && !font->path.empty()) pending.fontLeases.push_back(leaseTextFont(font->path));
        };
        forEachBatchPatchOf<BatchPatchText>(normalized,holdFont);
        load(pending.path,*ids.begin());
        pending.loaderGeneration=generation_;
        loadingBatchImage_=std::move(pending);
        return true;
    }
    for (const auto& object:edit.candidate.objects) if (object.basic.image && object.basic.image->nineSlice.enabled &&
        !object.basic.image->path.empty()) {
        const auto previous=std::find_if(before.objects.begin(),before.objects.end(),
            [&](const SavedObject& value){return value.id==object.id;});
        if (!images.contains(object.basic.image->path) || !images.at(object.basic.image->path)) {
            if (previous!=before.objects.end() && previous->basic.image &&
                previous->basic.image->nineSlice.enabled &&
                previous->basic.image->path==object.basic.image->path &&
                previous->basic.image->nineSlice==object.basic.image->nineSlice) continue;
            throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        }
        const auto image=images.at(object.basic.image->path);
        if ((!image->atlas.empty() && (previous==before.objects.end() || !previous->basic.image ||
             !previous->basic.image->nineSlice.enabled || previous->basic.image->path!=object.basic.image->path)) ||
            (image->atlas.empty() && !validImageNineSlice(object.basic.image->nineSlice,image->width,image->height)))
            throw E_INVALIDARG;
    }
    PreviewObjectPatch patch;
    const auto prepared=patch.prepare(edit.candidate,sceneManager_.objects(),sceneManager_.graph(),images,sceneManager_.imageVisuals());
    if (FAILED(prepared)) { status(L"일괄 편집 표시 자원을 준비하지 못했습니다."); throw prepared; }
    // PreparedText now holds a font lease for every changed text object.
    if (fontLock.owns_lock()) fontLock.unlock();
    auto metadata=edit.candidate.libraryMetadata;
    const auto selection=selectionManager_.ids(); const auto primary=hasSelection()?std::optional(selected().id):std::nullopt;
    sceneManager_.observeNextObjectId(edit.candidate.nextObjectId);
    const auto invalidate=[&] {
        if (patch.structural()) { sceneCache_.invalidateStructure(); editorRenderCache_.clear(); }
        else for (const auto& [index,_]:patch.changed) {
            sceneCache_.invalidateObject(sceneManager_.objects()[index].id);
            sceneCache_.invalidateGeometry(sceneManager_.objects()[index].id);
        }
        sceneCache_.invalidateOutlines();
        clock_.invalidateSet();presentation_.invalidate();
        const auto& indices=sceneCache_.hierarchy(sceneManager_.objects(),sceneManager_.graph()).indices;
        selectionManager_.setIds(selection);
        selectionManager_.setPrimaryIndex(primary && indices.contains(*primary)?indices.at(*primary):noSelection);
        projectStatusDirty_=true;
    };
    const auto rollback=[&] {
        patch.swapWith(sceneManager_);workspaceLibraryMetadata_.swap(metadata);
        bool restored=false;try {invalidate();restored=synchronizeScene();} catch (...) {}
        if (!restored) stateWritable_=false;
    };
    patch.swapWith(sceneManager_);workspaceLibraryMetadata_.swap(metadata);
    try {
        invalidate();
        if (!synchronizeScene()) {rollback();status(L"일괄 편집 표시를 적용하지 못해 원래 장면을 유지했습니다.");return false;}
        selectionInformation();fields();actionFields();highlightFields();
        projectEditSaveError_=S_OK;saveState();
        if (FAILED(projectEditSaveError_)) return false;
        status(edit.message);return true;
    } catch (...) {
        if (sceneHistory_.hasAdmittedSaveAfter(before.sceneId,before.generation)) {
            status(L"일괄 편집을 접수했습니다. 저장 완료 결과를 확인하세요.");return true;
        }
        rollback();workspaceGeneration_=before.generation;
        sceneHistory_.setAccepted(before,images);stateDirty_=wasDirty;
        projectEditSaveError_=E_FAIL;status(L"일괄 편집을 준비하지 못해 원래 장면을 유지했습니다.");return false;
    }
}
bool Probe::applyReorderObjects(const std::set<ObjectId>& targets,ObjectReorderOperation operation) {
    const auto before=workspaceSnapshot(); const auto wasDirty=stateDirty_;
    const std::vector<ObjectId> ids(targets.begin(),targets.end()); auto edit=reorderObjects(before,ids,operation);
    if (FAILED(edit.code)) { status(edit.message); throw edit.code; }
    if (edit.changedIds.empty()) { status(edit.message); return true; }
    return applyPreparedProjectOrder(before,wasDirty,edit);
}
bool Probe::applyOrdersInLayer(std::span<const ObjectOrderAssignment> assignments) {
    const auto before=workspaceSnapshot(); const auto wasDirty=stateDirty_;
    auto edit=setObjectsOrdersInLayer(before,assignments);
    if (FAILED(edit.code)) { status(edit.message); throw edit.code; }
    if (edit.changedIds.empty()) { status(edit.message); return true; }
    return applyPreparedProjectOrder(before,wasDirty,edit);
}
bool Probe::applyPreparedProjectOrder(const ProbeState& before,bool wasDirty,const ObjectOrderEditResult& edit) {
    const auto& indices=sceneCache_.hierarchy(sceneManager_.objects(),sceneManager_.graph()).indices;
    std::vector<std::pair<std::size_t,std::int64_t>> previous; previous.reserve(edit.changedIds.size());
    for (const auto id:edit.changedIds) previous.emplace_back(indices.at(id),sceneManager_.objects()[indices.at(id)].object.loadOrder);
    const auto invalidate=[&] { for (const auto& [index,_]:previous) sceneCache_.invalidateObject(sceneManager_.objects()[index].id); };
    const auto rollback=[&] {
        for (const auto& [index,order]:previous) sceneManager_.setLoadOrder(sceneManager_.objects()[index].id,order);
        bool restored=false; try { invalidate(); restored=synchronizeScene(); } catch (...) {}
        if (!restored) stateWritable_=false;
    };
    for (const auto& [index,_]:previous) sceneManager_.setLoadOrder(sceneManager_.objects()[index].id,edit.orders.at(sceneManager_.objects()[index].id));
    try {
        invalidate();
        if (!synchronizeScene()) { rollback(); status(L"일괄 정렬 표시를 적용하지 못해 원래 순서를 유지했습니다."); return false; }
        fields(); saveState();
        if (FAILED(projectEditSaveError_)) return false;
        status(edit.message); return true;
    } catch (...) {
        if (sceneHistory_.hasAdmittedSaveAfter(before.sceneId,before.generation)) {
            status(L"일괄 정렬을 접수했습니다. 저장 완료 결과를 확인하세요."); return true;
        }
        rollback(); workspaceGeneration_=before.generation; sceneHistory_.setAcceptedState(before); stateDirty_=wasDirty;
        projectEditSaveError_=E_FAIL; status(L"일괄 정렬을 준비하지 못해 원래 순서를 유지했습니다."); return false;
    }
}
ProjectEditResult Probe::applyProjectEdit(const ProjectEditRequest& request) {
    const auto reject=[](HRESULT code,const wchar_t* message) {
        return ProjectEditResult{code,ProjectEditPhase::Rejected,false,message};
    };
    if (!controls_ || GetWindowThreadProcessId(controls_,nullptr)!=GetCurrentThreadId())
        return reject(RPC_E_WRONG_THREAD,L"내부 편집은 native 장면 스레드에서 호출해야 합니다.");
    if (std::holds_alternative<ProjectSetLoadOrder>(request.value) || std::holds_alternative<ProjectSetOrdersInLayer>(request.value))
        return reject(E_ACCESSDENIED,L"ORDER_MANAGED: 객체 메뉴의 앞뒤 이동 명령을 사용하세요.");
    if (const auto* patch=std::get_if<ProjectPatchProperty>(&request.value);patch && patch->property==ProjectProperty::Order)
        return reject(E_ACCESSDENIED,L"ORDER_MANAGED: 객체 메뉴의 앞뒤 이동 명령을 사용하세요.");
    const bool orderBatch=std::holds_alternative<ProjectReorderObjects>(request.value);
    const bool slotItemBatch=std::holds_alternative<ProjectSetSlotItemComponents>(request.value);
    const bool imageCopyBatch=std::holds_alternative<ProjectCopyImageComponent>(request.value);
    const bool componentBatch=std::holds_alternative<ProjectBatchComponentEdit>(request.value);
    const bool scriptEdit=std::holds_alternative<ProjectEditAssetScript>(request.value);
    if ((orderBatch || slotItemBatch || imageCopyBatch || componentBatch) &&
        (request.intent!=FieldEditIntent::Commit || !request.context))
        return reject(E_INVALIDARG,L"일괄 편집에는 현재 장면을 고정한 확정 요청이 필요합니다.");
    if (scriptEdit && (request.intent!=FieldEditIntent::Commit || !request.context))
        return reject(E_INVALIDARG,L"스크립트 구성 변경에는 현재 장면을 고정한 확정 요청이 필요합니다.");
    const bool history=std::holds_alternative<ProjectUndo>(request.value) || std::holds_alternative<ProjectRedo>(request.value);
    const bool creating=std::holds_alternative<ProjectCreateObject>(request.value) || std::holds_alternative<ProjectCreateText>(request.value) ||
        std::holds_alternative<ProjectCreateIndicatorBar>(request.value);
    const bool structural=creating || std::holds_alternative<ProjectDuplicateObject>(request.value) ||
        std::holds_alternative<ProjectRemoveObjects>(request.value);
    if (history && request.intent!=FieldEditIntent::Commit)
        return reject(E_INVALIDARG,L"되돌리기·다시 실행은 확정 명령만 허용합니다.");
    if (request.intent==FieldEditIntent::CancelPreview) return cancelProjectPreview(request);
    const auto workspace=libraryModel_.value("studioWorkspace",nlohmann::json::object());
    const auto workspaceKind=workspace.value("kind",std::string{});
    if (workspaceKind=="preset" || workspaceKind=="unsaved-preset") {
        const auto sizeIsPlacement=[&] {
            if (request.targets.size()!=1) return false;
            const auto id=*request.targets.begin();
            const auto found=std::find_if(sceneManager_.objects().begin(),sceneManager_.objects().end(),
                [id](const auto& object){return object.id==id;});
            return found!=sceneManager_.objects().end() &&
                (!found->basic.text || found->basic.text->sizeMode==TextSizeMode::Fixed);
        };
        const bool placementOnly=std::visit([&](const auto& edit) {
            using T=std::decay_t<decltype(edit)>;
            if constexpr (std::is_same_v<T,ProjectPatchProperty>) {
                switch (edit.property) {
                case ProjectProperty::Width: case ProjectProperty::Height: return sizeIsPlacement();
                case ProjectProperty::X: case ProjectProperty::Y: case ProjectProperty::Scale:
                case ProjectProperty::Rotation: case ProjectProperty::Active:
                case ProjectProperty::BehindDesktopIcons:
                case ProjectProperty::Position: case ProjectProperty::Sorting: case ProjectProperty::Order:
                    return true;
                default: return false;
                }
            } else return std::is_same_v<T,ProjectUndo> || std::is_same_v<T,ProjectRedo> ||
                std::is_same_v<T,ProjectSetTransform> || std::is_same_v<T,ProjectCentreObject> ||
                (std::is_same_v<T,ProjectSetObjectSize> && sizeIsPlacement()) ||
                std::is_same_v<T,ProjectSetActive> ||
                std::is_same_v<T,ProjectSetBehindDesktopIcons> || std::is_same_v<T,ProjectSetPosition> ||
                std::is_same_v<T,ProjectSetSortingLayer> || std::is_same_v<T,ProjectSetLoadOrder> ||
                std::is_same_v<T,ProjectSetOrdersInLayer> || std::is_same_v<T,ProjectReorderObjects>;
        },request.value);
        if (!placementOnly) {
            const auto workspaceId=workspace.value("id",std::string("studio-draft"));
            return {E_ACCESSDENIED,ProjectEditPhase::Rejected,false,
                L"프리셋 "+std::wstring(workspaceId.begin(),workspaceId.end())+
                L"에서는 에셋 내용을 편집할 수 없습니다. 에셋을 새로 만들거나 기존 에셋을 수정하세요."};
        }
    }
    const bool preview=request.intent==FieldEditIntent::Preview;
    const auto previewKey=projectPreviewKey(request);
    if (preview && !request.context) return reject(E_INVALIDARG,L"미리보기에는 고정된 편집 대상이 필요합니다.");
    if (preview && !previewKey) return reject(E_INVALIDARG,L"연속 수치 속성만 미리 반영할 수 있습니다.");
    // Foreground scene edits own their own revision. Catalog responses cannot replace that revision.
    const bool foreground=structural || (history && sceneHistory_.interactiveEnabled());
    if (!stateReady_ || closing_ || closeRequested_ || restoring_ || loading_ || librarySceneBusy() ||
        sceneHistory_.editBarrier() || sceneHistory_.traversalPending() ||
        isolationEnabled_ || uiFrozen_ || input_.contextMenuOpen() || input_.dragActive() || items_.dragActive() ||
        (libraryService_ && (!libraryInitialized_ || (!foreground && (libraryBusy_ ||
            (librarySnapshotRequest_.empty() && !environmentQueue_.inFlight() && !libraryService_->idle()))))))
        return reject(HRESULT_FROM_WIN32(ERROR_BUSY),L"진행 중인 작업이 끝난 뒤 다시 시도하세요.");
    if (!stateWritable_) return reject(E_ACCESSDENIED,L"장면 저장이 중단된 상태입니다.");
    if (workspaceGeneration_==UINT64_MAX) return reject(E_INVALIDARG,L"장면 revision이 소진되어 편집할 수 없습니다.");
    if (history) {
        if (!request.targets.empty() || request.intent!=FieldEditIntent::Commit)
            return reject(E_INVALIDARG,L"되돌리기·다시 실행은 객체 대상 없는 장면 확정 명령입니다.");
        if (request.context && (request.context->sceneId!=workspaceSceneId_ || request.context->epoch!=workspaceEpoch_ ||
            request.context->generation!=workspaceGeneration_ || request.context->objectId))
            return reject(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"편집 기록 대상 장면이 변경되었습니다.");
        return applySceneHistory(std::holds_alternative<ProjectRedo>(request.value));
    }
    const bool global=scriptEdit || slotItemBatch;
    // A scene context can still carry explicit object IDs for batch edits.
    const bool targetBatch=orderBatch || imageCopyBatch || componentBatch;
    nlohmann::json scriptWorkspace;
    std::optional<asset_edit::StudioCreationScope> creationScope;
    try {
        const auto state=workspaceSnapshot();
        scriptWorkspace=asset_script::readWorkspace(state);
        if (creating) creationScope=asset_edit::studioCreationScope(state,request.assetScriptId);
    }
    catch (...) { return reject(E_INVALIDARG,L"에셋 스크립트 구성을 읽지 못했습니다."); }
    if (selectionManager_.explicitInstance() && !request.targets.empty() && request.targets!=selectionManager_.explicitInstance()->ids) {
        const bool movesGeometry=std::visit([](const auto& edit) {
            using T=std::decay_t<decltype(edit)>;
            if constexpr (std::is_same_v<T,ProjectPatchProperty>) return edit.property==ProjectProperty::X || edit.property==ProjectProperty::Y ||
                edit.property==ProjectProperty::Scale || edit.property==ProjectProperty::Rotation || edit.property==ProjectProperty::Width || edit.property==ProjectProperty::Height;
            else return std::is_same_v<T,ProjectSetTransform> || std::is_same_v<T,ProjectCentreObject> || std::is_same_v<T,ProjectSetObjectSize>;
        },request.value);
        if (movesGeometry) return reject(E_ACCESSDENIED,L"인스턴스 전체 선택 중 일부 객체만 배치할 수 없습니다. 객체를 개별 선택한 뒤 편집하세요.");
    }
    std::optional<ObjectId> parent;
    if (const auto* create=std::get_if<ProjectCreateObject>(&request.value)) parent=create->parent;
    else if (const auto* text=std::get_if<ProjectCreateText>(&request.value)) parent=text->parent;
    else if (const auto* duplicate=std::get_if<ProjectDuplicateObject>(&request.value)) parent=duplicate->parent;
    if (request.context && (request.context->sceneId!=workspaceSceneId_ || request.context->epoch!=workspaceEpoch_ ||
        ((scriptEdit || orderBatch || slotItemBatch || imageCopyBatch || componentBatch) &&
            (request.context->objectId || request.context->generation!=workspaceGeneration_)) ||
        request.context->generation>workspaceGeneration_ || (!global && !targetBatch && (creating?
            request.context->objectId!=parent.value_or(0):request.targets!=std::set<ObjectId>{request.context->objectId}))))
        return reject(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"편집 대상이 변경되었습니다. 초안을 다시 여세요.");
    const bool multiple=std::holds_alternative<ProjectRemoveObjects>(request.value) ||
        std::holds_alternative<ProjectSetActive>(request.value) || std::holds_alternative<ProjectSetDragEnabled>(request.value) ||
        std::holds_alternative<ProjectSetDragSnapAlways>(request.value) ||
        std::holds_alternative<ProjectSetBehindDesktopIcons>(request.value) || std::holds_alternative<ProjectSetOutline>(request.value) ||
        targetBatch;
    if (((creating || global) && !request.targets.empty()) || (!creating && !global && request.targets.empty()) ||
        (!creating && !global && !multiple && request.targets.size()!=1))
        return reject(E_INVALIDARG,L"명시적인 편집 대상 범위가 필요합니다.");
    if (preview && sceneHistory_.hasPreview() && !sceneHistory_.hasPreviewField(*previewKey) && sceneHistory_.previewFieldCount()>=64)
        return reject(HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA),L"진행 중인 수치 편집을 먼저 완료하세요.");
    auto suspended=preview?std::vector<ProjectEditRequest>{}:suspendProjectPreviews();
    if (!stateWritable_) return reject(E_ACCESSDENIED,L"확정 장면을 복구하지 못해 편집을 중단했습니다.");
    struct Resume {
        Probe& probe; std::vector<ProjectEditRequest> fields; std::optional<PreviewKey> completed;
        ~Resume() { if (!fields.empty()) try { probe.resumeProjectPreviews(std::move(fields),completed); } catch (...) { probe.stateWritable_=false; } }
    } resume{*this,std::move(suspended),{}};
    const auto& indices=sceneCache_.hierarchy(sceneManager_.objects(),sceneManager_.graph()).indices;
    if (auto failure=SceneEditSystem::validateTargets(request,sceneManager_.objects(),indices,parent)) return *failure;
    if (const auto* component=std::get_if<ProjectEditComponent>(&request.value);
        component && component->type==ComponentType::AudioPlayback) {
        if (pendingAudioEditReceipt_)
            return reject(HRESULT_FROM_WIN32(ERROR_BUSY),L"진행 중인 음원 등록이 끝난 뒤 다시 시도하세요.");
        if (component->operation==ComponentOperation::Add || component->operation==ComponentOperation::Update)
        if (const auto* audio=std::get_if<AudioPlaybackComponent>(&component->value);audio && !audio->path.empty())
            return queueAudioComponentEdit(request);
    }
    const auto previousScript=assetCreationScript_;
    const auto previousCloneOwners=std::move(assetCloneOwners_);
    assetCreationScript_=creationScope?creationScope->scriptId:request.assetScriptId;
    if (assetCreationScript_.empty() && scriptWorkspace.is_object() && request.targets.size()==1)
        assetCreationScript_=asset_script::objectOwner(scriptWorkspace,*request.targets.begin());
    assetCloneOwners_.clear();
    struct ScriptScope { Probe& probe;std::string script;std::map<ObjectId,std::string> clones;
        ~ScriptScope(){probe.assetCreationScript_=std::move(script);probe.assetCloneOwners_=std::move(clones);} }
        scriptScope{*this,previousScript,std::move(previousCloneOwners)};
    const auto previousSelection=selectionManager_.ids();
    const auto previousPrimary=hasSelection()?std::optional(selected().id):std::nullopt;
    if (preview) beginProjectPreview();
    // These are the command's explicit targets, never the status panel's viewed
    // object. Keep exact IDs here: interactive selection would promote an owned
    // Item to its Slot and could edit a different object than the caller named.
    if (!creating && !global && !targetBatch) {
        selectionManager_.setIds(request.targets);
        selectionManager_.setPrimaryIndex(indices.at(*request.targets.begin()));
    }
    const auto beforeMessage=statusText_;
    projectEditSaveError_=S_OK;
    const bool previousProjectEdit=projectEditActive_;
    const bool previousStructuralEdit=projectStructuralEditActive_;
    projectEditActive_=true;
    projectStructuralEditActive_=structural;
    struct ProjectEditScope { Probe& probe; bool previous,previousStructural;
        ~ProjectEditScope(){probe.projectEditActive_=previous;probe.projectStructuralEditActive_=previousStructural;}
    } projectEditScope{*this,previousProjectEdit,previousStructuralEdit};
    if (sceneHistory_.interactiveEnabled() && sceneHistory_.acceptedSnapshot())
        workspaceLibraryMetadata_=sceneHistory_.acceptedSnapshot()->libraryMetadata();
    if (preview) { sceneHistory_.setPreviewApplying(true); sceneHistory_.clearPreviewChanged(); }
    struct PreviewScope { SceneEditSystem& edit; ~PreviewScope(){edit.setPreviewApplying(false);} } previewScope{sceneHistory_};
    bool accepted=false;
    try { accepted=std::visit([&](const auto& edit)->bool {
        using T=std::decay_t<decltype(edit)>;
        if constexpr (std::is_same_v<T,ProjectCreateObject>) return newObject(edit.initialComponent,std::nullopt,edit.parent);
        else if constexpr (std::is_same_v<T,ProjectCreateIndicatorBar>) return createIndicatorBar(edit.style);
        else if constexpr (std::is_same_v<T,ProjectSetIndicatorBar>) return applyIndicatorBarConfig(edit.value,edit.updateMs);
        else if constexpr (std::is_same_v<T,ProjectSetIndicatorBarManualPercent>) return applyIndicatorBarManualPercent(edit.value);
        else if constexpr (std::is_same_v<T,ProjectCreateText>) return newObject(ComponentType::Text,edit.value,edit.parent);
        else if constexpr (std::is_same_v<T,ProjectSetText>) return applyText(edit.value);
        else if constexpr (std::is_same_v<T,ProjectPatchText>) return patchText(edit.value);
        else if constexpr (std::is_same_v<T,ProjectSetChildSize>) return applyChildSize(edit.value);
        else if constexpr (std::is_same_v<T,ProjectEditAssetScript>) {
            auto declaration=edit;
            if (declaration.operation==AssetScriptOperation::SetUserControls)
                declaration.userControls=LibraryManager::canonicalUserControls(workspaceSnapshot(),declaration.userControls);
            if (declaration.operation==AssetScriptOperation::SetComponentControls)
                declaration.componentControls=LibraryManager::canonicalComponentControls(declaration.componentControls);
            auto candidate=asset_script::editWorkspace(workspaceSnapshot(),declaration);
            if (declaration.operation==AssetScriptOperation::SetCommonOptions) {
                asset_common::validateEditedDefaults(declaration.commonOptions);
                asset_common::applyDefaults(candidate,asset_script::readWorkspace(candidate).at("scripts"));
            }
            if (candidate.libraryMetadata==workspaceLibraryMetadata_) return true;
            workspaceLibraryMetadata_=candidate.libraryMetadata;saveState();return SUCCEEDED(projectEditSaveError_);
        }
        else if constexpr (std::is_same_v<T,ProjectPatchImageShadow>) return patchImageShadow(edit.value);
        else if constexpr (std::is_same_v<T,ProjectSetImageFilterMode>) return setImageFilterMode(edit.value);
        else if constexpr (std::is_same_v<T,ProjectSetImageNineSlice>) return setImageNineSlice(edit.value);
        else if constexpr (std::is_same_v<T,ProjectPatchImageNineSlice>) return patchImageNineSlice(edit.value);
        else if constexpr (std::is_same_v<T,ProjectDuplicateObject>) return duplicateObject(edit.parent);
        else if constexpr (std::is_same_v<T,ProjectRemoveObjects>) return removeObject();
        else if constexpr (std::is_same_v<T,ProjectConfigureObject>) return configureObject(edit.value);
        else if constexpr (std::is_same_v<T,ProjectSetObjectSize>) return applyObjectSize(*request.targets.begin(),edit.width,edit.height);
        else if constexpr (std::is_same_v<T,ProjectPatchProperty>) return applyProjectProperty(edit,request.targets.empty()?std::nullopt:std::optional(*request.targets.begin()));
        else if constexpr (std::is_same_v<T,ProjectSetTransform>) return applyFields(edit);
        else if constexpr (std::is_same_v<T,ProjectCentreObject>) {
            if (selectedSlotGrid()) return false;
            cancelDrag();
            auto next=selected().object;
            const auto viewport=screen_.forMonitor(next.monitorId);
            next.x=sceneManager_.graph().parent(selected().id)?0:viewport.width()/2;
            next.y=sceneManager_.graph().parent(selected().id)?0:viewport.height()/2;
            if (!place(next)) return false;
            fields(); saveState(); status(L"객체를 중앙으로 이동했습니다."); return true;
        }
        else if constexpr (std::is_same_v<T,ProjectSetActive>) return setObjectsActive(request.targets,edit.value);
        else if constexpr (std::is_same_v<T,ProjectSetDragEnabled>) return setObjectsDragEnabled(request.targets,edit.value);
        else if constexpr (std::is_same_v<T,ProjectSetDragSnapAlways>) return setObjectsDragSnapAlways(request.targets,edit.value);
        else if constexpr (std::is_same_v<T,ProjectSetBehindDesktopIcons>) return setObjectsBehindDesktopIcons(request.targets,edit.value);
        else if constexpr (std::is_same_v<T,ProjectSetOutline>) return applyOutlineToggle(edit.value);
        else if constexpr (std::is_same_v<T,ProjectSetPosition>) return applyObjectPosition(edit.value);
        else if constexpr (std::is_same_v<T,ProjectSetLoadOrder>) return applyLoadOrder(edit.value);
        else if constexpr (std::is_same_v<T,ProjectSetOrdersInLayer>) return applyOrdersInLayer(edit.assignments);
        else if constexpr (std::is_same_v<T,ProjectReorderObjects>) return applyReorderObjects(request.targets,edit.operation);
        else if constexpr (std::is_same_v<T,ProjectSetSlotItemComponents>) return applySlotItemComponents(edit.containerId,edit.pairs);
        else if constexpr (std::is_same_v<T,ProjectCopyImageComponent>) return applyCopyImageComponent(edit.sourceId,request.targets,edit.containerId,edit.requireCompleteSiblingScope);
        else if constexpr (std::is_same_v<T,ProjectBatchComponentEdit>) return applyBatchComponentEdit(request.targets,edit);
        else if constexpr (std::is_same_v<T,ProjectSetSortingLayer>) return applySortingLayer(edit.value);
        else if constexpr (std::is_same_v<T,ProjectSetRectangle>) return applyRectangle(edit.value);
        else if constexpr (std::is_same_v<T,ProjectSetClickAction>) return applyClickAction(edit.value);
        else if constexpr (std::is_same_v<T,ProjectSetImage>) {
            auto* target=editableImageObject();
            if (!target || edit.path.find(L'\0')!=std::wstring::npos) return false;
            if (edit.path.empty()) return clearImage();
            if (!std::filesystem::path(edit.path).is_absolute()) return false;
            load(edit.path,target->id); return loading_;
        }
        else if constexpr (std::is_same_v<T,ProjectSetPlayback>) return setPlaybackSpeed(edit.speed);
        else if constexpr (std::is_same_v<T,ProjectSetSlotGrid>) return applySlotGrid(edit.value);
        else if constexpr (std::is_same_v<T,ProjectSetHoverTargets>) return applyHoverTargets(edit.targets);
        else if constexpr (std::is_same_v<T,ProjectEditComponent>) return setObjectComponent(edit.type,edit.operation,edit.value,edit.updateMs);
        else if constexpr (std::is_same_v<T,ProjectSetSlotSourceLink>) {
            const auto id=selected().id;
            if (!selected().slotGroup() || !selected().custom.slotPresentation ||
                !selected().custom.slotPresentation->sourceGroupId) return false;
            if (selected().custom.slotPresentation->sourceEnabled==edit.enabled) return true;
            const auto previous=selected();auto next=previous;
            next.custom.slotPresentation->sourceEnabled=edit.enabled;
            sceneManager_.replaceObject(id,std::move(next));
            sceneCache_.invalidateStructure();presentation_.invalidate();clock_.invalidateSet();
            if (!synchronizeScene()) {
                sceneManager_.replaceObject(id,previous);sceneCache_.invalidateStructure();
                presentation_.invalidate();clock_.invalidateSet();synchronizeScene();return false;
            }
            saveState();status(edit.enabled?L"슬롯 표시 원본을 연결했습니다.":L"슬롯 표시 원본을 해제했습니다.");
            return true;
        }
        else return false;
    },request.value); } catch (HRESULT code) {
        sceneHistory_.setPreviewApplying(false); if (preview) sceneHistory_.clearEmptyPreview();
        changeSelection(previousSelection,previousPrimary,true,true,editingMode()); return reject(code,L"편집값이 올바르지 않습니다.");
    } catch (...) {
        sceneHistory_.setPreviewApplying(false); if (preview) sceneHistory_.clearEmptyPreview();
        changeSelection(previousSelection,previousPrimary,true,true,editingMode()); return reject(E_INVALIDARG,L"편집값이 올바르지 않습니다.");
    }
    sceneHistory_.setPreviewApplying(false);
    if (!accepted || FAILED(projectEditSaveError_)) {
        if (preview) sceneHistory_.clearEmptyPreview();
        changeSelection(previousSelection,previousPrimary,true,true,editingMode());
        if (FAILED(projectEditSaveError_)) {
            status(L"편집 후보를 저장할 수 없어 적용하지 않았습니다.");
            return {projectEditSaveError_,ProjectEditPhase::Rejected,false,statusText_};
        }
        return {E_FAIL,ProjectEditPhase::Rejected,false,statusText_==beforeMessage?
            L"이 대상에 적용할 수 없는 편집값입니다.":statusText_};
    }
    if (preview) {
        if (!sceneHistory_.previewChanged() && sceneHistory_.previewEmpty()) {
            sceneHistory_.clearPreview(); changeSelection(previousSelection,previousPrimary,true,false,editingMode());
            return {S_FALSE,ProjectEditPhase::Preview,false,L"변경 없음"};
        }
        sceneHistory_.rememberPreviewField(*previewKey,request);
        changeSelection(previousSelection,previousPrimary,true,false,editingMode());
#if WALLPAPER_HUD_STUDIO
        if (studioValidationLive()) {
            projectStatus_.setPreviewing(true);
            textEditor_.setPreviewing(true); imageEditor_.setPreviewing(true);
        }
#endif
        auto receipt=projectEditTarget(request.targets.empty()?0:*request.targets.begin()); receipt.preview=true;
        return {S_OK,ProjectEditPhase::Preview,false,L"미리보기 · 저장 전",receipt};
    }
    resume.completed=previewKey;
    refreshInstanceSelection();
    refreshProjectStatus();
    const auto id=request.targets.empty()?0:*request.targets.begin();
    const auto receipt=projectEditTarget(id);
    const bool durable=!loading_ && sceneHistory_.durableState() && sceneHistory_.durableState()->sceneId==receipt.sceneId && sceneHistory_.durableState()->generation>=receipt.generation;
    ProjectEditResult result{S_OK,loading_ || restoring_?ProjectEditPhase::Queued:ProjectEditPhase::Applied,durable,statusText_,receipt};
    return finishProjectEdit(request,std::move(result));
}

ProjectEditResult Probe::finishProjectEdit(const ProjectEditRequest& request,ProjectEditResult result) {
    auto admission=sceneHistory_.admitImageEdit(request,std::move(result),restoring_,loading_,loadingObject_,
        restoreSelection_,sceneManager_.objects(),projectEditTarget(0),generation_);
    if (admission.cleanup!=SceneEditSystem::ImageAdmissionCleanup::None) {
        ++generation_; loader_->cancel(); loading_=false; loadingObject_.reset();loadingBatchImage_.reset();
        if (admission.cleanup==SceneEditSystem::ImageAdmissionCleanup::RestoreComposition) {
            restoring_=false; restoreQueue_.clear();
            if (sceneHistory_.acceptedState()) applyLibraryScene(*sceneHistory_.acceptedState(),sceneHistory_.acceptedImages(),false);
            stateUi(true);
        }
    }
    try { logEvent(FAILED(admission.result.code)?LogLevel::Error:LogLevel::Info,"scene","typed_edit_result",
        {{"editTypeIndex",request.value.index()},{"targetCount",request.targets.size()},
            {"sceneId",workspaceSceneId_},{"generation",workspaceGeneration_},
            {"phase",static_cast<unsigned>(admission.result.phase)},
            {"durable",admission.result.durable},{"hresult",static_cast<std::int32_t>(admission.result.code)},
            {"errorCode",FAILED(admission.result.code)?"SCENE_EDIT_FAILED":""}}); } catch (...) {}
    return admission.result;
}

bool Probe::canAllocateObjects(std::size_t count) {
    try { sceneManager_.requireIdCapacity(count); return true; }
    catch (...) { status(L"객체 ID 할당 범위가 소진되어 원본 장면을 유지합니다."); return false; }
}
bool Probe::attachCreatedObject(ObjectId root,ObjectId parent,bool preserveDisplay) {
    const auto& indices=sceneCache_.hierarchy(sceneManager_.objects(),sceneManager_.graph()).indices;
    if (!indices.contains(root) || !indices.contains(parent)) return false;
    auto attached=sceneManager_.graph();
    if (!attached.connect(parent,root)) {
        status(L"새 객체를 부모에 연결할 수 없습니다. 순환·역할·슬롯 소유 관계를 확인하세요."); return false;
    }
    ParentDisplayMap display;
    if (!preserveDisplay) {
        auto changes=sceneParentDisplayChanges(sceneManager_.objects(),sceneManager_.graph(),attached,
            [](const auto& object)->const Object& { return object.object; });
        if (!changes) { status(L"부모·자식 표시 설정을 확인할 수 없어 추가하지 않았습니다."); return false; }
        display=std::move(*changes);
    }
    sceneManager_.replaceGraph(std::move(attached));
    for (const auto& [id,value]:display) sceneManager_.applyParentDisplay(id,value);
    sceneCache_.invalidateStructure(); presentation_.invalidate(); return true;
}
bool Probe::duplicateObject(std::optional<ObjectId> parent) {
    if (!sceneHistory_.previewApplying()) cancelProjectPreviews();
    if (packWorkspace()) { status(L"프리셋에서는 객체 내용을 복제할 수 없습니다. 에셋을 열어 새 개정으로 저장하세요."); return false; }
    if (!hasSelection() || closing_ || restoring_) return false;
    advanceAnimations(true);
    cancelDrag();
    const auto oldIndex = selectionManager_.primaryIndex(); const auto oldObjects=sceneManager_.copyObjects(); const auto oldGraph=sceneManager_.graph(); const auto oldSelection=selectionManager_.ids();
    const auto originalMetadata=workspaceLibraryMetadata_;
    const auto scriptWorkspace=asset_script::readWorkspace(workspaceSnapshot());
    const auto world=worldTransforms(true); if (!world) return false;
    if (parent && !world->contains(*parent)) return false;
    const auto root=selected().id;
    const auto owned=sceneSubtree(sceneManager_.graph(),root);
    if (sceneManager_.objects().size()+owned.size()>4096) { status(L"장면의 객체 저장 한도(4096개)를 초과합니다."); return false; }
    if (!canAllocateObjects(owned.size())) return false;
    const auto oldParticleEvents=sceneManager_.eventBindings();
    std::map<ObjectId,ObjectId> copiedIds;
    std::vector<SceneObject> copies;
    const auto& hierarchy=sceneCache_.hierarchy(sceneManager_.objects(),sceneManager_.graph());
    const auto append=[&](ObjectId source) {
        auto copy=sceneManager_.objects()[hierarchy.indices.at(source)]; copy.id=sceneManager_.reserveId();
        copy.name=defaultObjectName(copy);
        if (source==root) {
            // Translate the source pose into the requested parent's monitor/local space.
            auto pose=world->at(source);
            const auto* parentPose=parent?&world->at(*parent):nullptr;
            if (parentPose) {
                const auto& inherited=*parentPose;
                const auto from=screen_.forMonitor(pose.monitorId),to=screen_.forMonitor(inherited.monitorId);
                const auto centre=to.toLogical(from.toPixels({pose.x,pose.y}));
                pose.x=centre.x; pose.y=centre.y; pose.scale*=from.layoutFactor()/to.layoutFactor();
                pose.monitorId=inherited.monitorId; pose=relativeTransform(pose,inherited);
            }
            offsetDuplicateRoot(pose,parentPose);
            copy.object.x=pose.x; copy.object.y=pose.y; copy.object.scale=pose.scale;
            copy.object.rotation=pose.rotation;
            copy.object.position=pose.position; copy.object.behindDesktopIcons=pose.behindDesktopIcons;
            copy.object.monitorId=pose.monitorId;
            if (auto slot=copy.slot()) slot->cell.reset();
        }
        copiedIds.emplace(source,copy.id);
        if (scriptWorkspace.is_object()) assetCloneOwners_[copy.id]=asset_script::objectOwner(scriptWorkspace,source);
        copies.push_back(std::move(copy));
    };
    append(root);
    for (auto source:owned) if (source!=root) append(source);
    for (auto& copy:copies) {
        if (copy.basic.clickAction) remapObjectAction(*copy.basic.clickAction,copiedIds,false);
        if (auto* group=copy.slotGroup()) remapObjectGroupReferences(*group,copiedIds);
        if (copy.custom.slotPresentation) {
            auto& rule=*copy.custom.slotPresentation;
            if (scriptWorkspace.is_object() && rule.sourceGroupId &&
                !copiedIds.contains(*rule.sourceGroupId) && !asset_script::objectOwner(scriptWorkspace,*rule.sourceGroupId).empty()) {
                // Cross-file references inside the same asset remain valid;
                // only references internal to the cloned subtree receive IDs.
            } else SlotManager::remapSlotPresentationReferences(rule,copiedIds);
        }
        if (auto* send=copy.hoverSend()) for (auto& target:send->targetIds)
            if (const auto found=copiedIds.find(target);found!=copiedIds.end()) target=found->second;
        if (copy.custom.item && copy.custom.item->tooltip)
            remapItemTooltipReferences(*copy.custom.item->tooltip,copiedIds);
        if (copy.custom.indicatorBar) remapIndicatorBarReferences(*copy.custom.indicatorBar,copiedIds);
        if (copy.custom.slot) remapSlotItemSizeReference(*copy.custom.slot,copiedIds);
        if (copy.basic.childSize && copy.basic.childSize->childId) {
            const auto target=copiedIds.find(copy.basic.childSize->childId);
            if (target==copiedIds.end()) {
                status(L"복제 대상의 자식 크기 연결이 복제 범위 밖을 가리킵니다.");return false;
            }
            copy.basic.childSize->childId=target->second;
        }
    }
    const auto links=sceneManager_.graph().links();
    const auto rollback=[&] {
        sceneManager_.replaceScene(oldObjects,oldGraph); selectionManager_.setPrimaryIndex(oldIndex); selectionManager_.setIds(oldSelection);
        sceneManager_.setParticleState(sceneManager_.particleDefinitions(),oldParticleEvents);
        auto restored=workspaceSnapshot();restored.libraryMetadata=originalMetadata;
        asset_script::retainHighwater(restored,workspaceSnapshot());workspaceLibraryMetadata_=std::move(restored.libraryMetadata);
        sceneCache_.invalidateStructure(); synchronizeScene();
    };
    try {
        auto candidateObjects=sceneManager_.copyObjects(); auto candidateGraph=sceneManager_.copyGraph();
        for (const auto& copy:copies) if (!candidateGraph.add(copy.id)) throw E_INVALIDARG;
        for (const auto& link:links) if (copiedIds.contains(link.parent) && copiedIds.contains(link.child))
            if (!candidateGraph.connect(copiedIds.at(link.parent),copiedIds.at(link.child))) throw E_INVALIDARG;
        selectionManager_.setPrimaryIndex(sceneManager_.objects().size()); selectionManager_.setIds({copiedIds.at(root)});
        candidateObjects.insert(candidateObjects.end(),std::make_move_iterator(copies.begin()),std::make_move_iterator(copies.end()));
        sceneManager_.replaceScene(std::move(candidateObjects),std::move(candidateGraph));
        sceneManager_.cloneParticleEventBindings(copiedIds);
        if (scriptWorkspace.is_object() || originalMetadata.find(gallery_scene::metadataKey)!=std::string::npos) {
            auto snapshot=workspaceSnapshot();
            if (scriptWorkspace.is_object()) asset_common::cloneTargets(snapshot,copiedIds);
            if (gallery_scene::hasLayer(snapshot)) {
                auto metadata=gallery_scene::metadata(snapshot);
                for (const auto& [source,copy]:copiedIds) {
                    const auto* old=sceneManager_.find(source);
                    const auto* created=sceneManager_.find(copy);
                    if (old && created)
                        gallery_scene::assignObjectLayer(metadata,saveObject(*created),gallery_scene::copyObjectLayer(metadata,saveObject(*old)));
                }
                snapshot.libraryMetadata=metadata.dump();
            }
            workspaceLibraryMetadata_=std::move(snapshot.libraryMetadata);
        }
        // A sibling copy already contains the source subtree's stored display options.
        // Keeping the source parent must retain its copied Position and layer.
        if (parent && !attachCreatedObject(copiedIds.at(root),*parent,parent==oldGraph.parent(root))) { rollback(); return false; }
        maintainSlots();
        if (!resolveLiveChildSizes()) { rollback();status(L"복제한 자식 크기 연결을 적용하지 못했습니다.");return false; }
        if (FAILED(slotPreparationError_) || !synchronizeScene()) { rollback(); return false; }
    } catch (...) {
        rollback(); status(L"복제 후보를 준비하지 못해 원래 장면을 유지했습니다."); return false;
    }
    ++generation_; loader_->cancel(); loadingAirEmptyRequest_.reset(); loadingBatchImage_.reset(); loading_ = false; selectionInformation(); fields(); actionFields();
    status(L"객체와 모든 하위 객체를 복제했습니다. 이미지 자원과 렌더러는 공유합니다.");
    if (!loadMissingSlotImages()) saveState();
    return true;
}

bool Probe::newObject(std::optional<ComponentType> initialComponent,std::optional<TextComponent> initialText,
    std::optional<ObjectId> parent,bool keepSelection) {
    if (!sceneHistory_.previewApplying()) cancelProjectPreviews();
    if (packWorkspace()) { status(L"프리셋에는 미소속 객체를 추가할 수 없습니다. 에셋을 새로 만들거나 기존 에셋을 수정하세요."); return false; }
    if (closing_ || restoring_ || isolationEnabled_) return false;
    cancelDrag(); ++generation_; loader_->cancel(); loadingAirEmptyRequest_.reset(); loadingBatchImage_.reset(); loading_=false;
    const auto required=1;
    if (sceneManager_.objects().size()+required>4096) { status(L"장면의 객체 저장 한도(4096개)를 초과합니다."); return false; }
    if (!canAllocateObjects(required)) return false;
    const auto id=sceneManager_.reserveId();
    auto object=SceneObject::create(id);
    if (initialText) {
        if (!initialText->valid()) return false;
        try {
            std::shared_ptr<std::recursive_mutex> fontMutex;
            std::unique_lock<std::recursive_mutex> fontLock;
            if (!initialText->font.path.empty()) {
                const auto root=stateFile_.empty()?favoritesPath().parent_path():std::filesystem::path(stateFile_).parent_path();
                // Block a pending font collector until prepare owns its final lease.
                fontMutex=profileMutex(root); fontLock=std::unique_lock(*fontMutex);
                initialText->font=importTextFont(root,initialText->font);
            }
        } catch (HRESULT code) {status(L"텍스트와 폰트를 준비하지 못했습니다. "+hresultText(code));return false;}
          catch (...) {status(L"텍스트와 폰트를 준비하지 못했습니다.");return false;}
    }
    object.object.x=parent?0:screen_.width()/2; object.object.y=parent?0:screen_.height()/2;
    if (const auto* primary=screen_.monitor({})) object.object.monitorId=primary->id;
    if (initialComponent && (*initialComponent==ComponentType::Slot || *initialComponent==ComponentType::Item ||
        *initialComponent==ComponentType::HoverReceive)) {
        object.basic.image.emplace();
        object.basic.image->width=object.basic.image->height=*initialComponent==ComponentType::Slot?60:64;
        if (*initialComponent!=ComponentType::Slot) object.basic.image->animation.emplace();
        if (*initialComponent==ComponentType::Item && parent && assetSceneActive()) {
            const auto* destination=sceneManager_.find(*parent);
            if (destination && destination->slot() && destination->componentEnabled(ComponentType::Slot)) {
                std::optional<std::array<double,3>> commonStyle;
                for (const auto& peer:sceneManager_.objects()) {
                    if (!peer.item() || !peer.componentEnabled(ComponentType::Item)) continue;
                    const auto owner=sceneManager_.graph().parent(peer.id);
                    const auto* slot=owner?sceneManager_.find(*owner):nullptr;
                    if (!slot || !slot->slot() || !slot->componentEnabled(ComponentType::Slot)) continue;
                    const std::array style{peer.object.width,peer.object.height,peer.object.scale};
                    if (!commonStyle) commonStyle=style;
                    else if (*commonStyle!=style) {commonStyle.reset();break;}
                }
                if (commonStyle) {
                    object.basic.image->width=(*commonStyle)[0];
                    object.basic.image->height=(*commonStyle)[1];
                    object.object.scale=(*commonStyle)[2];
                }
            }
        }
    }
    if (initialComponent) {
        auto candidate=workspaceSnapshot();
        candidate.objects.push_back(saveObject(object));candidate.nextObjectId=sceneManager_.nextObjectId();
        ComponentValue value;
        if (*initialComponent==ComponentType::Text && initialText) value=*initialText;
        if (*initialComponent==ComponentType::HoverReceive) {
            value=HoverReceiveComponent{HoverReceiveKind::HoverDisplay,HoverDisplayMode::FollowHoveredObject};
            object.object.active=false;object.object.leftClickAllowed=false;object.object.dragAllowed=false;object.object.rightClickAllowed=false;object.object.hoverEnabled=false;
            candidate.objects.back()=saveObject(object);
        }
        const auto edit=editObjectComponent(candidate,id,*initialComponent,ComponentOperation::Add,value);
        if (FAILED(edit.code)) {status(L"새 컴포넌트를 준비하지 못했습니다. "+hresultText(edit.code));return false;}
        const auto found=std::find_if(edit.candidate.objects.begin(),edit.candidate.objects.end(),
            [id](const auto& saved){return saved.id==id;});
        if (found==edit.candidate.objects.end()) return false;
        object=restoreObject(*found);object.name=defaultObjectName(object);
        if (object.basic.text) {
            std::wstring error;const auto code=prepareObjectText(object,error);
            if (FAILED(code)) {status(error);return false;}
        }
    }
    const auto previous=selectionManager_.primaryIndex(); const auto previousObjects=sceneManager_.copyObjects(); const auto previousGraph=sceneManager_.graph(); const auto previousSelection=selectionManager_.ids();
    const auto rollback=[&] {
        sceneManager_.replaceScene(previousObjects,previousGraph); selectionManager_.setPrimaryIndex(previous); selectionManager_.setIds(previousSelection);
        sceneCache_.invalidateStructure(); synchronizeScene(); fields();
    };
    const auto root=object.id;
    try {
        if (!sceneManager_.appendObject(std::move(object))) throw E_INVALIDARG;
        selectionManager_.setPrimaryIndex(sceneManager_.objects().size()-1); selectionManager_.setIds({root});
        maintainSlots();
        if (FAILED(slotPreparationError_)) { rollback(); return false; }
        if (parent) {
            if (!attachCreatedObject(root,*parent)) { rollback(); return false; }
            maintainSlots();
        }
        if (FAILED(slotPreparationError_) || !resolveLiveChildSizes() || !synchronizeScene()) {
            rollback(); status(L"새 객체를 표시하지 못했습니다."); return false;
        }
    } catch (...) {
        rollback(); status(L"새 객체 후보를 준비하지 못해 원래 장면을 유지했습니다."); return false;
    }
    if (keepSelection) {
        selectionManager_.setIds(previousSelection);
        selectionManager_.setPrimaryIndex(previous);
    }
    selectionInformation(); fields(); actionFields();
    if (!loadMissingSlotImages()) saveState();
    if (keepSelection && FAILED(projectEditSaveError_)) return false;
    status(L"새 객체를 추가했습니다.");
    return true;
}

bool Probe::applyHoverTargets(std::vector<ObjectId> targets) {
    if (!hasSelection() || !selected().hoverSend() || closing_ || restoring_ || isolationEnabled_) return false;
    const auto& indices=sceneCache_.hierarchy(sceneManager_.objects(),sceneManager_.graph()).indices;
    std::set<ObjectId> unique;
    for (const auto id:targets) {
        const auto found=indices.find(id);
        if (!unique.insert(id).second || found==indices.end()) {
            status(L"호버 호출 대상 객체가 없습니다."); return false;
        }
    }
    auto next=*selected().hoverSend();
    if (next.targetIds==targets) return true;
    next.targetIds=std::move(targets);
    return setObjectComponent(ComponentType::HoverSend,ComponentOperation::Update,next);
}
