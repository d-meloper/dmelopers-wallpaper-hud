HRESULT Probe::previewObjectGroupCount(ObjectId id,unsigned countX,unsigned countY,std::string owner) {
    const auto* object=sceneManager_.find(id);
    const auto* group=object?object->slotGroup():nullptr;
    if (!group || !group->publicPrefab || !group->templateId || owner.empty()) return E_INVALIDARG;
    if (countX==group->countX && countY==group->countY) {
        clearObjectGroupCountPreview();
        return S_OK;
    }
    try {
        ObjectGroupCountPreview next;
        next.groupId=id;
        next.epoch=workspaceEpoch_;
        next.generation=workspaceGeneration_;
        next.owner=std::move(owner);
        const auto& accepted=sceneHistory_.acceptedSnapshot();
        const auto* before=sceneHistory_.acceptedState();
        if (!before || !accepted || !userEditBindings_ || before->sceneId!=workspaceSceneId_ ||
            before->generation!=workspaceGeneration_ || accepted->generation()!=workspaceGeneration_) return E_ACCESSDENIED;
        const auto origins=objectEditorVerifiedGroupOriginAdditions(*userEditBindings_,*accepted,id);
        next.prepare(*before,sceneHistory_.objectGroupSession(),sceneManager_.objects(),countX,countY,origins);
        next.layout.setDetailSceneDisplay(detailSceneDisplay());
        if (!next.layout.displayedWorld(next.objects,next.graph,screen_,OutlineStyle{}.width)) return E_INVALIDARG;
        auto previous=std::exchange(objectGroupCountPreview_,std::optional(std::move(next)));
        editorRenderCache_.clear();
        try { if (synchronizeScene(SceneSync::EditorPreview)) return S_OK; } catch (...) {}
        objectGroupCountPreview_=std::move(previous);
        editorRenderCache_.clear();
        try { synchronizeScene(SceneSync::EditorPreview); } catch (...) {}
        return E_FAIL;
    } catch (HRESULT code) { return code; }
      catch (const std::bad_alloc&) { return E_OUTOFMEMORY; }
      catch (...) { return E_INVALIDARG; }
}

void Probe::clearObjectGroupCountPreview(bool repaint) {
    if (!objectGroupCountPreview_) return;
    objectGroupCountPreview_.reset();
    editorRenderCache_.clear();
    if (repaint && stateReady_ && !closing_ && !closeRequested_ && !restoring_)
        try { synchronizeScene(SceneSync::EditorPreview); } catch (...) {}
}

ObjectGroupCountPreview* Probe::activeObjectGroupCountPreview() {
    if (!objectGroupCountPreview_ || !editMode_ || closing_ || closeRequested_ || restoring_ || loading_ ||
        uiFrozen_ || isolationEnabled_ || objectEditorPending_ || objectEditorWaitingForBindings_ ||
        objectGroupCountPreview_->epoch!=workspaceEpoch_ || objectGroupCountPreview_->generation!=workspaceGeneration_ ||
        selectionManager_.ids().size()!=1 || !selectionManager_.ids().contains(objectGroupCountPreview_->groupId)) return nullptr;
    return &*objectGroupCountPreview_;
}

std::optional<PixelRect> Probe::paintObjectGroupCountPreview(ObjectGroupCountPreview& preview,const TransformMap& liveWorld,
    const SlotPresentationView& liveSlots,std::array<std::vector<RenderItem>,sceneSurfaceCount>& items,
    std::array<std::vector<Geometry>,sceneSurfaceCount>& placements) {
    auto& objects=preview.objects;
    const auto liveObjects=sceneManager_.objects();
    const auto& liveIndices=sceneCache_.hierarchy(liveObjects,sceneManager_.graph()).indices;
    const auto& graph=preview.graph;
    auto& layout=preview.layout;
    // A candidate stores authored Active values. Apply the current subscene before selecting paint.
    layout.setDetailSceneDisplay(detailSceneDisplay());
    const auto world=layout.displayedWorld(objects,graph,screen_,OutlineStyle{}.width);
    if (!world) return {};
    const auto& hierarchy=layout.hierarchy(objects,graph);
    const auto detail=activeDetailSceneId();
    const auto& detailRegistry=liveDetailSceneRegistry();
    const auto detailOwnsPaint=[&](ObjectId id) {
        return detail && detail_scene::contentAncestor(detailRegistry,graph,id)==detail;
    };
    const auto slots=layout.slotPresentation(objects,graph);
    const auto& order=layout.renderOrder(objects,graph,screen_);
    const auto& geometry=layout.geometries(objects,graph,screen_);
    auto redraw=preview.changed;
    redraw.insert(preview.groupId);
    for (const auto& [id,pose]:*world) {
        const auto old=liveWorld.find(id);
        if (old==liveWorld.end() || old->second!=pose) redraw.insert(id);
    }
    for (const auto& object:objects) if (object.slot() && object.componentEnabled(ComponentType::Slot)) {
        const auto source=slots->sourceSlot(object.id);
        const auto sourceItem=source?activeSlotItem(objects,graph,hierarchy.indices,*source):std::nullopt;
        if (source!=liveSlots.sourceSlot(object.id) || slots->itemScale(object.id)!=liveSlots.itemScale(object.id) ||
            (source && redraw.contains(*source)) || (sourceItem && redraw.contains(*sourceItem))) {
            redraw.insert(object.id);
            if (const auto owned=activeSlotItem(objects,graph,hierarchy.indices,object.id)) redraw.insert(*owned);
        }
    }

    std::array<std::vector<RenderItem>,sceneSurfaceCount> paint;
    const auto compose=[&](std::size_t index,Object pose,double itemScale,const ScenePaintOrder& paintOrder,
        std::optional<ObjectId> alias) {
        auto& object=objects[index];
        // Sample the accepted GIF before composing the image and its shadow.
        auto& image=object.basic.image;
        if (image && image->image && image->image->animated()) {
            if (const auto found=liveIndices.find(object.id);found!=liveIndices.end()) {
                const auto& liveImage=liveObjects[found->second].basic.image;
                if (liveImage && liveImage->image==image->image) image->animation=liveImage->animation;
            }
        }
        const auto layer=sceneSurface(pose);
        auto& output=paint[layer];
        const auto first=output.size();
        const auto unmodified=!alias && itemScale==1.0;
        RenderingSystem::composeObject(object,pose,pose,screen_,unmodified?geometry[index]:std::nullopt,
            !unmodified,1.0f,output,placements[layer],itemScale,{},std::nullopt,false,nullptr,objectImageFit(object));
        const bool detailOwned=detailOwnsPaint(object.id) || (alias && detailOwnsPaint(*alias));
        for (auto at=first;at<output.size();++at) {
            auto& render=output[at];
            render.detailTier=paintOrder.detailTier;
            render.detailSceneOwned=detailOwned;
            if (alias) {
                render.id=*alias;
                render.part+=linkedSlotAliasPart;
            }
            if (alias || paintOrder.slotDepth) {
                render.sortingLayer=pose.sortingLayer;
                render.loadOrder=pose.loadOrder;
                render.slotDepth=paintOrder.slotDepth;
            }
        }
    };
    for (const auto index:order) {
        const auto& object=objects[index];
        if (!redraw.contains(object.id)) continue;
        auto pose=world->at(object.id);
        const auto paintOrder=scenePaintOrder(objects,hierarchy,*world,index);
        usePaintOrder(pose,*paintOrder.pose);
        auto scale=1.0;
        if (object.item()) if (const auto slot=activeItemSlot(objects,graph,hierarchy.indices,object.id)) {
            if (slots->sourceSlot(*slot)) continue;
            scale=slots->itemScale(*slot);
            pose.scale*=scale;
        }
        compose(index,pose,scale,paintOrder,std::nullopt);
        if (const auto source=slots->sourceSlot(object.id))
            if (const auto item=activeSlotItem(objects,graph,hierarchy.indices,*source)) {
                const auto itemIndex=hierarchy.indices.at(*item);
                if (!layout.active(itemIndex)) continue;
                const auto factor=slots->itemScale(object.id);
                const auto alias=linkedItemSurfaceDisplay(pose,world->at(*source),world->at(*item),factor);
                compose(itemIndex,alias,factor,paintOrder,object.id);
            }
    }
    for (std::size_t layer=0;layer<items.size();++layer) {
        // Keep the accepted input/host coverage until the final resize. Paint
        // for new or temporarily hidden cells only belongs to this preview.
        auto& accepted=items[layer];
        std::erase_if(accepted,[&](const RenderItem& item) { return redraw.contains(item.id); });
        auto& provisional=paint[layer];
        const auto less=[](const RenderItem& left,const RenderItem& right) { return sortingLess(left,right); };
        std::stable_sort(provisional.begin(),provisional.end(),less);
        std::vector<RenderItem> merged;
        merged.reserve(accepted.size()+provisional.size());
        std::merge(std::make_move_iterator(accepted.begin()),std::make_move_iterator(accepted.end()),
            std::make_move_iterator(provisional.begin()),std::make_move_iterator(provisional.end()),std::back_inserter(merged),less);
        accepted=std::move(merged);
    }
    return layout.selectionBounds(objects,graph,screen_)[hierarchy.indices.at(preview.groupId)];
}
