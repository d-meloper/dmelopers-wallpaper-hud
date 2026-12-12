// Included after Probe's declaration, inside namespace hud.
bool Probe::editItemTransferAllowed(ObjectId item,ObjectId surface) const {
    if (!editMode_) return true;
    if (editGroupForObject(item) || editGroupForObject(surface)) return false;
    const auto& objects=sceneManager_.objects();
    const auto& graph=sceneManager_.graph();
    const auto& indices=sceneCache_.hierarchy(objects,graph).indices;
    const auto found=indices.find(item);
    if (found==indices.end() || !editModeMember(item)) return false;
    const auto& object=objects[found->second];
    if (!object.item() || !object.componentEnabled(ComponentType::Item) || !slotItemEditExposure(object)) return false;
    if (const auto source=activeItemSlot(objects,graph,indices,item)) {
        if (surface==item) surface=*source;
        if (!editExposed(*source) || !editExposed(surface)) return false;
        return surface==*source || sceneCache_.slotPresentation(objects,graph)->sourceSlot(surface)==source;
    }
    return surface==item && detailSceneEditAdmits(item) && directEditExposure(object);
}

DragTarget Probe::dragTargetAt(std::size_t targetIndex,bool selectionModifier,std::optional<ObjectId> displayedInputOwner,
    bool exactSelection) const {
    const auto& objects=sceneManager_.objects();
    const auto& graph=sceneManager_.graph();
    if (targetIndex>=objects.size()) return {};
    const auto& hierarchy=sceneCache_.hierarchy(objects,graph);
    const auto& object=objects[targetIndex];
    const auto& selected=editorSelectionIds();
    const auto surface=displayedInputOwner.value_or(object.id);
    const auto publicGroup=exactSelection && selected.size()>1?
        publicObjectGroupInputOwner(objects,graph,hierarchy.indices,surface):std::nullopt;
    const bool multiSelectionHandle=exactSelection && selected.size()>1 &&
        (selected.contains(object.id) || (publicGroup && selected.contains(*publicGroup)));
    // A selected Item can be a layout handle; single selection owns transfers.
    const DragContext context{interactionMode(),selectionModifier || multiSelectionHandle,isolationEnabled_};
    const auto linked=object.slot() && object.componentEnabled(ComponentType::Slot)?
        sceneCache_.slotPresentation(objects,graph)->sourceSlot(object.id):std::nullopt;
    const auto target=resolveDragTarget(objects,graph,hierarchy.indices,object.id,context,surface,linked);
    if (target.kind==DragKind::Object) return canMoveObject(target.object)?target:DragTarget{};
    if (target.kind==DragKind::ItemTransfer) {
        const auto source=activeItemSlot(objects,graph,hierarchy.indices,target.object);
        const auto dataOwner=hierarchy.interactionOwners[targetIndex];
        if (surface!=object.id && surface!=objects[dataOwner].id && surface!=source) {
            if (!source || sceneCache_.slotPresentation(objects,graph)->sourceSlot(surface)!=source) return {};
        }
        if (!editItemTransferAllowed(target.object,source?surface:object.id)) return {};
        if (source) {
            const auto index=hierarchy.indices.at(target.object);
            if (!itemHasOutputContent(objects[index]) || !sceneCache_.active(index) ||
                !presentation_.present(index) || presentation_.opacity(index)<=0) return {};
        }
    }
    return target;
}

bool Probe::canTransferItem(ObjectId item,std::optional<ObjectId> inputSurface) const {
    const auto& objects=sceneManager_.objects();
    const auto& graph=sceneManager_.graph();
    const auto& hierarchy=sceneCache_.hierarchy(objects,graph);
    const auto& indices=hierarchy.indices;
    const auto found=indices.find(item);
    if (found==indices.end()) return false;
    const auto dataOwner=objects[hierarchy.interactionOwners[found->second]].id;
    const auto surface=inputSurface.value_or(dataOwner);
    const auto owner=indices.find(surface);
    if (owner==indices.end() || !sceneCache_.active(owner->second) ||
        !presentation_.inputEnabled(owner->second) || !presentation_.present(owner->second) ||
        presentation_.opacity(owner->second)<=0 || !sceneCache_.hoverDirectInputVisible(surface)) return false;
    if (surface!=dataOwner) {
        const auto slot=activeItemSlot(objects,graph,indices,item);
        if (!slot || (surface!=*slot && sceneCache_.slotPresentation(objects,graph)->sourceSlot(surface)!=slot))
            return false;
    }
    const auto target=dragTargetAt(owner->second,false,surface,exactPointerGesture());
    return target.kind==DragKind::ItemTransfer && target.object==item;
}

bool Probe::beginItemDrag(ObjectId item,Point point,double width,double height,std::optional<ObjectId> surfaceSlot) {
    const auto world=worldTransforms(); if (!world) return false;
    const auto& hierarchy=sceneCache_.hierarchy(sceneManager_.objects(),sceneManager_.graph());
    const auto found=hierarchy.indices.find(item);
    const auto inputSurface=surfaceSlot.value_or(interactionOwner(sceneManager_.objects(),sceneManager_.graph(),item));
    if (found==hierarchy.indices.end() || !canTransferItem(item,inputSurface)) return false;
    ItemDragState state;
    state.inputSurface=inputSurface;
    state.item=item; state.parent=sceneManager_.graph().parent(item); state.slot=itemSlot(sceneManager_.objects(),sceneManager_.graph(),item);
    state.local=sceneManager_.objects()[found->second].object; state.world=world->at(item);
    auto visibleSurface=state.slot;
    const auto slotSnapshot=sceneCache_.slotPresentation(sceneManager_.objects(),sceneManager_.graph());
    const auto& slotPresentation=*slotSnapshot;
    if (surfaceSlot && state.slot && *surfaceSlot!=*state.slot)
        if (const auto mapped=slotPresentation.sourceSlot(*surfaceSlot);
                mapped && *mapped==state.slot && world->contains(*surfaceSlot)) {
                state.world=composeTransform(world->at(*surfaceSlot),sceneManager_.objects()[found->second].object);
                visibleSurface=*surfaceSlot;
            }
    if (visibleSurface) state.displayScaleFactor=slotPresentation.itemScale(*visibleSurface);
    state.previewPosition=state.world.position; state.previewBehindDesktopIcons=state.world.behindDesktopIcons; state.pointer=point;
    state.members=sceneSubtree(sceneManager_.graph(),item);
    if (editingMode() && std::any_of(selectionManager_.ids().begin(),selectionManager_.ids().end(),[&](auto id) {
        const auto selected=hierarchy.indices.find(id);
        return selected!=hierarchy.indices.end() && !sceneManager_.objects()[selected->second].basic.image;
    })) state.selectionBounds=sceneCache_.selectionBounds(sceneManager_.objects(),sceneManager_.graph(),screen_);
    groupDragWorld_.clear(); groupDragLocal_.clear();
    groupDragLocal_.emplace(item,sceneManager_.objects()[found->second].object);
    items_.beginDrag(std::move(state));
    input_.beginAuthorizedDrag(items_.drag()->world,point,screen_,width,height,
        !items_.drag()->parent && !items_.drag()->slot);
    return true;
}

std::optional<ItemDropTarget> Probe::itemDropAt(Point point,const Object* proposed) {
    if (!items_.dragActive()) return {};
    const auto query=preparePointerQuery(&items_.drag()->members);
    if (!query.ready) return {};
    const auto world=query.world?query.world:worldTransforms();
    if (!world) return {};
    const auto& objects=sceneManager_.objects();
    const auto& graph=sceneManager_.graph();
    const auto& slotPresentation=*query.slots;
    const auto& origin=*items_.drag();
    const auto& indices=query.hierarchy->indices;
    const auto source=indices.find(origin.item);
    const auto live=world->find(origin.item);
    if (source==indices.end() || (!proposed && live==world->end())) return {};
    // Use the current free-drag geometry, before rendering any fitted preview.
    auto display=presentation_.transform(source->second,proposed?*proposed:live->second);
    display.scale*=origin.displayScaleFactor;
    const auto& draggedObject=objects[source->second];
    const auto& draggedRectangle=draggedObject.basic.rectangle;
    const auto draggedBody=draggedRectangle && draggedRectangle->fillViewport &&
        !draggedObject.componentEnabled(ComponentType::Rectangle)?
        geometry(display,draggedObject.object.width,draggedObject.object.height,screen_):
        objectGeometry(draggedObject,display,screen_);
    const auto accepts=[&](const ItemDropTarget& target,Point sample) {
        const auto presented=InputSystem::hitItemDropForeground(objects,graph,sceneCache_,presentation_,
            screen_,world.get(),sample,query.exclusions,slotPresentation);
        if (hitEditGroupGap(sample,presented?&*presented:nullptr)) return false;
        if (presented) {
            auto foreground=presented->target;
            if (editMode_ && objects[foreground].item()) {
                if (const auto slot=activeItemSlot(objects,graph,indices,objects[foreground].id)) {
                    const auto owner=objects[presented->owner].id;
                    foreground=slotPresentation.sourceSlot(owner)==slot?presented->owner:indices.at(*slot);
                }
            }
            if (objects[foreground].id!=target.surface) return false;
        }
        if (!editMode_) return true;
        auto displaced=std::optional(target.object);
        if (target.kind!=ItemDropKind::ExternalItem) {
            if (!editExposed(target.surface) || !editExposed(target.object))
                return false;
            displaced=slotItem(objects,graph,indices,target.object);
        }
        return !displaced || editItemTransferAllowed(*displaced,target.surface);
    };
    const auto target=items_.resolveDrop(point,draggedBody,objects,graph,sceneCache_,presentation_,screen_,*world,
        accepts,slotPresentation);
    if (!target) return {};
    auto result=*target;
    if (ItemManager::shouldFitSlotDrop(target->kind,origin)) {
        const auto owner=world->find(target->object);
        if (owner==world->end() || !owner->second.active) return {};
        result.fit=ItemManager::fitSlotDrop(objects[source->second],*world,origin,target->surface,
            slotPresentation.itemScale(target->surface));
        if (!result.fit) return {};
    }
    return result;
}

bool Probe::moveItemDrag(Object value,Point pointer,bool shiftDown) {
    if (!items_.dragActive() || !validTransform(value) || !canTransferItem(items_.drag()->item,items_.drag()->inputSurface)) return false;
    if (input_.actualDrag()) suspendEditorHover();
    applyPendingDragSelection();
    preparePlacementDrag();
    const auto world=worldTransforms(); if (!world) return false;
    const auto& indices=sceneCache_.hierarchy(sceneManager_.objects(),sceneManager_.graph()).indices;
    const auto item=items_.drag()->item;
    const auto found=indices.find(item); if (found==indices.end()) return false;
    const auto previousGuideX=dragSnapGuides_.x,previousGuideY=dragSnapGuides_.y;
    if (!items_.drag()->slot)
        value=snapObjectDrag(item,value,dragSnapMode(shiftDown,sceneManager_.objects()[found->second].object.dragSnapAlways));
    else dragSnapGuides_={};
    auto next=sceneManager_.objects()[found->second].object;
    const auto anchor=items_.drag()->slot?items_.drag()->slot:items_.drag()->parent;
    const auto adjusted=anchor?relativeTransform(value,world->at(*anchor)):value;
    const auto local=adjusted;
    next.x=local.x;next.y=local.y;
    if (!anchor) next.monitorId=local.monitorId;
    normalizeObjectTransform(next);
    const auto freePose=anchor?composeTransform(world->at(*anchor),next):next;
    if (dragSnapGuides_.x || dragSnapGuides_.y) {
        const auto bounds=sceneCache_.physicalBounds(sceneManager_.objects(),sceneManager_.graph(),item,screen_,freePose);
        const auto viewport=screen_.forMonitor(freePose.monitorId);
        const auto centre=bounds?dragSnapCentre(*bounds):viewport.toPixels({freePose.x,freePose.y});
        auto actual=constrainDragSnap({{},dragSnapGuides_.x,dragSnapGuides_.y},centre,viewport.factor()/2+0.00001,bounds);
        dragSnapGuides_.x=std::move(actual.x);
        dragSnapGuides_.y=std::move(actual.y);
    }
    items_.setPointer(pointer);
    const bool hintChanged=items_.setPreview(itemDropAt(pointer,&freePose));
    const bool guidesChanged=previousGuideX!=dragSnapGuides_.x || previousGuideY!=dragSnapGuides_.y;
    const auto& previous=sceneManager_.objects()[found->second].object;
    if (next.x==previous.x && next.y==previous.y && next.scale==previous.scale && next.monitorId==previous.monitorId)
        return (!hintChanged && !guidesChanged) || synchronizeScene();
    return placeObject(item,next);
}

bool Probe::finishItemDrag(bool apply) {
    if (!items_.dragActive()) return false;
    const bool exactSelection=exactPointerGesture();
    using DragClock=std::chrono::steady_clock;
    const auto finishStarted=DragClock::now();
    const auto milliseconds=[](DragClock::time_point start,DragClock::time_point end) {
        return std::chrono::duration<double,std::milli>(end-start).count();
    };
    const bool hadSnapGuides=dragSnapGuides_.x.has_value() || dragSnapGuides_.y.has_value();
    dragSnapGuides_={};
    dragSnapPointer_.reset();
    resetDragSnapCandidates();
    apply=apply && canTransferItem(items_.drag()->item,items_.drag()->inputSurface);
    if (apply && input_.dragActive() && input_.dragMoved())
        items_.setPreview(itemDropAt(items_.drag()->pointer));
    auto origin=items_.takeDrag();
    if (const auto* live=sceneManager_.find(origin.item)) {
        const auto* accepted=sceneHistory_.acceptedSnapshot()?sceneHistory_.acceptedSnapshot()->object(origin.item):nullptr;
        auto current=live->object;
        const auto& position=accepted?accepted->transform:origin.local;
        current.x=position.x;current.y=position.y;current.monitorId=position.monitorId;
        origin.local=std::move(current);
    }
    const bool moved=input_.dragActive() && input_.dragMoved();
    if (apply) input_.commitDrag(); else input_.cancelDrag();
    input_.cancelClick(); pendingDragSelection_.reset(); dragInputOwner_.reset();
    resetPointerSelectionGestures();
    // Clear gesture ownership before releasing capture. Capture notifications
    // must not undo a completed swap or restore a different selected object.
    if (ownsSurface(GetCapture())) ReleaseCapture();
    const auto& indices=sceneCache_.hierarchy(sceneManager_.objects(),sceneManager_.graph()).indices;
    const auto found=indices.find(origin.item);
    if (found==indices.end()) {
        if (hadSnapGuides) synchronizeScene(SceneSync::EditorPreview);
        return false;
    }
    std::optional<ItemTransferPlan> plan;
    const bool transfer=apply && moved && origin.target && origin.target!=origin.slot;
    const auto planStarted=DragClock::now();
    if (transfer) {
        const auto world=worldTransforms();
        if (world && world->contains(origin.item)) {
            auto preview=world->at(origin.item);
            preview.position=origin.previewPosition;
            preview.behindDesktopIcons=origin.previewBehindDesktopIcons;
            plan=ItemManager::planItemTransfer(sceneManager_.objects(),sceneManager_.graph(),indices,*world,origin,
                origin.target,preview);
        }
    }
    const auto planFinished=DragClock::now();
    const auto* destination=origin.target?sceneManager_.find(*origin.target):nullptr;
    const bool slotTransfer=plan && destination && destination->slot();
    bool presentedSelection=false;
    double sceneSyncMs=0,selectionMs=0;
    if (plan) {
        // Transfer planning owns attachment/placement; options remain attached
        // to the Item ID even if they changed after this gesture began.
        const auto& live=sceneManager_.objects()[indices.at(origin.item)].object;
        plan->incoming.active=live.active;plan->incoming.dragEnabled=live.dragEnabled;
        plan->incoming.dragSnapAlways=live.dragSnapAlways;plan->incoming.updateMs=live.updateMs;
        const auto previousGraph=sceneManager_.graph();
        const std::optional<Object> previousOther=plan->displaced?
            std::optional<Object>{sceneManager_.objects()[indices.at(*plan->displaced)].object}:std::nullopt;
        ParentDisplayMap previousDisplay;
        for (const auto& [id,_]:plan->display) previousDisplay.emplace(id,parentDisplay(sceneManager_.objects()[indices.at(id)].object));
        struct SlotLinkChange {
            ObjectId slot;
            std::optional<SlotItemSizeLink> previous,next;
        };
        std::vector<SlotLinkChange> slotLinks;
        const auto snapshot=sceneHistory_.acceptedSnapshot();
        const auto rebindSlot=[&](ObjectId slotId,std::optional<ObjectId> itemId,const Object* pose) {
            const auto* slot=sceneManager_.find(slotId);
            if (!slot || !slot->slot()) return;
            const auto& previous=slot->slot()->itemSizeLink;
            if (!previous && (!snapshot || !userEditBindings_ ||
                !objectEditorUsesSlot(*userEditBindings_,*snapshot,slotId))) return;
            SlotLinkChange change{slotId,previous,{}};
            if (itemId && pose) {
                const auto* item=sceneManager_.find(*itemId);
                if (!item) return;
                const bool sizeEnabled=slotItemSizeEnabledOnAttachment(*slot,*item,previous);
                SlotItemSizeLink link{*itemId,pose->width/slot->object.width,pose->height/slot->object.height,
                    slotItemPositionRatios(slot->object,*pose),sizeEnabled};
                if (link.valid()) change.next=link;
            }
            if (change.previous!=change.next) slotLinks.push_back(std::move(change));
        };
        if (destination && plan->graph.parent(origin.item)==destination->id)
            rebindSlot(destination->id,origin.item,&plan->incoming);
        if (origin.slot) {
            const auto nextItem=plan->displaced && plan->graph.parent(*plan->displaced)==origin.slot?
                plan->displaced:std::nullopt;
            rebindSlot(*origin.slot,nextItem,plan->outgoing?&*plan->outgoing:nullptr);
        }
        sceneManager_.replaceGraph(std::move(plan->graph));
        sceneManager_.setTransform(origin.item,plan->incoming);
        if (plan->displaced && plan->outgoing) sceneManager_.setTransform(*plan->displaced,*plan->outgoing);
        for (const auto& [id,value]:plan->display) sceneManager_.applyParentDisplay(id,value);
        for (const auto& change:slotLinks) sceneManager_.setSlotItemSizeLink(change.slot,change.next);
        sceneCache_.invalidateStructure(); presentation_.invalidate(); clock_.invalidateSet();
        const auto selectDestination=[&] {
            // Resolve ownership against the new links, including linked Slots.
            const auto selection=exactSelection && editSelectionOwner(origin.item)==origin.item?
                origin.item:plan->selection;
            changeSelection({selection},selection,true,false,exactSelection);
        };
        struct SelectionBeforeTransfer {
            SelectionManager selection;
            std::optional<ObjectId> inspected;
            std::optional<EditModePendingSelection> afterBindings;
        };
        std::optional<SelectionBeforeTransfer> previousSelection;
        const auto sceneSyncStarted=DragClock::now();
        if (slotTransfer && origin.slot &&
            !loading_ && !sceneResizeGesture_ && !projectTreeSelectionVisible()) {
            // Publish the Slot-to-Slot transfer and its selection together.
            previousSelection.emplace(SelectionBeforeTransfer{
                selectionManager_,objectEditorInspectedId_,editModeSelectionAfterBindings_});
            selectDestination();
        }
        const bool sceneSynchronized=synchronizeScene();
        sceneSyncMs=milliseconds(sceneSyncStarted,DragClock::now());
        if (!sceneSynchronized) {
            if (previousSelection) {
                selectionManager_=std::move(previousSelection->selection);
                objectEditorInspectedId_=previousSelection->inspected;
                editModeSelectionAfterBindings_=std::move(previousSelection->afterBindings);
            }
            sceneManager_.replaceGraph(previousGraph); sceneManager_.setTransform(origin.item,origin.local);
            if (plan->displaced && previousOther) sceneManager_.setTransform(*plan->displaced,*previousOther);
            for (const auto& [id,value]:previousDisplay) sceneManager_.applyParentDisplay(id,value);
            for (const auto& change:slotLinks) sceneManager_.setSlotItemSizeLink(change.slot,change.previous);
            sceneCache_.invalidateStructure(); presentation_.invalidate(); clock_.invalidateSet();
            finishPlacementDrag(true); groupDragLocal_.clear(); groupDragWorld_.clear();
            synchronizeScene(); fields(); actionFields();
            status(L"실행 객체 이동을 적용하지 못해 원래 배치로 복원했습니다."); saveState(); return false;
        }
        presentedSelection=previousSelection.has_value();
        if (!presentedSelection) selectDestination();
        status(plan->displaced?L"실행 객체의 자리를 교환했습니다.":L"실행 객체를 빈 슬롯으로 옮겼습니다.");
    } else {
        if (!apply || origin.slot || (transfer && origin.target)) {
            if (const auto* live=sceneManager_.find(origin.item)) {
                auto position=live->object;position.x=origin.local.x;position.y=origin.local.y;position.monitorId=origin.local.monitorId;
                sceneManager_.setTransform(origin.item,std::move(position)); sceneCache_.invalidateObject(origin.item);
            }
        }
        synchronizeScene(); fields(); actionFields();
        if (transfer && origin.target) status(L"이 계층으로는 실행 객체를 옮길 수 없어 원래 배치로 복원했습니다.");
    }
    if (plan) groupDragLocal_.clear();
    // A successful Slot transfer already submitted the new parentage. Publish
    // the finished placement and selection together when following the edit.
    finishPlacementDrag(!apply || (origin.slot && !plan),slotTransfer);
    groupDragWorld_.clear(); groupDragLocal_.clear();
    if (apply && moved && (plan || (!origin.slot && !origin.target))) {
        const auto generationBeforeSave=workspaceGeneration_;
        const auto saveStarted=DragClock::now();
        saveState(slotTransfer);
        const auto saveFinished=DragClock::now();
        if (plan) {
            const auto selectionStarted=DragClock::now();
            selectionInformation(); fields(); actionFields();
            const bool acceptedPresentation=presentedSelection && workspaceGeneration_!=generationBeforeSave;
            followSceneSelection(acceptedPresentation?SceneSelectionRefresh::None:SceneSelectionRefresh::SceneAndEditor);
            selectionMs=milliseconds(selectionStarted,DragClock::now());
        }
        if (slotTransfer) try {
            HUD_LOG_EVENT(LogLevel::Info,"item_drag","slot_transfer_timing",
                {{"kind",plan->displaced?"swap":origin.slot?"empty_move":"insert"},{"itemId",origin.item},
                    {"sourceSlotId",origin.slot?nlohmann::json(*origin.slot):nlohmann::json(nullptr)},
                    {"destinationSlotId",*origin.target},
                    {"displacedItemId",plan->displaced? nlohmann::json(*plan->displaced):nlohmann::json(nullptr)},
                    {"objectCount",sceneManager_.objects().size()},
                    {"planMs",milliseconds(planStarted,planFinished)},
                    {"sceneSyncMs",sceneSyncMs},{"selectionMs",selectionMs},
                    {"saveStateMs",milliseconds(saveStarted,saveFinished)},
                    {"finishMs",milliseconds(finishStarted,DragClock::now())},
                    {"generationBeforeSave",generationBeforeSave},
                    {"generationAfterSave",workspaceGeneration_}});
        } catch (...) {}
    }
    return plan.has_value(); // A completed transfer already followed the accepted selection.
}
