// Included after Probe's declaration, inside namespace hud.
namespace {
Object presentationObject(const ScenePresentation::Pose& pose) {
    Object value;
    value.x=pose.x;value.y=pose.y;value.scale=pose.scale;value.rotation=pose.rotation;
    value.width=pose.width;value.height=pose.height;
    return value;
}
std::optional<Geometry> retainedPresentationGeometry(const RenderItem& item,const PresentationVisualBinding& binding,
    const Object& display,const Screen& screen) {
    const auto& geometry=item.geometry;
    if (!(binding.baseScale>0)) return {};
    const auto ratio=display.scale/binding.baseScale;
    const auto bounds=screen.desktopBounds();
    const Point previous{bounds.left+binding.baseCenter.x*binding.renderFactor,
        bounds.top+binding.baseCenter.y*binding.renderFactor};
    const Point current{binding.originX+display.x*binding.layoutFactor,binding.originY-display.y*binding.layoutFactor};
    const auto angle=display.rotation-binding.baseRotation;
    if (ratio==1 && current.x==previous.x && current.y==previous.y && angle==0) return geometry;
    const auto radians=std::remainder(angle,360.0)*3.14159265358979323846/180.0;
    const auto cosine=std::cos(radians),sine=std::sin(radians);
    const auto dx=(geometry.pivotPixels.x-previous.x)*ratio,dy=(geometry.pivotPixels.y-previous.y)*ratio;
    const Point pivot{current.x+dx*cosine-dy*sine,current.y+dx*sine+dy*cosine};
    const auto unit=screen.renderFactor();
    const auto left=pivot.x+(geometry.window.left+geometry.left*unit-geometry.pivotPixels.x)*ratio;
    const auto top=pivot.y+(geometry.window.top+geometry.top*unit-geometry.pivotPixels.y)*ratio;
    const auto right=pivot.x+(geometry.window.left+geometry.right*unit-geometry.pivotPixels.x)*ratio;
    const auto bottom=pivot.y+(geometry.window.top+geometry.bottom*unit-geometry.pivotPixels.y)*ratio;
    if (item.rectMask && item.outline) {
        const auto& mask=*item.rectMask;
        const auto width=mask.unclippedLocalBounds.width()*mask.stablePixelsPerLocalUnit;
        const auto height=mask.unclippedLocalBounds.height()*mask.stablePixelsPerLocalUnit;
        const auto radius=relativeOutlineWidth(item.outline->width,width,height);
        const auto padding=std::ceil(radius)+rectOutlineGuard;
        const auto padX=padding*(right-left)/width,padY=padding*(bottom-top)/height;
        auto result=rotatedPixelGeometry(left-padX,top-padY,right+padX,bottom+padY,
            screen,geometry.rotation+angle,pivot);
        if (!result) {
            if (!std::isfinite(left) || !std::isfinite(top) || !std::isfinite(right) ||
                !std::isfinite(bottom) || !std::isfinite(padX) || !std::isfinite(padY) ||
                right<=left || bottom<=top) return {};
            // Preserve only the previous clipped host reservation while the
            // entire ring is outside. Its draw pose is current, so final ink is
            // empty; re-entry replaces the window, retirement releases it.
            result=geometry;
            result->rotation=geometry.rotation+angle;result->pivotPixels=pivot;
        }
        result->left=(left-result->window.left)/unit;result->top=(top-result->window.top)/unit;
        result->right=(right-result->window.left)/unit;result->bottom=(bottom-result->window.top)/unit;
        return result;
    }
    return rotatedPixelGeometry(left,top,right,bottom,screen,geometry.rotation+angle,pivot);
}
}
Object Probe::presentationDisplay(const PresentationVisualBinding& binding) const {
    if (binding.part==slotHoverImagePart) {
        if (!binding.followSource) return {}; // The receiver fades the last committed paint on leave.
        const auto source=*binding.followSource;
        return presentation_.transform(source,presentationObject(presentation_.pose(source)));
    }
    auto display=presentation_.transform(binding.owner,presentationObject(presentation_.pose(binding.owner)));
    if (binding.aliasSource && binding.aliasSlot) {
        const auto sourceSlot=presentationObject(binding.sourceSlotPose);
        const auto source=presentation_.localTransform(*binding.aliasSource,presentationObject(presentation_.pose(*binding.aliasSource)));
        display=linkedItemSurfaceDisplay(display,sourceSlot,source,binding.itemScale);
    } else if (binding.followSource) {
        const auto& sourcePose=presentation_.pose(*binding.followSource);
        const auto source=presentation_.transform(*binding.followSource,presentationObject(sourcePose));
        display.x=source.x;display.y=source.y;
        if (sourcePose.scale>0) display.scale*=source.scale/sourcePose.scale;
        display.rotation+=source.rotation-sourcePose.rotation;
    }
    return display;
}
float Probe::presentationExternalOpacity(const PresentationVisualBinding& binding) const {
    if (presentation_.held(binding.owner) && !binding.aliasSource) return binding.frozenExternal;
    auto opacity=1.0f;
    for (const auto source:binding.relativeSources) opacity*=presentation_.localOpacity(source);
    return opacity;
}
bool Probe::registerPresentationVisuals() {
    presentationVisualEpoch_=renderer_?renderer_->presentationEpoch():0;
    presentationVisualBindings_.clear();presentationAdmissions_.clear();
    const auto& objects=sceneManager_.objects();
    presentationVisualDependents_.resize(objects.size());presentationOwnedVisuals_.resize(objects.size());
    for (auto& values:presentationVisualDependents_) values.clear();
    for (auto& values:presentationOwnedVisuals_) values.clear();
    if (!renderer_) return true;
    const auto& hierarchy=sceneCache_.hierarchy(objects,sceneManager_.graph());
    const auto world=worldTransforms();
    if (!world) return false;
    const auto aliasSnapshot=sceneCache_.slotPresentation(objects,sceneManager_.graph());
    const auto& aliases=*aliasSnapshot;
    const auto bounds=screen_.desktopBounds();
    const auto visuals=renderer_->presentationVisuals();
    presentationVisualBindings_.reserve(visuals.size());presentationUpdates_.reserve(visuals.size());
    presentationAdmissions_.reserve(visuals.size());
    for (const auto& visual:visuals) {
        if (visual.part>=64) continue;
        const auto owner=hierarchy.indices.find(visual.objectId);
        if (owner==hierarchy.indices.end() || !presentation_.present(owner->second)) continue;
        PresentationVisualBinding binding;
        binding.visual=visual.index;binding.owner=owner->second;binding.part=visual.part;binding.matrix=visual.baseTransform;
        const auto& object=objects[binding.owner];
        if ((visual.part&linkedSlotAliasPart)!=0) {
            if (const auto sourceSlot=aliases.sourceSlot(object.id)) {
                if (const auto item=activeSlotItem(objects,sceneManager_.graph(),hierarchy.indices,*sourceSlot)) {
                    binding.aliasSource=hierarchy.indices.at(*item);binding.aliasSlot=hierarchy.indices.at(*sourceSlot);
                    binding.sourceSlotPose=presentation_.pose(*binding.aliasSlot);
                    binding.itemScale=aliases.itemScale(object.id);binding.relativeSources.push_back(*binding.aliasSource);
                }
            }
        } else if (const auto* follow=sceneCache_.hoverBinding(object.id);
            follow && !follow->frozenWorld && follow->mode==HoverDisplayMode::FollowHoveredObject) {
            const auto source=hierarchy.indices.find(follow->source);
            const bool frozenSlot=visual.part==slotHoverImagePart &&
                (presentation_.held(binding.owner) || !world->contains(follow->source));
            if (source!=hierarchy.indices.end() && !frozenSlot) {
                binding.followSource=source->second;
                auto node=source->second;
                while (node!=SceneHierarchy::none && !(hierarchy.start[node]<=hierarchy.start[binding.owner] &&
                    hierarchy.end[binding.owner]<=hierarchy.end[node])) {
                    binding.relativeSources.push_back(node);node=hierarchy.parents[node];
                }
            }
        }
        const auto viewportOwner=binding.part==slotHoverImagePart && binding.followSource?
            objects[*binding.followSource].id:object.id;
        const auto viewport=screen_.forMonitor(world->at(viewportOwner).monitorId);
        binding.originX=viewport.pixels.left;binding.originY=viewport.pixels.bottom;
        binding.layoutFactor=viewport.layoutFactor();binding.renderFactor=screen_.dpi/96.0;
        const auto display=presentationDisplay(binding);
        binding.baseScale=display.scale;binding.baseRotation=display.rotation;binding.displayRotation=display.rotation;
        binding.displayPosition={display.x,display.y};binding.displayScale=display.scale;
        binding.baseCenter={(binding.originX+display.x*binding.layoutFactor-bounds.left)/binding.renderFactor,
            (binding.originY-display.y*binding.layoutFactor-bounds.top)/binding.renderFactor};
        for (const auto source:binding.relativeSources) binding.frozenExternal*=presentation_.localOpacity(source);
        if (presentation_.held(binding.owner)) {
            for (const auto& part:presentationFrames_.parts(binding.owner,object.id))
                if (part.item.part==binding.part) { binding.frozenExternal=part.externalOpacity;break; }
        }
        const auto index=presentationVisualBindings_.size();
        presentationOwnedVisuals_[binding.owner].push_back(index);
        presentationVisualDependents_[binding.owner].push_back(index);
        for (const auto source:binding.relativeSources) if (source!=binding.owner)
            presentationVisualDependents_[source].push_back(index);
        if (binding.followSource && *binding.followSource!=binding.owner &&
            std::find(binding.relativeSources.begin(),binding.relativeSources.end(),*binding.followSource)==binding.relativeSources.end())
            presentationVisualDependents_[*binding.followSource].push_back(index);
        const bool animated=presentation_.held(binding.owner) || presentation_.transformed(binding.owner) ||
            std::any_of(binding.relativeSources.begin(),binding.relativeSources.end(),[&](auto source) {
                return presentation_.held(source) || presentation_.localTransformed(source);
            });
        if (animated) { binding.admitted=true;presentationAdmissions_.push_back(binding.visual); }
        presentationVisualBindings_.push_back(std::move(binding));
    }
    presentationUpdates_.reserve(presentationVisualBindings_.size());
    presentationSampled_.reserve(presentationVisualBindings_.size());
    if (!presentationAdmissions_.empty() && renderer_->preparePresentation(presentationVisualEpoch_,presentationAdmissions_)!=S_OK)
        return false;
    completeAnimationLoopRecovery();
    // This is a registry/admission boundary, not an animation-frame pass.
    // Native loop ownership is published only after the renderer binding commits.
    return synchronizeAnimationLoopBindings();
}
bool Probe::patchPresentationVisuals() {
    if (!renderer_ || presentationVisualEpoch_!=renderer_->presentationEpoch() || presentation_.changes().lifetime ||
        presentation_.changes().appearance) return false;
    presentationUpdates_.clear();
    presentationSampled_.clear();
    const auto stamp=++presentationUpdateStamp_;
    const auto bounds=screen_.desktopBounds();
    const auto& objects=sceneManager_.objects();
    for (const auto changed:presentation_.changedIndices()) {
        if (changed>=presentationVisualDependents_.size()) return false;
        if (presentation_.changes().transform && presentationVisualDependents_[changed].empty() &&
            presentation_.present(changed)) {
            const auto& object=objects[changed];
            if (itemHasOutputContent(object) || (object.slotGroup() && object.basic.outline &&
                object.componentEnabled(ComponentType::Outline) && object.basic.outline->enabled)) {
                const auto pose=presentationObject(presentation_.pose(changed));
                // A delayed image with zero composed scale has no paint geometry yet.
                if (presentation_.transform(changed,pose).scale!=0 || presentation_.inputTransform(changed,pose).scale!=0 ||
                    presentation_.held(changed) || object.slot() || object.slotGroup() ||
                    object.basic.rectangle || object.basic.text) return false;
                const auto& graph=sceneManager_.graph();
                // A linked Slot can paint an Item with only its local presentation scale.
                if (object.item() && activeItemSlot(objects,graph,sceneCache_.hierarchy(objects,graph).indices,object.id))
                    return false;
            }
        }
        for (const auto index:presentationVisualDependents_[changed]) {
            auto& binding=presentationVisualBindings_[index];
            if (binding.updateStamp==stamp) continue;
            binding.updateStamp=stamp;
            if (!binding.admitted || !presentation_.present(binding.owner)) return false;
            PresentationUpdate update{binding.visual,presentation_.opacity(binding.owner)*presentationExternalOpacity(binding)};
            if (presentation_.changes().transform) {
                const auto display=presentationDisplay(binding);
                binding.pendingPosition={display.x,display.y};binding.pendingScale=display.scale;binding.pendingRotation=display.rotation;
                presentationSampled_.push_back(index);
                if (!(binding.baseScale>0)) return false;
                const auto ratio=display.scale/binding.baseScale;
                const Point center{(binding.originX+display.x*binding.layoutFactor-bounds.left)/binding.renderFactor,
                    (binding.originY-display.y*binding.layoutFactor-bounds.top)/binding.renderFactor};
                const auto radians=std::remainder(display.rotation-binding.baseRotation,360.0)*3.14159265358979323846/180.0;
                const auto a=ratio*std::cos(radians),b=ratio*std::sin(radians);
                const auto x=center.x-binding.baseCenter.x*a+binding.baseCenter.y*b;
                const auto y=center.y-binding.baseCenter.x*b-binding.baseCenter.y*a;
                const auto& original=binding.matrix;
                auto matrix=original;
                matrix._11=static_cast<float>(original._11*a-original._12*b);
                matrix._12=static_cast<float>(original._11*b+original._12*a);
                matrix._21=static_cast<float>(original._21*a-original._22*b);
                matrix._22=static_cast<float>(original._21*b+original._22*a);
                matrix._31=static_cast<float>(original._31*a-original._32*b+x);
                matrix._32=static_cast<float>(original._31*b+original._32*a+y);
                update.transform=matrix;
            }
            presentationUpdates_.push_back(update);
        }
    }
    if (renderer_->updatePresentation(presentationVisualEpoch_,presentationUpdates_)!=S_OK) return false;
    for (const auto index:presentationSampled_) {
        auto& binding=presentationVisualBindings_[index];
        binding.displayPosition=binding.pendingPosition;binding.displayScale=binding.pendingScale;binding.displayRotation=binding.pendingRotation;
    }
    presentation_.clearChanges();
    return true;
}
