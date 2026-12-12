// Included with Probe's scene controllers.
namespace {
#if defined(HUD_NATIVE_PROBE_TEST_HOST)
thread_local const std::function<bool(bool)>* offscreenDeletionProbe{};
#endif
}

void Probe::recordOffscreenPlacement(const SceneSnapshot::Ref& before,const SceneSnapshot::Ref& after,
    const nlohmann::json* command,std::optional<std::span<const SavedObject>> edits) noexcept {
    if (!editMode_ || !before || !after || before==after || before->size()!=after->size() ||
        before->header().sceneId!=after->header().sceneId) return;
    try {
        std::string interaction;
        std::string phase;
        if (command && command->value("action",std::string{})=="objectEditor.set") {
            phase=command->value("placementGesture",std::string{});
            if (phase.empty()) phase=command->value("sizeGesture",std::string{});
            if (phase.empty()) phase="commit";
            interaction=command->value("placementInteraction",std::string{});
        }
        if (!interaction.empty() && phase=="cancel") {
            offscreenPlacementDrafts_.erase(interaction);
            return;
        }
        std::set<ObjectId> changed;
        const auto collect=[&](const SavedObject& object) {
            const auto* previous=before->object(object.id);
            if (previous && offscreen_placement::changed(previous->transform,object.transform)) changed.insert(object.id);
        };
        if (edits) {
            for (const auto& object:*edits) if (const auto* current=after->object(object.id)) collect(*current);
        } else after->forEachObject(collect);
        if (before->header().links!=after->header().links) {
            std::map<ObjectId,ObjectId> previous,current;
            for (const auto& [parent,child]:before->header().links) previous.emplace(child,parent);
            for (const auto& [parent,child]:after->header().links) current.emplace(child,parent);
            for (const auto& [child,parent]:previous)
                if (!current.contains(child) && after->object(child)) changed.insert(child);
            for (const auto& [child,parent]:current) if (before->object(child)) {
                const auto oldParent=previous.find(child);
                if (oldParent==previous.end() || oldParent->second!=parent) changed.insert(child);
            }
        }
        if (!interaction.empty() && (phase=="continue" || phase=="preview")) {
            if (changed.empty()) return;
            if (offscreenPlacementDrafts_.size()>=64) offscreenPlacementDrafts_.clear();
            auto& draft=offscreenPlacementDrafts_[interaction];
            if (!draft.baseline || draft.epoch!=workspaceEpoch_ || draft.version!=objectEditorVersion_) {
                draft={};
                draft.epoch=workspaceEpoch_; draft.version=objectEditorVersion_;
                draft.detail=activeDetailSceneId(); draft.screen=screen_; draft.baseline=before;
            }
            draft.ids.merge(changed);
            return;
        }
        if (!interaction.empty() && phase=="commit") {
            if (const auto draft=offscreenPlacementDrafts_.find(interaction);draft!=offscreenPlacementDrafts_.end()) {
                draft->second.ids.merge(changed);
                finishOffscreenPlacement(interaction,false);
                return;
            }
        }
        queueOffscreenPlacement(std::move(changed));
    } catch (...) {
        // Confirmation is optional UI following an already accepted edit.
    }
}

void Probe::finishOffscreenPlacement(std::string_view interaction,bool cancel) {
    auto draft=offscreenPlacementDrafts_.extract(std::string(interaction));
    if (cancel || draft.empty()) return;
    auto& edit=draft.mapped();
    const auto current=sceneHistory_.acceptedSnapshot();
    if (!current || edit.epoch!=workspaceEpoch_ || edit.version!=objectEditorVersion_ ||
        edit.detail!=activeDetailSceneId() || edit.screen!=screen_) return;
    std::erase_if(edit.ids,[&](ObjectId id) {
        const auto* before=edit.baseline->object(id);
        const auto* after=current->object(id);
        return !before || !after || !offscreen_placement::changed(before->transform,after->transform);
    });
    queueOffscreenPlacement(std::move(edit.ids));
}

void Probe::queueOffscreenPlacement(std::set<ObjectId> ids) {
    if (!editMode_ || closing_ || restoring_ || ids.empty() || !controls_) return;
    const auto detail=activeDetailSceneId();
    if (offscreenPlacementPending_ && (offscreenPlacementPending_->epoch!=workspaceEpoch_ ||
        offscreenPlacementPending_->detail!=detail || offscreenPlacementPending_->screen!=screen_))
        offscreenPlacementPending_.reset();
    const auto generation=sceneHistory_.acceptedGeneration();
    if (!offscreenPlacementPending_) offscreenPlacementPending_=OffscreenPlacementRequest{workspaceEpoch_,detail,screen_,{},generation};
    offscreenPlacementPending_->generation=generation;
    offscreenPlacementPending_->ids.merge(ids);
    if (!offscreenPlacementPosted_)
        offscreenPlacementPosted_=PostMessageW(controls_,offscreenPlacementReady,0,0)!=FALSE;
}

void Probe::showOffscreenPlacementPrompt() {
    offscreenPlacementPosted_=false;
    if (!offscreenPlacementPending_ || offscreenPlacementConfirming_) return;
    const auto& monitorContext=*offscreenPlacementPending_;
    if (!editMode_ || closing_ || closeRequested_ || restoring_ || monitorContext.epoch!=workspaceEpoch_ ||
        monitorContext.screen!=screen_ || monitorContext.detail!=activeDetailSceneId() ||
        monitorContext.generation!=sceneHistory_.acceptedGeneration()) {
        offscreenPlacementPending_.reset();
        return;
    }
    if (!editModeChangeReady() || !IsWindowEnabled(controls_) || ownsSurface(GetCapture()) || sceneHistory_.hasPreview()) {
        if (!SetTimer(controls_,offscreenPlacementTimer,100,nullptr)) offscreenPlacementPending_.reset();
        return;
    }
    auto request=std::exchange(offscreenPlacementPending_,{});
    const auto accepted=sceneHistory_.acceptedSnapshot();
    if (!accepted) return;
    const auto outsideUnits=[this](const SceneSnapshot& snapshot,const std::set<ObjectId>& ids) {
        std::vector<std::set<ObjectId>> outside;
        const auto& graph=sceneManager_.graph();
        const auto world=worldTransforms();
        if (!world) return outside;
        const auto units=offscreen_placement::deletionUnits(graph,snapshot.editModeEdits().groups,snapshot.editGroupIndex(),
            ids,[&](ObjectId id){return snapshot.object(id) && detailSceneEditAdmits(id);});
        if (units.empty()) return outside;
        std::vector<PixelRect> taskbars;
#if defined(HUD_NATIVE_PROBE_TEST_HOST) && HUD_NATIVE_PROBE_TEST_HOST
        if (!isolatedDesktopForTests_)
#endif
            taskbars=visibleDesktopTaskbars(screen_);
        for (const auto& unit:units) {
            std::optional<BoundsRect> bounds;
            for (const auto id:unit) {
                const auto pose=world->find(id);
                if (pose!=world->end() && pose->second.active)
                    bounds=unionBounds(bounds,sceneCache_.physicalBounds(sceneManager_.objects(),graph,id,screen_,pose->second));
            }
            if (bounds && offscreen_placement::mostlyOutside(*bounds,screen_,taskbars)) outside.push_back(unit);
        }
        return outside;
    };
    const auto outside=outsideUnits(*accepted,request->ids);
    if (outside.empty()) return;
    const auto state=workspaceSnapshot();
    const auto scope=editModeSceneScope();
    const auto plan=[&](const std::set<ObjectId>& roots) {
        return edit_mode::deleteObjects(state,scope,roots,SceneCandidateEncoding::DeferToCommit);
    };
    std::set<ObjectId> targets;
    for (const auto& unit:outside) targets.insert(unit.begin(),unit.end());
    auto change=plan(targets);
    std::size_t count=outside.size();
    if (FAILED(change.code) && outside.size()>1) {
        targets.clear();count=0;
        for (const auto& unit:outside) if (SUCCEEDED(plan(unit).code)) {
            targets.insert(unit.begin(),unit.end()); ++count;
        }
        if (targets.empty()) return;
        change=plan(targets);
    }
    if (FAILED(change.code) || !change.candidate) return;

    const auto editor=objectEditorWindow_?objectEditorWindow_->handle():nullptr;
    const auto foreground=GetForegroundWindow();
    // Windows returns activation to the dialog owner. Use the focused edit
    // window so Undo and Redo keep reaching the canvas or object editor.
    const bool editingWindow=foreground && (foreground==editor || ownsSurface(foreground));
    const auto owner=editingWindow?foreground:controls_;
    const auto complete=[this,request=std::move(*request),accepted,targets=std::move(targets),
        selection=selectionManager_.ids(),outsideUnits,owner,editor](SettingsSystem::MessageResult result) {
        offscreenPlacementConfirming_=false;
        if (offscreenPlacementPending_ && !offscreenPlacementPosted_ && !closing_)
            offscreenPlacementPosted_=PostMessageW(controls_,offscreenPlacementReady,0,0)!=FALSE;
        if (result!=SettingsSystem::MessageResult::Accepted || !editModeChangeReady() || ownsSurface(GetCapture()) ||
            sceneHistory_.hasPreview() || request.epoch!=workspaceEpoch_ || request.detail!=activeDetailSceneId() ||
            request.screen!=screen_ || sceneHistory_.acceptedSnapshot()!=accepted || selectionManager_.ids()!=selection) return;

        std::set<ObjectId> stillOutside;
        for (const auto& unit:outsideUnits(*accepted,request.ids)) stillOutside.insert(unit.begin(),unit.end());
        if (!std::ranges::includes(stillOutside,targets)) return;
        auto change=edit_mode::deleteObjects(workspaceSnapshot(),editModeSceneScope(),targets,SceneCandidateEncoding::DeferToCommit);
        if (FAILED(change.code) || !change.candidate) return;
        auto remaining=selection;
        for (const auto id:change.affected) remaining.erase(id);
        // An empty selection closes the editor. Return its keyboard input to the canvas first.
        const bool handoffToCanvas=editor && owner==editor && remaining.empty() && GetForegroundWindow()==editor;
        if (handoffToCanvas) activateSceneInput({double(screen_.pixels.left),double(screen_.pixels.top)});
        change.selection=std::move(remaining);
        if (FAILED(commitEditModeChange(std::move(change)))) {
            if (handoffToCanvas && sceneInputFocus_ && GetForegroundWindow()==sceneInputFocus_ && IsWindowVisible(editor))
                SetForegroundWindow(editor);
            status(L"객체를 삭제하지 못했습니다.");
        }
    };
    offscreenPlacementConfirming_=true;
#if defined(HUD_NATIVE_PROBE_TEST_HOST)
    if (offscreenDeletionProbe) {
        complete((*offscreenDeletionProbe)(count>1)?SettingsSystem::MessageResult::Accepted:SettingsSystem::MessageResult::Canceled);
        return;
    }
#endif
    const bool english=objectEditorEnglish(appSettings_);
    const auto body=english?(count>1?L"Very little of these objects is visible on screen.\n\nDelete these objects?":
        L"Very little of this object is visible on screen.\n\nDelete this object?"):
        (count>1?L"객체가 화면에 보여지는 영역이 매우 적습니다.\n\n이 객체들은 삭제할까요?":
            L"객체가 화면에 보여지는 영역이 매우 적습니다.\n\n이 객체를 삭제할까요?");
    try {
        if (settingsWindow_ && settingsWindow_->showMessage(owner,
            {english?L"Delete objects":L"객체 삭제",body,english?L"Delete":L"삭제",true},appSettings_,complete)) return;
    } catch (...) {
        // Message text or its callback can fail to allocate before admission.
    }
    complete(SettingsSystem::MessageResult::Canceled);
}
