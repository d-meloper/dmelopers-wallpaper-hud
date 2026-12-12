// Included after Probe and the interactive preparation controller.
#if defined(HUD_NATIVE_PROBE_TEST_HOST) && HUD_NATIVE_PROBE_TEST_HOST
namespace {
using EditModePopupProbe=std::function<UINT(std::span<const canvas_menu::Item>)>;
thread_local const EditModePopupProbe* activeEditModePopupProbe{};

class ScopedEditModePopupProbe {
public:
    explicit ScopedEditModePopupProbe(EditModePopupProbe probe)
        : probe_(std::move(probe)),previous_(std::exchange(activeEditModePopupProbe,&probe_)) {}
    ~ScopedEditModePopupProbe() { activeEditModePopupProbe=previous_; }
    ScopedEditModePopupProbe(const ScopedEditModePopupProbe&)=delete;
    ScopedEditModePopupProbe& operator=(const ScopedEditModePopupProbe&)=delete;
private:
    const EditModePopupProbe probe_;
    const EditModePopupProbe* previous_;
};

enum class EditModeCutStage {
    MenuReady, Command, LiveSnapshot, Plan, Prepared, AcceptedSnapshot, DisplayStart, Presented,
    SaveQueued, Pins, DurableReceipt, InputReady, Count
};

struct EditModeCutTimings {
    using Clock=std::chrono::steady_clock;
    Clock::time_point start;
    std::array<Clock::time_point,static_cast<std::size_t>(EditModeCutStage::Count)> stages{};
};
thread_local std::shared_ptr<EditModeCutTimings> measuredEditModeCut;

void markEditModeCut(EditModeCutStage stage) noexcept {
    if (measuredEditModeCut)
        measuredEditModeCut->stages[static_cast<std::size_t>(stage)]=EditModeCutTimings::Clock::now();
}
}
#define HUD_EDIT_MODE_CUT_STAGE(stage) markEditModeCut(EditModeCutStage::stage)
#else
#define HUD_EDIT_MODE_CUT_STAGE(stage) ((void)0)
#endif

const edit_mode::InstancePolicy* Probe::editModeAssetPolicy(std::string_view instanceId) const {
    if (!userEditBindings_ || userEditBindings_->sceneId!=workspaceSceneId_) return nullptr;
    const auto found=userEditBindings_->editModePolicies.find(std::string(instanceId));
    return found==userEditBindings_->editModePolicies.end()?nullptr:found->second.get();
}

edit_mode::SceneScope Probe::editModeSceneScope() const {
    edit_mode::SceneScope scope;
    scope.sceneId=workspaceSceneId_;
    if (!userEditBindings_ || userEditBindings_->sceneId!=scope.sceneId) return scope;
    scope.owners=userEditBindings_->editModeOwners;
    scope.members=userEditBindings_->editWorkspaceMembers;
    for (const auto id:scope.members)
        if (editExposed(id)) scope.exposed.insert(id);
    if (editModeUnboundEpoch_==workspaceEpoch_) for (const auto& [id,owner]:editModeUnboundOwners_) {
        scope.owners.emplace(id,owner);
        scope.members.insert(id);
        if (editExposed(id)) scope.exposed.insert(id);
    }
    return scope;
}

std::optional<Probe::EditDragLockTarget> Probe::editDragLockTarget(const SceneSnapshot& snapshot,
    const edit_mode::SceneScope& scope,const std::set<ObjectId>& selected) {
    const auto& graph=sceneManager_.graph();
    const auto objects=sceneManager_.objects();
    const auto& indices=sceneCache_.hierarchy(objects,graph).indices;
    const auto& groups=snapshot.editModeEdits().groups;
    const auto& groupIndex=snapshot.editGroupIndex();
    const auto find=[&](ObjectId id) { return snapshot.object(id); };
    const auto eligible=[&](ObjectId id) { return scope.exposed.contains(id) && find(id) && detailSceneEditAdmits(id); };
    EditDragLockTarget result;
    for (auto id:edit_mode::normalizeCommandTargets(graph,scope,selected,find)) {
        if (!groupIndex.parent(id)) {
            const auto slot=activeItemSlot(objects,graph,indices,id);
            const auto group=slot?publicSlotGroupOf(objects,graph,indices,*slot):managedSlotGroup(objects,graph,indices,id);
            id=edit_mode::commandTarget(graph,scope,group.value_or(id),find);
        }
        if (!eligible(id)) return {};
        result.ids.insert(id);
    }
    if (result.ids.empty()) return {};
    std::set<edit_mode::GroupMember> units;
    for (const auto id:result.ids) units.insert(groupIndex.outer(id));
    result.locked=true;
    for (const auto& unit:units) {
        if (const auto* group=std::get_if<edit_mode::EditGroupId>(&unit)) {
            if (!std::ranges::all_of(groupIndex.leaves(groups,unit),eligible)) return {};
            result.locked &= !groups.at(*group).dragEnabled;
        } else result.locked &= !find(std::get<ObjectId>(unit))->transform.dragEnabled;
    }
    return result;
}

HRESULT Probe::toggleEditDragLock(const edit_mode::SceneScope& scope,const EditDragLockTarget& target) {
    if (!editModeChangeReady()) return E_ACCESSDENIED;
    return commitEditModeChange(edit_mode::setEditDragEnabled(workspaceSnapshot(),scope,target.ids,target.locked));
}

bool Probe::editModePointerActive() const {
    return input_.contextMenuOpen() || input_.dragActive() || input_.clickActive() || items_.dragActive() ||
        selectionManager_.marqueeActive() || sceneResizeGesture_.has_value();
}

bool Probe::editModeChangeReady(bool clipboardRead,SceneChangeSource source) const {
    return (editMode_ || source==SceneChangeSource::AppSettings) &&
        stateReady_ && stateWritable_ && !closing_ && !closeRequested_ && !loading_ &&
        !restoring_ && !isolationEnabled_ && !uiFrozen_ && !editModePointerActive() && !sceneHistory_.editBarrier() &&
        !librarySceneBusy() && (clipboardRead || !pendingEditModeChange_) &&
        userEditBindings_ && userEditBindings_->sceneId==workspaceSceneId_ &&
        sceneHistory_.acceptedSnapshot() && sceneHistory_.acceptedGeneration()==workspaceGeneration_;
}

bool Probe::editModeMenuContextCurrent(std::string_view scene,std::uint64_t epoch,std::uint64_t generation,
    const UserEditBindingPlan* captured) const {
    if (scene!=workspaceSceneId_ || epoch!=workspaceEpoch_ || generation!=workspaceGeneration_) return false;
    const auto* current=userEditBindings_.get();
    // The library can republish the same verified plan during the popup loop.
    return current==captured || (current && captured && current->sceneId==captured->sceneId &&
        current->token==captured->token);
}

void Probe::clearEditModeClipboard() {
    const bool hadPins=editModeClipboard_.has_value() || pendingEditModeChange_.has_value();
    editModeClipboard_.reset();
    pendingEditModeChange_.reset();
    editModeSelectionAfterBindings_.reset();
    if (hadPins && !closing_) refreshAssetPins();
}

float Probe::editModeCutOpacity(ObjectId id,const ObjectGraph* projection) const noexcept {
    if (!editMode_ || pendingEditModeCutPlacement_ || !editModeClipboard_ || !editModeClipboard_->cut ||
        editModeClipboard_->scene!=workspaceSceneId_ || editModeClipboard_->epoch!=workspaceEpoch_) return 1.0f;
    try {
        const auto& graph=projection?*projection:sceneManager_.graph();
        if (edit_mode::cutContains(graph,*editModeClipboard_->cut,id)) return 0.5f;
    } catch (...) {}
    return 1.0f;
}

bool Probe::cancelEditModeCut() {
    if (pendingEditModeCutPlacement_ || !editModeClipboard_ || !editModeClipboard_->cut ||
        editModeClipboard_->scene!=workspaceSceneId_ || editModeClipboard_->epoch!=workspaceEpoch_) return false;
    editModeClipboard_.reset();
    try { refreshAssetPins(); } catch (...) {}
    if (stateReady_ && !restoring_ && !closing_) try { synchronizeScene(SceneSync::EditorPreview); } catch (...) {}
    return true;
}

HRESULT Probe::rollbackEditModeCutPlacement(HRESULT code) {
    auto placement=std::exchange(pendingEditModeCutPlacement_,std::nullopt);
    if (!placement) return code;
    sceneHistory_.discardProvisionalNativeSave(placement->sequence);
    bool restored=false;
    try {
        const auto& before=*placement->before;
        if (workspaceGeneration_==before.generation()) {
            restored=true;
            synchronizeScene(SceneSync::EditorPreview);
        }
        else if (workspaceSceneId_==before.header().sceneId && sceneHistory_.acceptedSnapshot()==placement->before) {
            EditModeScenePresentation presentation{before,placement->selection.before,
                std::move(placement->previousBindings),std::move(placement->previousUnbound)};
            restored=SUCCEEDED(applyUserEditScene(before.materialize(),placement->images,nullptr,nullptr,&presentation));
        }
    } catch (...) {}
    sceneHistory_.setEditBarrier(interactiveBarrierCommand_.has_value());
    if (!restored) stateWritable_=false;
    stateDirty_=sceneHistory_.interactiveDirty() || sceneHistory_.hasLatestSave();
    projectSaveError_=code; projectStatusDirty_=true;
    if (closeRequested_) { closeRequested_=false; stateUi(true); }
    try {
        refreshAssetPins(); refreshObjectEditor(); updateInteractiveUserEdit({},false);
        if (restored) status(L"잘라낸 객체를 저장하지 못해 원래 위치를 유지합니다. "+hresultText(code));
        else status(L"잘라낸 객체의 표시를 복구하지 못했습니다. 마지막 저장 파일을 유지합니다. "+hresultText(code));
    } catch (...) {}
    return code;
}

bool Probe::settleEditModeCutSave(const ProbeStateSave& result) {
    if (!pendingEditModeCutPlacement_ || pendingEditModeCutPlacement_->sequence!=result.sequence) return false;
    const auto& candidate=*pendingEditModeCutPlacement_->next;
    if (FAILED(result.code) || result.superseded || candidate.header().sceneId!=result.sceneId ||
        candidate.generation()!=result.generation) {
        rollbackEditModeCutPlacement(FAILED(result.code)?result.code:HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
#if !WALLPAPER_HUD_STUDIO && HUD_DISTRIBUTION_BUILD
        rejectAppUpdateShutdown("APP_UPDATE_SAVE_FAILED");
#endif
        failTrayRestart();
        finishInteractiveBarrier();
        return true;
    }
    HUD_EDIT_MODE_CUT_STAGE(DurableReceipt);
    auto placement=std::exchange(pendingEditModeCutPlacement_,std::nullopt);
    sceneHistory_.acceptNative(placement->next,std::move(placement->images),GetTickCount64(),true,
        std::move(placement->selection),{},std::move(placement->groupSession));
    sceneHistory_.completeInteractiveSave(result.sequence,S_OK,false,GetTickCount64());
    sceneHistory_.completeQueuedSave(result.sceneId,result.generation,S_OK,workspaceEpoch_);
    sceneHistory_.setEditBarrier(interactiveBarrierCommand_.has_value());
    editModeClipboard_.reset();
    stateDirty_=sceneHistory_.interactiveDirty() || sceneHistory_.hasLatestSave();
    projectSaveError_=S_OK; projectStatusDirty_=true;
    if (placement->refreshBindings) {
#if WALLPAPER_HUD_STUDIO
        studioWorkspaceDirty_.reset();
#endif
        librarySnapshotDirty_=true;
        librarySnapshotForced_=true;
    }
    try {
        durableAssetPins_.clear();
        placement->next->appendResourcePaths(durableAssetPins_);
        refreshAssetPins();
        followSceneSelection(SceneSelectionRefresh::None);
        refreshObjectEditor();
        updateInteractiveUserEdit({},false);
        if (settleDetailSceneSettingsSave(result.sceneId,result.generation,S_OK)) updateSettings(false);
        if (placement->refreshBindings && !PostMessageW(controls_,libraryReady,0,0)) requestLibrarySnapshot(true);
    } catch (...) {}
    finishInteractiveBarrier();
#if defined(HUD_NATIVE_PROBE_TEST_HOST) && HUD_NATIVE_PROBE_TEST_HOST
    if (measuredEditModeCut && editModeChangeReady()) HUD_EDIT_MODE_CUT_STAGE(InputReady);
#endif
    return true;
}

void Probe::deferEditModeSelection(SceneEditSystem::EditSelection selection) {
    editModeSelectionAfterBindings_=EditModePendingSelection{workspaceSceneId_,workspaceEpoch_,std::move(selection),
        {selectionManager_.ids(),hasSelection()?std::optional(selected().id):std::nullopt}};
}

bool Probe::isDeferredEditModeSelectionCurrent() const {
    const auto& pending=editModeSelectionAfterBindings_;
    return pending && pending->scene==workspaceSceneId_ && pending->epoch==workspaceEpoch_ &&
        pending->before.ids==selectionManager_.ids() &&
        pending->before.primary==(hasSelection()?std::optional(selected().id):std::nullopt);
}

HRESULT Probe::applyEditModeOrder(const edit_mode::SceneScope& scope,const std::set<ObjectId>& targets,
    ObjectReorderOperation operation) {
    if (!editModeChangeReady() || workspaceGeneration_==UINT64_MAX) return E_ACCESSDENIED;
    try {
        const auto orderedTargets=expandEditGroupSelection(targets);
        const auto current=workspaceSnapshot();
        const auto before=sceneHistory_.acceptedSnapshot();
        // A legacy preview or an unsettled policy may change more than order.
        if (sceneHistory_.hasPreview() || sceneManager_.managedPolicyDirty())
            return commitEditModeChange(edit_mode::reorder(current,scope,orderedTargets,operation));
        const auto plan=edit_mode::planReorder(current,scope,orderedTargets,operation);
        if (plan.orders.empty()) return S_OK;

        struct Change { std::size_t index; ObjectId id; std::int64_t label; };
        std::vector<Change> changes;
        std::vector<SavedObject> replacements;
        changes.reserve(plan.orders.size());
        replacements.reserve(plan.orders.size());
        const auto& indices=sceneCache_.hierarchy(sceneManager_.objects(),sceneManager_.graph()).indices;
        for (const auto& [id,label]:plan.orders) {
            const auto found=indices.find(id);
            const auto* saved=before->object(id);
            if (found==indices.end() || !saved) return HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
            const auto& live=sceneManager_.objectAt(found->second);
            if (live.id!=id || live.object.sortingLayer!=saved->transform.sortingLayer ||
                live.object.loadOrder!=saved->transform.loadOrder) return HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
            changes.push_back({found->second,id,label});
            auto& replacement=replacements.emplace_back(*saved);
            replacement.transform.loadOrder=label;
        }
        auto next=before->patchWithEditorState(replacements,current,workspaceGeneration_+1);
        const auto invalidate=[&] {
            for (const auto& change:changes) sceneCache_.invalidateObject(change.id);
        };
        const auto swapOrders=[&] {
            for (auto& change:changes) sceneManager_.swapPreparedLoadOrder(change.index,change.label);
        };
        invalidate();
        swapOrders();
        bool presented=false;
        try { presented=synchronizeScene(); } catch (...) {}
        if (!presented) {
            swapOrders();
            try { invalidate(); presented=synchronizeScene(); } catch (...) {}
            if (!presented) stateWritable_=false;
            return E_FAIL;
        }
        workspaceGeneration_=next->generation();
        sceneHistory_.acceptInteractive(std::move(next),{},GetTickCount64());
        stateDirty_=true;
        projectSaveError_=S_OK;
        projectStatusDirty_=true;
        // The same timer as field edits selects the debounced save deadline.
        // Resource identities did not change, so the current pins remain valid.
        SetTimer(controls_,interactiveSaveTimer,1,nullptr);
        return S_OK;
    } catch (HRESULT code) { return code; }
      catch (const std::bad_alloc&) { return E_OUTOFMEMORY; }
      catch (...) { return E_INVALIDARG; }
}

HRESULT Probe::commitEditModeChange(edit_mode::SceneChange&& change,SceneEditSystem::Images images,SceneChangeSource source,
    LiveEditImages liveImages,const nlohmann::json* placementCommand,std::uint64_t* placementSubmittedQpc) {
    if (FAILED(change.code) || !change.candidate) return change.code;
    if (!editModeChangeReady(false,source) || workspaceGeneration_==UINT64_MAX) return E_ACCESSDENIED;
    if (change.cutPlacement && (!state_ || sceneHistory_.interactiveSaveInFlight() || sceneHistory_.hasInFlightSave() ||
        sceneHistory_.hasLatestSave())) return HRESULT_FROM_WIN32(ERROR_BUSY);
    if (change.cutPlacement && sceneHistory_.interactiveConflict())
        return FAILED(sceneHistory_.interactiveSaveError())?sceneHistory_.interactiveSaveError():HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    try {
        if (change.stillCurrent && !change.stillCurrent()) return HRESULT_FROM_WIN32(ERROR_CANCELLED);
        if (auto finalize=std::move(change.finalizePreparedImages)) {
            const auto code=finalize(change,images);
            if (FAILED(code)) return code;
            if (!change.candidate) return E_INVALIDARG;
        }
        auto& candidate=*change.candidate;
        if (candidate.sceneId!=workspaceSceneId_ || candidate.generation!=workspaceGeneration_)
            return HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
        candidate.generation=workspaceGeneration_+1;
        const auto before=sceneHistory_.acceptedSnapshot();
        const bool changesObjectCount=candidate.objects.size()!=before->size();
        const bool composeOnce=changesObjectCount || change.holdObjectEditor || change.cutPlacement;
        if (changesObjectCount) asset_script::retainHighwater(candidate,*sceneHistory_.acceptedState());
        auto prepared=sceneHistory_.prepareCandidate(candidate);
        if (FAILED(prepared.code)) return prepared.code;
        if (change.cutPlacement) HUD_EDIT_MODE_CUT_STAGE(Prepared);
        auto& state=prepared.edit.candidate;
        if (prepared.edit.changes.empty()) {
            if (change.cutPlacement) cancelEditModeCut();
            return S_OK;
        }
        const auto selectionBefore=SceneEditSystem::EditSelection{selectionManager_.ids(),
            hasSelection()?std::optional(selected().id):std::nullopt};
        SceneEditSystem::EditSelection selectionAfter=selectionBefore;
        if (change.selection) selectionAfter.ids=*change.selection;
        else if (change.selected) selectionAfter.ids={*change.selected};
        if (change.selected && selectionAfter.ids.contains(*change.selected)) selectionAfter.primary=change.selected;
        if (selectionAfter.primary && !selectionAfter.ids.contains(*selectionAfter.primary)) selectionAfter.primary.reset();
        std::optional<SceneEditSystem::SelectionChange> historySelection;
        if (change.selection) historySelection=SceneEditSystem::SelectionChange{selectionBefore,selectionAfter};
        if (liveImages==LiveEditImages::Collect) for (const auto& object:sceneManager_.objects()) {
            if (object.basic.image && !object.basic.image->path.empty() && object.image())
                images.try_emplace(object.basic.image->path,object.image());
        }
        for (const auto& object:state.objects) {
            if (!change.affected.contains(object.id) || !object.basic.image || !object.basic.image->nineSlice.enabled ||
                object.basic.image->path.empty()) continue;
            const auto& visual=*object.basic.image;
            const auto* previous=before->object(object.id);
            if (previous && previous->basic.image && previous->basic.image->path==visual.path &&
                previous->basic.image->nineSlice==visual.nineSlice) continue;
            const auto found=images.find(visual.path);
            if (found==images.end() || !found->second || !found->second->atlas.empty() ||
                !validImageNineSlice(visual.nineSlice,found->second->width,found->second->height)) return E_INVALIDARG;
        }
        auto accepted=SceneSnapshot::fromState(state);
        if (change.cutPlacement) HUD_EDIT_MODE_CUT_STAGE(AcceptedSnapshot);
        const auto& previousGroupSession=sceneHistory_.objectGroupSession();
        const auto& parkedGroups=change.groupSession?change.groupSession->groups:previousGroupSession.groups;
        std::vector<ObjectId> resetParkedGroups;
        for (const auto& [id,group]:parkedGroups)
            if (group->pendingDefaults.size()!=group->parked.size() &&
                publicGroupDefaultSourceChanged(*before,*accepted,id,change.affected)) resetParkedGroups.push_back(id);
        if (!resetParkedGroups.empty()) {
            if (!change.groupSession) change.groupSession=previousGroupSession;
            for (const auto id:resetParkedGroups) change.groupSession->markParkedDefaults(id);
        }
        const auto& proposedGroups=change.groupSession?change.groupSession->groups:previousGroupSession.groups;
        std::set<ObjectId> retainedGroups;
        std::vector<ObjectId> queuedGroups;
        const auto retainGroup=[&](const SavedObject* object) {
            if (object && object->custom.objectGroup && object->custom.objectGroup->publicPrefab &&
                proposedGroups.contains(object->id) && retainedGroups.insert(object->id).second)
                queuedGroups.push_back(object->id);
        };
        for (const auto& [id,_]:proposedGroups) retainGroup(accepted->object(id));
        for (std::size_t i=0;i<queuedGroups.size();++i)
            for (const auto& cell:proposedGroups.at(queuedGroups[i])->parked)
                for (const auto& member:cell->members) retainGroup(&member.object);
        if (!change.groupSession && retainedGroups.size()!=proposedGroups.size()) change.groupSession=previousGroupSession;
        SceneEditSystem::GroupSession groupSession;
        if (change.groupSession) {
            std::erase_if(change.groupSession->groups,[&](const auto& entry){ return !retainedGroups.contains(entry.first); });
            if (change.groupSession->groups!=previousGroupSession.groups) {
                change.groupSession->retainImages(images);
                groupSession=std::make_shared<const PublicObjectGroupSession>(std::move(*change.groupSession));
            }
        }
        const bool refreshBindings=!sameInteractiveBindingContext(*before,*accepted);
        auto immediateBindings=refreshBindings?projectPortableEditBindings(*userEditBindings_,*before,*accepted,state):nullptr;
        if (placementCommand && !immediateBindings) return S_FALSE;
        const bool waitForEditorBindings=change.holdObjectEditor && refreshBindings && !immediateBindings;
        auto unbound=editModeUnboundEpoch_==workspaceEpoch_?editModeUnboundOwners_:std::map<ObjectId,std::string>{};
        if (refreshBindings) for (const auto id:change.affected) {
            const auto* object=accepted->object(id);
            if (!object) { unbound.erase(id); continue; }
            if (before->object(id) || !directEditExposure(*object)) continue;
            const auto& origins=accepted->editModeEdits().objects;
            const auto origin=origins.find(id);
            if (origin!=origins.end()) {
                const auto* policy=editModeAssetPolicy(origin->second.instanceId);
                if (!policy || origin->second.source.assetId!=policy->assetId ||
                    (origin->second.source.revision!=policy->revision && !policy->publicCopy(origin->second.source)))
                    return E_ACCESSDENIED;
                unbound.emplace(id,origin->second.instanceId);
            } else {
                // A restored installed member already has an exact asset
                // owner and stable ID. It was absent from the live binding
                // map while parked, so prove the restored mapping directly.
                const PublicObjectGroupSession::AuthoredMember* restored=nullptr;
                for (const auto& [_,group]:previousGroupSession.groups) for (const auto& cell:group->parked)
                    for (const auto& member:cell->members)
                        if (member.object.id==id && member.authored && !member.authored->stableId.empty())
                            restored=&*member.authored;
                if (!restored || !editModeAssetPolicy(restored->instanceId)) return E_ACCESSDENIED;
                const auto& instances=accepted->metadataRoot().at("instances");
                const auto owner=std::ranges::find_if(instances,[&](const auto& row){return row.at("id")==restored->instanceId;});
                if (owner==instances.end() || !owner->at("elements").contains(restored->stableId) ||
                    stateUnsigned(owner->at("elements").at(restored->stableId))!=id) return E_ACCESSDENIED;
                unbound.emplace(id,restored->instanceId);
            }
        }
        if (immediateBindings) std::erase_if(unbound,[&](const auto& entry) {
            return immediateBindings->editWorkspaceMembers.contains(entry.first);
        });
        if (change.cutPlacement) {
            auto cutSaveImages=images;
            auto previousUnbound=editModeUnboundEpoch_==workspaceEpoch_?editModeUnboundOwners_:std::map<ObjectId,std::string>{};
            pendingEditModeCutPlacement_.emplace(PendingEditModeCutPlacement{before,accepted,std::move(images),
                {selectionBefore,selectionAfter},userEditBindings_,std::move(previousUnbound),0,refreshBindings,std::move(groupSession)});
            sceneHistory_.setEditBarrier(true);
            sceneHistory_.admitProvisionalNativeSave(accepted,0,std::move(cutSaveImages));
            stateDirty_=true; projectStatusDirty_=true;
        }
        const auto& displayImages=change.cutPlacement?pendingEditModeCutPlacement_->images:images;
        HRESULT applied;
        if (change.cutPlacement) HUD_EDIT_MODE_CUT_STAGE(DisplayStart);
        if (composeOnce) {
            EditModeScenePresentation presentation{*accepted,selectionAfter,
                immediateBindings?immediateBindings:userEditBindings_,std::move(unbound)};
            if (changesObjectCount) applied=applyLibraryScene(std::move(state),displayImages,false,false,nullptr,nullptr,&presentation);
            else applied=applyUserEditScene(std::move(state),displayImages,nullptr,nullptr,&presentation);
        } else applied=applyUserEditScene(std::move(state),displayImages);
        if (placementSubmittedQpc && SUCCEEDED(applied)) {
            LARGE_INTEGER submitted{};
            if (QueryPerformanceCounter(&submitted)) *placementSubmittedQpc=static_cast<std::uint64_t>(submitted.QuadPart);
        }
        if (change.cutPlacement) {
            if (FAILED(applied)) return rollbackEditModeCutPlacement(applied);
            HUD_EDIT_MODE_CUT_STAGE(Presented);
            const auto sequence=state_->requestSnapshot(accepted);
            if (!sequence) return rollbackEditModeCutPlacement(HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA));
            pendingEditModeCutPlacement_->sequence=sequence;
            sceneHistory_.bindProvisionalNativeSave(sequence);
            HUD_EDIT_MODE_CUT_STAGE(SaveQueued);
            try { refreshAssetPins(); } catch (...) {}
            HUD_EDIT_MODE_CUT_STAGE(Pins);
            return S_OK;
        }
        if (FAILED(applied)) return applied;
        const bool recordHistory=source==SceneChangeSource::EditMode;
        sceneHistory_.acceptNative(accepted,std::move(images),GetTickCount64(),recordHistory,std::move(historySelection),
            std::move(change.historyInteraction),std::move(groupSession));
        recordOffscreenPlacement(before,accepted,placementCommand);
        if (!recordHistory) sceneHistory_.clear();
        if (refreshBindings) {
            if (!composeOnce) {
                if (immediateBindings) userEditBindings_=std::move(immediateBindings);
                editModeUnboundOwners_=std::move(unbound);
                editModeUnboundEpoch_=workspaceEpoch_;
            }
#if WALLPAPER_HUD_STUDIO
            studioWorkspaceDirty_.reset();
#endif
            librarySnapshotDirty_=true;
        }
        stateDirty_=true;
        projectStatusDirty_=true;
        queueInteractiveSave();
        refreshAssetPins();
        const bool deferSelection=waitForEditorBindings || (refreshBindings &&
            !std::ranges::all_of(selectionAfter.ids,[this](ObjectId id){return editExposed(id); }));
        auto deferredSelection=deferSelection?std::optional(selectionAfter):std::nullopt;
        if (!composeOnce) changeSelection(std::move(selectionAfter.ids),selectionAfter.primary,true,false,true);
        if (deferredSelection) deferEditModeSelection(std::move(*deferredSelection));
        else if (change.selection || change.selected) editModeSelectionAfterBindings_.reset();
        const bool publishWithCompletion=change.holdObjectEditor && change.completion;
        if (composeOnce) {
            followSceneSelection(SceneSelectionRefresh::None);
            // The type command publishes its ready rows with the terminal receipt.
            if (!publishWithCompletion) refreshObjectEditor();
        } else {
            followSceneSelection(SceneSelectionRefresh::SceneAndEditor);
        }
        updateInteractiveUserEdit({},false);
        if (refreshBindings) {
            // Let the editor's completion publish before preparing the background library refresh.
            librarySnapshotForced_=true;
            if (!PostMessageW(controls_,libraryReady,0,0)) requestLibrarySnapshot(true);
        }
        return S_OK;
    } catch (HRESULT code) { return change.cutPlacement?rollbackEditModeCutPlacement(code):code; }
      catch (...) { return change.cutPlacement?rollbackEditModeCutPlacement(E_INVALIDARG):E_INVALIDARG; }
}

HRESULT Probe::prepareEditModeChange(edit_mode::SceneChange change,SceneChangeSource source) {
    if (FAILED(change.code) || !change.candidate) return change.code;
    if (!editModeChangeReady(false,source)) return E_ACCESSDENIED;
    if (change.stillCurrent && !change.stillCurrent()) return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    std::map<std::wstring,SceneImageUses> uses;
    std::map<std::wstring,ImageDecodeIntent> intents;
    const bool authoring=studioValidationLive() || assetSceneActive();
    for (const auto& object:change.candidate->objects) if (object.basic.image && !object.basic.image->path.empty())
        uses[object.basic.image->path].add(*object.basic.image,authoring);
    SceneEditSystem::Images images;
    for (const auto& object:sceneManager_.objects())
        if (object.basic.image && !object.basic.image->path.empty() && object.image())
            images.try_emplace(object.basic.image->path,object.image());
    const auto accepted=sceneHistory_.acceptedSnapshot();
    for (const auto& object:change.candidate->objects) {
        if (!change.affected.contains(object.id) || !object.basic.image || object.basic.image->path.empty()) continue;
        const auto& path=object.basic.image->path;
        const auto intent=uses.at(path).intent();
        const auto live=images.find(path);
        if (live!=images.end() && sceneImagePrepared(*live->second,intent)) continue;
        const auto& reserved=sceneHistory_.objectGroupSession().images;
        if (const auto retained=reserved.find(path);retained!=reserved.end() && retained->second &&
            sceneImagePrepared(*retained->second,intent)) {
            images.insert_or_assign(path,retained->second);
            continue;
        }
        // A section edit can leave a pre-existing unavailable image untouched.
        const auto* previous=change.stillCurrent?accepted->object(object.id):nullptr;
        if (live==images.end() && previous && previous->basic.image && previous->basic.image->path==path &&
            previous->basic.image->nineSlice==object.basic.image->nineSlice) continue;
        intents.insert_or_assign(path,intent);
    }
    if (intents.empty()) return commitEditModeChange(std::move(change),std::move(images),source,LiveEditImages::AlreadyCollected);
    return queueEditModePreparation(std::move(change),std::move(images),std::move(intents),source);
}

HRESULT Probe::queueEditModePreparation(edit_mode::SceneChange change,SceneEditSystem::Images images,
    std::map<std::wstring,ImageDecodeIntent> missing,SceneChangeSource source,
    std::optional<PreparedPrefabPlacement> placement) {
    if (editModePreparationRequest_==UINT64_MAX) return E_FAIL;
    if (!interactivePreparation_) {
        const auto root=stateFile_.empty()?favoritesPath().parent_path():std::filesystem::path(stateFile_).parent_path();
        interactivePreparation_=std::make_unique<UserEditPreparationSystem>(root,[window=controls_] {
            PostMessageW(window,interactivePreparedMessage,0,0);
        });
    }
    const auto request=++editModePreparationRequest_;
    const nlohmann::json command={{"action","editMode.prepareImages"},{"clientId","@edit-mode"},{"instanceId","@edit-mode"},
        {"controlId","images"},{"requestId",stateWireUnsigned(request)}};
    std::vector<std::wstring> paths;
    paths.reserve(missing.size());
    for (const auto& [path,_]:missing) paths.push_back(path);
    if (!interactivePreparation_->submitManagedImages(command,std::move(paths),std::move(missing),placement.has_value()))
        return HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA);
    pendingEditModeChange_=PendingEditModeChange{std::move(change),std::move(images),workspaceSceneId_,
        workspaceEpoch_,workspaceGeneration_,request,source,std::nullopt,std::move(placement)};
    try { refreshAssetPins(); } catch (...) {}
    return S_OK;
}

void Probe::finishEditModePreparation(UserEditPreparationSystem::Result& result) {
    if (!pendingEditModeChange_ || stateUnsigned(result.command.at("requestId"))!=pendingEditModeChange_->request) return;
    const auto code=result.code;
    if (FAILED(code) && !result.failedManagedImage.empty() && pendingEditModeChange_->change.imagePreparationFailed) {
        auto ready=std::exchange(pendingEditModeChange_,std::nullopt);
        refreshAssetPins();
        if (!ready->change.stillCurrent || ready->change.stillCurrent())
            ready->change.imagePreparationFailed(result.failedManagedImage);
        else if (ready->change.completion)
            ready->change.completion(HRESULT_FROM_WIN32(ERROR_CANCELLED));
        return;
    }
    if (SUCCEEDED(code)) for (auto& [path,image]:result.images)
        pendingEditModeChange_->images.insert_or_assign(path,std::move(image));
    pendingEditModeChange_->result=code;
    resumeEditModePreparation();
}

void Probe::resumeEditModePreparation() {
    if (!pendingEditModeChange_ || !pendingEditModeChange_->result) return;
    const auto& pending=*pendingEditModeChange_;
    const bool current=(editMode_ || pending.source==SceneChangeSource::AppSettings) &&
        !closing_ && !closeRequested_ && pending.scene==workspaceSceneId_ &&
        pending.epoch==workspaceEpoch_ && pending.generation==workspaceGeneration_ &&
        (!pending.change.stillCurrent || pending.change.stillCurrent());
    // An unsuccessful prefab decode can still retry through the library placement path.
    if (current && (pending.prefab || SUCCEEDED(*pending.result)) && editModePointerActive()) return;
    auto ready=std::exchange(pendingEditModeChange_,std::nullopt);
    const auto& completion=ready->change.completion;
    if (!current) {
        refreshAssetPins();
        if (completion) completion(HRESULT_FROM_WIN32(ERROR_CANCELLED));
        return;
    }
    auto code=*ready->result;
    if (ready->prefab) {
        const auto& prefab=*ready->prefab;
        const bool exact=editModeChangeReady() && prefab.bindings.lock()==userEditBindings_ &&
            stateUnsigned(prefab.command.at("expectedDetailRevision"))==detailSceneRevision_;
        if (SUCCEEDED(code) && exact)
            code=commitPreparedPrefab(std::move(ready->change),std::move(ready->images),prefab);
        else code=S_FALSE;
        if (code==S_FALSE) {
            if (debugLoggingEnabled()) try {
                HUD_LOG_EVENT(LogLevel::Debug,"editor","prefab_preparation_fallback",{{"assetId",prefab.command.at("id")},
                    {"prefabId",prefab.command.at("prefabId")},{"hresult",static_cast<std::int32_t>(*ready->result)},
                    {"bindingCurrent",exact}});
            } catch (...) {}
            try { refreshAssetPins(); } catch (...) {}
            settingsCommand(std::move(ready->prefab->command),false,false,true);
            return;
        }
    } else if (SUCCEEDED(code)) code=commitEditModeChange(std::move(ready->change),std::move(ready->images),ready->source);
    if (completion) completion(code);
    if (FAILED(code)) {
        refreshAssetPins();
        if (ready->prefab) {
            if (!closing_ && !closeRequested_ && !libraryClosing_) {
                const bool english=objectLibraryEnglish();
                showCanvasLibraryMessage(settingsWindow_.get(),controls_,appSettings_,english?L"Add object":L"객체 추가",
                    (english?L"Could not place the object. ":L"객체를 배치하지 못했습니다. ")+hresultText(code));
            }
        } else status(L"객체를 만들지 못했습니다. 기존 장면을 유지합니다. "+hresultText(code));
    }
}

void Probe::queuePreparedEditModeChange() {
    if (editModePointerActive()) return;
    if (pendingEditModeChange_ && pendingEditModeChange_->result)
        PostMessageW(controls_,interactivePreparedMessage,0,0);
    if (pendingInstalledPrefabPlacement_ && !libraryBusy_) queueSelectionRefresh();
}

namespace {
edit_mode::ShortcutKeys editModeShortcutKeys() noexcept {
    return {GetKeyState(VK_CONTROL)<0,GetKeyState(VK_MENU)<0,GetKeyState(VK_SHIFT)<0};
}

canvas_menu::ShortcutResult editModePopupShortcut(const MSG& message) noexcept {
    if (message.message<WM_KEYFIRST || message.message>WM_KEYLAST) return {};
    return edit_mode::popupShortcut(message,editModeShortcutKeys());
}

const edit_mode::PrefabDefinition* editModePrefab(const edit_mode::InstancePolicy& policy,std::string_view id) {
    const auto& prefabs=policy.declaration.prefabs;
    const auto found=std::find_if(prefabs.begin(),prefabs.end(),[&](const auto& prefab){return prefab.id==id;});
    return found==prefabs.end()?nullptr:&*found;
}
bool editModePrefabHas(const edit_mode::PrefabDefinition& prefab,edit_mode::PrefabComponent component) {
    return std::find(prefab.components.begin(),prefab.components.end(),component)!=prefab.components.end();
}
std::wstring editModeManagedImage(const edit_mode::InstancePolicy& policy,const edit_mode::PrefabDefinition& prefab) {
    if (!prefab.image) return {};
    const auto* path=policy.managedImagePath(prefab);
    if (!path) throw E_ACCESSDENIED;
    return *path;
}
const edit_mode::PrefabDefinition* editModeGroupMemberRecipe(const edit_mode::InstancePolicy& policy,
    const edit_mode::ObjectGroupPrefab& group,std::string_view id) {
    if (std::ranges::find(group.prefabs,id)==group.prefabs.end()) return nullptr;
    return editModePrefab(policy,id);
}

struct EditModePrefabConversion {
    const edit_mode::ObjectOrigin* origin{};
    const edit_mode::InstancePolicy* policy{};
    std::string_view prefabId;
    std::vector<std::pair<std::string_view,const edit_mode::PrefabDefinition*>> options;
};

std::optional<EditModePrefabConversion> editModePrefabConversion(const UserEditBindingPlan& plan,
    const SceneSnapshot& snapshot,const ObjectGraph& graph,ObjectId id) {
    const auto* object=snapshot.object(id);
    const auto& stored=snapshot.editModeEdits().objects;
    const auto origin=stored.find(id),source=plan.editModeSources.find(id);
    if (!object || !userEditObjectExposed(plan,*object) || origin==stored.end() || source==plan.editModeSources.end() ||
        source->second!=origin->second) return {};
#if WALLPAPER_HUD_STUDIO
    if (plan.studioDraftSources.contains(id)) return {};
#endif
    const auto& [instanceId,sourcePrefab]=origin->second;
    const auto owner=plan.editModeOwners.find(id);
    const auto policy=plan.editModePolicies.find(instanceId);
    const auto verified=plan.verifiedInstances.find(instanceId);
    if (owner==plan.editModeOwners.end() || owner->second!=instanceId || policy==plan.editModePolicies.end() ||
        !policy->second || policy->second->assetId!=sourcePrefab.assetId || verified==plan.verifiedInstances.end() ||
        !verified->second || !verified->second->definitions.contains({sourcePrefab.revision,sourcePrefab.prefabId}) ||
        policy->second->authoredPrefabs.contains(sourcePrefab.prefabId)) return {};
    if (const auto parent=graph.parent(id)) {
        const auto* parentObject=snapshot.object(*parent);
        if (!parentObject || (parentObject->custom.slot && object->custom.item)) return {};
        if (const auto& group=parentObject->custom.objectGroup;group &&
            (group->templateId==id || std::ranges::any_of(group->cells,[id](const auto& cell) {return cell.second==id;}))) return {};
    }
    if (object->custom.slot && (object->custom.slot->cell || objectEditorContentSlot(snapshot,id)!=id)) return {};
    if (object->custom.objectGroup && !objectEditorPublicGroup(plan,snapshot,id)) return {};
    const auto& asset=*policy->second;
    const auto* groupRecipe=editModePrefab(asset,"object-group");
    const auto* current=plan.editorPrefabFor(id);
    if (!current || !groupRecipe || !groupRecipe->objectGroup ||
        (current!=groupRecipe && !editModeGroupMemberRecipe(asset,*groupRecipe->objectGroup,current->id))) return {};

    EditModePrefabConversion result{&origin->second,&asset,current->id,{}};
    for (const auto& type:groupRecipe->objectGroup->prefabs) {
        if (type==current->id) continue;
        const auto active=std::ranges::find(asset.declaration.prefabs,type,&edit_mode::PrefabDefinition::replacesPrefab);
        const auto* recipe=active==asset.declaration.prefabs.end()?editModePrefab(asset,type):&*active;
        if (recipe && (!recipe->image || asset.managedImagePath(*recipe)) &&
            verified->second->definitions.contains({asset.revision,recipe->id})) result.options.emplace_back(type,recipe);
    }
    if (current!=groupRecipe && !snapshot.editGroupIndex().parent(id) &&
        verified->second->definitions.contains({asset.revision,groupRecipe->id}))
        result.options.emplace_back(groupRecipe->id,groupRecipe);
    if (result.options.empty()) return {};
    return result;
}

edit_mode::SceneChange editModeConvertPrefab(const ProbeState& before,const edit_mode::SceneScope& scope,
    ObjectId id,const EditModePrefabConversion& conversion,std::string_view type,bool english) {
    const auto option=std::ranges::find_if(conversion.options,[&](const auto& value){return value.first==type;});
    if (option==conversion.options.end()) throw E_ACCESSDENIED;

    const auto& policy=*conversion.policy;
    const auto& recipe=*option->second;
    auto destination=edit_mode::preparePrefabConversionContent(policy,recipe,english);
    std::optional<std::string> wrapMember;
    std::optional<edit_mode::PrefabConversionContent> memberDestination;
    if (recipe.objectGroup) {
        const auto* member=editModeGroupMemberRecipe(policy,*recipe.objectGroup,conversion.prefabId);
        if (!member) throw E_ACCESSDENIED;
        wrapMember=member->id;
        memberDestination=edit_mode::preparePrefabConversionContent(policy,*member,english);
    }
    const edit_mode::ObjectOrigin origin{conversion.origin->instanceId,{policy.assetId,policy.revision,recipe.id}};
    return edit_mode::convertScenePrefab(before,scope,id,origin,std::move(destination),
        std::move(wrapMember),std::move(memberDestination),false,SceneCandidateEncoding::DeferToCommit);
}

void editModeUsePrefabShape(edit_mode::ClipboardNode& node,const std::vector<edit_mode::PrefabComponent>& components) {
    using edit_mode::PrefabComponent;
    node.components=components;
    const auto has=[&](PrefabComponent component) {return std::find(components.begin(),components.end(),component)!=components.end();};
    std::erase_if(node.fields.scalars,[&](const auto& value) {
        const auto& field=value.field;
        if (field.starts_with("image.")) return !has(PrefabComponent::Image);
        if (field.starts_with("outline.")) return !has(PrefabComponent::Outline);
        if (field.starts_with("hoverFeedback.")) return !has(PrefabComponent::HoverFeedback);
        if (field.starts_with("item.")) return !has(PrefabComponent::Item);
        if (field.starts_with("text.")) return !has(PrefabComponent::Text);
        if (field.starts_with("rectangle.")) return !has(PrefabComponent::Rectangle);
        if (field.starts_with("clockText.")) return !has(PrefabComponent::ClockText);
        return false;
    });
}
}

bool Probe::handleEditModeEscape() {
    if (!editMode_ || closing_ || closeRequested_ || restoring_ || input_.contextMenuOpen() ||
        !IsWindowEnabled(controls_)) return false;
    if (pendingEditModeCutPlacement_) return true;
    if (sceneResizeGesture_ && (sceneResizeGesture_->hit.rotatesSelection() || sceneResizeGesture_->hit.togglesDragLock())) {
        cancelDrag();
        return true;
    }
    const bool canceledCut=cancelEditModeCut();
    // Closing the ObjectEditor may wait for its draft handoff. Cancel the
    // canvas gesture now so a button release cannot accept its preview.
    if (editModePointerActive()) cancelDrag();
    if (!canceledCut) requestExitEditMode();
    return true;
}

bool Probe::routeEditModeShortcut(const MSG& message) {
    if (!editMode_ || !edit_mode::shortcutKeyDown(message)) return false;
    return dispatchEditModeShortcut(message,GetFocus(),GetForegroundWindow(),editModeShortcutKeys());
}

bool Probe::dispatchEditModeShortcut(const MSG& message,HWND focus,HWND foreground,edit_mode::ShortcutKeys keys) {
    if (!editMode_ || !edit_mode::shortcutKeyDown(message)) return false;
    // Only the focused HUD canvas or controller owns scene shortcuts.
    if ((!ownsSurface(message.hwnd) && message.hwnd!=imageWindow_ && message.hwnd!=controls_) ||
        focus!=message.hwnd || foreground!=GetAncestor(message.hwnd,GA_ROOT)) return false;
    const bool repeated=edit_mode::repeatedShortcutKey(message);
    if (message.wParam==VK_ESCAPE && !keys.control && !keys.alt && !keys.shift)
        return repeated || handleEditModeEscape();
    if (const auto history=edit_mode::historyShortcut(message,keys)) {
        if (repeated || ownsSurface(GetCapture()) || !IsWindowEnabled(controls_)) return true;
        const bool redo=*history==edit_mode::HistoryDirection::Redo;
        try {
#if WALLPAPER_HUD_STUDIO
            requestSceneHistory(redo);
#else
            const auto result=applySceneHistoryRequest(redo,true);
            if (FAILED(result.code)) status(result.message);
            else consumeProjectCompletion(result.receipt);
#endif
        } catch (...) { status(L"장면 편집 기록을 적용하지 못했습니다."); }
        return true;
    }
    if (message.message==WM_KEYDOWN && message.wParam=='A' && keys.control && !keys.alt && !keys.shift) {
        if (repeated || ownsSurface(GetCapture()) || !IsWindowEnabled(controls_) || !editModeChangeReady(true)) return true;
        try {
            const auto primary=hasSelection()?std::optional(selected().id):std::nullopt;
            auto ids=expandEditGroupSelection(editModeSceneScope().exposed);
            changeSelection(std::move(ids),primary,true,true,false,MultiSelectionIds::Exact);
            followSceneSelection(SceneSelectionRefresh::None);
        } catch (...) { status(L"편집 가능한 객체를 선택하지 못했습니다."); }
        return true;
    }
    const auto* shortcut=edit_mode::findShortcut(message,keys);
    if (!shortcut) return false;
    const bool clipboardRead=shortcut->action==edit_mode::MenuAction::Copy || shortcut->action==edit_mode::MenuAction::Cut;
    if (repeated || ownsSurface(GetCapture()) ||
        !IsWindowEnabled(controls_) || !editModeChangeReady(clipboardRead)) return true;
    ScopedDesktopDpiContext sceneDpi(controls_);
    Point point{};
    if (shortcut->action==edit_mode::MenuAction::Paste) {
        POINT cursor{};
        if (!GetCursorPos(&cursor)) return true;
        point={double(cursor.x),double(cursor.y)};
    }
    const auto target=hasSelection()?std::optional(selected().id):std::nullopt;
    try {
        if (shortcut->action==edit_mode::MenuAction::DragEnabled) {
            if (!sceneHistory_.previewApplying()) cancelProjectPreviews();
            if (!editModeChangeReady()) return true;
            const auto scope=editModeSceneScope();
            if (const auto lock=editDragLockTarget(*sceneHistory_.acceptedSnapshot(),scope,selectionManager_.ids());lock &&
                FAILED(toggleEditDragLock(scope,*lock))) status(L"드래그 잠금 상태를 변경하지 못했습니다.");
        } else runEditModeMenu(point,target,shortcut->action,shortcut->order);
    }
    catch (...) { status(L"선택한 편집 명령을 적용하지 못했습니다."); }
    return true;
}

bool Probe::currentPlacementBindings(const SceneSnapshot& scene) const {
    return userEditBindings_ && userEditBindings_->sceneId==scene.header().sceneId &&
        (userEditBindings_->sceneGeneration==scene.generation() ||
            (retainedPlacementBindingGeneration_==scene.generation() && retainedPlacementBindings_.lock()==userEditBindings_));
}

void Probe::retainPlacementBindingsFor(const SceneSnapshot& scene) {
    retainedPlacementBindings_=userEditBindings_;
    retainedPlacementBindingGeneration_=scene.generation();
}

HRESULT Probe::tryPlaceVerifiedPrefab(const nlohmann::json& command,edit_mode::Placement placement,
    std::uint64_t selectedQpc) try {
    using namespace edit_mode;
    const auto& accepted=sceneHistory_.acceptedSnapshot();
    const auto& bindings=userEditBindings_;
    const auto& assetId=command.at("id").get_ref<const std::string&>();
    const auto& prefabId=command.at("prefabId").get_ref<const std::string&>();
    const auto prepare=[&](std::string_view reason) {
        if (debugLoggingEnabled()) try {
            HUD_LOG_EVENT(LogLevel::Debug,"editor","prefab_needs_preparation",{{"assetId",assetId},{"prefabId",prefabId},{"reason",reason}});
        } catch (...) {}
        return S_FALSE;
    };
    if (libraryBusy_ || !editModeChangeReady() || command.at("sceneId")!=workspaceSceneId_ ||
        stateUnsigned(command.at("expectedGeneration"))!=workspaceGeneration_ ||
        stateUnsigned(command.at("targetEpoch"))!=workspaceEpoch_ ||
        stateUnsigned(command.at("expectedDetailRevision"))!=detailSceneRevision_) return prepare("scene-context");
    if (placement.instanceId.empty()) return prepare("first-instance");
    if (!currentPlacementBindings(*accepted)) return prepare("binding-context");
    const auto& packageHash=command.at("hash").get_ref<const std::string&>();
    const auto revision=command.at("revision").get<unsigned>();
    const auto verified=bindings->verifiedInstances.find(placement.instanceId);
    const auto* instance=accepted->instanceDefinition(placement.instanceId);
    const auto* policy=editModeAssetPolicy(placement.instanceId);
    if (!instance || !policy || verified==bindings->verifiedInstances.end() ||
        instance->at("assetId")!=assetId || stateUnsigned(instance->at("revision"))!=revision || instance->at("hash")!=packageHash ||
        verified->second->assetId!=assetId || verified->second->revision!=revision || verified->second->packageHash!=packageHash)
        return S_FALSE;
    std::size_t instanceCount{};
    accepted->forEachInstance([&](const auto& row) { instanceCount+=row.at("assetId")==assetId; });
    if (instanceCount!=1) return S_FALSE;

    const auto recipe=std::ranges::find(policy->declaration.prefabs,prefabId,&PrefabDefinition::id);
    if (recipe==policy->declaration.prefabs.end() || !menuCreationPrefab(policy->declaration,*recipe)) return S_FALSE;
    const auto hasHelper=[&](ObjectId stable) {
        const auto runtime=policy->runtimeObjects.find(stable);
        return runtime!=policy->runtimeObjects.end() && accepted->object(runtime->second);
    };
    bool usesItemTooltip=false;
    for (const auto* related:menuCreationFamily(policy->declaration,*recipe)) {
        const auto dependencies=policy->menuPrefabDependencies.find(related->id);
        if (dependencies==policy->menuPrefabDependencies.end() ||
            !std::ranges::all_of(dependencies->second.requiredObjects,hasHelper)) return prepare("helper");
        usesItemTooltip|=dependencies->second.usesItemTooltip;
    }
    if (usesItemTooltip) for (const auto& tooltip:{policy->declaration.desktopItemTooltip,policy->declaration.detailSceneItemTooltip})
        if (tooltip && (!hasHelper(tooltip->display) || !hasHelper(tooltip->text))) return prepare("tooltip-helper");

    auto before=workspaceSnapshot();
    const edit_mode::scene_detail::SceneIndex index(before);
    if (placement.parent) {
        if (!detail_scene::readRegistry(before).isContent(*placement.parent) || !index.find(*placement.parent)) return S_FALSE;
        const auto world=resolveTransformPaths(index.graph,std::span(&*placement.parent,1),
            [&](ObjectId id,const Object*) -> std::optional<Object> {return index.objects.at(id)->transform;});
        if (!world || !setChildPlacementPoint(placement,world->at(*placement.parent))) return S_FALSE;
    }
    SceneScope scope;
    scope.sceneId=before.sceneId;
    scope.verifiedCreationInstance=SceneScope::VerifiedCreationInstance{placement.instanceId,assetId};
    policy->addPlacementOwners(scope.owners,placement.instanceId);
    const auto node=prepareCreationRecipeNode(*policy,*recipe,before,index.graph,placement,command.at("english").get<bool>());
    auto change=insertObjects(before,scope,std::span(&node,1),placement,{},SceneCandidateEncoding::DeferToCommit);
    if (FAILED(change.code) || !change.candidate || !change.selection || change.selection->empty()) return S_FALSE;

    auto images=sceneHistory_.acceptedImages();
    std::map<std::wstring,SceneImageUses> imageUses;
    for (const auto& object:change.candidate->objects) if (change.affected.contains(object.id)) {
        // The ordinary path prepares any backing that the accepted scene does not already own.
        if (object.basic.audioPlayback || object.basic.text ||
            (object.custom.indicatorBar && !object.custom.indicatorBar->emptyImagePath.empty())) return S_FALSE;
        if (object.basic.image && !object.basic.image->path.empty()) imageUses[object.basic.image->path];
    }
    for (const auto& object:change.candidate->objects) if (object.basic.image)
        if (const auto found=imageUses.find(object.basic.image->path);found!=imageUses.end())
            found->second.add(*object.basic.image,studioValidationLive());
    std::map<std::wstring,ImageDecodeIntent> missing;
    for (const auto& [path,uses]:imageUses) {
        const auto image=images.find(path);
        if (image==images.end() || !image->second || !image->second->storageLease ||
            !profile_detail::same(profile_detail::normalized(image->second->storagePath),profile_detail::normalized(path)) ||
            !sceneImagePrepared(*image->second,uses.intent())) missing.emplace(path,uses.intent());
    }
    PreparedPrefabPlacement prepared{command,selectedQpc,bindings,!missing.empty()};
    if (!missing.empty()) {
        const auto queued=queueEditModePreparation(std::move(change),std::move(images),std::move(missing),
            SceneChangeSource::EditMode,std::move(prepared));
        return FAILED(queued)?prepare("image-preparation-queue"):queued;
    }

    const auto code=commitPreparedPrefab(std::move(change),std::move(images),prepared);
    return code==S_FALSE?prepare("projected-bindings"):code;
} catch (...) { return S_FALSE; }

HRESULT Probe::commitPreparedPrefab(edit_mode::SceneChange change,SceneEditSystem::Images images,
    const PreparedPrefabPlacement& placement) {
    const auto selectedQpc=placement.selectedQpc;
    std::uint64_t submittedQpc{};
    const auto code=commitEditModeChange(std::move(change),std::move(images),SceneChangeSource::EditMode,
        LiveEditImages::AlreadyCollected,&placement.command,selectedQpc?&submittedQpc:nullptr);
    if (code==S_OK && submittedQpc>=selectedQpc && selectedQpc) try {
        LARGE_INTEGER now{},frequency{};
        if (QueryPerformanceCounter(&now) && QueryPerformanceFrequency(&frequency)) {
            const auto milliseconds=[&](std::uint64_t end) {
                return static_cast<double>(end-selectedQpc)*1000.0/static_cast<double>(frequency.QuadPart);
            };
            HUD_LOG_EVENT(LogLevel::Debug,"editor","prepared_prefab_placed",{{"assetId",placement.command.at("id")},
                {"prefabId",placement.command.at("prefabId")},
                {"preparedImage",placement.prepareImages},
                {"firstSubmitMs",milliseconds(submittedQpc)},{"inputReadyMs",milliseconds(static_cast<std::uint64_t>(now.QuadPart))}});
        }
    } catch (...) {}
    return code;
}

void Probe::runEditModeMenu(Point point,std::optional<ObjectId> hit,std::optional<edit_mode::MenuAction> shortcut,
    std::optional<ObjectReorderOperation> shortcutOrder,std::optional<ObjectId> hitSurface) {
    using canvas_menu::Icon;
    using edit_mode::MenuAction;
    canvas_menu::Metrics menuMetrics;
    if (!editMode_ || closing_ || closeRequested_ || restoring_ || isolationEnabled_ || input_.contextMenuOpen() ||
        input_.dragActive() || items_.dragActive() || !IsWindowEnabled(controls_)) return;
    if (!sceneHistory_.previewApplying()) cancelProjectPreviews();
    const auto verifiedBindings=userEditBindings_;
    auto scope=editModeSceneScope();
    const auto snapshot=sceneHistory_.acceptedSnapshot();
    if (!snapshot || snapshot->header().sceneId!=scope.sceneId) return;
    const auto menuDetail=activeDetailSceneId();
    const bool showSettings=settingsWindow_ && !hit && !hitSurface;
    const bool detailBackdrop=!shortcut && hitSurface && isDetailSceneBackdrop(*hitSurface);
    if (detailBackdrop) {hit.reset(); hitSurface.reset();}
    else if (hit && !detailSceneEditAdmits(*hit)) return;
    const auto openDetail=!shortcut && hit?detailSceneMenuBinding(*hit,hitSurface):std::nullopt;
    const auto& groups=snapshot->editModeEdits().groups;
    const auto& groupIndex=snapshot->editGroupIndex();
    const auto hitGroup=hit?editGroupForObject(*hit):std::nullopt;
    if (hitGroup) hit=editGroupDragAnchor(*hit);
    const auto ownerOf=[&](ObjectId id) -> std::string {
        const auto found=scope.owners.find(id);
        return found==scope.owners.end()?std::string{}:found->second;
    };
    const auto policyTarget=hit?hit:menuDetail;
    const auto basisInstance=policyTarget?ownerOf(*policyTarget):std::string{};
    const bool useAllAssetPolicies=!hit && basisInstance.empty();
    const auto* policy=basisInstance.empty()?nullptr:editModeAssetPolicy(basisInstance);
    const auto specialInstance=hitSurface?ownerOf(*hitSurface):std::string{};
    const auto resolveSpecialMenu=[&](const edit_mode::InstancePolicy& source,
        const std::string& instanceId,const edit_mode::SpecialAction& action) -> std::optional<ObjectActionTarget> {
        const auto* plan=userEditBindings_.get();
        if (!hitSurface || !plan || !editModeMember(*hitSurface) ||
            !plan->verifiedInstances.contains(instanceId) || !sceneManager_.find(*hitSurface) ||
            !edit_mode::specialActionMenuSource(source,action,*hitSurface)) return {};
        const auto owner=plan->editModeOwners.find(*hitSurface);
        if (owner==plan->editModeOwners.end() || owner->second!=instanceId) return {};
        const auto resolved=edit_mode::resolveSpecialAction(source,action);
        if (!resolved || !sceneManager_.find(resolved->id)) return {};
        const auto targetOwner=plan->editModeOwners.find(resolved->id);
        if (targetOwner==plan->editModeOwners.end() || targetOwner->second!=instanceId) return {};
        const bool opensDetail=resolved->mode==ObjectActionMode::Enable && liveDetailSceneRegistry().isContent(resolved->id);
        // Detail roots can be opened by their declared menu without becoming editable objects.
        return opensDetail || editModeMember(resolved->id)?resolved:std::nullopt;
    };
    struct SpecialMenuEntry {
        const edit_mode::SpecialAction* action;
        Icon icon;
        std::optional<ObjectId> detailToOpen;
    };
    std::vector<SpecialMenuEntry> specialActions;
    if (const auto* source=specialInstance.empty()?nullptr:editModeAssetPolicy(specialInstance)) {
        const auto& detailScenes=liveDetailSceneRegistry();
        for (const auto& action:source->declaration.specialActions) {
            const auto target=resolveSpecialMenu(*source,specialInstance,action);
            if (!target) continue;
            const bool opening=target->mode==ObjectActionMode::Enable;
            const bool opensDetail=opening && detailScenes.isContent(target->id);
            if (opensDetail && openDetail && openDetail->second==target->id) continue;
            specialActions.push_back({&action,opensDetail?Icon::OpenDetailScene:opening?Icon::Expand:Icon::Collapse,
                opensDetail?std::optional(target->id):std::nullopt});
        }
    }
    std::optional<std::pair<ObjectId,ObjectId>> ejectTarget;
    if (!shortcut && hitSurface) {
        const auto* surface=snapshot->object(*hitSurface);
        const auto slot=surface && surface->custom.item && !surface->custom.slot?
            sceneManager_.graph().parent(*hitSurface):hitSurface;
        if (slot) {
            const auto item=editModeOwnedSlotItem(*slot);
            if (item && (*slot==*hitSurface || *item==*hitSurface)) ejectTarget=std::pair{*slot,*item};
        }
    }
    const bool anchor=hit && !hitGroup && policy && policy->anchors.contains(*hit);
    auto target=anchor?std::nullopt:hit;
    const bool specialOnly=target && !scope.exposed.contains(*target);
    if (specialOnly) {
        if (specialActions.empty() && !ejectTarget && !openDetail) return;
        target.reset();
    }
    const auto* menuObject=target && !shortcut?sceneManager_.find(*target):nullptr;
    const bool publicGroupMenu=menuObject && !hitGroup && isPublicObjectGroup(*menuObject);
    if (publicGroupMenu && !objectAcceptsPointer(menuObject->object,Hit::RightClick)) return;
    const auto& graph=sceneManager_.graph();
    const auto findObject=[&](ObjectId id) { return snapshot->object(id); };
    std::set<ObjectId> targets;
    if (target) {
        const auto& selected=selectionManager_.ids();
        if (publicGroupMenu) {
            const bool alreadySelected=std::ranges::any_of(selected,[&](ObjectId id) {
                return edit_mode::commandTarget(graph,scope,id,findObject)==*target;
            });
            targets=alreadySelected?selected:std::set<ObjectId>{*target};
        } else if (shortcut==MenuAction::GroupEdit && (!hitGroup || selected.size()!=1)) targets=selected;
        else {
            targets=editGroupSelection(*target);
            if (std::any_of(targets.begin(),targets.end(),[&](ObjectId id){return selected.contains(id);})) {
                if (groups.empty()) targets=selected;
                else for (const auto& unit:edit_mode::selectedEditUnits(groups,groupIndex,selected))
                    if (!groupIndex.parent(unit)) targets.merge(groupIndex.leaves(groups,unit));
            }
        }
        if (shortcut) {
            std::erase_if(targets,[&](ObjectId id) { return !scope.exposed.contains(id); });
        } else {
            // Following the selection below also submits the scene.
            changeSelection(targets,target,true,false,true,MultiSelectionIds::Normalize,SelectionSource::ContextMenu);
            selectionInformation(); fields(); actionFields();
            targets=selectionManager_.ids();
            followSceneSelection();
        }
    }
    const auto selectedAtInvocation=selectionManager_.ids();
    const auto editorTargets=target && !shortcut?objectEditorDisplayIds():std::set<ObjectId>{};
    const auto selectionTarget=target;
    const bool singleSelectionTarget=target && targets.size()==1 && targets.contains(*target);
    targets=edit_mode::normalizeCommandTargets(graph,scope,targets,findObject);
    if (target) target=edit_mode::commandTarget(graph,scope,*target,findObject);
    const auto units=edit_mode::selectedEditUnits(groups,groupIndex,targets);
    const auto* singleGroup=units.size()==1 && !groupIndex.parent(*units.begin())?
        std::get_if<edit_mode::EditGroupId>(&*units.begin()):nullptr;
    const auto& objects=sceneManager_.objects();
    const bool groupable=target && units.size()>1 && [&] {
        // A preview or unaccepted scene change can expose values outside the approved snapshot.
        const bool approved=sceneHistory_.interactiveEnabled() && !sceneHistory_.editBarrier() && !librarySceneBusy() &&
            !sceneHistory_.hasPreview() && !sceneHistory_.previewApplying() && !sceneManager_.managedPolicyDirty() &&
            sceneHistory_.acceptedSnapshot()==snapshot && snapshot->header().sceneId==workspaceSceneId_ &&
            snapshot->generation()==workspaceGeneration_ && snapshot->size()==objects.size() &&
            std::ranges::equal(snapshot->header().links,graph.links());
        bool allowed;
        if (approved) {
            allowed=edit_mode::canGroupObjects(snapshot->header().sceneId,scope,groups,groupIndex,graph,targets,
                [&](ObjectId id) { return snapshot->object(id); });
        } else {
            const auto state=workspaceSnapshot();
            allowed=edit_mode::canGroupObjects(state,scope,targets);
        }
        return allowed;
    }();
    const auto dragLock=editDragLockTarget(*snapshot,scope,targets);
    const bool canSetDrag=dragLock.has_value();
    const bool dragLocked=canSetDrag && dragLock->locked;
    const auto language=appSettings_.value("language",std::string{"system"});
    const bool english=language=="en-US" || (language=="system" && PRIMARYLANGID(GetUserDefaultUILanguage())!=LANG_KOREAN);
    const auto label=[&](const wchar_t* korean,const wchar_t* translation) {return english?translation:korean;};
    const auto releasedReady=editModeChangeReady();
    const auto clipboardReady=editModeChangeReady(true);
    if (editModeClipboard_ && (editModeClipboard_->scene!=workspaceSceneId_ ||
        editModeClipboard_->epoch!=workspaceEpoch_)) clearEditModeClipboard();
    std::vector<std::string> rootInstances;
    if (useAllAssetPolicies && userEditBindings_) {
        for (const auto& [id,value]:userEditBindings_->editModePolicies)
            if (value && !value->declaration.prefabs.empty()) rootInstances.push_back(id);
        if (rootInstances.size()==1) policy=editModeAssetPolicy(rootInstances.front());
    }
    const auto recipeFor=[&](const edit_mode::InstancePolicy& value,const edit_mode::PrefabSource& source) {
        return value.assetId==source.assetId && value.revision==source.revision?
            editModePrefab(value,value.prefabFor(source.prefabId)):nullptr;
    };
#if WALLPAPER_HUD_STUDIO
    const auto draftFor=[&](std::string_view instanceId,const edit_mode::PrefabSource& source) -> const SavedObject* {
        for (const auto id:userEditBindings_->studioDraftSources) {
            const auto found=userEditBindings_->editModeSources.find(id);
            if (found!=userEditBindings_->editModeSources.end() && found->second.instanceId==instanceId && found->second.source==source)
                return snapshot->object(id);
        }
        return nullptr;
    };
#endif
    const auto originFor=[&](ObjectId id) -> std::optional<edit_mode::ObjectOrigin> {
        if (!policy || !scope.members.contains(id) || ownerOf(id)!=basisInstance) return {};
        const auto approved=userEditBindings_->editModeSources.find(id);
        const auto* object=snapshot->object(id);
        if (!object || approved==userEditBindings_->editModeSources.end() ||
            approved->second.instanceId!=basisInstance || approved->second.source.assetId!=policy->assetId) return {};
        const auto& source=approved->second.source;
        if (const auto* recipe=recipeFor(*policy,source)) {
            auto origin=approved->second;
            origin.source.prefabId=recipe->id;
            return origin;
        }
        if (policy->publicCopy(source)) return approved->second;
#if WALLPAPER_HUD_STUDIO
        if (userEditBindings_->studioDraftSources.contains(id) && edit_mode::publicObjectCopy(*object)) return approved->second;
#endif
        return {};
    };
    const bool canCopy=target && policy && verifiedBindings &&
        edit_mode::singleInstanceTargets(scope,targets,basisInstance,&verifiedBindings->editModeSources) &&
        std::all_of(targets.begin(),targets.end(),[&](ObjectId id) {
            const auto* object=snapshot->object(id);
            return object && (!object->custom.objectGroup || (object->custom.objectGroup->publicPrefab &&
                !object->custom.objectGroup->fixedCells)) && (!object->custom.slot || !object->custom.slot->cell);
        });
    const bool canAddRecipes=useAllAssetPolicies?!rootInstances.empty():policy && !policy->declaration.prefabs.empty();
    const auto placementBasis=target?target:hit;
    const auto parent=placementBasis?sceneManager_.graph().parent(*placementBasis):menuDetail;
    const bool detailParent=parent && parent==menuDetail;
    const bool allowInstalledRecipes=!assetSceneActive() && (menuDetail?detailParent:!parent);
    const auto* placementParent=parent?snapshot->object(*parent):nullptr;
    const bool canPlace=!parent || detailParent || (!basisInstance.empty() && ownerOf(*parent)==basisInstance &&
        (!placementParent || !placementParent->custom.objectGroup ||
            (!placementParent->custom.objectGroup->publicPrefab && !placementParent->custom.objectGroup->fixedCells)));
    const bool canEditStructure=std::ranges::none_of(targets,[&](ObjectId id) {
        const auto* object=snapshot->object(id);
        return object && object->custom.objectGroup && object->custom.objectGroup->fixedCells;
    });
    const auto structuralTargets=target && policy && canEditStructure?
        edit_mode::outerEditSelection(groups,groupIndex,targets):std::set<ObjectId>{};
    const bool canCut=edit_mode::singleInstanceTargets(scope,structuralTargets,basisInstance);
    const bool showSavedObjects=!specialOnly;
    const auto* objectLibrary=objectLibraryRows();
    const auto savedObjectsModel=libraryModel_.find("objectLibrary");
    const auto recovery=libraryModel_.find("recovery");
    const bool recoveryRequired=recovery!=libraryModel_.end() && recovery->is_object() && recovery->value("required",false);
    const bool canPlaceSavedObjects=releasedReady && objectLibrarySceneAdmitted() && !sceneHistory_.interactiveConflict() &&
        !recoveryRequired && savedObjectsModel!=libraryModel_.end() && savedObjectsModel->is_object() &&
        savedObjectsModel->value("canManage",false);
    const bool showSaveToLibrary=target && scope.exposed.contains(*target);
    const bool canSaveToLibrary=showSaveToLibrary && verifiedBindings && (units.size()==1 || groupable) &&
        std::ranges::all_of(targets,[&](ObjectId id) {
            const auto* object=snapshot->object(id);
            return object && verifiedBindings->editModeSources.contains(id) &&
                !verifiedBindings->studioDraftSources.contains(id) &&
                (!object->custom.objectGroup || (object->custom.objectGroup->publicPrefab &&
                    !object->custom.objectGroup->fixedCells)) && (!object->custom.slot || !object->custom.slot->cell);
        });
    const bool canPaste=editModeClipboard_ && editModeAssetPolicy(editModeClipboard_->instanceId) &&
        (useAllAssetPolicies || editModeClipboard_->instanceId==basisInstance ||
            (editModeClipboard_->cut && detailParent && !target));
    const bool canDuplicate=target && verifiedBindings && structuralTargets.contains(*target) &&
        edit_mode::singleInstanceTargets(scope,structuralTargets,basisInstance,&verifiedBindings->editModeSources) &&
        std::ranges::all_of(edit_mode::duplicateSceneRoots(graph,structuralTargets),[&](ObjectId id) {
            const auto currentParent=graph.parent(id);
            if (!currentParent) return true;
            const auto* parentObject=snapshot->object(*currentParent);
            const auto* object=snapshot->object(id);
            return (currentParent==menuDetail || ownerOf(*currentParent)==basisInstance) && object && parentObject &&
                edit_mode::allowsDuplicateSibling(*object,*parentObject);
        });
    const auto conversion=verifiedBindings && !shortcut && singleSelectionTarget && target==selectionTarget?
        editModePrefabConversion(*verifiedBindings,*snapshot,graph,*target):std::nullopt;
    std::vector<MenuAction> actions;
    if (target) {
        if (policy) actions=policy->declaration.objectMenu;
        if (std::find(actions.begin(),actions.end(),MenuAction::Order)==actions.end())
            actions.insert(actions.begin(),MenuAction::Order);
        if (!policy) actions.insert(actions.end(),{MenuAction::Separator,MenuAction::EditMode});
        auto drag=std::find(actions.begin(),actions.end(),MenuAction::DragEnabled);
        if (drag==actions.end())
            drag=actions.insert(std::next(std::find(actions.begin(),actions.end(),MenuAction::Order)),MenuAction::DragEnabled);
        if (singleGroup || targets.size()>1) actions.insert(drag,MenuAction::GroupEdit);
        else if (conversion) {
            const auto order=std::ranges::find(actions,MenuAction::Order);
            actions.insert(std::max(order,drag),MenuAction::ConvertPrefab);
        }
        if (const auto copy=std::ranges::find(actions,MenuAction::Copy);copy!=actions.end())
            actions.insert(std::next(copy),MenuAction::Cut);
    } else if (!specialOnly) {
        if (policy) actions=policy->declaration.emptyMenu;
        else {
            if (!rootInstances.empty()) actions.push_back(MenuAction::Add);
            if (canPaste) actions.push_back(MenuAction::Paste);
            if (!actions.empty()) actions.push_back(MenuAction::Separator);
            actions.push_back(MenuAction::EditMode);
        }
    }
    if (showSaveToLibrary) {
        const auto drag=std::ranges::find(actions,MenuAction::DragEnabled);
        actions.insert(std::next(drag),MenuAction::SaveToObjectLibrary);
    }
    if (showSavedObjects && std::ranges::find(actions,MenuAction::Add)==actions.end())
        actions.insert(actions.begin(),MenuAction::Add);

    struct Choice {
        enum class Window { None,Settings,ObjectEditor };
        MenuAction action{};
        std::string instanceId,prefabId;
        std::optional<ObjectReorderOperation> order;
        std::string specialActionId;
        Window window{};
        std::optional<std::pair<ObjectId,ObjectId>> ejectTarget;
        bool closeDetail{};
        std::string objectLibraryId;
        std::string installedAssetId,installedHash;
        unsigned installedRevision{};
        bool openDetail{};
    };
    const auto commandEnabled=[&](MenuAction action) {
        if (action==MenuAction::EditMode) return true;
        if (action==MenuAction::Copy) return clipboardReady && canCopy;
        if (action==MenuAction::Cut) return clipboardReady && canCut;
        if (action==MenuAction::SaveToObjectLibrary)
            return clipboardReady && canSaveToLibrary && objectLibrarySourceReady();
        if (!releasedReady) return false;
        switch (action) {
        case MenuAction::Add: return canPlace;
        case MenuAction::AddFromObjectLibrary: return canPlaceSavedObjects && objectLibrary;
        case MenuAction::Paste: return canPaste && canPlace;
        case MenuAction::Duplicate: return canDuplicate;
        case MenuAction::Remove: case MenuAction::Order: return target.has_value() && canEditStructure;
        case MenuAction::GroupEdit: return singleGroup || groupable;
        case MenuAction::DragEnabled: return canSetDrag;
        case MenuAction::ConvertPrefab: return conversion.has_value();
        case MenuAction::SpecialAction: return true;
        default: return false;
        }
    };
    const auto pasteInstance=canPaste?editModeClipboard_->instanceId:std::string{};
    const auto menuScene=workspaceSceneId_;
    const auto menuEpoch=workspaceEpoch_,menuGeneration=workspaceGeneration_;
    const auto menuDetailRevision=detailSceneRevision_;
    const auto menuInput=detailSceneInput(detail_scene::TransitionSource::EditModeMenu);
    const auto shortcutChoice=[&](MenuAction action,std::optional<ObjectReorderOperation> order) -> std::optional<Choice> {
        // A canvas Delete applies to the whole selection even when the
        // primary object's asset omits Delete from its own context menu.
        const bool deleteSelection=shortcut==MenuAction::Remove && action==MenuAction::Remove &&
            selectedAtInvocation.size()>1;
        if ((!deleteSelection && std::ranges::find(actions,action)==actions.end()) || !commandEnabled(action)) return {};
        return Choice{action,action==MenuAction::Paste?pasteInstance:std::string{}, {},order};
    };
    bool shortcutFromPopup=false;
    const auto trackMenu=[&]() -> std::optional<Choice> {
        using canvas_menu::Kind;
        using Rows=std::vector<canvas_menu::Item>;
        std::vector<Choice> choices;
        Rows menu;
        menu.reserve(actions.size()+specialActions.size()+3);
        bool separator=false;
        const auto appendRow=[&](Rows& rows,canvas_menu::Item item) {
            if (&rows==&menu && std::exchange(separator,false) && !menu.empty()) menu.push_back({Kind::Separator});
            rows.push_back(std::move(item));
        };
        const auto append=[&](Rows& rows,std::wstring_view text,Choice value,Icon icon) {
            if (choices.size()>=edit_mode::popupShortcutBase-1) return;
            const auto id=static_cast<UINT>(choices.size()+1);
            const auto key=std::ranges::find_if(edit_mode::shortcuts,[&](const auto& binding) {
                return binding.action==value.action && binding.order==value.order;
            });
            const auto* shortcutLabel=!value.closeDetail && !value.openDetail && value.window==Choice::Window::None &&
                key!=edit_mode::shortcuts.end()?key->label:L"";
            appendRow(rows,{Kind::Command,std::wstring(text),shortcutLabel,icon,id,commandEnabled(value.action)});
            choices.push_back(std::move(value));
        };
        const auto submenu=[&](Rows& rows,Rows children,std::wstring_view title,Icon icon) {
            if (!children.empty())
                appendRow(rows,{Kind::Submenu,std::wstring(title),{},icon,0,true,std::move(children)});
        };
        const auto prefabIcon=[](const edit_mode::PrefabDefinition& prefab) {
            using edit_mode::PrefabComponent;
            if (prefab.objectGroup) return Icon::ObjectGroup;
            if (editModePrefabHas(prefab,PrefabComponent::Slot)) return Icon::Slot;
            if (editModePrefabHas(prefab,PrefabComponent::Item)) return Icon::Run;
            if (editModePrefabHas(prefab,PrefabComponent::Image)) return Icon::Image;
            return Icon::Add;
        };
        if (detailBackdrop && menuDetail) {
            Choice choice{MenuAction::EditMode};
            choice.closeDetail=true;
            append(menu,detailSceneCloseLabel(*menuDetail),std::move(choice),Icon::Collapse);
        }
        if (openDetail) {
            Choice choice{MenuAction::EditMode};
            choice.openDetail=true;
            append(menu,detailSceneOpenLabel(openDetail->second),std::move(choice),Icon::OpenDetailScene);
        }
        for (const auto& [action,icon,detail]:specialActions) {
            const auto caption=detail?detailSceneOpenLabel(*detail):std::wstring{};
            append(menu,caption.empty()?action->name.text(english):caption,
                {MenuAction::SpecialAction,specialInstance,{},{},action->id},icon);
        }
        if (ejectTarget) {
            Choice choice{MenuAction::SpecialAction};
            choice.ejectTarget=ejectTarget;
            append(menu,label(L"실행 객체 꺼내기",L"Eject launch object"),std::move(choice),Icon::EjectItem);
        }
        separator=!menu.empty();
        for (const auto action:actions) {
            if (action==MenuAction::Separator) {separator=!menu.empty();continue;}
            if ((action==MenuAction::Copy && !canCopy) || (action==MenuAction::Duplicate && !canDuplicate)) continue;
            if (action==MenuAction::Paste && !editModeClipboard_) continue;
            if (action==MenuAction::Add && !canAddRecipes && !showSavedObjects) continue;
            if ((action==MenuAction::Remove || action==MenuAction::Order) && !canEditStructure) continue;
            switch (action) {
            case MenuAction::Add: {
                Rows recipes,basic;
                const auto appendAsset=[&](const std::string& assetId,const std::string& name,Rows children) {
                    if (children.empty()) return;
                    const bool builtin=builtin_asset::isId(assetId);
                    auto& rows=builtin?basic:recipes;
                    if (!builtin) {
                        if (!rows.empty()) rows.push_back({Kind::SectionGap});
                        rows.push_back({Kind::Header,libraryWide(name)});
                        rows.push_back({Kind::Separator});
                    }
                    rows.insert(rows.end(),std::make_move_iterator(children.begin()),std::make_move_iterator(children.end()));
                };
                const auto appendDeclaredRecipes=[&](Rows& rows,const edit_mode::InstancePolicy& source,Choice value,
                    bool occupiedSlot) {
                    for (const auto& prefab:source.declaration.prefabs) {
                        if (!edit_mode::menuCreationPrefab(source.declaration,prefab) ||
                            (occupiedSlot && editModePrefabHas(prefab,edit_mode::PrefabComponent::Item))) continue;
                        const auto* member=prefab.objectGroup?
                            editModeGroupMemberRecipe(source,*prefab.objectGroup,prefab.objectGroup->defaultPrefab):nullptr;
                        if ((prefab.image && !source.managedImagePath(prefab)) ||
                            (prefab.objectGroup && (!member || !source.managedImagePath(*member)))) continue;
                        value.prefabId=prefab.id;
                        append(rows,prefab.name.text(english),value,prefabIcon(prefab));
                    }
                };
                if (allowInstalledRecipes && commandEnabled(action) && verifiedBindings) {
                    using Json=nlohmann::json;
                    std::map<std::string,const Json*,std::less<>> sceneInstances;
                    snapshot->forEachInstance([&](const Json& instance) {
                        auto [found,inserted]=sceneInstances.emplace(instance.at("assetId").get<std::string>(),&instance);
                        if (!inserted) found->second=nullptr;
                    });
                    std::vector<const Json*> installedAssets;
                    const auto installMenu=libraryModel_.find("installedPrefabMenu");
                    if (installMenu!=libraryModel_.end()) for (const auto& asset:*installMenu) installedAssets.push_back(&asset);
                    std::stable_sort(installedAssets.begin(),installedAssets.end(),[](const Json* a,const Json* b) {
                        const auto builtin=[](const Json* card) {
                            return builtin_asset::isId(card->at("assetId").get_ref<const std::string&>());
                        };
                        return std::pair{builtin(a),a->at("ordinal").get<std::uint64_t>()}<
                            std::pair{builtin(b),b->at("ordinal").get<std::uint64_t>()};
                    });
                    for (const auto* asset:installedAssets) {
                        const auto& assetId=asset->at("assetId").get_ref<const std::string&>();
                        Choice choice{MenuAction::Add};
                        choice.installedAssetId=assetId;
                        Rows rows;
                        const auto active=sceneInstances.find(assetId);
                        if (active!=sceneInstances.end()) {
                            if (!active->second) continue;
                            const auto& instance=*active->second;
                            choice.instanceId=instance.at("id").get<std::string>();
                            const auto pin=verifiedBindings->verifiedInstances.find(choice.instanceId);
                            const auto* declared=editModeAssetPolicy(choice.instanceId);
                            if (pin==verifiedBindings->verifiedInstances.end() || !declared ||
                                pin->second->assetId!=assetId || instance.at("hash")!=pin->second->packageHash ||
                                stateUnsigned(instance.at("revision"))!=pin->second->revision) continue;
                            choice.installedHash=pin->second->packageHash;
                            choice.installedRevision=pin->second->revision;
                            appendDeclaredRecipes(rows,*declared,std::move(choice),false);
                        } else {
                            choice.installedHash=asset->at("hash").get<std::string>();
                            choice.installedRevision=asset->at("revision").get<unsigned>();
                            for (const auto& row:asset->at("prefabs")) {
                                const auto& kind=row.at("kind").get_ref<const std::string&>();
                                const auto icon=kind=="group"?Icon::ObjectGroup:kind=="slot"?Icon::Slot:
                                    kind=="item"?Icon::Run:kind=="image"?Icon::Image:Icon::Add;
                                choice.prefabId=row.at("id").get<std::string>();
                                append(rows,libraryWide(row.at(english?"en":"ko").get_ref<const std::string&>()),choice,icon);
                            }
                        }
                        appendAsset(assetId,asset->at("name").get_ref<const std::string&>(),std::move(rows));
                    }
                } else if (canAddRecipes && commandEnabled(action) && verifiedBindings) {
                    std::map<std::string_view,std::string_view,std::less<>> assetNames;
                    const auto instances=verifiedBindings->model.find("instances");
                    if (instances!=verifiedBindings->model.end() && instances->is_array())
                        for (const auto& instance:*instances) {
                            const auto id=instance.find("instanceId"),name=instance.find("displayName");
                            if (id!=instance.end() && id->is_string() && name!=instance.end() && name->is_string())
                                assetNames.emplace(id->get_ref<const std::string&>(),name->get_ref<const std::string&>());
                        }
                    const auto* parentObject=parent?sceneManager_.find(*parent):nullptr;
                    const bool occupiedSlot=parentObject && parentObject->slot() &&
                        slotItem(sceneManager_.objects(),graph,*parent);
                    const auto addAsset=[&](const std::string& instance) {
                        const auto* source=editModeAssetPolicy(instance);
                        if (!source) return;
                        Rows group;
                        appendDeclaredRecipes(group,*source,{MenuAction::Add,instance},occupiedSlot);
                        const auto name=assetNames.find(instance);
                        const auto title=name==assetNames.end()?source->assetId:std::string(name->second);
                        appendAsset(source->assetId,title,std::move(group));
                    };
                    if (useAllAssetPolicies) for (const auto& instance:rootInstances) addAsset(instance);
                    else addAsset(basisInstance);
                }
                Rows saved;
                if (showSavedObjects && commandEnabled(MenuAction::AddFromObjectLibrary)) {
                    for (const auto& row:*objectLibrary) {
                        if (!row.value("addDisabledReason",std::string{}).empty()) continue;
                        Choice choice{MenuAction::AddFromObjectLibrary};
                        choice.objectLibraryId=row.at("id").get<std::string>();
                        append(saved,libraryWide(row.at("name").get_ref<const std::string&>()),std::move(choice),Icon::None);
                    }
                }
                if (!recipes.empty() && (!saved.empty() || !basic.empty())) recipes.push_back({Kind::Separator});
                submenu(recipes,std::move(saved),label(L"객체 보관함",L"Object library"),Icon::ObjectLibrary);
                submenu(recipes,std::move(basic),label(L"기본",L"Basic"),Icon::Asset);
                submenu(menu,std::move(recipes),label(L"객체 추가",L"Add object"),Icon::Add);
                break;
            }
            case MenuAction::Copy: append(menu,label(L"복사",L"Copy"),{action},Icon::Copy);break;
            case MenuAction::Cut: append(menu,label(L"잘라내기",L"Cut"),{action},Icon::Cut);break;
            case MenuAction::Paste: append(menu,label(L"붙여넣기",L"Paste"),{action,pasteInstance},Icon::Paste);break;
            case MenuAction::Duplicate: append(menu,label(L"복제",L"Duplicate"),{action},Icon::Duplicate);break;
            case MenuAction::SaveToObjectLibrary:
                append(menu,label(L"보관함에 저장",L"Save to object library"),{action},Icon::InboxIn);
                break;
            case MenuAction::Remove: append(menu,label(L"삭제",L"Delete"),{action},Icon::Remove);break;
            case MenuAction::Order: {
                Rows order;
                append(order,label(L"맨 앞으로 가져오기",L"Bring to front"),{action,{},{},ObjectReorderOperation::Front},Icon::Front);
                append(order,label(L"앞으로 가져오기",L"Bring forward"),{action,{},{},ObjectReorderOperation::Forward},Icon::Forward);
                append(order,label(L"뒤로 보내기",L"Send backward"),{action,{},{},ObjectReorderOperation::Backward},Icon::Backward);
                append(order,label(L"맨 뒤로 보내기",L"Send to back"),{action,{},{},ObjectReorderOperation::Back},Icon::Back);
                submenu(menu,std::move(order),label(L"순서",L"Order"),Icon::Order);
                break;
            }
            case MenuAction::GroupEdit:
                append(menu,singleGroup?label(L"그룹 해제",L"Ungroup"):label(L"그룹화",L"Group"),{action},
                    singleGroup?Icon::Ungroup:Icon::Group);
                break;
            case MenuAction::DragEnabled:
                append(menu,dragLockActionLabel(dragLocked,english),{action},dragLocked?Icon::Unlock:Icon::Lock);
                break;
            case MenuAction::ConvertPrefab: {
                if (!conversion) break;
                Rows types;
                for (const auto& [id,recipe]:conversion->options)
                    append(types,recipe->name.text(english),{action,{},std::string(id)},prefabIcon(*recipe));
                submenu(menu,std::move(types),label(L"객체 유형 변경",L"Change object type"),Icon::Convert);
                break;
            }
            case MenuAction::EditMode:
            case MenuAction::SpecialAction:
            case MenuAction::AddFromObjectLibrary:
            case MenuAction::Separator: break;
            }
        }
        separator=!menu.empty();
        if (showSettings) {
            Choice choice{MenuAction::EditMode};
            choice.window=Choice::Window::Settings;
            append(menu,settingsActionLabel(english),std::move(choice),Icon::Settings);
        }
        if (std::ranges::find(actions,MenuAction::EditMode)!=actions.end()) {
            if (!editorTargets.empty()) {
                std::wstring editorLabel=label(L"객체 편집",L"Edit object");
                if (verifiedBindings && editorTargets.size()==1) {
                    if (const auto* recipe=verifiedBindings->editorPrefabFor(*editorTargets.begin())) {
                        const auto& name=recipe->name.text(english);
                        editorLabel=english?L"Edit "+name:name+L" 편집";
                    }
                }
                Choice editor{MenuAction::EditMode};
                editor.window=Choice::Window::ObjectEditor;
                append(menu,editorLabel,std::move(editor),Icon::ObjectEditor);
            }
            append(menu,editModeActionLabel(false,english),{MenuAction::EditMode},Icon::ExitEdit);
        }
        if (choices.empty()) return {};
        clearNormalHover();
        input_.setContextMenuOpen(true,sceneEffects().objectHover);
        UINT id{};
        {
            struct MenuScope {
                Probe& probe;
                ~MenuScope() {
                    probe.input_.setContextMenuOpen(false);
                    probe.input_.requestHoverResume(true);
                    probe.queueSelectionRefresh();
                }
            } scope{*this};
            suspendEditorHover();
            HUD_EDIT_MODE_CUT_STAGE(MenuReady);
#if defined(HUD_NATIVE_PROBE_TEST_HOST) && HUD_NATIVE_PROBE_TEST_HOST
            if (activeEditModePopupProbe) id=(*activeEditModePopupProbe)(menu);
            else
#endif
                id=trackHudCanvasMenu(point,menu,editModePopupShortcut,
                    debugLoggingEnabled()?&menuMetrics:nullptr);
        }
        if (const auto* binding=edit_mode::popupShortcutBinding(id)) {
            shortcutFromPopup=true;
            return shortcutChoice(binding->action,binding->order);
        }
        if (!id || id>choices.size()) return {};
        return std::move(choices[id-1]);
    };
    std::optional<Choice> selectedChoice;
    if (shortcut) selectedChoice=shortcutChoice(*shortcut,shortcutOrder);
    else selectedChoice=trackMenu();
    if (!selectedChoice || closing_ || closeRequested_) return;
    if (!editMode_ || activeDetailSceneId()!=menuDetail ||
        !editModeMenuContextCurrent(menuScene,menuEpoch,menuGeneration,verifiedBindings.get())) return;
    if (selectedChoice->closeDetail) {switchDetailScene(menuInput,{});return;}
    if (selectedChoice->openDetail && openDetail) {
        if (detailSceneInputCurrent(menuInput) && detailSceneMenuTarget(openDetail->first)==openDetail->second)
            activateObject(openDetail->first,&menuInput);
        return;
    }
    if (selectedChoice->window==Choice::Window::Settings) { if (settingsWindow_) openSettings(); return; }
    if (selectedChoice->window==Choice::Window::ObjectEditor) {
        if (!editorTargets.empty() && objectEditorDisplayIds()==editorTargets)
            refreshObjectEditor(false,POINT{static_cast<LONG>(point.x),static_cast<LONG>(point.y)});
        return;
    }
    auto choice=std::move(*selectedChoice);
    if (choice.action==MenuAction::EditMode) {requestExitEditMode();return;}
    if (choice.action==MenuAction::SaveToObjectLibrary) {
        if (canSaveToLibrary && selectionManager_.ids()==selectedAtInvocation)
            beginObjectLibrarySave(targets,singleGroup || units.size()>1);
        return;
    }
    if (choice.action==MenuAction::AddFromObjectLibrary) {
        if (editModeChangeReady()) settingsCommand({{"action","objectLibrary.add"},{"id",choice.objectLibraryId},
            {"objectLibraryCanvas",true},{"sceneId",menuScene},{"targetEpoch",stateWireUnsigned(menuEpoch)},
            {"expectedGeneration",stateWireUnsigned(menuGeneration)},{"expectedDetailRevision",stateWireUnsigned(menuDetailRevision)},
            {"placement",objectLibraryPlacement(point)}});
        return;
    }
    if (choice.action==MenuAction::SpecialAction) {
        if (!editModeChangeReady()) return;
        if (choice.ejectTarget) {
            const auto [slotId,itemId]=*choice.ejectTarget;
            const auto code=commitEditModeChange(planEditModeSlotItemEjection(slotId,itemId));
            if (SUCCEEDED(code)) status(label(L"실행 객체를 꺼냈습니다.",L"Launch object ejected."));
            else status(label(L"실행 객체를 꺼내지 못했습니다. ",L"Could not eject the launch object. ")+hresultText(code));
            return;
        }
        const auto* source=editModeAssetPolicy(choice.instanceId);
        if (!source) return;
        const auto& declared=source->declaration.specialActions;
        const auto action=std::ranges::find(declared,choice.specialActionId,&edit_mode::SpecialAction::id);
        if (action!=declared.end())
            if (const auto resolved=resolveSpecialMenu(*source,choice.instanceId,*action))
                executeObjectAction(*resolved,menuScene,menuGeneration,&menuInput);
        return;
    }
    if (!editModeChangeReady(choice.action==MenuAction::Copy || choice.action==MenuAction::Cut) ||
        (target && (!editExposed(*target) || (!shortcutFromPopup && selectionManager_.ids()!=selectedAtInvocation)))) return;
    const auto displayBasis=placementBasis?placementBasis:(detailParent?parent:std::nullopt);
    const auto resolvePlacementDisplay=[&](edit_mode::Placement& placement,const TransformMap* world) {
        if (!displayBasis) {
            if (const auto* monitor=screen_.monitorAt(point)) placement.monitorId=monitor->id;
            return true;
        }
        if (!world) return false;
        const auto source=world->find(*displayBasis);
        if (source==world->end()) return false;
        const auto& pose=source->second;
        placement.monitorId=pose.monitorId;
        placement.sortingLayer=pose.sortingLayer;
        if (placementBasis) {
            placement.position=pose.position;
            placement.behindDesktopIcons=pose.behindDesktopIcons;
        }
        return true;
    };
    if (choice.action==MenuAction::Add && !choice.installedAssetId.empty()) {
        if (!canPlace || !allowInstalledRecipes) return;
        edit_mode::Placement onto;
        const auto world=displayBasis?worldTransforms(true):nullptr;
        if (!resolvePlacementDisplay(onto,world.get())) return;
        const auto local=screen_.forMonitor(onto.monitorId).toLogical(point);
        onto.instanceId=choice.instanceId;
        onto.localPoint=local;
        if (detailParent) onto.parent=parent;
        nlohmann::json placement={{"x",local.x},{"y",local.y},{"monitor",libraryUtf8(onto.monitorId)},
            {"layer",static_cast<unsigned>(onto.sortingLayer)},{"position",static_cast<unsigned>(onto.position)},
            {"behindDesktopIcons",onto.behindDesktopIcons}};
        if (detailParent) placement["detail"]=stateWireUnsigned(*parent);
        nlohmann::json command={{"action",edit_mode::placeInstalledPrefabAction},{"id",choice.installedAssetId},
            {"instanceId",choice.instanceId},{"prefabId",choice.prefabId},{"hash",choice.installedHash},
            {"revision",choice.installedRevision},{"sceneId",menuScene},{"targetEpoch",stateWireUnsigned(menuEpoch)},
            {"expectedGeneration",stateWireUnsigned(menuGeneration)},{"expectedDetailRevision",stateWireUnsigned(menuDetailRevision)},
            {"placement",std::move(placement)},{"english",english}};
        const auto placed=tryPlaceVerifiedPrefab(command,std::move(onto),menuMetrics.selectedQpc);
        if (placed==S_FALSE) settingsCommand(std::move(command),false,false,true);
        else if (FAILED(placed) && !closing_ && !closeRequested_ && !libraryClosing_)
            showCanvasLibraryMessage(settingsWindow_.get(),controls_,appSettings_,english?L"Add object":L"객체 추가",
                label(L"객체를 배치하지 못했습니다. ",L"Could not place the object. ")+hresultText(placed));
        return;
    }
#if defined(HUD_NATIVE_PROBE_TEST_HOST) && HUD_NATIVE_PROBE_TEST_HOST
    const bool measureCut=choice.action==MenuAction::Cut ||
        (choice.action==MenuAction::Paste && editModeClipboard_ && editModeClipboard_->cut);
    if (measureCut) HUD_EDIT_MODE_CUT_STAGE(Command);
#endif
    auto code=S_OK;
    try {
        if (choice.action==MenuAction::ConvertPrefab && target) {
            const auto approved=editModePrefabConversion(*userEditBindings_,*sceneHistory_.acceptedSnapshot(),graph,*target);
            if (!approved) throw E_ACCESSDENIED;
            code=prepareEditModeChange(editModeConvertPrefab(workspaceSnapshot(),scope,*target,*approved,choice.prefabId,english));
        } else if (choice.action==MenuAction::DragEnabled && target && dragLock) {
            code=toggleEditDragLock(scope,*dragLock);
        } else if (choice.action==MenuAction::GroupEdit && target) {
            code=commitEditModeChange(singleGroup?edit_mode::ungroupObjects(workspaceSnapshot(),scope,*singleGroup,*target):
                edit_mode::groupObjects(workspaceSnapshot(),scope,targets));
        } else if (choice.action==MenuAction::Remove && target) {
            code=commitEditModeChange(edit_mode::deleteObjects(workspaceSnapshot(),scope,targets,SceneCandidateEncoding::DeferToCommit));
        } else if (choice.action==MenuAction::Order && target && choice.order) {
            code=applyEditModeOrder(scope,targets,*choice.order);
            if (SUCCEEDED(code)) updateInteractiveUserEdit({},false);
        } else if (choice.action==MenuAction::Duplicate && target && canDuplicate) {
            auto before=workspaceSnapshot();
            std::set<ObjectId> copiedDrafts;
            auto change=edit_mode::duplicateObjects(before,scope,targets,*target,userEditBindings_->editModeSources,
#if WALLPAPER_HUD_STUDIO
                userEditBindings_->studioDraftSources,copiedDrafts,SceneCandidateEncoding::DeferToCommit);
            if (change.candidate && !copiedDrafts.empty())
                asset_edit::recordStudioDraftOrigins(*change.candidate,before,copiedDrafts);
#else
                {},copiedDrafts,SceneCandidateEncoding::DeferToCommit);
#endif
            code=prepareEditModeChange(std::move(change));
        } else {
            EditModeClipboard clipboard;
            auto before=workspaceSnapshot();
#if defined(HUD_NATIVE_PROBE_TEST_HOST) && HUD_NATIVE_PROBE_TEST_HOST
            if (measureCut) HUD_EDIT_MODE_CUT_STAGE(LiveSnapshot);
#endif
            const auto world=worldTransforms(true);
            if (!world) throw E_FAIL;
            const auto localPoint=[&](Point pointInPixels,std::wstring_view monitorId) {
                auto local=screen_.forMonitor(monitorId).toLogical(pointInPixels);
                if (parent) {
                    const auto& pose=world->at(*parent);
                    const auto relative=unrotateScenePoint({local.x-pose.x,local.y-pose.y},pose.rotation);
                    local={relative.x/pose.scale,relative.y/pose.scale};
                }
                return local;
            };
            if ((choice.action==MenuAction::Copy || choice.action==MenuAction::Cut) && target && policy) {
                std::vector<ObjectId> roots(targets.begin(),targets.end());
                std::ranges::sort(roots,[&](ObjectId a,ObjectId b) {
                    return world->at(a).loadOrder<world->at(b).loadOrder;
                });
                if (choice.action==MenuAction::Cut) {
                    clipboard.cut=edit_mode::captureCutObjects(before,scope,targets,*target,basisInstance);
                    roots.assign(clipboard.cut->roots.begin(),clipboard.cut->roots.end());
                    std::iter_swap(roots.begin(),std::ranges::find(roots,clipboard.cut->anchor));
                }
                if (roots.empty()) throw E_ACCESSDENIED;
                if (roots.size()>1) {
                    if (!clipboard.cut) {
                        const edit_mode::scene_detail::SceneIndex index(before);
                        const auto boundary=edit_mode::scene_detail::groupBoundary(index,*world,&scope,roots.front());
                        for (const auto id:roots)
                            if (edit_mode::scene_detail::groupBoundary(index,*world,&scope,id)!=boundary)
                                throw edit_mode::ClipboardObjectError{id};
                    }
                    std::optional<BoundsRect> bounds;
                    for (const auto& unit:units) {
                        if (const auto* id=std::get_if<ObjectId>(&unit))
                            bounds=hud::unionBounds(bounds,sceneCache_.physicalBounds(sceneManager_.objects(),sceneManager_.graph(),
                                *id,screen_,world->at(*id)));
                        else if (const auto group=editGroupSurfaces_.find(std::get<edit_mode::EditGroupId>(unit));group!=editGroupSurfaces_.end()) {
                            const auto& r=group->second.outline.bounds;
                            bounds=hud::unionBounds(bounds,BoundsRect{double(r.left),double(r.top),double(r.right),double(r.bottom)});
                        }
                    }
                    if (bounds) {
                        const auto centre=localPoint({(bounds->left+bounds->right)/2,(bounds->top+bounds->bottom)/2},
                            world->at(roots.front()).monitorId);
                        const auto& pose=snapshot->object(roots.front())->transform;
                        clipboard.anchorFromCentre={pose.x-centre.x,pose.y-centre.y};
                    }
                }
                if (!clipboard.cut) {
                    std::map<ObjectId,ObjectId> capturedRoots;
                    clipboard.nodes=edit_mode::captureClipboard(*userEditBindings_,*snapshot,roots,originFor,&capturedRoots);
                    clipboard.groups=edit_mode::remapEditGroups(groups,capturedRoots);
                    if (clipboard.nodes.empty()) throw E_ACCESSDENIED;
                }
                clipboard.scene=menuScene;
                clipboard.instanceId=basisInstance;
                clipboard.epoch=menuEpoch;
                for (const auto& node:clipboard.nodes) {
                    if (node.fields.image) clipboard.imagePins.push_back(node.fields.image->path);
                    if (node.managedObject) appendObjectResourcePaths(*node.managedObject,clipboard.imagePins);
                    if (const auto image=node.galleryLayer.find("image");image!=node.galleryLayer.end()) {
                        const auto& base=image->at("base").get_ref<const std::string&>();
                        if (!base.empty()) clipboard.imagePins.push_back(profile_detail::path(base).wstring());
                    }
                }
                const bool repaint=clipboard.cut || (editModeClipboard_ && editModeClipboard_->cut);
                editModeClipboard_=std::move(clipboard);
#if defined(HUD_NATIVE_PROBE_TEST_HOST) && HUD_NATIVE_PROBE_TEST_HOST
                if (measureCut) HUD_EDIT_MODE_CUT_STAGE(Plan);
#endif
                refreshAssetPins();
#if defined(HUD_NATIVE_PROBE_TEST_HOST) && HUD_NATIVE_PROBE_TEST_HOST
                if (measureCut) HUD_EDIT_MODE_CUT_STAGE(Pins);
#endif
                if (repaint) {
                    if (synchronizeScene(SceneSync::EditorPreview)) HUD_EDIT_MODE_CUT_STAGE(Presented);
                }
                return;
            } else if (choice.action==MenuAction::Paste && canPaste && editModeClipboard_ &&
                choice.instanceId==editModeClipboard_->instanceId) clipboard=*editModeClipboard_;
            else if (choice.action!=MenuAction::Add) throw E_ACCESSDENIED;
            const auto* destinationPolicy=editModeAssetPolicy(choice.instanceId);
            if (!destinationPolicy || !canPlace) throw E_ACCESSDENIED;
            edit_mode::Placement placement;
            placement.instanceId=choice.instanceId;
            placement.parent=parent;
#if WALLPAPER_HUD_STUDIO
            placement.creationScript=destinationPolicy->creationScript;
#endif
            if (!resolvePlacementDisplay(placement,world.get())) throw E_INVALIDARG;
            placement.localPoint=localPoint(point,placement.monitorId);
            if (choice.action==MenuAction::Paste) {
                placement.localPoint.x+=clipboard.anchorFromCentre.x;
                placement.localPoint.y+=clipboard.anchorFromCentre.y;
                if (clipboard.cut) {
                    auto move=edit_mode::placeCutObjects(before,scope,*clipboard.cut,placement,*destinationPolicy,
                        SceneCandidateEncoding::DeferToCommit,&sceneHistory_.objectGroupSession());
                    HUD_EDIT_MODE_CUT_STAGE(Plan);
                    code=commitEditModeChange(std::move(move));
                    if (FAILED(code)) throw code;
                    return;
                }
            }
            std::vector<edit_mode::PreparedNode> nodes;
#if WALLPAPER_HUD_STUDIO
            std::set<std::size_t> draftNodes;
#endif
            if (choice.action==MenuAction::Add) {
                const auto* prefab=editModePrefab(*destinationPolicy,choice.prefabId);
                if (!prefab) throw E_ACCESSDENIED;
                nodes.push_back(edit_mode::prepareCreationRecipeNode(*destinationPolicy,*prefab,before,graph,placement,english));
            } else for (auto& node:clipboard.nodes) {
                if (node.source.assetId!=destinationPolicy->assetId)
                    throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
                SavedObject object;
                std::optional<edit_mode::ItemTooltipTargets> tooltip;
                std::optional<ObjectId> hoverReceiver;
                if (node.managedObject) {
                    object=*node.managedObject;
                    object.transform.x=node.relativeX;
                    object.transform.y=node.relativeY;
                } else if (const auto* prefab=recipeFor(*destinationPolicy,node.source)) {
                    editModeUsePrefabShape(node,prefab->components);
                    object=edit_mode::instantiateClipboardNode(node,0,prefab,editModeManagedImage(*destinationPolicy,*prefab),
                        english,destinationPolicy->galleryDefaults.get());
                    hoverReceiver=edit_mode::preparePrefabHoverTarget(object,*prefab,destinationPolicy->runtimeObjects);
                } else if (const auto* exact=destinationPolicy->publicCopy(node.source)) {
                    editModeUsePrefabShape(node,exact->components);
                    object=edit_mode::instantiatePublicObjectCopy(node,0,*exact,destinationPolicy->galleryDefaults.get());
                    if (const auto* instance=snapshot->instanceDefinition(placement.instanceId);
                        exact->tooltip && instance && instance->contains("elements")) {
                        const auto& elements=instance->at("elements");
                        tooltip=edit_mode::resolveItemTooltipTargets(*exact->tooltip,[&](ObjectId id) -> ObjectId {
                            const auto found=elements.find(std::to_string(id));
                            return found==elements.end()?0:stateUnsigned(*found);
                        });
                    }
#if WALLPAPER_HUD_STUDIO
                } else if (const auto* draft=draftFor(placement.instanceId,node.source)) {
                    const auto shape=edit_mode::publicObjectCopy(*draft);
                    if (!shape) throw E_ACCESSDENIED;
                    editModeUsePrefabShape(node,shape->components);
                    object=edit_mode::instantiatePublicObjectCopy(node,0,*shape);
                    draftNodes.insert(nodes.size());
#endif
                } else throw E_ACCESSDENIED;
                const auto visuals=object.basic.image?edit_mode::clipboardImageVisuals(node,object.basic.image->path):std::nullopt;
                nodes.push_back({std::move(object),{placement.instanceId,node.source},node.parent,
                    visuals?std::optional(visuals->second):std::nullopt,tooltip,std::move(node.galleryLayer),hoverReceiver,
                    {},node.sourceObject,node.managedObject.has_value()});
            }
            auto change=edit_mode::insertObjects(before,scope,nodes,placement,clipboard.groups,SceneCandidateEncoding::DeferToCommit);
#if WALLPAPER_HUD_STUDIO
            if (change.candidate && !draftNodes.empty()) {
                std::set<ObjectId> newDrafts;
                std::size_t index{};
                for (const auto id:change.affected) if (draftNodes.contains(index++)) newDrafts.insert(id);
                asset_edit::recordStudioDraftOrigins(*change.candidate,before,newDrafts);
            }
#endif
            code=prepareEditModeChange(std::move(change));
        }
    } catch (const edit_mode::ClipboardObjectError& error) {
        const auto* object=snapshot->object(error.object);
        const auto name=object && !object->name.empty()?object->name:std::to_wstring(error.object);
        status(label(L"복사할 수 없는 객체가 있습니다. ",L"An object cannot be copied. ")+name+
            L" ("+std::to_wstring(error.object)+L")");
        return;
    } catch (HRESULT error) {code=error;}
      catch (...) {code=E_INVALIDARG;}
    if (FAILED(code)) status(L"선택한 편집 명령을 적용하지 못했습니다. "+hresultText(code));
}

#undef HUD_EDIT_MODE_CUT_STAGE
