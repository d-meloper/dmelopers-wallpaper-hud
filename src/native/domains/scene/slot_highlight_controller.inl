// Included after Probe's declaration, inside namespace hud.
void Probe::highlightFields() {
    if (!studioValidationLive()) return;
    projectStatusDirty_=true;
    refreshProjectStatus();
}
bool Probe::resetHoverCalls(bool resetActive) {
    sceneCache_.refreshTooltipManagement(sceneManager_.objects(),sceneManager_.graph());
    presentation_.cancelAllReleases();
    bool changed=false;
    for (const auto& object:sceneManager_.objects()) if (object.hoverDisplay() || sceneCache_.managedTooltipTarget(object.id) ||
            hoverCalls_.received().contains(object.id)) {
            const auto received=hoverCalls_.received().find(object.id);
            const bool managed=sceneCache_.managedTooltipTarget(object.id) ||
                (received!=hoverCalls_.received().end() && received->second.tooltipItem);
            if (!resetActive && !managed) continue;
            if (!managed && object.object.active) {
                sceneManager_.setActive(object.id,false);sceneCache_.invalidateObject(object.id);changed=true;
            }
            presentation_.finishRelease(object.id,false);
        }
    hoverCalls_.clearReceived();
    return sceneCache_.setHoverCallBindings({}) || changed;
}

PresentedHoverItem Probe::sceneHoverItem(ObjectId surface,const SceneHierarchy& hierarchy,
    const SlotPresentationView& slots,const TransformMap& world) const {
    const auto& objects=sceneManager_.objects();
    const auto& graph=sceneManager_.graph();
    const auto displayed=presentedHoverItem(surface,objects,graph,hierarchy.indices,slots);
    const auto anchor=world.find(displayed.anchor),item=world.find(displayed.item);
    if (anchor==world.end() || item==world.end() || !anchor->second.active || !item->second.active) return {};
    const auto& details=liveDetailSceneRegistry();
    return resolveItemTooltipForScene(displayed,details,graph,activeDetailSceneId(),
        [&](ObjectId anchorId,ObjectId itemId) -> std::optional<edit_mode::ItemTooltipTargets> {
            if (!userEditBindings_ || userEditBindings_->sceneId!=workspaceSceneId_) return {};
            for (const auto id:{anchorId,itemId}) {
                const auto owner=userEditBindings_->editModeOwners.find(id);
                const auto* policy=owner==userEditBindings_->editModeOwners.end()?nullptr:editModeAssetPolicy(owner->second);
                if (policy)
                    if (auto supported=edit_mode::itemTooltipForPlacement(*policy,details,graph,anchorId)) return supported;
            }
            return {};
        });
}

bool Probe::refreshItemTooltip(ObjectId receiver,const TransformMap& world,PresentationStart* hoverStartedAt) {
    const auto& objects=sceneManager_.objects();
    const auto& graph=sceneManager_.graph();
    const auto& hierarchy=sceneCache_.hierarchy(objects,graph);
    const auto slots=sceneCache_.slotPresentation(objects,graph);
    const auto displayed=sceneHoverItem(normalHoverSurface_.value_or(receiver),hierarchy,*slots,world);
    return hoverCalls_.itemTooltipChanged(receiver,objects,graph,hierarchy.indices,displayed) &&
        updateHoverCalls({receiver,ObjectEventType::HoverEnter},hoverStartedAt,displayed);
}

std::vector<ItemTooltipPaintScope> Probe::itemTooltipPaintScopes(const SceneHierarchy& hierarchy,
    const SlotPresentationView& slots,const TransformMap& world) const {
    std::vector<ItemTooltipPaintScope> scopes;
    const bool detail=activeDetailSceneId().has_value();
    for (const auto& call:sceneCache_.hoverCallBindings()) {
        if (!call.tooltipItem || !call.placement) continue;
        const auto root=hierarchy.indices.find(call.receiver);
        if (root==hierarchy.indices.end()) continue;
        const auto displayed=sceneHoverItem(call.source,hierarchy,slots,world);
        const auto* item=sceneManager_.find(displayed.item);
        const bool visible=displayed.item==call.tooltipItem && displayed.tooltip && displayed.tooltip->enabled &&
            displayed.tooltip->displayObjectId==call.receiver && item && item->item() && !item->item()->name.empty();
        scopes.push_back({hierarchy.start[root->second],hierarchy.end[root->second],
            visible?&world.at(displayed.anchor):nullptr,detail,visible?displayed.tooltip->textObjectId:0});
    }
    return scopes;
}

bool Probe::synchronizeHoverBindings() {
    const auto& objects=sceneManager_.objects();
    const auto& graph=sceneManager_.graph();
    const auto& indices=sceneCache_.hierarchy(objects,graph).indices;
    const auto receivers=hoverCalls_.automaticNameReceivers(objects,indices);
    const auto world=receivers.empty()?std::shared_ptr<const TransformMap>{}:sceneCache_.worldForNodes(objects,graph,receivers);
    return sceneCache_.setHoverCallBindings(hoverCalls_.bindings(objects,graph,indices,screen_,world.get()));
}

bool Probe::advanceHoverReleases(HighlightManager::Clock::time_point) {
    const auto retire=[&](ObjectId id,bool structural) {
        const auto received=hoverCalls_.received().find(id);
        const bool managed=sceneCache_.managedTooltipTarget(id) ||
            (received!=hoverCalls_.received().end() && received->second.tooltipItem);
        return hoverCalls_.retire(id,structural,[&](ObjectId target) {
            if (managed) presentation_.finishRelease(target,false);
            if (const auto* object=sceneManager_.find(target);!managed && object && object->hoverDisplay() && object->object.active) {
                sceneManager_.setActive(target,false);sceneCache_.invalidateObject(target);
            }
        });
    };
    bool changed=false;
    for (auto id:presentation_.finishedReleases()) changed=retire(id,false) || changed;
    for (auto id:presentation_.retiredPresentations()) changed=retire(id,true) || changed;
    presentation_.clearFinishedReleases();
    presentation_.clearRetiredPresentations();
    return changed?synchronizeHoverBindings():false;
}

bool Probe::updateHoverCalls(ObjectEvent event,PresentationStart* hoverStartedAt,std::optional<PresentedHoverItem> displayed) {
    if (event.type!=ObjectEventType::HoverEnter && event.type!=ObjectEventType::HoverLeave) return false;
    const bool allowEnter=sceneEffects().objectHover && !closing_ && !restoring_ && !closeRequested_ &&
        !uiFrozen_ && !input_.contextMenuOpen();
    const auto world=event.type==ObjectEventType::HoverEnter && allowEnter?worldTransforms():std::shared_ptr<const TransformMap>{};
    const auto& objects=sceneManager_.objects();
    const auto& graph=sceneManager_.graph();
    const auto& hierarchy=sceneCache_.hierarchy(objects,graph);
    if (!displayed && world) {
        const auto surface=input_.hoveredObject()==event.id?normalHoverSurface_.value_or(event.id):event.id;
        const auto slots=sceneCache_.slotPresentation(objects,graph);
        displayed=sceneHoverItem(surface,hierarchy,*slots,*world);
    }
    struct Adapter {
        Probe& probe;
        std::shared_ptr<const TransformMap> frozen;
        PresentationStart* hoverStartedAt;
        void recordStart(ScenePresentation::Clock::time_point now,bool wasAnimating) const {
            if (!hoverStartedAt) return;
            if (!probe.presentation_.animating()) hoverStartedAt->reset();
            else if (!wasAnimating) *hoverStartedAt=now;
        }
        bool managed(ObjectId id) const {
            const auto received=probe.hoverCalls_.received().find(id);
            return probe.sceneCache_.managedTooltipTarget(id) ||
                (received!=probe.hoverCalls_.received().end() && received->second.tooltipItem);
        }
        HoverReleaseResult release(ObjectId id,TransitionProfile style) {
            const bool managedTarget=managed(id);
            if (!frozen || !frozen->contains(id)) {
                const std::array<ObjectId,1> requested{id};
                frozen=probe.sceneCache_.worldForNodes(probe.sceneManager_.objects(),probe.sceneManager_.graph(),requested);
            }
            const auto now=ScenePresentation::Clock::now();
            const auto wasAnimating=probe.presentation_.animating();
            const bool held=probe.presentation_.beginRelease(id,style,now);
            HoverReleaseResult result{held};
            if (held && frozen && frozen->contains(id)) result.frozenWorld=frozen->at(id);
            if (!managedTarget) probe.sceneManager_.setActive(id,false);
            else if (!held) probe.presentation_.finishRelease(id,false);
            probe.sceneCache_.invalidateObject(id);
            recordStart(now,wasAnimating);
            return result;
        }
        void activate(ObjectId id) {
            if (!managed(id)) probe.sceneManager_.setActive(id,true);
            probe.sceneCache_.invalidateObject(id);
        }
        void reenter(ObjectId id,bool immediateOpaque) {
            const auto now=ScenePresentation::Clock::now();
            const auto wasAnimating=probe.presentation_.animating();
            probe.presentation_.cancelRelease(id,now,immediateOpaque);
            recordStart(now,wasAnimating);
        }
    } adapter{*this,{},hoverStartedAt};
    const bool changed=hoverCalls_.dispatch(event,objects,graph,hierarchy.indices,
        hierarchy.start,world.get(),allowEnter,adapter,std::move(displayed));
    return synchronizeHoverBindings() || changed;
}
