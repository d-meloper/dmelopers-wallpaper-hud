// Included after Probe's declaration, inside namespace hud.
void Probe::configureDesktopPlayback() {
    const auto saved=appSettings_.find(fullscreenPlaybackField);
    const auto setting=saved==appSettings_.end() || !saved->is_string()?fullscreenPlaybackDefault:
        parseFullscreenPlayback(saved->get_ref<const std::string&>()).value_or(fullscreenPlaybackDefault);
    if (desktopPlaybackSetting_==setting) return;
    desktopPlaybackSetting_=setting;
    if (!desktopPlayback_.configure(setting)) HUD_LOG_EVENT(LogLevel::Warn,"render","fullscreen_watch_unavailable");
    refreshDesktopPlayback();
}

void Probe::refreshDesktopPlayback() {
    ScopedDesktopDpiContext sceneDpi(controls_);
    if (closing_ || !desktopPlayback_.refresh(screen_)) return;
    const auto now=ScenePresentation::Clock::now();
    clearAnimationLoopBindings(now,false);
    clock_.invalidateWallClock();
    monitorPlaybackFrames_.reconcile(desktopPlayback_,screen_);

    auto pointer=input_.hoverPoint();
    if (desktopPlayback_.restricted() && !pointer) {
        POINT cursor{};
        if (GetPhysicalCursorPos(&cursor)) pointer=Point{double(cursor.x),double(cursor.y)};
    }
    if (desktopPlayback_.allStopped() || (pointer && desktopPlayback_.mode(screen_,*pointer)!=FullscreenPlayback::Continue)) {
        clearNormalHover(HoverResetReason::Cancel,true);
        if (ownsSurface(GetCapture())) cancelDrag();
    }
    if ((stateReady_ || (renderer_ && desktopPlayback_.allStopped())) && !synchronizeScene()) {
        if (desktopPlayback_.stopping() && !desktopPlayback_.anyRunning(screen_)) suppressScenePresentation();
        HUD_LOG_EVENT(LogLevel::Error,"render","fullscreen_playback_update_failed");
    }
}

void Probe::synchronizeDisplayPlayback(const TransformMap& world,ScenePresentation::Clock::time_point now) {
    const bool restricted=desktopPlayback_.restricted();
    if (!restricted && !displayPlaybackApplied_) return;
    displayPlaybackApplied_=restricted;
    auto objects=sceneManager_.objects();
    const auto& hierarchy=sceneCache_.hierarchy(objects,sceneManager_.graph());
    std::vector<bool> running(objects.size(),!restricted);
    if (restricted && desktopPlayback_.anyRunning(screen_)) {
        for (std::size_t index=0;index<objects.size();++index) {
            const auto found=world.find(objects[index].id);
            if (found==world.end()) continue;
            const auto pose=presentation_.transform(index,found->second);
            const auto bounds=sceneCache_.physicalBounds(objects,sceneManager_.graph(),objects[index].id,screen_,pose);
            const auto* monitor=screen_.monitor(pose.monitorId);
            running[index]=desktopPlayback_.mode(monitor?monitor->id:pose.monitorId)==FullscreenPlayback::Continue ||
                (bounds && desktopPlayback_.shows(screen_,*bounds));
        }
        const auto slots=sceneCache_.slotPresentation(objects,sceneManager_.graph());
        for (const auto& [surface,source]:slots->linkedSlots) {
            const auto target=hierarchy.indices.find(surface);
            if (target==hierarchy.indices.end() || !running[target->second] || !presentation_.present(target->second)) continue;
            const auto item=activeSlotItem(objects,sceneManager_.graph(),hierarchy.indices,source);
            if (item) if (const auto found=hierarchy.indices.find(*item);found!=hierarchy.indices.end()) running[found->second]=true;
        }
        // An animating ancestor remains live if any of its descendants paints
        // on a live screen. Its covered pixels are handled by the frozen view.
        for (const auto index:hierarchy.traversal | std::views::reverse)
            if (running[index] && hierarchy.parents[index]!=SceneHierarchy::none) running[hierarchy.parents[index]]=true;
    }
    for (std::size_t index=0;index<objects.size();++index) {
        const bool paused=!running[index];
        presentation_.setDisplayPaused(index,paused,now);
        sceneManager_.pauseDisplayAnimation(index,paused,now);
    }
    presentation_.publishDisplayPause();
}

bool Probe::suppressScenePresentation() {
    desktopSurfaces_.clearInputRegions();
    for (unsigned index=0;index<DesktopSurfaceSystem::hostCount;++index) desktopSurfaces_.hideHost(index);
    if (!displayPresentationSuppressed_) {
        editModeOverlay_.hide();
        particleSystem_.discardDisplayResources(*this);
        monitorPlaybackFrames_.reconcile(desktopPlayback_,screen_);
        presentationFrames_.clear();editorRenderCache_.clear();renderCompositions_.clear();
        indicatorBarEmptyImages_.clear();indicatorBarDisplays_.clear();airEmptyUntil_.clear();airPreviousFractions_.clear();
        imageDisplayCache_={};imageRegions_={};
        imageRegions_.discardInactive([](auto*) { return false; });
        if (renderer_) {
            renderer_->releaseParticleEffect(false);
            renderer_->setSceneRasterContext(std::nullopt,{},std::nullopt,false);
            if (FAILED(renderer_->drawLayers({},screen_.dpi,nullptr,true))) return false;
        }
        displayPresentationSuppressed_=true;
    }
    indicatorBarTargets_={};indicatorBarTransitioning_=false;
    configureIndicatorBarSampler(indicatorBarTargets_);
    clock_.beginPresentation();clock_.endPresentation(true);
    slotHoverCoverage_.reset();
    synchronizeSelectionInput(false);
    synchronizePlaybackDriver();
    return true;
}
