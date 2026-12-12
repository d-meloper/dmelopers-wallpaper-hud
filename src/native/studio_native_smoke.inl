// Included after Probe's declaration and shared controllers, inside namespace hud.
#if !defined(WALLPAPER_HUD_STUDIO) || !WALLPAPER_HUD_STUDIO || \
    (defined(HUD_USER_BUILD) && HUD_USER_BUILD)
#error "This file requires the Wallpaper HUD Studio host."
#endif

namespace {
// Pure work oracle for the smoke fixture, shared by per-identity and full-run
// checks. It uses the same composed part and pixel-placement decision as the
// renderer, without consulting measured counters or preparing GPU resources.
std::optional<std::uint64_t> smokeStaticRasterPreparations(
    const SceneObject& object,const Object& pose,const Screen& screen) {
    const auto image=object.image();
    if (pose.position!=ObjectPosition::Normal || !image || image->animated() ||
        !image->atlas.empty() || image->pixels.size()<4 ||
        !object.basic.image || object.basic.image->pixelGrid || object.hoverDisplay() ||
        object.slot() || object.slotGroup() || object.custom.indicatorBar || object.custom.clock)
        return std::nullopt;
    std::vector<RenderItem> parts;
    std::vector<Geometry> placements;
    RenderingSystem::composeObject(object,pose,pose,screen,
        objectGeometry(object,pose,screen),false,1.0f,parts,placements);
    if (parts.size()!=1 || parts.front().part!=0 || parts.front().image!=image ||
        parts.front().text || parts.front().outline || parts.front().shadow.enabled ||
        parts.front().nineSlice.enabled || imageCropActive(parts.front()))
        return std::nullopt;
    return imagePixelPlacement(parts.front(),screen.dpi).rasterized?1:0;
}
}

bool Probe::verifyMeasurementControls() {
    if (smokeStage_ == 0) {
        if (!hasSelection() || !contentRefreshVerified_ || !sharedSceneVerified_ ||
            !decoderCacheVerified_ || selected().object.scale!=1.5) {
            finishSmoke(false,L"measurement accounting fixture was not established"); return false;
        }
        const auto scaledRaster=smokeStaticRasterPreparations(selected(),selected().object,screen_);
        auto sourcePose=selected().object; sourcePose.scale=1;
        const auto sourceRaster=smokeStaticRasterPreparations(selected(),sourcePose,screen_);
        // verifySharedScene moves all siblings to scale1 without new raster
        // work; its existing exact submission checks require this prerequisite.
        if (!scaledRaster || !sourceRaster || *sourceRaster!=0) {
            finishSmoke(false,L"measurement accounting requires the static scale1 source path"); return false;
        }
        // Initial load and the independent sibling each upload a source.
        // Changed/restored images upload twice in direct mode, or once at the
        // shared-scene scale1 step in raster mode. Raster mode also prepares
        // pixels for scaling, change, restore, and the return from scale1.
        const auto expectedColdUploads=4-*scaledRaster;
        const auto expectedBitmapWork=expectedColdUploads+4*(*scaledRaster);
        const auto d = diagnostics_.snapshot();
        const auto count = [&](DiagnosticEvent event, std::uint64_t expected) {
            const auto value = d.operations[static_cast<unsigned>(event)];
            return value.calls == expected && value.succeeded == expected;
        };
        const auto scene = sceneCounts();
        instrumentationVerified_ = d.operations[static_cast<unsigned>(DiagnosticEvent::DrawBitmap)].calls == expectedBitmapWork &&
            count(DiagnosticEvent::ImageRedraw, expectedBitmapWork) && count(DiagnosticEvent::Present, expectedColdUploads) &&
            count(DiagnosticEvent::Commit, renderer_->compositionCommits()) &&
            count(DiagnosticEvent::DeviceCreate, 1) && count(DiagnosticEvent::SwapchainCreate, expectedColdUploads) &&
            count(DiagnosticEvent::ResizeBuffers, 0) && scene.objects == 1 && scene.visibleImages == 1 &&
            scene.renderWindows == 1 && scene.d3dDevices == 1 && scene.swapchains == 1 &&
            d.times[static_cast<unsigned>(DiagnosticTime::Decode)].samples == 1 &&
            d.times[static_cast<unsigned>(DiagnosticTime::PrepareSubmit)].samples == expectedColdUploads;
        if (!instrumentationVerified_) { finishSmoke(false, L"actual event counter/timing mismatch"); return false; }
        SendMessageW(measurementToggle_, BM_CLICK, 0, 0);
        smokeStage_ = 1;
        smokeDeadline_ = GetTickCount64() + 8000;
    } else if (smokeStage_ == 1) {
        if (telemetry_->settledGeneration() != diagnostics_.token()) {
            if (GetTickCount64() >= smokeDeadline_) finishSmoke(false, L"sampler OFF acknowledgement timeout");
            return false;
        }
        pausedQueryCycles_ = telemetry_->queryCycles();
        pausedUiUpdates_ = telemetryUiUpdates_;
        smokeDeadline_ = GetTickCount64() + 1200;
        smokeStage_ = 2;
    } else if (smokeStage_ == 2 && GetTickCount64() >= smokeDeadline_) {
        if (telemetry_->queryCycles() != pausedQueryCycles_ || telemetryUiUpdates_ != pausedUiUpdates_) {
            finishSmoke(false, L"OFF continued resource queries or periodic UI updates"); return false;
        }
        SendMessageW(resetStatistics_, BM_CLICK, 0, 0); // reset also resumes measurement
        const auto d = diagnostics_.snapshot();
        bool empty = measurement_.samples == 0 && !measurement_.cpuPercent.average && d.enabled;
        for (const auto& operation : d.operations) empty = empty && !operation.calls && !operation.succeeded;
        for (auto timing : {DiagnosticTime::Decode, DiagnosticTime::PrepareSubmit})
            empty = empty && !d.times[static_cast<unsigned>(timing)].samples;
        if (!empty) { finishSmoke(false, L"statistics reset retained old samples"); return false; }
        smokeStage_ = 3;
        smokeDeadline_ = GetTickCount64() + 8000;
    } else if (smokeStage_ == 3) {
        if (measurement_.samples >= 2 && measurement_.generation == diagnostics_.token()) {
            measurementControlsVerified_ = telemetry_->queryCycles() > pausedQueryCycles_;
            return measurementControlsVerified_;
        }
        if (GetTickCount64() >= smokeDeadline_) finishSmoke(false, L"sampler restart timeout");
    }
    return false;
}

bool Probe::verifyDetailToggles() {
    const auto summary = text(telemetryLabel_);
    const auto samples = measurement_.samples;
    const auto submissions = renderer_ ? renderer_->submissions() : 0;
    if (activeDetail_ != -1 || !text(detailLabel_).empty() ||
        summary.find(L"n=") != std::wstring::npos || summary.find(L"PDH") != std::wstring::npos)
        return false;
    constexpr std::array<const wchar_t*, detailCount> expected{
        L"전체 논리 CPU", L"가장 바쁜 엔진", L"Private commit", L"GPU nonlocal", L"DrawBitmap", L"ResizeBuffers", L"디코딩"};
    for (int i = 0; i < detailCount; ++i) {
        SendMessageW(detailToggles_[i], BM_CLICK, 0, 0);
        if (activeDetail_ != i || text(detailLabel_).find(expected[i]) == std::wstring::npos ||
            !labelFits(detailLabel_) || text(telemetryLabel_) != summary) return false;
        for (int j = 0; j < detailCount; ++j)
            if (SendMessageW(detailToggles_[j], BM_GETCHECK, 0, 0) !=
                (j == i ? BST_CHECKED : BST_UNCHECKED)) return false;
    }
    SendMessageW(detailToggles_.back(), BM_CLICK, 0, 0);
    RECT client{};
    GetClientRect(controls_, &client);
    return activeDetail_ == -1 && text(detailLabel_).empty() &&
        !(GetWindowLongPtrW(detailLabel_, GWL_STYLE) & WS_VISIBLE) &&
        client.bottom == px(controllerHeight_) && samples == measurement_.samples &&
        submissions == (renderer_ ? renderer_->submissions() : 0);
}

bool Probe::verifyIsolation() {
    const auto now = GetTickCount64();
    const auto retainDragSnapshot=[&] {
        const auto world=worldTransforms(true); if (!world || !world->contains(selected().id)) return false;
        groupDragWorld_={{selected().id,world->at(selected().id)}};
        groupDragLocal_={{selected().id,selected().object}};
        preparePlacementDrag(); return true;
    };
    if (isolationSmokeStage_ == 0) {
        // The smoke fixture starts in normal mode without a saved scene.
        resetSceneInteraction(true);
        // Exercise OFF -> OFF as well as normal ON -> OFF acknowledgement.
        configureMeasurement(false, false);
        configureIsolation(true);
        isolationSmokeStage_ = 1;
        smokeDeadline_ = now + 8000;
    } else if (isolationSmokeStage_ == 1 && isolationReady_) {
        frozenStatus_ = text(statusLabel_);
        frozenTelemetry_ = text(telemetryLabel_);
        isolationSmokeStart_ = selected().object;
        pausedQueryCycles_ = telemetry_->queryCycles();
        pausedUiUpdates_ = telemetryUiUpdates_;
        if (!retainDragSnapshot()) { finishSmoke(false,L"isolated drag snapshot failed"); return false; }
        input_.beginAuthorizedDrag(selected().object, {400, 400}, screen_, 4, 4);
        if (!beginIsolatedDrag()) { finishSmoke(false, L"isolated drag did not start"); return false; }
        auto moved = selected().object;
        moved.x = std::max(0.0, moved.x - 20);
        place(moved);
        fields(); information(); telemetryInformation(); selectionInformation();
        smokeDeadline_ = now + 700;
        isolationSmokeStage_ = 2;
    } else if (isolationSmokeStage_ == 2 && now >= smokeDeadline_) {
        bool frozen = uiFrozen_ && !IsWindowVisible(controls_) &&
            telemetry_->queryCycles() == pausedQueryCycles_ && telemetryUiUpdates_ == pausedUiUpdates_ &&
            frozenStatus_ == text(statusLabel_) && frozenTelemetry_ == text(telemetryLabel_) &&
            selected().object.x != isolationSmokeStart_.x;
        if (!frozen) { finishSmoke(false, L"debug UI/query isolation failed"); return false; }
        commitDrag();
        smokeDeadline_ = now + 8000;
        isolationSmokeStage_ = 3;
    } else if (isolationSmokeStage_ == 3 && !uiFrozen_ && isolatedMeasurement_) {
        const auto& m = *isolatedMeasurement_;
        if (!m.hudCpuPercent || m.seconds < 0.5 || m.monitorPid == GetCurrentProcessId() ||
            m.monitorPid != monitor_->processId() || !labelFits(telemetryLabel_)) {
            finishSmoke(false, L"external process CPU result missing/invalid"); return false;
        }
        // Cancellation must restore both object position and the frozen UI.
        isolationSmokeStart_ = selected().object;
        if (!retainDragSnapshot()) { finishSmoke(false,L"second isolated drag snapshot failed"); return false; }
        input_.beginAuthorizedDrag(selected().object, {400, 400}, screen_, 4, 4);
        if (!beginIsolatedDrag()) { finishSmoke(false, L"second isolated drag failed"); return false; }
        auto moved = selected().object;
        moved.x = std::max(0.0, moved.x - 20);
        place(moved);
        smokeDeadline_ = now + 300;
        isolationSmokeStage_ = 4;
    } else if (isolationSmokeStage_ == 4 && now >= smokeDeadline_) {
        cancelDrag();
        smokeDeadline_ = now + 8000;
        isolationSmokeStage_ = 5;
    } else if (isolationSmokeStage_ == 5 && !uiFrozen_ && isolatedMeasurement_ && isolatedCanceled_) {
        if (selected().object.x != isolationSmokeStart_.x || selected().object.y != isolationSmokeStart_.y ||
            DiagnosticsStore::active(diagnostics_.token())) {
            finishSmoke(false, L"isolated cancellation changed position/measurement state"); return false;
        }
        configureIsolation(false);
        if (DiagnosticsStore::active(diagnostics_.token())) {
            finishSmoke(false, L"isolation did not preserve previous OFF state"); return false;
        }
        configureMeasurement(true, false);
        isolatedDragVerified_ = true;
        return true;
    }
    if (isolationSmokeStage_ != 2 && isolationSmokeStage_ != 4 && now >= smokeDeadline_)
        finishSmoke(false, L"isolation readiness/result timed out");
    return false;
}

bool Probe::verifySharedScene() {
    const auto original=sceneManager_.copyObjects(); const auto originalIndex=selectionManager_.primaryIndex(); const auto originalGraph=sceneManager_.graph();
    const auto originalSelection=selectionManager_.ids();
    const auto scaledRaster=smokeStaticRasterPreparations(selected(),selected().object,screen_);
    if (!scaledRaster) return false;
    const auto before=renderer_->submissions();
    duplicateObject(); duplicateObject();
    const auto counts=sceneCounts();
    bool ok=sceneManager_.objects().size()==3 && counts.objects==3 && counts.visibleImages==3 &&
        counts.renderWindows==1 && counts.d3dDevices==1 && counts.swapchains==1-*scaledRaster &&
        sceneManager_.objects()[0].basic.image->image ==sceneManager_.objects()[1].image() && sceneManager_.objects()[1].basic.image->image ==sceneManager_.objects()[2].image() &&
        renderer_->submissions()==before;
    // The native input region is the union of image rectangles, not its gaps.
    if (ok) {
        for (std::size_t index=0;index<3;++index) {
            const auto& object=sceneManager_.objects()[index];
            auto next=object.object; next.x=screen_.width()*(index+1)/4; next.y=screen_.height()/2; next.scale=1;
            sceneManager_.setTransform(object.id,std::move(next));
        }
        sceneCache_.invalidateObjects();
        const auto sharedUploads=before+*scaledRaster;
        ok=synchronizeScene() && sceneCounts().swapchains==1 && renderer_->submissions()==sharedUploads;
        HRGN region=CreateRectRgn(0,0,0,0);
        ok=ok && GetWindowRgn(imageWindow_,region)!=ERROR;
        const auto first=screen_.toPixels({sceneManager_.objects()[0].object.x,sceneManager_.objects()[0].object.y});
        const auto gap=screen_.toPixels({(sceneManager_.objects()[0].object.x+sceneManager_.objects()[1].object.x)/2,sceneManager_.objects()[0].object.y});
        ok=ok && PtInRegion(region,int(first.x)-desktopSurfaces_.hostBounds(1)->left,int(first.y)-desktopSurfaces_.hostBounds(1)->top) &&
            !PtInRegion(region,int(gap.x)-desktopSurfaces_.hostBounds(1)->left,int(gap.y)-desktopSurfaces_.hostBounds(1)->top);
        DeleteObject(region);
        const auto unchanged=sceneManager_.objects()[0].object.x;
        selectionManager_.setPrimaryIndex(1);
        selectionManager_.setIds({selected().id});
        auto moved=selected().object; moved.y+=20;
        ok=place(moved) && sceneManager_.objects()[0].object.x==unchanged && renderer_->submissions()==sharedUploads && ok;
        // Replacing one object's immutable image must leave its siblings' asset
        // untouched. Only the new unique image allocates/uploads another asset.
        const auto shared = sceneManager_.objects()[0].image();
        auto separate = std::make_shared<DecodedImage>(*shared);
        separate->pixels[0] ^= 1;
        sceneManager_.setVisualImage(sceneManager_.objects()[1].id,separate);
        ok=synchronizeScene() && sceneCounts().swapchains==2 &&
            renderer_->submissions()==sharedUploads+1 && sceneManager_.objects()[0].basic.image->image ==shared && sceneManager_.objects()[2].basic.image->image ==shared && ok;
        sceneManager_.setVisualImage(sceneManager_.objects()[1].id,shared);
        ok=synchronizeScene() && sceneCounts().swapchains==1 && renderer_->submissions()==sharedUploads+1 && ok;
    }
    sceneManager_.replaceScene(original,originalGraph); selectionManager_.setPrimaryIndex(originalIndex); selectionManager_.setIds(originalSelection);
    sceneCache_.invalidateStructure();
    return synchronizeScene() && ok;
}

void Probe::startSmoke() {
    const auto initialRaster=smokeStaticRasterPreparations(selected(),selected().object,screen_);
    if (!initialRaster || *initialRaster!=0) {
        finishSmoke(false,L"content accounting requires an initial direct image"); return;
    }
    auto next = selected().object;
    next.scale = 1.5;
    if (!place(next)) { finishSmoke(false, L"scale change failed"); return; }
    const auto beforeEdges = renderer_->submissions();
    const double halfWidth = selected().image()->width * next.scale / 2;
    const double halfHeight = selected().image()->height * next.scale / 2;
    const auto desktop=screen_.desktopBounds();
    const auto stableHost=[&] {
        RECT window{}; if (!GetWindowRect(imageWindow_,&window)) return false;
        return window.left==desktop.left && window.top==desktop.top && window.right==desktop.right && window.bottom==desktop.bottom;
    };
    const auto clippedRegion=[&] {
        const auto region=CreateRectRgn(0,0,0,0); if (!region) return false;
        RECT bounds{}; POINT origin{};
        const auto kind=GetWindowRgn(imageWindow_,region); const auto box=GetRgnBox(region,&bounds); DeleteObject(region);
        if (kind==ERROR || kind==NULLREGION || box==ERROR || box==NULLREGION || !ClientToScreen(imageWindow_,&origin)) return false;
        OffsetRect(&bounds,origin.x,origin.y);
        return bounds.left>=desktop.left && bounds.top>=desktop.top && bounds.right<=desktop.right && bounds.bottom<=desktop.bottom;
    };
    // Walk into and back out of all four clipped edges through the same
    // placement/renderer path as mouse moves. The host stays at the virtual
    // desktop bounds while only its content region moves and clips.
    for (unsigned edge = 0; edge < 4; ++edge) {
        for (unsigned step = 0; step <= 64; ++step) {
            const double t = (step <= 32 ? step : 64 - step) / 32.0;
            next.x = screen_.width() / 2;
            next.y = screen_.height() / 2;
            if (edge == 0) next.x = halfWidth * (1 - t);
            if (edge == 1) next.x = screen_.width() - halfWidth * (1 - t);
            if (edge == 2) next.y = halfHeight * (1 - t);
            if (edge == 3) next.y = screen_.height() - halfHeight * (1 - t);
            if (!place(next)) { finishSmoke(false, L"edge placement failed"); return; }
            if (!stableHost() || !clippedRegion()) {
                finishSmoke(false, L"edge host moved or content escaped virtual desktop clipping"); return;
            }
            ++edgeMoveChecks_;
        }
    }
    edgeMoveSubmissions_ = renderer_->submissions() - beforeEdges;
    if (edgeMoveSubmissions_ != 0) {
        finishSmoke(false, L"unchanged image was redrawn while moving across screen edges"); return;
    }
    next.x = next.y = 0;
    if (!place(next)) { finishSmoke(false, L"lower-left clipping failed"); return; }
    if (!stableHost() || !clippedRegion()) {
        finishSmoke(false, L"lower-left fixed host/content region mismatch"); return;
    }
    next.x = screen_.width(); next.y = screen_.height();
    if (!place(next)) { finishSmoke(false, L"upper-right clipping failed"); return; }
    if (!stableHost() || !clippedRegion()) {
        finishSmoke(false, L"upper-right fixed host/content region mismatch"); return;
    }
    const auto originalImage = selected().image();
    const auto contentPose = selected().object;
    const auto contentIndex = selectionManager_.primaryIndex();
    // This accounting is for the smoke fixture's sole static root image,
    // without a presentation transform or extra image parts.
    if (sceneManager_.objects().size()!=1 || sceneManager_.graph().parent(selected().id) ||
        items_.dragActive() || sceneCache_.hoverBinding(selected().id) ||
        !presentation_.present(contentIndex) || presentation_.animating() ||
        presentation_.transformed(contentIndex) || presentation_.opacity(contentIndex)!=1.0f ||
        presentation_.held(contentIndex)) {
        finishSmoke(false, L"content accounting requires one static root image"); return;
    }
    const auto rasterPreparations=smokeStaticRasterPreparations(selected(),contentPose,screen_);
    if (!rasterPreparations) {
        finishSmoke(false, L"content accounting requires one static undecorated image part"); return;
    }
    const auto freshAssetUploadsPerLeg=1-*rasterPreparations;
    constexpr std::uint64_t expectedPixelWorkPerLeg=1;
    constexpr std::uint64_t expectedCompositionCommitsPerLeg=1;
    struct ContentMetrics {
        std::uint64_t submissions,bitmapCommands,compositionCommits;
    };
    const auto contentMetrics=[&] {
        return ContentMetrics{renderer_->submissions(),renderer_->bitmapDrawCalls(),renderer_->compositionCommits()};
    };
    const auto contentWorkMatches=[&](const ContentMetrics& before) {
        const auto after=contentMetrics();
        return after.submissions==before.submissions+expectedPixelWorkPerLeg &&
            after.bitmapCommands==before.bitmapCommands+expectedPixelWorkPerLeg &&
            after.compositionCommits==before.compositionCommits+expectedCompositionCommitsPerLeg;
    };
    const auto contentStateMatches=[&](const DecodedImage* image,std::uint64_t expectedSwapchains) {
        const auto resources=renderer_->resourceCounts();
        return selected().image().get()==image && selected().object==contentPose &&
            resources.imageAssets==1 && resources.swapchains==expectedSwapchains && resources.atlasPages==0 &&
            stableHost() && clippedRegion();
    };
    if (!contentStateMatches(originalImage.get(),1)) {
        finishSmoke(false, L"content accounting fixture resources/geometry mismatch"); return;
    }
    // A new source upload or a new scaled raster adds one DrawBitmap and one
    // submission. The visual update commits once.
    const auto beforeChanged=contentMetrics();
    auto changed = *originalImage;
    changed.pixels[0] ^= 0xff;
    changed.pixels[3] = 0xff;
    auto changedImage=std::make_shared<DecodedImage>(std::move(changed));
    const auto* changedIdentity=changedImage.get();
    sceneManager_.setVisualImage(selected().id,std::move(changedImage));
    if (!place(selected().object) ||
        !contentWorkMatches(beforeChanged) || !contentStateMatches(changedIdentity,freshAssetUploadsPerLeg) ||
        changedIdentity==originalImage.get() ||
        selected().image()->pixels[0]!=(originalImage->pixels[0]^0xff) || selected().image()->pixels[3]!=0xff) {
        finishSmoke(false, L"changed image upload/raster/commit accounting mismatch"); return;
    }
    // drawLayers retains only active image assets; collectImageFrames also drops
    // the inactive original raster variant. Keeping originalImage alive on the
    // CPU does not retain either GPU cache entry, so restore needs the same work.
    const auto beforeRestored=contentMetrics();
    sceneManager_.setVisualImage(selected().id,originalImage);
    if (!place(selected().object) ||
        !contentWorkMatches(beforeRestored) || !contentStateMatches(originalImage.get(),freshAssetUploadsPerLeg)) {
        finishSmoke(false, L"restored image upload/raster/commit accounting mismatch"); return;
    }
    contentRefreshVerified_ = true;
    sharedSceneVerified_ = verifySharedScene();
    if (!sharedSceneVerified_) { finishSmoke(false,L"shared scene/resources/input region check failed"); return; }
    DwmFlush();
    idleSubmissions_ = renderer_->submissions();
    smokeDeadline_ = GetTickCount64() + 8000;
    if (!SetTimer(controls_, smokeTimer, 200, nullptr))
        finishSmoke(false, L"smoke observation timer failed");
}

void Probe::finishSmoke(bool success, std::wstring detail) {
    if (closing_) return;
    exitCode_ = success ? 0 : 1;
    if (!smokeReport_.empty()) {
        std::ofstream out(std::filesystem::path(smokeReport_), std::ios::binary);
        out << "{\n  \"ok\": " << (success ? "true" : "false")
            << ",\n  \"detail\": " << jsonString(detail)
            << ",\n  \"renderer\": " << jsonString(renderer_ ? renderer_->description() : L"unavailable")
            << ",\n  \"dpi\": " << screen_.dpi
            << ",\n  \"widthDip\": " << screen_.width() << ",\n  \"heightDip\": " << screen_.height()
            << ",\n  \"imageWidth\": " << (selected().image() ? selected().image()->width : 0)
            << ",\n  \"imageHeight\": " << (selected().image() ? selected().image()->height : 0)
            << ",\n  \"submissions\": " << (renderer_ ? renderer_->submissions() : 0)
            << ",\n  \"edgeMoveChecks\": " << edgeMoveChecks_
            << ",\n  \"edgeMoveSubmissions\": " << edgeMoveSubmissions_
            << ",\n  \"contentRefreshVerified\": " << (contentRefreshVerified_ ? "true" : "false")
            << ",\n  \"sharedSceneVerified\": " << (sharedSceneVerified_ ? "true" : "false")
            << ",\n  \"decoderCacheVerified\": " << (decoderCacheVerified_ ? "true" : "false")
            << ",\n  \"bitmapDrawCalls\": " << (renderer_ ? renderer_->bitmapDrawCalls() : 0)
            << ",\n  \"compositionCommits\": " << (renderer_ ? renderer_->compositionCommits() : 0)
            << ",\n  \"telemetryTextFits\": " << (labelFits(telemetryLabel_) ? "true" : "false")
            << ",\n  \"detailTogglesVerified\": " << (detailTogglesVerified_ ? "true" : "false")
            << ",\n  \"measurementControlsVerified\": " << (measurementControlsVerified_ ? "true" : "false")
            << ",\n  \"instrumentationVerified\": " << (instrumentationVerified_ ? "true" : "false")
            << ",\n  \"isolatedDragVerified\": " << (isolatedDragVerified_ ? "true" : "false")
            << ",\n  \"externalMonitorPid\": " << (monitor_ ? monitor_->processId() : 0)
            << ",\n  \"isolatedSeconds\": " << (isolatedMeasurement_ ? isolatedMeasurement_->seconds : 0)
            << ",\n  \"telemetry\": {\"samples\":" << measurement_.samples
            << ",\"elapsedSeconds\":" << measurement_.elapsedSeconds
            << ",\"intervalSeconds\":" << measurement_.intervalSeconds
            << ",\"gpuDisabled\":" << (disableGpuMetrics_ ? "true" : "false") << ",\"cpuPercent\":";
        metricJson(out, measurement_.cpuPercent);
        out << ",\"ramWorkingSetMiB\":"; metricJson(out, measurement_.workingSetMiB);
        out << ",\"gpuPercent\":"; metricJson(out, measurement_.gpuPercent);
        out << ",\"gpuLocalMiB\":"; metricJson(out, measurement_.gpuLocalMiB);
        out << "},\n  \"physicalInputVerified\": false,\n  \"visualEquivalenceVerified\": false\n}\n";
        out.close();
        if (!out) exitCode_ = 1;
    }
    close();
}

bool Probe::handleStudioDecodeProbe(const std::shared_ptr<const DecodedImage>& image) {
    if (!smokeImage_.empty() && !decoderCacheVerified_) {
        if (!cacheProbeImage_) {
            cacheProbeImage_ = image;
            load(smokeImage_);
            return true;
        }
        decoderCacheVerified_ = cacheProbeImage_ == image;
        cacheProbeImage_.reset();
        if (!decoderCacheVerified_) { finishSmoke(false,L"same-file decode cache did not share image"); return true; }
    }
    return false;
}

LRESULT Probe::handleStudioSmokeTimer(WPARAM wp) {
    if (wp == smokeTimer && !smokeImage_.empty()) {
        if (smokeStage_ == 0 && measurement_.samples < 2 && GetTickCount64() < smokeDeadline_) return 0;
        if (smokeStage_ == 0) detailTogglesVerified_ = verifyDetailToggles();
        if (!measurementControlsVerified_ && !verifyMeasurementControls()) return 0;
        if (!isolatedDragVerified_ && !verifyIsolation()) return 0;
        KillTimer(controls_, smokeTimer);
        const auto label = text(telemetryLabel_);
        const bool metricsOk = measurement_.samples >= 2 &&
            measurement_.cpuPercent.validSamples >= 2 && measurement_.workingSetMiB.validSamples >= 2 &&
            measurement_.intervalSeconds >= 0.45 && measurement_.intervalSeconds < 2.0 &&
            (!disableGpuMetrics_ || (!measurement_.gpuPercent.current &&
             !measurement_.gpuPercent.average && !measurement_.gpuLocalMiB.current &&
             !measurement_.gpuLocalMiB.average &&
             label.find(L"GPU: --- (---)") != std::wstring::npos &&
             label.find(L"VRAM: --- (---)") != std::wstring::npos)) &&
            labelFits(telemetryLabel_) && detailTogglesVerified_ && measurementControlsVerified_ && instrumentationVerified_;
        finishSmoke(renderer_ && renderer_->submissions() == idleSubmissions_ && metricsOk,
                    metricsOk ? L"native GPU/WIC, clipping, scale, 500ms telemetry, retained idle image" :
                                L"telemetry cadence/CPU/RAM/fallback verification failed");
    }
    return 0;
}
