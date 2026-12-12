// Included after Probe's declaration and the scene command controllers.
const detail_scene::Registry& Probe::liveDetailSceneRegistry() const {
    const auto graphRevision=sceneManager_.graph().revision();
    auto& live=detailSceneLiveRegistry_;
    if (live.scene==workspaceSceneId_ && live.epoch==workspaceEpoch_ &&
        live.generation==workspaceGeneration_ && live.graphRevision==graphRevision) return live.registry;
    auto registry=detail_scene::Registry{};
    if (!workspaceLibraryMetadata_.empty()) {
        // Avoid reading the previous accepted snapshot while the renderer is
        // composing a library candidate or restoring its predecessor.
        if (const auto snapshot=sceneHistory_.acceptedSnapshot();snapshot &&
            snapshot->header().sceneId==workspaceSceneId_ &&
            snapshot->libraryMetadata()==workspaceLibraryMetadata_) {
            registry=detail_scene::readRegistry(snapshot->metadataRoot());
        } else registry=detail_scene::readRegistry(nlohmann::json::parse(workspaceLibraryMetadata_));
    }
    if (live.scene!=workspaceSceneId_) live.scene=workspaceSceneId_;
    live.epoch=workspaceEpoch_;
    live.generation=workspaceGeneration_;
    live.graphRevision=graphRevision;
    live.registry=std::move(registry);
    return live.registry;
}

std::optional<ObjectId> Probe::activeDetailSceneId() const {
    const auto& activation=detailSceneActivation_;
    if (!activation || activation->scene!=workspaceSceneId_ || activation->epoch!=workspaceEpoch_) return {};
    const auto& registry=liveDetailSceneRegistry();
    if (!registry.isContent(activation->id) || sceneManager_.graph().parent(activation->id)!=registry.root) return {};
    return activation->id;
}

std::optional<Probe::DetailOpenEffect> Probe::spongeDetailOpenEffect(ObjectId detail) const {
    constexpr std::string_view assetId="a2af8693-a441-4d3c-978b-39533db744b1";
    // The shipped Sponge more-open-bubble-effects control owns this stable
    // element. Resolve its instance mapping in the accepted scene.
    constexpr auto effectElement="337";
    const auto snapshot=sceneHistory_.acceptedSnapshot();
    if (!snapshot || snapshot->header().sceneId!=workspaceSceneId_ ||
        snapshot->generation()!=workspaceGeneration_) return {};
    const auto& registry=liveDetailSceneRegistry();
    const auto& graph=sceneManager_.graph();
    std::optional<DetailOpenEffect> selected;
    bool selectedLocal=false;
    snapshot->forEachInstance([&](const nlohmann::json& instance) {
        if (instance.at("assetId").get_ref<const std::string&>()!=assetId) return;
        const auto& elements=instance.at("elements");
        const auto effect=elements.find(effectElement);
        if (effect==elements.end()) return;
        const auto id=effect->get<ObjectId>();
        const auto* object=sceneManager_.find(id);
        const auto parent=graph.parent(id);
        if (!object || !object->object.active || !parent || !registry.isContent(*parent) ||
            !graph.children(id).empty() || std::ranges::any_of(componentDescriptors,[&](const auto& descriptor) {
                return descriptor.type!=ComponentType::ParticlePlayback && descriptor.type!=ComponentType::AudioPlayback &&
                    hasComponent(*object,descriptor.type);
            })) return;
        const bool particles=object->componentEnabled(ComponentType::ParticlePlayback) &&
            object->basic.particlePlayback && object->basic.particlePlayback->particleId=="more-bubbles" &&
            std::ranges::find(sceneManager_.eventBindings(),ParticleEventBinding{id,PlaybackEvent::DetailSceneOpen})!=
                sceneManager_.eventBindings().end();
        const bool audio=object->componentEnabled(ComponentType::AudioPlayback) &&
            object->basic.audioPlayback && object->basic.audioPlayback->playlistId=="bubble-sfx" &&
            std::ranges::find(sceneManager_.audioState().events,AudioEventBinding{id,PlaybackEvent::DetailSceneOpen})!=
                sceneManager_.audioState().events.end();
        if (!particles && !audio) return;
        const bool local=*parent==detail;
        if (!selected || (local && !selectedLocal) || (local==selectedLocal && id<selected->id)) {
            selected=DetailOpenEffect{id,particles,audio};
            selectedLocal=local;
        }
    });
    return selected;
}

const Object* Probe::detailOpenPlaybackPose(ObjectId source,DetailOpenPlayback opening,
    const TransformMap& world,ComponentType playback) const {
    if (opening.revision!=detailSceneRevision_ || activeDetailSceneId()!=opening.detailId ||
        !liveDetailSceneRegistry().openEffectEnabled(opening.detailId)) return nullptr;
    const auto effect=spongeDetailOpenEffect(opening.detailId);
    if (!effect || effect->id!=source ||
        !(playback==ComponentType::ParticlePlayback?effect->particles:effect->audio)) return nullptr;
    const auto target=world.find(opening.detailId);
    return target!=world.end() && target->second.active?&target->second:nullptr;
}

DetailSceneDisplay Probe::detailSceneDisplay() const {
    const auto& registry=liveDetailSceneRegistry();
    return {registry.root,registry.backdrop,activeDetailSceneId().value_or(0)};
}

bool Probe::isDetailSceneBackdrop(ObjectId id) const {
    return id && activeDetailSceneId() && liveDetailSceneRegistry().backdrop==id;
}

bool Probe::detailSceneEditAdmits(ObjectId id) const {
    const auto& registry=liveDetailSceneRegistry();
    if (!registry.root) return true;
    if (registry.isStructural(id)) return false;
    const auto content=detail_scene::contentAncestor(registry,sceneManager_.graph(),id);
    return content==activeDetailSceneId();
}

std::wstring Probe::detailSceneOpenLabel(ObjectId id) const {
    const auto& snapshot=sceneHistory_.acceptedSnapshot();
    const auto* object=snapshot?snapshot->object(id):nullptr;
    if (!object || snapshot->header().sceneId!=workspaceSceneId_ || snapshot->generation()!=workspaceGeneration_ ||
        !liveDetailSceneRegistry().isContent(id)) return {};
    return objectEditorEnglish(appSettings_)?L"Open "+object->name:object->name+L" 열기";
}

std::optional<ObjectId> Probe::detailSceneMenuTarget(ObjectId surface) const {
    const auto* object=sceneManager_.find(surface);
    if (!object || (editMode_ && (object->object.blockEditInput || !editModeMember(surface) ||
        !detailSceneEditAdmits(surface)))) return {};
    const auto& snapshot=sceneHistory_.acceptedSnapshot();
    if (!snapshot || snapshot->header().sceneId!=workspaceSceneId_ || snapshot->generation()!=workspaceGeneration_) return {};
    const auto& objects=sceneManager_.objects();
    const auto& graph=sceneManager_.graph();
    const auto slots=sceneCache_.slotPresentation(objects,graph);
    const auto* action=sceneAction(objects,graph,slots->sourceSlot(surface).value_or(surface),
        &sceneCache_,surface,slots.get(),Hit::RightClick);
    if (!action || action->type!=LaunchType::DetailScene) return {};
    return detail_scene::findContent(liveDetailSceneRegistry(),*snapshot,action->path);
}

std::optional<std::pair<ObjectId,ObjectId>> Probe::detailSceneMenuBinding(ObjectId receiver,std::optional<ObjectId> surface) const {
    if (surface && *surface!=receiver)
        if (const auto target=detailSceneMenuTarget(*surface)) return std::pair{*surface,*target};
    if (const auto target=detailSceneMenuTarget(receiver)) return std::pair{receiver,*target};
    return {};
}

std::wstring Probe::detailSceneCloseLabel(ObjectId id) const {
    const auto* object=sceneManager_.find(id);
    if (!object) return {};
    return objectEditorEnglish(appSettings_)?L"Close "+object->name:object->name+L" 닫기";
}

detail_scene::TransitionInput Probe::detailSceneInput(detail_scene::TransitionSource source) const {
    return {source,workspaceSceneId_,workspaceEpoch_,workspaceGeneration_,detailSceneRevision_,
        source==detail_scene::TransitionSource::CanvasClick?detailSceneCanvasRevision_:0,activeDetailSceneId(),editMode_};
}

bool Probe::detailSceneInputCurrent(const detail_scene::TransitionInput& input) const {
    return input==detailSceneInput(input.source);
}

bool Probe::detailSceneCanvasPointAdmitted(Point point) const {
    if (sceneHistory_.hasPreview() || sceneHistory_.previewApplying() || sceneHistory_.previewRestoring() ||
        objectGroupCountPreview_ || objectEditorRotationPreview_ || objectEditorImageStylePreview_) return false;
    // A window move/show queues a proxy region refresh. Check the current
    // client and caption bounds before accepting an already queued mouse event.
    const std::array windows{controls_,settingsWindow_?settingsWindow_->handle():nullptr,
        objectEditorWindow_?objectEditorWindow_->handle():nullptr};
    return std::ranges::none_of(windows,[&](HWND window) {
        const auto bounds=visibleWindowInputBounds(window);
        return bounds && point.x>=bounds->left && point.x<bounds->right && point.y>=bounds->top && point.y<bounds->bottom;
    });
}

std::vector<TransitionProfile> Probe::detailEntranceProfiles(ObjectId detail,const TransformMap& world) {
    const auto& objects=sceneManager_.objects();
    const auto& graph=sceneManager_.graph();
    const auto& hierarchy=sceneCache_.hierarchy(objects,graph);
    const auto root=hierarchy.indices.find(detail);
    if (root==hierarchy.indices.end()) return {};
    const auto slots=sceneCache_.slotPresentation(objects,graph);
    const auto draws=[](const SceneObject& object) {
        return (object.componentEnabled(ComponentType::Image) && object.image()) ||
            (object.componentEnabled(ComponentType::Text) && object.basic.text && object.preparedText) ||
            (object.componentEnabled(ComponentType::Rectangle) && object.basic.rectangle && object.basic.rectangle->opacity>0) ||
            (object.componentEnabled(ComponentType::IndicatorBar) && object.custom.indicatorBar) ||
            (object.componentEnabled(ComponentType::Outline) && object.basic.outline && object.basic.outline->enabled);
    };

    std::vector<TransitionProfile> profiles;
    auto first=SceneHierarchy::none;
    const auto end=hierarchy.end[root->second];
    for (auto position=hierarchy.start[root->second]+1;position<end;) {
        const auto index=hierarchy.traversal[position];
        const auto id=objects[index].id;
        const auto members=std::span(hierarchy.traversal).subspan(position,hierarchy.end[index]-position);
        position=hierarchy.end[index];
        const auto pose=world.find(id);
        if (pose==world.end() || !pose->second.active) continue;
        bool hasOutput=false,blocked=false;
        for (const auto member:members) {
            const auto& object=objects[member];
            if (detail_scene::blocksAutomaticEntrance(object)) {blocked=true;break;}
            if (hasOutput || !sceneCache_.active(member)) continue;
            hasOutput=draws(object);
            if (!hasOutput && object.slot()) {
                if (const auto source=slots->sourceSlot(object.id))
                    if (const auto item=activeSlotItem(objects,graph,hierarchy.indices,*source))
                        hasOutput=draws(objects[hierarchy.indices.at(*item)]);
            }
        }
        if (blocked || !hasOutput) continue;

        const auto bounds=sceneCache_.physicalBounds(objects,graph,id,screen_,pose->second);
        if (!bounds || bounds->width()<=0 || bounds->height()<=0) continue;
        const auto overlaps=[&](const PixelRect& pixels) {
            return bounds->left<pixels.right && bounds->right>pixels.left &&
                bounds->top<pixels.bottom && bounds->bottom>pixels.top;
        };
        const bool visible=screen_.monitors.empty()?overlaps(screen_.pixels):
            std::ranges::any_of(screen_.monitors,[&](const auto& monitor){return overlaps(monitor.pixels);});
        if (!visible) continue;

        if (profiles.empty()) profiles.resize(objects.size());
        profiles[index]=detail_scene::automaticEntranceProfile(detail,id,false);
        if (first==SceneHierarchy::none || id<objects[first].id) first=index;
    }
    if (first!=SceneHierarchy::none) profiles[first].delayMs=0;
    return profiles;
}

bool Probe::switchDetailScene(const detail_scene::TransitionInput& input,std::optional<std::wstring_view> name,
    std::optional<bool> requestedEditMode) {
    const auto ready=[&] {
        return stateReady_ && !closing_ && !closeRequested_ && !restoring_ && !loading_ && !isolationEnabled_ &&
            !uiFrozen_ && !librarySceneBusy() && !sceneHistory_.editBarrier() && !sceneHistory_.traversalPending() &&
            !sceneHistory_.previewApplying() && !sceneHistory_.previewRestoring() &&
            sceneHistory_.acceptedGeneration()==workspaceGeneration_ && detailSceneInputCurrent(input);
    };
    if (!ready()) return false;
    if (requestedEditMode && input.source!=detail_scene::TransitionSource::AppSettings) return false;
    if (requestedEditMode.value_or(false) && (!name || !stateWritable_)) return false;

    const auto before=activeDetailSceneId();
    std::optional<ObjectId> next;
    if (name) {
        const auto& registry=liveDetailSceneRegistry();
        for (auto id:registry.contents) if (const auto* object=sceneManager_.find(id);object && object->name==*name) {
            next=id;
            break;
        }
        if (!next) return false;
    }
    if (!name && !detailSceneActivation_) return true;
    if (next && before==next && (!requestedEditMode || editMode_==*requestedEditMode)) return true;

    cancelProjectPreviews();
    cancelDrag(false);
    // The new scene frame already clears the old hover presentation.
    const bool changingScene=before!=next;
    const bool hoverChanged=clearNormalHover(HoverResetReason::Cancel,changingScene);
    editorHover_={};
    if (!ready()) {
        if (changingScene && hoverChanged && !closing_) synchronizeScene(SceneSync::Hover);
        return false;
    }
    if (changingScene) resetHoverCalls();
    auto thumbnail=changingScene && editMode_ && before?captureDetailSceneThumbnail(*before):std::nullopt;
    auto previous=std::exchange(detailSceneActivation_,next?
        std::optional(detail_scene::Activation{workspaceSceneId_,workspaceEpoch_,*next}):std::nullopt);
    // Drop a selection from the outgoing scene in the transition frame. Keep
    // its previous owner available until that frame is accepted.
    const bool clearsSelection=changingScene && hasSelection() && !detailSceneEditAdmits(selected().id);
    auto previousSelection=clearsSelection?std::optional(selectionManager_):std::nullopt;
    if (clearsSelection) selectionManager_.clearSelection(noSelection);
    const auto entrance=changingScene && next && !requestedEditMode.value_or(editMode_) &&
        liveDetailSceneRegistry().automaticEntrance.contains(*next) && detail_scene::automaticEntranceAllowed()?
        next:std::nullopt;
    if (changingScene && !synchronizeScene(SceneSync::DetailSceneTransition,{}, {},entrance)) {
        detailSceneActivation_=std::move(previous);
        if (previousSelection) selectionManager_=std::move(*previousSelection);
        synchronizeScene(SceneSync::EditorPreview);
        return false;
    }
    if (changingScene) {
        ++detailSceneRevision_;
        particleSystem_.cancelDetailOpenPlayback(*this);
        stopDetailOpenAudio();
    }
    if (thumbnail) queueDetailSceneThumbnail(std::move(*thumbnail));
    if (clearsSelection) {
        changeSelection({},std::nullopt,true,false);
        followSceneSelection(SceneSelectionRefresh::None);
    }
    if (requestedEditMode && editMode_!=*requestedEditMode) setEditMode(*requestedEditMode);
    input_.requestHoverResume(true);
    queueSelectionRefresh();
    // The settings command publishes the new view with its terminal response.
    // For canvas input, a closed view gets the current model when opened.
    if (input.source!=detail_scene::TransitionSource::AppSettings) {
        if (studioValidationLive() || (settingsWindow_ && settingsWindow_->isOpen())) queueSceneSettingsRefresh(true);
        else settleDetailSceneSettingsSave();
    }
    if (next && changingScene && !requestedEditMode.value_or(editMode_)) {
        const auto effects=sceneEffects();
        const auto& particles=sceneManager_.eventBindings();
        const auto& audio=sceneManager_.audioState().events;
        if ((effects.particles && hasDetailSceneOpenEvents(particles)) ||
            (effects.clickAudio && sceneManager_.audioState().hasDetailSceneOpenEvents())) {
            const auto world=worldTransforms();
            const auto& registry=liveDetailSceneRegistry();
            const auto& graph=sceneManager_.graph();
            const auto sponge=spongeDetailOpenEffect(*next);
            const auto admitted=[&](const auto& binding) {
                if (binding.event!=PlaybackEvent::DetailSceneOpen || !world ||
                    (sponge && sponge->id==binding.objectId)) return false;
                const auto pose=world->find(binding.objectId);
                return pose!=world->end() && pose->second.active &&
                    detail_scene::contentAncestor(registry,graph,binding.objectId)==next;
            };
            if (effects.particles) for (const auto& binding:particles)
                if (admitted(binding)) startParticleEffect(binding.objectId);
            const auto playAudio=[&](ObjectId id,ObjectAudioTrigger trigger) {
                try {
                    const auto result=playObjectAudio(id,{},trigger);
                    if (FAILED(result.code)) HUD_LOG_EVENT(LogLevel::Warn,"audio","play_request_failed",
                        {{"objectId",id},{"hresult",static_cast<std::int32_t>(result.code)}});
                } catch (...) {HUD_LOG_EVENT(LogLevel::Warn,"audio","play_request_failed",{{"objectId",id}});}
            };
            if (effects.clickAudio) for (const auto& binding:audio)
                if (admitted(binding)) playAudio(binding.objectId,ObjectAudioTrigger::Click);
            if (sponge && world && registry.openEffectEnabled(*next)) {
                if (effects.particles && sponge->particles)
                    particleSystem_.play(*this,sponge->id,DetailOpenPlayback{*next,detailSceneRevision_});
                if (effects.clickAudio && sponge->audio)
                    playAudio(sponge->id,ObjectAudioTrigger::DetailSceneOpen);
            }
        }
    }
    return true;
}

void Probe::openDetailSceneBackdropMenu(ObjectId id,Point point) {
    const auto detail=activeDetailSceneId();
    if (editMode_ || !detail || !isDetailSceneBackdrop(id) || closing_ || restoring_ || closeRequested_ ||
        input_.contextMenuOpen() || !IsWindowEnabled(controls_) || !canEditObjectWorkspace()) return;
    const auto input=detailSceneInput(detail_scene::TransitionSource::EditModeMenu);
    constexpr UINT editCommand=1;
    using canvas_menu::Icon;
    using canvas_menu::Kind;
    const std::array rows{canvas_menu::Item{Kind::Command,
        editModeActionLabel(true,objectEditorEnglish(appSettings_)),{},Icon::Edit,editCommand,true}};
    input_.setContextMenuOpen(true,false);
    struct MenuScope {
        Probe& probe;
        ~MenuScope() {
            probe.input_.setContextMenuOpen(false);
            probe.input_.requestHoverResume(true);
            probe.queueSelectionRefresh();
        }
    };
    UINT chosen{};
    {
        const MenuScope scope{*this};
        chosen=trackHudCanvasMenu(point,rows);
    }
    if (chosen==editCommand && detailSceneInputCurrent(input))
        setEditMode(true,{},point);
}
