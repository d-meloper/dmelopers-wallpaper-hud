// The scene owns capture and the durable generation. The library worker owns
// the optional PNG files and never receives the scene or its rendering resources.
std::optional<Probe::DetailSceneThumbnail> Probe::captureDetailSceneThumbnail(ObjectId id) try {
    const auto& snapshot=sceneHistory_.acceptedSnapshot();
    if (!renderer_ || !snapshot || snapshot->header().sceneId!=workspaceSceneId_ ||
        snapshot->generation()!=workspaceGeneration_ || !liveDetailSceneRegistry().isContent(id) ||
        librarySceneBusy() || !stateReady_ || restoring_ || closing_ || closeRequested_ ||
        sceneHistory_.hasPreview() || sceneHistory_.previewRestoring() || sceneHistory_.previewApplying())
        return {};

    const auto& cache=detailSceneThumbnails_;
    if (cache.scene==workspaceSceneId_ && cache.epoch==workspaceEpoch_) {
        const auto inFlight=cache.submitted.find(id);
        const auto pending=cache.pending.find(id);
        const auto saved=cache.versions.find(id);
        if ((inFlight!=cache.submitted.end() && inFlight->second==workspaceGeneration_) ||
            (pending!=cache.pending.end() && pending->second.generation==workspaceGeneration_) ||
            (saved!=cache.versions.end() && saved->second==std::to_string(workspaceGeneration_))) return {};
    }
    return DetailSceneThumbnail{id,workspaceGeneration_,captureSceneThumbnail(id)};
} catch (...) { return {}; }

std::shared_ptr<ImageDetailsPreviewPixels> Probe::captureSceneThumbnail(std::optional<ObjectId> detail) try {
    if (!renderer_) return {};
    const auto& graph=sceneManager_.graph();
    const auto& objects=sceneManager_.objects();
    const auto& registry=liveDetailSceneRegistry();
    SceneLayoutSystem previewLayout;
    previewLayout.setDetailSceneDisplay({registry.root,registry.backdrop,detail.value_or(0)});
    const auto world=previewLayout.displayedWorld(objects,graph,screen_,OutlineStyle{}.width,detail.has_value());
    if (!world) return {};
    const auto& hierarchy=previewLayout.hierarchy(objects,graph);
    const auto slots=previewLayout.slotPresentation(objects,graph);
    auto first=std::size_t{0},end=hierarchy.traversal.size();
    if (detail) {
        const auto target=hierarchy.indices.at(*detail);
        first=hierarchy.start[target]+1; // The structural root does not paint.
        end=hierarchy.end[target];
    }
    std::vector<RenderItem> items;
    std::vector<Geometry> geometry;
    for (auto position=first;position<end;) {
        const auto index=hierarchy.traversal[position];
        const auto& object=objects[index];
        if (!object.object.active || (!detail && detailPaintTier(hierarchy,index)!=DetailPaintTier::Scene)) {
            position=hierarchy.end[index];
            continue;
        }
        ++position;
        const auto posed=world->find(object.id);
        if (posed==world->end() || (!detail && (!posed->second.active || sceneCache_.managedTooltipTarget(object.id))))
            continue;
        auto pose=posed->second;
        const auto order=scenePaintOrder(objects,hierarchy,*world,index);
        usePaintOrder(pose,*order.pose);
        const auto slot=activeItemSlot(objects,graph,hierarchy.indices,object.id);
        const auto itemScale=slot?slots->itemScale(*slot):1.0;
        pose.scale*=itemScale;
        const auto firstItem=items.size();
        RenderingSystem::composeObject(object,pose,pose,screen_,{},true,1.0f,items,geometry,
            itemScale,{},std::nullopt,false,nullptr,objectImageFit(object));
        for (auto j=firstItem;j<items.size();++j) {
            items[j].sortingLayer=pose.sortingLayer;
            items[j].loadOrder=pose.loadOrder;
            items[j].slotDepth=order.slotDepth;
        }
        geometry.clear();
    }

    std::stable_sort(items.begin(),items.end(),[](const RenderItem& a,const RenderItem& b) { return sortingLess(a,b); });
    std::vector<const RenderItem*> paint;
    for (const auto& item:items) if (item.opacity>0 && item.part<64) paint.push_back(&item);
    if (paint.empty()) return {};
    auto pixels=std::make_shared<ImageDetailsPreviewPixels>();
    if (renderer_->renderSceneThumbnail(paint,screen_.dpi,*pixels)!=S_OK) return {};
    return pixels;
} catch (...) { return {}; }

void Probe::refreshDetailSceneThumbnails() try {
    auto& cache=detailSceneThumbnails_;
    if (cache.scene!=workspaceSceneId_ || cache.epoch!=workspaceEpoch_) {
        cache={};
        cache.scene=workspaceSceneId_;
        cache.epoch=workspaceEpoch_;
    }
    if (!libraryService_ || !settingsScenePageOpen() || cache.scene.empty() || !stateReady_ || restoring_ || closing_) return;
    if (std::exchange(cache.retryCleanup,false)) {
        cache.reconciled.reset();
        flushDetailSceneThumbnails();
    }
    if (cache.indexReady || cache.requestedIndex || liveDetailSceneRegistry().contents.empty()) return;
    auto request=profile_detail::token();
    if (libraryService_->submit({{"action","detailScene.thumbnailIndex"},{"requestId",request},
        {"sceneId",cache.scene},{"targetEpoch",stateWireUnsigned(cache.epoch)}})) cache.requestedIndex=std::move(request);
} catch (...) {}

void Probe::queueDetailSceneThumbnail(DetailSceneThumbnail thumbnail) try {
    if (!thumbnail.pixels) return;
    refreshDetailSceneThumbnails();
    auto& cache=detailSceneThumbnails_;
    const auto id=thumbnail.id;
    const auto generation=thumbnail.generation;
    const auto saved=cache.versions.find(id);
    const auto sent=cache.submitted.find(id);
    if ((saved!=cache.versions.end() && saved->second==std::to_string(generation)) ||
        (sent!=cache.submitted.end() && sent->second>=generation)) return;
    if (const auto old=cache.pending.find(id);old!=cache.pending.end() && old->second.generation>=generation) return;
    if (cache.pending.size()<64 || cache.pending.contains(id)) cache.pending.insert_or_assign(id,std::move(thumbnail));
    flushDetailSceneThumbnails();
} catch (...) {}

void Probe::flushDetailSceneThumbnails() try {
    auto& cache=detailSceneThumbnails_;
    if (!libraryService_ || cache.scene!=workspaceSceneId_ || cache.epoch!=workspaceEpoch_) {
        cache={};
        return;
    }
    const auto& durable=sceneHistory_.durableSnapshot();
    if (!durable || durable->header().sceneId!=cache.scene || closing_ ||
        (cache.pending.empty() && cache.submitted.empty() && cache.versions.empty())) return;
    if (cache.pending.empty() && cache.reconciled.lock()==durable) return;
    const auto registry=detail_scene::readRegistry(durable->metadataRoot());
    const auto command=[&](const char* action,ObjectId id) {
        return nlohmann::json{{"action",action},{"sceneId",cache.scene},
            {"targetEpoch",stateWireUnsigned(cache.epoch)},{"id",stateWireUnsigned(id)}};
    };
    if (!cache.retryCleanup && cache.reconciled.lock()!=durable) {
        // Drop files only after deletion is durable, including deletion by a
        // scene edit outside Settings. Only a successful terminal result retires the version.
        cache.reconciled=durable;
        for (const auto& [id,request]:cache.deleting)
            if (registry.isContent(id)) libraryService_->cancel(request);
        std::set<ObjectId> removed;
        for (const auto& [id,_]:cache.versions) if (!registry.isContent(id)) removed.insert(id);
        for (const auto& [id,_]:cache.submitted) if (!registry.isContent(id)) removed.insert(id);
        for (const auto id:removed) {
            if (cache.deleting.contains(id)) continue;
            auto request=profile_detail::token();
            auto remove=command("detailScene.thumbnailDelete",id);
            remove["requestId"]=request;
            if (!libraryService_->submit(std::move(remove))) {
                cache.retryCleanup=true;
                break;
            }
            cache.deleting.emplace(id,std::move(request));
        }
    }

    for (auto it=cache.pending.begin();it!=cache.pending.end();) {
        const auto& thumbnail=it->second;
        if (durable->generation()<thumbnail.generation) {
            if (sceneHistory_.acceptedGeneration()<thumbnail.generation) it=cache.pending.erase(it);
            else ++it;
            continue;
        }
        if (!registry.isContent(thumbnail.id)) {
            it=cache.pending.erase(it);
            continue;
        }
        if (cache.submitted.contains(thumbnail.id) || cache.deleting.contains(thumbnail.id)) { ++it; continue; }
        auto write=command("detailScene.thumbnailWrite",thumbnail.id);
        write["thumbnailVersion"]=std::to_string(thumbnail.generation);
        if (!libraryService_->submit(std::move(write),{},{},{},{},{},thumbnail.pixels)) return;
        cache.submitted.insert_or_assign(thumbnail.id,thumbnail.generation);
        it=cache.pending.erase(it);
    }
} catch (...) {}

void Probe::detailSceneThumbnailCommand(const nlohmann::json& command) {
    if (!settingsWindow_ || !validRequestIdentity(command.at("requestId").get_ref<const std::string&>())) return;
    const auto response=[&](const char* status) {
        settingsWindow_->postThumbnail({{"kind","detailSceneThumbnail"},{"requestId",command.at("requestId")},
            {"sceneId",command.at("sceneId")},{"targetEpoch",command.at("targetEpoch")},{"id",command.at("id")},
            {"thumbnailVersion",command.at("thumbnailVersion")},{"source",""},{"status",status}});
    };
    try {
        auto& cache=detailSceneThumbnails_;
        const auto id=stateUnsigned(command.at("id"));
        const auto version=cache.versions.find(id);
        if (libraryService_ && settingsScenePageOpen() && command.at("sceneId")==cache.scene &&
            cache.scene==workspaceSceneId_ && cache.epoch==workspaceEpoch_ &&
            stateUnsigned(command.at("targetEpoch"))==cache.epoch && liveDetailSceneRegistry().isContent(id)) {
            if (version==cache.versions.end()) {
                if (!cache.indexReady || stateDirty_ || command.at("thumbnailVersion")!=std::to_string(workspaceGeneration_)) {
                    response("canceled"); return;
                }
                if (cache.pending.contains(id) || cache.submitted.contains(id)) { response("canceled"); return; }
                auto captured=captureDetailSceneThumbnail(id);
                if (!captured || !captured->pixels) { response(captured?"unavailable":"canceled"); return; }
                queueDetailSceneThumbnail(std::move(*captured));
                response("canceled"); return;
            }
            if (command.at("thumbnailVersion")!=version->second) { response("canceled"); return; }
            const auto& request=command.at("requestId").get_ref<const std::string&>();
            if (cache.reading) {
                // A repeated request ID still belongs to the original operation.
                if (cache.reading!=request) response("failed");
                return;
            }
            // Copy only the fields owned by the preview transport.
            if (libraryService_->submit({{"action","detailScene.thumbnail"},{"requestId",request},{"sceneId",cache.scene},
                {"targetEpoch",stateWireUnsigned(cache.epoch)},{"id",stateWireUnsigned(id)},
                {"thumbnailVersion",version->second}})) {
                cache.reading=request;
                return;
            }
            response("failed");
            return;
        }
    } catch (...) { response("failed"); return; }
    response("canceled");
}

bool Probe::receiveDetailSceneThumbnail(const LibraryWorkResult& result) {
    const auto& command=result.command;
    const auto action=command.value("action",std::string{});
    if (!detail_scene_thumbnail::job(action)) return false;
    if (!result.terminal) return true;
    auto& cache=detailSceneThumbnails_;
    const auto current=command.at("sceneId")==cache.scene && cache.scene==workspaceSceneId_ &&
        cache.epoch==workspaceEpoch_ && stateUnsigned(command.at("targetEpoch"))==cache.epoch;

    if (action=="detailScene.thumbnail") {
        if (cache.reading!=result.requestId) return true;
        cache.reading.reset();
        std::string source;
        auto status=result.result.status;
        if (current && settingsScenePageOpen()) {
            const auto id=stateUnsigned(command.at("id"));
            const auto version=cache.versions.find(id);
            if (liveDetailSceneRegistry().isContent(id) && version!=cache.versions.end() &&
                command.at("thumbnailVersion")==version->second) {
                if (SUCCEEDED(result.result.code) && result.model.is_object()) {
                    source=result.model.value("source",std::string{});
                    if (source.empty()) {
                        cache.versions.erase(version);
                        status="canceled";
                        queueSceneSettingsRefresh(true);
                    }
                }
            } else status="canceled";
        } else status="canceled";
        if (settingsWindow_) settingsWindow_->postThumbnail({{"kind","detailSceneThumbnail"},{"requestId",result.requestId},
            {"sceneId",command.at("sceneId")},{"targetEpoch",command.at("targetEpoch")},{"id",command.at("id")},
            {"thumbnailVersion",command.at("thumbnailVersion")},{"source",std::move(source)},{"status",std::move(status)}});
        return true;
    }
    if (!current) return true;
    if (action=="detailScene.thumbnailIndex") {
        if (cache.requestedIndex!=result.requestId) return true;
        if (FAILED(result.result.code)) {
            cache.requestedIndex.reset();
            return true;
        }
        cache.requestedIndex.reset();
        cache.indexReady=true;
        const auto& versions=result.model.at("versions");
        for (const auto& [key,version]:versions.items())
            cache.versions.try_emplace(stateUnsigned(nlohmann::json(key)),version.get<std::string>());
        cache.reconciled.reset();
        if (settingsScenePageOpen()) queueSceneSettingsRefresh(true);
    } else if (action=="detailScene.thumbnailDelete") {
        const auto id=stateUnsigned(command.at("id"));
        const auto submitted=cache.deleting.find(id);
        if (submitted==cache.deleting.end() || submitted->second!=result.requestId) return true;
        cache.deleting.erase(submitted);
        if (SUCCEEDED(result.result.code)) {
            cache.versions.erase(id);
            if (settingsScenePageOpen() && liveDetailSceneRegistry().isContent(id)) queueSceneSettingsRefresh(true);
        } else cache.retryCleanup=true;
    } else if (action=="detailScene.thumbnailWrite") {
        const auto id=stateUnsigned(command.at("id"));
        const auto version=command.at("thumbnailVersion").get<std::string>();
        const auto outstanding=cache.submitted.find(id);
        if (outstanding==cache.submitted.end() || std::to_string(outstanding->second)!=version) return true;
        cache.submitted.erase(outstanding);
        if (SUCCEEDED(result.result.code)) {
            cache.versions.insert_or_assign(id,version);
            cache.reconciled.reset();
            if (settingsScenePageOpen()) queueSceneSettingsRefresh(true);
        }
    }
    return true;
}
