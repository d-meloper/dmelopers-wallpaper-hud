// The canvas owns pointer capture. The scene planner and transaction own the
// candidate and the fields it is allowed to change.
namespace {
bool canvasResizeAllowed(const SavedObject& object) {
    const bool viewportFill=object.basic.rectangle && object.basic.rectangle->fillViewport &&
        object.componentEnabled(ComponentType::Rectangle);
    const bool managedGroup=object.custom.objectGroup && object.custom.objectGroup->publicPrefab;
    const bool automaticText=object.basic.text && object.basic.text->sizeMode==TextSizeMode::Automatic;
    return !viewportFill && !managedGroup && !automaticText;
}

unsigned frontResizeSurface(unsigned first,unsigned second) {
    if (desktopSurface(first)) return desktopSurface(second)?desktopFrontSurface:second;
    if (desktopSurface(second)) return first;
    return std::max(first,second);
}

std::optional<Point> dragLockCenter(std::span<const EditorResizeHandle> handles) {
    const auto lock=std::ranges::find_if(handles,[](const auto& handle) { return handle.hit.togglesDragLock(); });
    if (lock!=handles.end()) return lock->center;
    return {};
}

struct CanvasSlotItemDisplay {
    ObjectId id;
    Object pose;
    EditorResizeFrame frame;
    bool canEdit{};
};
}

void Probe::paintSceneResizeControls(const TransformMap& displayed,const SlotPresentationView& slots,
    std::array<std::vector<RenderItem>,sceneSurfaceCount>& items,
    std::array<std::vector<Geometry>,sceneSurfaceCount>& placements) {
    const auto& snapshot=sceneHistory_.acceptedSnapshot();
    if (!snapshot || !userEditBindings_ || !selectionUiVisible() || (!sceneResizeGesture_ &&
        (!editModeChangeReady() || sceneHistory_.hasPreview() || objectEditorRotationPreview_ || activeObjectGroupCountPreview()))) {
        clearSceneButtonTooltip();
        sceneResizeControls_.reset();
        return;
    }
    const auto detail=activeDetailSceneId();
    auto primaryFrame=editorRenderCache_.resizeFrame();
    const auto& selection=selectionManager_.ids();
    const auto objects=sceneManager_.objects();
    const auto& graph=sceneManager_.graph();
    const auto& hierarchy=sceneCache_.hierarchy(objects,graph);
    const auto visible=[&](std::size_t index) {
        return sceneCache_.active(index) && presentation_.present(index) && presentation_.opacity(index)>0;
    };
    std::optional<Object> slotDisplay;
    const auto itemDisplay=[&]() -> std::optional<CanvasSlotItemDisplay> {
        if (selection.size()!=1) return {};
        const auto id=*selection.begin();
        const auto* slot=snapshot->object(id);
        const auto index=hierarchy.indices.find(id);
        if (!slot || !slot->custom.slot || !slot->componentEnabled(ComponentType::Slot) || !editExposed(id) ||
            slot->transform.blockEditInput || index==hierarchy.indices.end() || !visible(index->second) ||
            !displayed.contains(id)) return {};
        const auto slotIndex=index->second;
        slotDisplay=presentation_.transform(slotIndex,displayed.at(id));
        usePaintOrder(*slotDisplay,*scenePaintOrder(objects,hierarchy,displayed,slotIndex).pose);
        primaryFrame.reset();
        const auto& slotBody=sceneCache_.resizePresentationObject(objects[slotIndex]);
        if (const auto body=objectGeometry(slotBody,*slotDisplay,screen_))
            primaryFrame=editorSelectionResizeFrame(body->window,sceneSurface(*slotDisplay),screen_,&*body,1);

        // The chosen surface supplies geometry. The source Slot owns the Item
        // and both of its stored relative coordinates.
        const auto sourceSlot=slots.sourceSlot(id);
        const auto contentSlot=sourceSlot.value_or(id);
        const auto itemId=activeSlotItem(objects,graph,hierarchy.indices,contentSlot);
        if (!itemId || !displayed.contains(*itemId) || !displayed.contains(contentSlot)) return {};
        const auto itemIndex=hierarchy.indices.at(*itemId);
        const auto& itemBody=sceneCache_.resizePresentationObject(objects[itemIndex]);
        if (!sceneCache_.active(itemIndex) || !presentation_.present(itemIndex) ||
            (sourceSlot?presentation_.localOpacity(itemIndex):presentation_.opacity(itemIndex))<=0) return {};
        const auto factor=slots.itemScale(id);
        Object pose;
        if (sourceSlot) pose=linkedItemSurfaceDisplay(*slotDisplay,displayed.at(contentSlot),
            presentation_.localTransform(itemIndex,displayed.at(*itemId)),factor);
        else {
            pose=presentation_.transform(itemIndex,displayed.at(*itemId));
            usePaintOrder(pose,*scenePaintOrder(objects,hierarchy,displayed,itemIndex).pose);
            pose.scale*=factor;
        }
        const auto body=objectGeometry(itemBody,pose,screen_);
        if (!body) return {};
        auto surface=sceneSurface(pose);
        const bool canEdit=!itemBody.object.blockEditInput &&
            objectEditorTransformTargets(*userEditBindings_,*snapshot,selection,"item").contains(*itemId);
        if (primaryFrame) surface=frontResizeSurface(primaryFrame->surface,surface);
        if (primaryFrame && canEdit) primaryFrame->surface=surface;
        return CanvasSlotItemDisplay{*itemId,std::move(pose),editorSelectionResizeFrame(body->window,surface,screen_,&*body,1),
            canEdit};
    }();
    auto itemMove=itemDisplay && itemDisplay->canEdit?makeSceneSlotItemMoveBasis(*snapshot,graph,itemDisplay->id,*slotDisplay,
        primaryFrame?std::optional(SceneSlotItemMovePresentation{itemDisplay->frame.geometry.center,primaryFrame->geometry}):
            std::nullopt):std::nullopt;
    const auto itemTarget=itemMove?std::optional(SlotItemMoveMode{*selection.begin(),itemDisplay->id,workspaceEpoch_,
        activeDetailSceneId()}):std::nullopt;
    if (slotItemMoveMode_ && slotItemMoveMode_!=itemTarget) slotItemMoveMode_.reset();
    const bool itemMoveActive=slotItemMoveMode_.has_value();
    const auto itemAnchor=itemTarget?std::optional(itemDisplay->frame):std::nullopt;
    const auto itemFrame=itemMoveActive?itemAnchor:std::nullopt;
    if (!itemMoveActive) itemMove.reset();
    if (!primaryFrame && !itemDisplay) {
        clearSceneButtonTooltip();
        sceneResizeControls_.reset();
        return;
    }
    const auto& frame=primaryFrame?*primaryFrame:itemDisplay->frame;
    const auto* slotFrame=primaryFrame?&*primaryFrame:nullptr;
    if (const auto& gesture=sceneResizeGesture_) {
        sceneResizeControls_.reset();
        if (gesture->hit.togglesItemMove() || gesture->hit.togglesDragLock()) {
            editorRenderCache_.appendResizeDecorations(items,placements,screen_,gesture->controls.handles,
                std::nullopt,gesture->controls.itemFrame,gesture->controls.itemMoveActive);
            return;
        }
        const auto& activeFrame=gesture->hit.slotItem?itemFrame:primaryFrame;
        std::optional<EditorResizeBadge> badge;
        if (activeFrame && !gesture->hit.movesItem() && !gesture->hit.rotatesSelection() &&
            (gesture->pointer.x!=gesture->press.x || gesture->pointer.y!=gesture->press.y))
            badge=EditorResizeBadge{gesture->pointer,activeFrame->geometry.width,activeFrame->geometry.height,activeFrame->surface};
        std::array<EditorResizeHandle,3> actions;
        std::size_t count=0;
        if (primaryFrame) {
            if (gesture->controls.slotActionsPaired && gesture->hit.rotatesSelection()) {
                // Keep both buttons pinned until the rotation is committed.
                for (const auto& handle:gesture->controls.handles)
                    if (handle.hit.squareButton()) actions[count++]=handle;
            } else if (gesture->controls.dragLock) {
                const auto paired=gesture->controls.slotActionsPaired && itemAnchor?
                    editorSlotSelectionActions(*primaryFrame,*itemAnchor,screen_,gesture->controls.dragLock->locked):
                    std::nullopt;
                const auto fixedCenter=gesture->hit.rotatesSelection()?dragLockCenter(gesture->controls.handles):std::nullopt;
                if (paired) {
                    for (const auto& handle:*paired) actions[count++]=handle;
                } else if (const auto lock=editorDragLockToggle(*primaryFrame,screen_,gesture->controls.dragLock->locked,fixedCenter)) {
                    actions[count++]=*lock;
                }
            }
            if (gesture->hit.rotatesSelection()) {
                // The captured handle follows its original edge until the gesture ends.
                if (const auto rotation=editorRotationHandle(*primaryFrame,screen_,{},gesture->hit.handle))
                    actions[count++]=*rotation;
            }
        }
        editorRenderCache_.appendResizeDecorations(items,placements,screen_,std::span(actions).first(count),badge,itemFrame,itemMoveActive);
        return;
    }
    const auto layoutRevision=sceneCache_.layoutRevision();
    if (!sceneResizeControls_ || sceneResizeControls_->frame!=frame || sceneResizeControls_->snapshot!=snapshot ||
        sceneResizeControls_->bindings!=userEditBindings_ || sceneResizeControls_->selection!=selection ||
        sceneResizeControls_->layoutRevision!=layoutRevision || sceneResizeControls_->itemFrame!=itemFrame ||
        sceneResizeControls_->itemMove!=itemMove || sceneResizeControls_->itemTarget!=itemTarget ||
        sceneResizeControls_->itemAnchor!=itemAnchor ||
        sceneResizeControls_->itemMoveActive!=itemMoveActive || sceneResizeControls_->detail!=detail) {
        const bool subtreeOnly=selection.size()==1 && frame.geometry.aggregate;
        std::vector<SceneResizeTarget> targets;
        targets.reserve(selection.size());
        if (!itemMoveActive) for (const auto id:selection) {
            const auto* object=snapshot->object(id);
            const auto index=hierarchy.indices.find(id);
            if (!object || index==hierarchy.indices.end() || !editExposed(id) || object->transform.blockEditInput ||
                !visible(index->second)) {
                targets.clear();
                break;
            }
            // A canvas gesture edits the object's layout. Public group size
            // controls edit the managed cell defaults through the Object Editor.
            const bool canChangeSize=canvasResizeAllowed(*object) && !subtreeOnly;
            const bool resizeLinkedSlot=canChangeSize && objectEditorCanDriveSlotSize(*userEditBindings_,*snapshot,graph,id,"slot");
            targets.push_back({id,canChangeSize,resizeLinkedSlot,slotDisplay?&*slotDisplay:nullptr,nullptr,slotDisplay.has_value()});
        }
        std::optional<EditDragLockTarget> dragLock;
        std::optional<EditorResizeHandle> lockHandle;
        std::optional<std::array<EditorResizeHandle,2>> pairedActions;
        if (primaryFrame) {
            if (sceneResizeControls_ && sceneResizeControls_->snapshot==snapshot &&
                sceneResizeControls_->bindings==userEditBindings_ && sceneResizeControls_->selection==selection &&
                sceneResizeControls_->detail==detail) dragLock=sceneResizeControls_->dragLock;
            else dragLock=editDragLockTarget(*snapshot,editModeSceneScope(),selection);
            if (dragLock && itemAnchor) {
                const auto reserved=editorResizeHandles(frame,screen_,{true,true,true});
                pairedActions=editorSlotSelectionActions(frame,*itemAnchor,screen_,dragLock->locked,reserved);
            }
            if (dragLock && !pairedActions) lockHandle=editorDragLockToggle(frame,screen_,dragLock->locked);
        }
        auto selectionActions=std::span<const EditorResizeHandle>{};
        if (pairedActions) selectionActions=std::span<const EditorResizeHandle>{*pairedActions};
        else if (lockHandle) selectionActions=std::span<const EditorResizeHandle>{&*lockHandle,1};
        auto basis=primaryFrame && !itemMoveActive?
            makeSceneResizeBasis(*snapshot,graph,screen_,displayed,frame.geometry,targets):std::nullopt;
        auto handles=basis?editorResizeHandles(frame,screen_,basis->availability,false,selectionActions):std::vector<EditorResizeHandle>{};
        if (!selectionActions.empty()) handles.insert(handles.end(),selectionActions.begin(),selectionActions.end());
        if (itemTarget && !pairedActions) {
            // Anchor the toggle in the same place whether Slot grips are visible or hidden.
            auto reserved=primaryFrame?editorResizeHandles(frame,screen_,{true,true,true},false,selectionActions):
                std::vector<EditorResizeHandle>{};
            if (lockHandle) reserved.push_back(*lockHandle);
            const auto lockHalfSize=lockHandle?std::optional(lockHandle->halfSize):std::nullopt;
            if (const auto toggle=editorSlotItemMoveToggle(itemDisplay->frame,screen_,reserved,slotFrame,lockHalfSize))
                handles.push_back(*toggle);
        }
        std::optional<SceneResizeBasis> itemBasis;
        if (itemFrame) {
            const auto id=itemDisplay->id;
            const SceneResizeTarget target{
                .id=id,
                .sizeAllowed=canvasResizeAllowed(*snapshot->object(id)),
                .presentedPose=&itemDisplay->pose,
                .presentedParent=&*slotDisplay,
                .keepSlotSize=true
            };
            itemBasis=makeSceneResizeBasis(*snapshot,graph,screen_,displayed,itemFrame->geometry,std::span(&target,1));
            auto itemHandles=editorResizeHandles(*itemFrame,screen_,itemBasis?itemBasis->availability:SceneResizeAvailability{},
                true,handles);
            handles.insert(handles.end(),std::make_move_iterator(itemHandles.begin()),std::make_move_iterator(itemHandles.end()));
        }
        std::optional<SceneRotationBasis> rotation;
        if (primaryFrame) {
            const bool eligible=!selection.empty() && std::ranges::all_of(selection,[&](ObjectId id) {
                const auto* object=snapshot->object(id);
                const auto index=hierarchy.indices.find(id);
                return object && index!=hierarchy.indices.end() && visible(index->second) && editExposed(id) &&
                    !object->transform.blockEditInput;
            });
            if (eligible) if (const auto handle=editorRotationHandle(frame,screen_,handles)) {
                std::optional<Point> pivot;
                if (selection.size()==1) {
                    const auto id=*selection.begin();
                    if (const auto found=displayed.find(id);found!=displayed.end()) {
                        const auto pose=slotDisplay?*slotDisplay:presentation_.transform(hierarchy.indices.at(id),found->second);
                        pivot=screen_.toPixels({pose.x,pose.y},pose.monitorId);
                    }
                }
                rotation=makeSceneRotationBasis(*snapshot,graph,screen_,frame.geometry,selection,pivot);
                if (rotation) handles.push_back(*handle);
            }
        }
        sceneResizeControls_=SceneResizeControls{frame,snapshot,userEditBindings_,selection,layoutRevision,std::move(basis),
            itemFrame,std::move(itemBasis),std::move(itemMove),itemTarget,itemAnchor,itemMoveActive,pairedActions.has_value(),std::move(handles),
            std::move(rotation),std::move(dragLock),detail};
        if (sceneButtonTooltipTool_.hwnd) {
            POINT cursor{};
            if (!GetPhysicalCursorPos(&cursor) ||
                sceneButtonTooltipLabel({double(cursor.x),double(cursor.y)})!=sceneButtonTooltipText_)
                clearSceneButtonTooltip();
        }
    }
    const auto& handles=sceneResizeControls_->handles;
    for (const auto& handle:handles)
        if (handle.surface>0 && handle.surface<desktopFrontSurface)
            desktopSurfaces_.addInputRegion(handle.surface,handle.geometry.window);
    editorRenderCache_.appendResizeDecorations(items,placements,screen_,handles,std::nullopt,itemFrame,itemMoveActive);
}

bool Probe::sceneResizeGestureCurrent(const SceneResizeGesture& gesture) const {
    return editingMode() && stateReady_ && stateWritable_ && !closing_ && !closeRequested_ && !restoring_ && !loading_ &&
        !isolationEnabled_ && !uiFrozen_ && !librarySceneBusy() && !sceneHistory_.editBarrier() && !sceneHistory_.hasPreview() &&
        IsWindowEnabled(controls_) && gesture.epoch==workspaceEpoch_ && gesture.screen==screen_ &&
        gesture.controls.snapshot==sceneHistory_.acceptedSnapshot() && gesture.controls.selection==selectionManager_.ids() &&
        gesture.controls.detail==activeDetailSceneId() &&
        (!gesture.controls.itemMoveActive || slotItemMoveMode_==gesture.controls.itemTarget) &&
        (!gesture.controls.itemTarget || gesture.controls.itemTarget->detail==activeDetailSceneId()) &&
        editModeMenuContextCurrent(gesture.controls.snapshot->header().sceneId,gesture.epoch,
            gesture.controls.snapshot->generation(),gesture.controls.bindings.get());
}

const Probe::SceneResizeControls* Probe::currentSceneResizeControls() const {
    if (!sceneResizeControls_ || !editModeChangeReady() || !selectionUiVisible() ||
        sceneResizeControls_->snapshot!=sceneHistory_.acceptedSnapshot() ||
        sceneResizeControls_->bindings!=userEditBindings_ || sceneResizeControls_->selection!=selectionManager_.ids() ||
        sceneResizeControls_->detail!=activeDetailSceneId() ||
        (sceneResizeControls_->itemTarget && (sceneResizeControls_->itemTarget->epoch!=workspaceEpoch_ ||
            sceneResizeControls_->itemTarget->detail!=activeDetailSceneId()))) return nullptr;
    return &*sceneResizeControls_;
}

std::optional<EditorResizeHit> Probe::hitSceneResizeHandle(Point point) const {
    const auto* controls=currentSceneResizeControls();
    return controls?hitEditorResizeHandle(controls->handles,point):std::nullopt;
}

bool Probe::hitSceneSlotItemBody(Point point) const {
    const auto* controls=currentSceneResizeControls();
    if (!controls || !controls->itemMove || !slotItemMoveMode_ || slotItemMoveMode_!=controls->itemTarget) return false;
    InputSystem::PresentedHit hit;
    if (!hitEditInput(point,hit)) return false;
    const auto objects=sceneManager_.objects();
    const auto physical=objects[hit.physical].id;
    return objects[hit.bodySource].id==slotItemMoveMode_->item &&
        (physical==slotItemMoveMode_->item || physical==slotItemMoveMode_->displayedSlot);
}

void Probe::clearSlotItemMoveMode() {
    if (!slotItemMoveMode_) return;
    slotItemMoveMode_.reset();
    sceneResizeControls_.reset();
    if (!closing_ && !restoring_) queueSelectionRefresh();
}

void Probe::clearSceneButtonTooltip(HWND source) noexcept {
    if (!sceneButtonTooltipSource_ || (source && sceneButtonTooltipSource_!=source)) return;
    sceneButtonTooltipSource_=nullptr;
    sceneButtonTooltipText_=nullptr;
    sceneButtonTooltipAt_=0;
    KillTimer(controls_,sceneButtonTooltipTimer);
    auto tool=std::exchange(sceneButtonTooltipTool_,TOOLINFOW{});
    if (!tool.hwnd) return;
    SendMessageW(sceneButtonTooltip_,TTM_TRACKACTIVATE,FALSE,reinterpret_cast<LPARAM>(&tool));
    SendMessageW(sceneButtonTooltip_,TTM_DELTOOLW,0,reinterpret_cast<LPARAM>(&tool));
}

LPCWSTR Probe::sceneButtonTooltipLabel(Point point) const {
    if (sceneResizeGesture_ || input_.contextMenuOpen() || input_.dragActive() || items_.dragActive()) return nullptr;
    const auto hit=hitSceneResizeHandle(point);
    if (!hit) return nullptr;
    const bool english=objectEditorEnglish(appSettings_);
    if (hit->togglesDragLock()) return dragLockActionLabel(sceneResizeControls_->dragLock->locked,english);
    if (hit->rotatesSelection()) return english?L"Rotate":L"회전";
    if (hit->togglesItemMove()) return english?L"Launch object move mode":L"실행 객체 이동 모드";
    return nullptr;
}

void Probe::updateSceneButtonTooltip(HWND window,WPARAM buttons,Point point) {
    const auto* label=(buttons&(MK_LBUTTON|MK_RBUTTON|MK_MBUTTON|MK_XBUTTON1|MK_XBUTTON2))?
        nullptr:sceneButtonTooltipLabel(point);
    if (label && sceneButtonTooltipSource_==window && sceneButtonTooltipText_==label) return;
    clearSceneButtonTooltip();
    if (!label) return;
    TRACKMOUSEEVENT tracking{sizeof(tracking),TME_LEAVE,window,0};
    TrackMouseEvent(&tracking);
    UINT delay=400;
    SystemParametersInfoW(SPI_GETMOUSEHOVERTIME,0,&delay,0);
    sceneButtonTooltipSource_=window;
    sceneButtonTooltipText_=label;
    sceneButtonTooltipAt_=GetTickCount64()+delay;
    if (!SetTimer(controls_,sceneButtonTooltipTimer,delay,nullptr)) clearSceneButtonTooltip();
}

void Probe::updateSceneButtonTooltipVisibility() {
    if (!sceneButtonTooltipSource_ || GetTickCount64()<sceneButtonTooltipAt_) return;
    POINT cursor{};
    if (!IsWindowVisible(sceneButtonTooltipSource_) || !GetPhysicalCursorPos(&cursor) ||
        sceneButtonTooltipLabel({double(cursor.x),double(cursor.y)})!=sceneButtonTooltipText_) {
        clearSceneButtonTooltip();
        return;
    }
    if (sceneButtonTooltipTool_.hwnd) return;
    KillTimer(controls_,sceneButtonTooltipTimer);
    sceneButtonTooltipAt_=0;
    if (!sceneButtonTooltip_) {
        const INITCOMMONCONTROLSEX common{sizeof(common),ICC_BAR_CLASSES};
        if (InitCommonControlsEx(&common))
            sceneButtonTooltip_=CreateWindowExW(WS_EX_TOPMOST|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE|WS_EX_TRANSPARENT,
                TOOLTIPS_CLASSW,nullptr,WS_POPUP|TTS_ALWAYSTIP|TTS_NOPREFIX|TTS_NOANIMATE|TTS_NOFADE,CW_USEDEFAULT,CW_USEDEFAULT,
                CW_USEDEFAULT,CW_USEDEFAULT,nullptr,nullptr,instance_,nullptr);
    }
    if (!sceneButtonTooltip_) {
        clearSceneButtonTooltip();
        return;
    }
    // A layered canvas supplies the hover target. The native control only displays the tip.
    TOOLINFOW tool{sizeof(tool),TTF_TRACK|TTF_TRANSPARENT,sceneButtonTooltipSource_,1};
    tool.lpszText=const_cast<LPWSTR>(sceneButtonTooltipText_);
    if (!SendMessageW(sceneButtonTooltip_,TTM_ADDTOOLW,0,reinterpret_cast<LPARAM>(&tool))) {
        clearSceneButtonTooltip();
        return;
    }
    sceneButtonTooltipTool_=tool;
    const auto x=std::clamp(cursor.x,LONG(SHRT_MIN),LONG(SHRT_MAX));
    const auto y=std::clamp(cursor.y,LONG(SHRT_MIN),LONG(SHRT_MAX));
    SendMessageW(sceneButtonTooltip_,TTM_TRACKPOSITION,0,MAKELPARAM(x,y));
    SendMessageW(sceneButtonTooltip_,TTM_TRACKACTIVATE,TRUE,reinterpret_cast<LPARAM>(&tool));
    if (x!=cursor.x || y!=cursor.y)
        SetWindowPos(sceneButtonTooltip_,HWND_TOPMOST,cursor.x,cursor.y+20,0,0,SWP_NOACTIVATE|SWP_NOSIZE);
    // Recheck only while the popup is visible, including if a layered host loses mouse tracking.
    if (!SetTimer(controls_,sceneButtonTooltipTimer,150,nullptr)) clearSceneButtonTooltip();
}

LPCWSTR Probe::sceneResizeCursor(Point point) const {
    const auto hit=sceneResizeGesture_?std::optional(sceneResizeGesture_->hit):hitSceneResizeHandle(point);
    if (!hit) return hitSceneSlotItemBody(point)?IDC_SIZEALL:nullptr;
    if (hit->movesItem()) return IDC_SIZEALL;
    if (hit->togglesItemMove() || hit->togglesDragLock()) return IDC_HAND;
    if (hit->rotatesSelection()) return sceneResizeGesture_?IDC_CROSS:IDC_HAND;
    const auto& controls=sceneResizeGesture_?sceneResizeGesture_->controls:*sceneResizeControls_;
    const auto& frame=(hit->slotItem?*controls.itemFrame:controls.frame).geometry;
    const auto x=hit->handle.x*frame.xAxis.x+hit->handle.y*frame.yAxis.x;
    const auto y=hit->handle.x*frame.xAxis.y+hit->handle.y*frame.yAxis.y;
    const auto direction=static_cast<int>(std::lround(std::atan2(y,x)*4/std::numbers::pi));
    const LPCWSTR cursors[]{IDC_SIZEWE,IDC_SIZENWSE,IDC_SIZENS,IDC_SIZENESW};
    return cursors[(direction+4)%4];
}

bool Probe::beginSceneResize(HWND window,Point point) {
    auto hit=hitSceneResizeHandle(point);
    if (!hit && hitSceneSlotItemBody(point)) hit=EditorResizeHit{{},true};
    if (!hit) return false;
    auto controls=std::move(*sceneResizeControls_);
    sceneResizeControls_.reset();
    SceneResizeGesture gesture{std::move(controls),screen_,*hit,nullptr,workspaceEpoch_,point,point,{}};
    previousObjectEditorClick_.reset();
    activateSceneInput(point);
    const auto capture=sceneInputFocus_ && GetForegroundWindow()==sceneInputFocus_?sceneInputFocus_:window;
    gesture.capture=capture;
    if (!sceneResizeGestureCurrent(gesture)) return true;
    SetCapture(capture);
    if (GetCapture()!=capture) {
        status(L"트랜스폼을 조절하기 위한 마우스 입력을 시작하지 못했습니다.");
        synchronizeScene(SceneSync::EditorPreview);
        return true;
    }
    if (!sceneResizeGestureCurrent(gesture)) { ReleaseCapture(); return true; }
    sceneResizeGesture_=std::move(gesture);
    suspendEditorHover();
    if (sceneResizeGesture_ && !synchronizeScene(SceneSync::EditorPreview)) cancelDrag();
    return true;
}

void Probe::finishSceneSlotItemMoveToggle(const SceneResizeGesture& gesture,Point point) {
    const auto hit=hitEditorResizeHandle(gesture.controls.handles,point);
    if (gesture.controls.itemTarget && sceneResizeGestureCurrent(gesture) && hit && hit->togglesItemMove()) {
        if (slotItemMoveMode_==gesture.controls.itemTarget) slotItemMoveMode_.reset();
        else slotItemMoveMode_=gesture.controls.itemTarget;
    }
    synchronizeScene(SceneSync::EditorPreview);
    input_.requestHoverResume(true);
    queueSelectionRefresh();
}

void Probe::updateSceneResize(Point point,bool shiftDown) {
    auto& gesture=*sceneResizeGesture_;
    if (gesture.hit.togglesItemMove() || gesture.hit.togglesDragLock()) return;
    const bool movesItem=gesture.hit.movesItem();
    const bool rotates=gesture.hit.rotatesSelection();
    const bool moved=gesture.pointer.x!=point.x || gesture.pointer.y!=point.y;
    if (!moved && ((!movesItem && !rotates) || gesture.shiftDown==shiftDown)) return;
    gesture.pointer=point;
    gesture.shiftDown=shiftDown;
    gesture.moved|=moved;
    if (!gesture.moved) return;
    const auto removeInactiveGuide=[&] {
        if (movesItem && !shiftDown && (dragSnapGuides_.x || dragSnapGuides_.y)) {
            dragSnapGuides_={};
            synchronizeScene(SceneSync::EditorPreview);
        }
    };
    try {
        const Point delta{point.x-gesture.press.x,point.y-gesture.press.y};
        const auto& snapshot=*gesture.controls.snapshot;
        const auto& graph=sceneManager_.graph();
        DragSnapResult snap;
        SceneTransformEditPlan candidate;
        if (movesItem)
            candidate=planSceneSlotItemMoveGesture(snapshot,graph,gesture.screen,*gesture.controls.itemMove,delta,shiftDown,&snap);
        else if (rotates)
            candidate=planSceneRotationGesture(snapshot,graph,*gesture.controls.rotation,gesture.press,point,shiftDown);
        else candidate=planSceneResizeGesture(snapshot,graph,gesture.screen,
            *(gesture.hit.slotItem?gesture.controls.itemBasis:gesture.controls.basis),gesture.hit.handle,delta);
        DragSnapGuides guides;
        if (snap.x || snap.y) {
            const auto& basis=*gesture.controls.itemMove;
            const auto& slot=basis.presentedSlot;
            guides={basis.item,slot.position,slot.monitorId,std::move(snap.x),std::move(snap.y),slot.behindDesktopIcons};
        }
        if (SUCCEEDED(presentEditModeResize(candidate,std::move(guides))) && sceneResizeGesture_) {
            sceneResizeGesture_->candidate=std::move(candidate);
            queueCanvasTransformPreview();
        }
        else removeInactiveGuide();
    } catch (HRESULT) {
        // Keep the last displayable candidate at the limit of native geometry.
        removeInactiveGuide();
    }
}

void Probe::finishSceneResize(Point point,bool shiftDown) {
    updateSceneResize(point,shiftDown);
    if (!sceneResizeGesture_) return;
    auto gesture=std::exchange(sceneResizeGesture_,std::nullopt);
    dragSnapGuides_={};
    if (GetCapture()==gesture->capture) ReleaseCapture();
    if (gesture->hit.togglesItemMove()) { finishSceneSlotItemMoveToggle(*gesture,point); return; }
    if (gesture->hit.togglesDragLock()) {
        const auto hit=hitEditorResizeHandle(gesture->controls.handles,point);
        if (hit && hit->togglesDragLock() && gesture->controls.dragLock && sceneResizeGestureCurrent(*gesture) &&
            FAILED(toggleEditDragLock(editModeSceneScope(),*gesture->controls.dragLock)))
            status(L"드래그 잠금 상태를 변경하지 못했습니다.");
        input_.requestHoverResume(true);
        queueSelectionRefresh();
        return;
    }
    if (!sceneResizeGestureCurrent(*gesture) || !editModeResizePreviewCurrent() || gesture->candidate.objects.empty()) {
        clearEditModeResizePreview(false);
        synchronizeScene(SceneSync::EditorPreview);
    }
    else {
        const auto before=sceneHistory_.acceptedGeneration();
        if (FAILED(commitEditModeResize(gesture->candidate))) status(L"트랜스폼 변경을 적용하지 못했습니다.");
        else noteCanvasTransformCommit(before);
    }
    endCanvasTransformPreview();
    input_.requestHoverResume(true);
    queueSelectionRefresh();
}

bool Probe::discardSceneResize() noexcept {
    if (!sceneResizeGesture_) return false;
    sceneResizeGesture_.reset();
    dragSnapGuides_={};
    clearEditModeResizePreview(false);
    endCanvasTransformPreview();
    return true;
}

void Probe::reevaluateCanvasDragShift(const MSG& message) {
    const bool down=message.message==WM_KEYDOWN || message.message==WM_SYSKEYDOWN;
    if (!down && message.message!=WM_KEYUP && message.message!=WM_SYSKEYUP) return;
    if (message.wParam!=VK_SHIFT && message.wParam!=VK_LSHIFT && message.wParam!=VK_RSHIFT) return;
    const auto capture=GetCapture();
    if (!ownsSurface(capture) || !ownsSurface(message.hwnd) || GetFocus()!=message.hwnd ||
        input_.contextMenuOpen() || sceneInputBlockedByLibrary() || sceneHistory_.traversalPending()) return;
    const bool transformGesture=sceneResizeGesture_ && (sceneResizeGesture_->hit.movesItem() ||
        sceneResizeGesture_->hit.rotatesSelection()) && sceneResizeGesture_->moved &&
        sceneResizeGesture_->capture==capture && sceneResizeGestureCurrent(*sceneResizeGesture_);
    const bool dragging=dragSnapPointer_ && input_.actualDrag() && pointerGestureCurrent(leftPointerSelection_) &&
        (!items_.dragActive() || !items_.drag()->slot);
    const bool repeat=down && (message.lParam & (LPARAM{1}<<30));
    if ((!transformGesture && !dragging) || repeat) return;
    const bool shiftDown=GetKeyState(VK_LSHIFT)<0 || GetKeyState(VK_RSHIFT)<0;
    const auto edge=dragSnapShiftEdge(transformGesture || dragging,
        transformGesture?sceneResizeGesture_->shiftDown:dragSnapShiftDown_,shiftDown,repeat);
    if (!edge) return;
    if (transformGesture) {
        updateSceneResize(sceneResizeGesture_->pointer,*edge);
        return;
    }
    const auto point=*dragSnapPointer_;
    dragSnapShiftDown_=*edge;
    const auto pose=input_.moveDrag(point);
    if (items_.dragActive()) {
        if (!moveItemDrag(pose,point,*edge)) cancelDrag();
    } else if (moveSelection(pose,*edge)) {
        if (objectEditorMovePreviewCurrent()) queueCanvasTransformPreview();
        dragFields();
    } else cancelDrag();
}
