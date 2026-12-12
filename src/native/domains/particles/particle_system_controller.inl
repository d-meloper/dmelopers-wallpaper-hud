// ParticleSystem implementation, included after the native host declaration.
namespace {
// Lazy cache ceilings, not reservations or startup allocations.
constexpr std::size_t particleImageBudget=128u*1024u*1024u;
constexpr std::size_t particleClipBudget=512u*1024u*1024u;
constexpr std::size_t particleClipSetBudget=ParticleClipSet::memoryLimit;
constexpr std::size_t particleClipEntryLimit=128;
constexpr std::size_t detailOpenWarmupParticleLimit=128;
constexpr std::size_t detailOpenWarmupClipBudget=1024u*1024u;

bool admittedParticleImage(const std::shared_ptr<const DecodedImage>& image) {
    return image && image->width && image->height && image->width<=512 && image->height<=512 &&
        image->atlas.empty() && !image->animated() &&
        std::uint64_t(image->stride)>=std::uint64_t(image->width)*4 &&
        std::uint64_t(image->pixels.size())>=std::uint64_t(image->stride)*image->height &&
        image->decodedBytes()<=particleImageBudget;
}

bool particleImageFits(const auto& images,const std::wstring& path,
    const std::shared_ptr<const DecodedImage>& image,const std::shared_ptr<const DecodedImage>& active) {
    if (!admittedParticleImage(image)) return false;
    std::size_t bytes{};
    bool activeCounted=false;
    for (const auto& [cachedPath,cached]:images) {
        if (cachedPath==path || !cached || !*cached) continue;
        bytes+=(*cached)->decodedBytes();
        activeCounted=activeCounted || cached->get()==active.get();
    }
    if (active && !activeCounted) bytes+=active->decodedBytes();
    return bytes<=particleImageBudget && image->decodedBytes()<=particleImageBudget-bytes;
}

bool particleEmitterHasEffect(const ParticleEmitterComponent& config) noexcept {
    return config.valid() && config.count && config.lifeMaxMs && config.sizeMaxDip>0 && !config.imagePath.empty();
}

std::optional<ParticleClipRequest> particleClipRequest(const ParticleEmitterComponent& config,
    const PixelRect& bounds,double dpi,const std::shared_ptr<const DecodedImage>& image,
    const ParticleClipTuning& tuning={}) {
    const auto width=std::int64_t(bounds.right)-bounds.left;
    const auto height=std::int64_t(bounds.bottom)-bounds.top;
    if (!particleEmitterHasEffect(config) || !admittedParticleImage(image) || width<=0 || height<=0 ||
        width>65536 || height>65536 || !std::isfinite(dpi) || dpi<=0 || dpi>9600) return {};
    ParticleClipRequest request;
    request.config=config;request.width=static_cast<std::uint32_t>(width);
    request.height=static_cast<std::uint32_t>(height);request.dpi=dpi;request.image=image;request.tuning=tuning;
    request.key=particleClipKey(config,request.width,request.height,dpi,
        image->storagePath.empty()?config.imagePath:image->storagePath,tuning);
    if (request.key.empty()) return {};
    return request;
}
}

void ParticleSystem::registerScene(Probe& host) {
    std::map<std::string,std::shared_ptr<const AssetParticleDefinition>> next;
    for (const auto& value:host.sceneManager_.particleDefinitions()) {
        const auto key=particleDefinitionKey(value);
        const auto found=definitions_.find(key);
        next.emplace(key,found!=definitions_.end() && *found->second==value?
            found->second:std::make_shared<const AssetParticleDefinition>(value));
    }
    definitions_.swap(next);resolved_.clear();clickBindings_.clear();detailOpenBindings_.clear();
    for (const auto& binding:host.sceneManager_.eventBindings()) {
        if (binding.event==PlaybackEvent::Click) clickBindings_.insert(binding.objectId);
        if (binding.event==PlaybackEvent::DetailSceneOpen) detailOpenBindings_.insert(binding.objectId);
    }
    // A Studio preview can replace the runtime metadata before it is accepted.
    const auto& encoded=host.workspaceLibraryMetadata_;
    if (scopeMetadata_!=encoded) {
        scopes_.clear();
        std::string{}.swap(scopeMetadata_);
    }
    std::optional<nlohmann::json> metadata;
    std::size_t emitterCount=0,cachedEmitters=0;
    for (const auto& object:host.sceneManager_.objects()) {
        if (!object.basic.particlePlayback || !object.componentEnabled(ComponentType::ParticlePlayback)) continue;
        ++emitterCount;
        try {
            auto scoped=scopes_.find(object.id);
            if (scoped==scopes_.end()) {
                if (!metadata && !encoded.empty()) {
                    auto parsed=nlohmann::json::parse(encoded);
                    if (!parsed.is_object()) throw E_INVALIDARG;
                    metadata=std::move(parsed);
                }
                auto scope=metadata?assetParticleContextFromMetadata(*metadata,object.id):AssetParticleScope{};
                if (scopeMetadata_.empty()) scopeMetadata_=encoded;
                scoped=scopes_.emplace(object.id,std::move(scope)).first;
            }
            ++cachedEmitters;
            const auto& scope=scoped->second;
            const auto key=scope.assetId+"/"+scope.revisionHash+"/"+object.basic.particlePlayback->particleId;
            if (const auto found=definitions_.find(key);found!=definitions_.end()) resolved_.emplace(object.id,found->second);
        } catch (...) {} // Missing context becomes an internal warning only when called.
    }
    if (!emitterCount) {
        scopes_.clear();
        std::string{}.swap(scopeMetadata_);
    } else if (scopes_.size()>cachedEmitters) {
        std::erase_if(scopes_,[&](const auto& entry) {
            const auto* object=host.sceneManager_.find(entry.first);
            return !object || !object->basic.particlePlayback || !object->componentEnabled(ComponentType::ParticlePlayback);
        });
    }
}

void ParticleSystem::reset(Probe& host) {
    stop(host,false);
    cancelPendingPreparation(host);
    particleImages_.clear();particleClips_.clear();particleClipAttempts_.clear();particleClipPriority_.clear();
    particleClipLiveKeys_.clear();particleClipProtectedKey_.clear();particleClipKeysPublished_=false;
    definitions_.clear();resolved_.clear();clickBindings_.clear();detailOpenBindings_.clear();
    detailOpenWarmup_.reset();oversizedDetailOpenClip_.clear();
    scopes_.clear();std::string{}.swap(scopeMetadata_);
    registeredScene_=host.workspaceSceneId_;registeredEpoch_=host.workspaceEpoch_;
}

void ParticleSystem::synchronize(Probe& host) {
    if (host.closing_ || !host.desktopPlayback_.anyRunning(host.screen_)) return;
    try {
        registerScene(host);
        const auto world=host.worldTransforms();
        if (!world) return;
        const auto& durable=host.sceneHistory_.durableSnapshot();
        const bool currentIsDurable=durable && durable->header().sceneId==host.workspaceSceneId_ &&
            durable->generation()==host.workspaceGeneration_;
        const bool awaitingCommit=host.libraryRollback_ &&
            (host.workspaceSceneId_!=host.libraryRollback_->sceneId || host.workspaceGeneration_!=host.libraryRollback_->generation);
        const bool sceneUnconfirmed=awaitingCommit || (!host.stateWritable_ && !currentIsDurable);
        const bool canPrepare=host.sceneEffects().particles && !sceneUnconfirmed && !host.loading_ &&
            !host.restoring_ && !host.loadingAirEmptyRequest_;
        const auto* preparedImages=canPrepare && !loadingParticleImageRequest_ &&
            sameScene(host.workspaceSceneId_,host.workspaceEpoch_) && currentIsDurable?
            &host.sceneHistory_.durableImages():nullptr;
        const auto objects=host.sceneManager_.objects();
        const auto& graph=host.sceneManager_.graph();
        const auto& hierarchy=host.sceneCache_.hierarchy(objects,graph);
        const auto detailSuppressed=[&](ObjectId id) {
            if (hierarchy.detailRoot==SceneHierarchy::none) return false;
            const auto index=hierarchy.indices.find(id);
            return index!=hierarchy.indices.end() && host.sceneCache_.detailSceneSuppressed(index->second);
        };
        const auto pendingDetailPose=pendingPlay_ && pendingPlay_->opening?
            host.detailOpenPlaybackPose(pendingPlay_->objectId,*pendingPlay_->opening,*world,ComponentType::ParticlePlayback):nullptr;
        if (pendingPlay_ && (pendingPlay_->opening?!pendingDetailPose:detailSuppressed(pendingPlay_->objectId))) {
            pendingPlay_.reset();
            particleClipPriority_.clear();
        }

        // Prepare one opening effect even before the first visit. Prefer the
        // current opening effect, then retain that choice when the detail closes.
        std::optional<ObjectId> firstOpening,currentOpening,previousOpening;
        for (auto id:detailOpenBindings_) {
            const auto particle=definition(id);
            const auto index=hierarchy.indices.find(id);
            if (!particle || !particleEmitterHasEffect(particle->config) ||
                particle->config.count>detailOpenWarmupParticleLimit || index==hierarchy.indices.end() ||
                detailPaintTier(hierarchy,index->second)!=DetailPaintTier::Content) continue;
            bool enabled=true;
            for (auto at=index->second;at!=SceneHierarchy::none;at=hierarchy.parents[at]) {
                if (at==hierarchy.detailRoot || hierarchy.parents[at]==hierarchy.detailRoot) continue;
                if (!objects[at].object.active || host.sceneCache_.managedTooltipTarget(objects[at].id)) {
                    enabled=false;break;
                }
            }
            if (!enabled) continue;
            if (!firstOpening) firstOpening=id;
            if (detailOpenWarmup_==id) previousOpening=id;
            if (!detailSuppressed(id)) {currentOpening=id;break;}
        }
        detailOpenWarmup_=currentOpening?currentOpening:previousOpening;
        if (!detailOpenWarmup_) detailOpenWarmup_=firstOpening;

        std::set<std::wstring> paths;
        const auto rememberImage=[&](const std::wstring& path) {
            const bool inserted=paths.insert(path).second;
            if (inserted && preparedImages && !particleImages_.contains(path)) {
                const auto prepared=preparedImages->find(path);
                if (prepared!=preparedImages->end() && prepared->second && prepared->second->storageLease &&
                    prepared->second->storagePath==path &&
                    particleImageFits(particleImages_,path,prepared->second,particleEffectImage_))
                    particleImages_.emplace(path,prepared->second);
            }
            return inserted;
        };
        std::map<std::string,ParticleClipRequest> desired;
        const std::string* warmupOnlyKey=nullptr;
        const std::wstring* requestedImage=nullptr;
        std::string requestedClip;
        const auto addClip=[&](const ParticleEmitterComponent& config,const Object& pose,bool warmup,bool requested=false) {
            const auto image=particleImages_.find(config.imagePath);
            if (image==particleImages_.end()) {
                if (requested) requestedImage=&config.imagePath;
                return;
            }
            if (!image->second || !*image->second) return;
            const auto* monitor=host.screen_.monitor(pose.monitorId);
            auto request=particleClipRequest(config,monitor?monitor->pixels:host.screen_.pixels,
                monitor?monitor->dpi:host.screen_.dpi,*image->second,config.tuning);
            if (!request) return;
            if (requested) requestedClip=request->key;
            if (desired.contains(request->key)) return;
            if (warmup) {
                const auto cached=particleClips_.find(request->key);
                if (cached!=particleClips_.end() && cached->second.clips->bytes()>detailOpenWarmupClipBudget)
                    oversizedDetailOpenClip_=request->key;
                if (oversizedDetailOpenClip_==request->key) return;
            }
            const auto inserted=desired.try_emplace(request->key,std::move(*request)).first;
            if (warmup) warmupOnlyKey=&inserted->first;
        };
        for (const auto& [id,definition]:resolved_) {
            const auto& config=definition->config;
            if (!particleEmitterHasEffect(config) || detailSuppressed(id)) continue;
            const auto pose=world->find(id);
            if (pose!=world->end() && host.desktopPlayback_.mode(pose->second.monitorId)==FullscreenPlayback::Stop) continue;
            rememberImage(config.imagePath);
            if (pose!=world->end() && pose->second.active)
                addClip(config,pose->second,false,pendingPlay_ && !pendingPlay_->opening && pendingPlay_->objectId==id &&
                    host.desktopPlayback_.mode(pose->second.monitorId)==FullscreenPlayback::Continue);
        }
        if (pendingDetailPose && pendingPlay_ &&
            host.desktopPlayback_.mode(pendingDetailPose->monitorId)==FullscreenPlayback::Continue) {
            if (const auto effect=definition(pendingPlay_->objectId)) {
                const auto& config=effect->config;
                rememberImage(config.imagePath);
                addClip(config,*pendingDetailPose,false,true);
            }
        }
        const std::wstring* warmupOnlyImage=nullptr;
        if (!host.desktopPlayback_.stopping() && detailOpenWarmup_ && detailSuppressed(*detailOpenWarmup_)) {
            const auto& config=resolved_.at(*detailOpenWarmup_)->config;
            if (rememberImage(config.imagePath)) warmupOnlyImage=&config.imagePath;
            const auto image=particleImages_.find(config.imagePath);
            if (image!=particleImages_.end() && image->second && *image->second) {
                // Only the selected emitter's inactive parent chain is needed
                // to predict the same monitor key that open-playback will use.
                const std::array ids{*detailOpenWarmup_};
                const auto openingWorld=host.sceneCache_.worldForNodes(objects,graph,ids);
                if (openingWorld && openingWorld->contains(ids.front()))
                    addClip(config,openingWorld->at(ids.front()),true);
            }
        }
        std::erase_if(particleImages_,[&](const auto& entry) { return !paths.contains(entry.first); });
        std::erase_if(particleClips_,[&](const auto& entry) {
            return !desired.contains(entry.first) && entry.second.clips!=particleEffectClips_;
        });
        if (!particleEffect_.active() && host.renderer_) {
            const auto* pooledImage=host.renderer_->particleEffectImage();
            if (pooledImage && std::none_of(particleImages_.begin(),particleImages_.end(),[&](const auto& entry) {
                return (!warmupOnlyImage || entry.first!=*warmupOnlyImage) &&
                    entry.second && *entry.second && entry.second->get()==pooledImage;
            })) host.renderer_->releaseParticleEffect(false);
        }
        // Publish a complete reference snapshot, including an old clip still
        // playing. Unknown images during restore/preparation must not erase a
        // valid disk cache before their canonical image identity is available.
        const bool complete=!host.loading_ && !host.restoring_ &&
            std::all_of(paths.begin(),paths.end(),[&](const auto& path) { return particleImages_.contains(path); });
        if (complete && !sceneUnconfirmed && host.loader_ && !host.desktopPlayback_.restricted()) {
            std::vector<std::string> keys;
            keys.reserve(desired.size()+1);
            for (const auto& [key,request]:desired) keys.push_back(key);
            if (particleEffectClips_) keys.push_back(particleEffectClips_->key);
            std::sort(keys.begin(),keys.end());
            keys.erase(std::unique(keys.begin(),keys.end()),keys.end());
            const auto protectedKey=particleEffectClips_?particleEffectClips_->key:std::string{};
            if (!particleClipKeysPublished_ || keys!=particleClipLiveKeys_ ||
                protectedKey!=particleClipProtectedKey_) {
                std::vector<std::string> protectedKeys;
                if (!protectedKey.empty()) protectedKeys.push_back(protectedKey);
                host.loader_->collectParticleClips(keys,std::move(protectedKeys));
                particleClipLiveKeys_=std::move(keys);particleClipProtectedKey_=protectedKey;
                particleClipKeysPublished_=true;
            }
        }
        particleMaintenanceDirty_=false;
        std::erase_if(particleClipAttempts_,[&](const auto& key) { return !desired.contains(key); });
        particleClipPriority_=std::move(requestedClip);
        // Eviction does not cause a preparation loop when a scene has more
        // emitters than fit in RAM. A click can request a cold set asynchronously.
        if (loadingParticleImageRequest_ && loadingParticleImageRequest_->generation!=host.generation_) {
            particleClipAttempts_.erase(loadingParticleImageRequest_->clipKey);
            loadingParticleImageRequest_.reset();
        }
        if (loadingParticleImageRequest_ &&
            (!paths.contains(loadingParticleImageRequest_->path) ||
             (!loadingParticleImageRequest_->clipKey.empty() && !desired.contains(loadingParticleImageRequest_->clipKey)))) {
            cancelPendingPreparation(host);
        }
        // A prepared library scene can refer to files still owned by its transaction.
        if (!canPrepare || loadingParticleImageRequest_ || !host.loader_) return;
        // Only an eligible play request can move ahead of background preparation.
        const auto needsClip=[&](const std::string& key) {
            return !particleClips_.contains(key) && !particleClipAttempts_.contains(key);
        };
        auto next=desired.end();
        if (!particleClipPriority_.empty() && needsClip(particleClipPriority_))
            next=desired.find(particleClipPriority_);
        auto missing=requestedImage?paths.find(*requestedImage):std::find_if(paths.begin(),paths.end(),[&](const auto& path) {
            return (!warmupOnlyImage || path!=*warmupOnlyImage) && !particleImages_.contains(path);
        });
        if (missing==paths.end() && warmupOnlyImage && !particleImages_.contains(*warmupOnlyImage))
            missing=paths.find(*warmupOnlyImage);
        if (missing!=paths.end() && next==desired.end()) {
            const auto requestGeneration=++host.generation_;
            loadingParticleImageRequest_=ParticleImageRequest{*missing,requestGeneration,{}};
            try { host.loader_->request(requestGeneration,*missing); }
            catch (...) {
                loadingParticleImageRequest_.reset();
                particleImages_.insert_or_assign(*missing,std::nullopt);
            }
            return;
        }
        if (next==desired.end()) next=std::find_if(desired.begin(),desired.end(),[&](const auto& entry) {
            return (!warmupOnlyKey || entry.first!=*warmupOnlyKey) && needsClip(entry.first);
        });
        if (next==desired.end() && warmupOnlyKey && needsClip(*warmupOnlyKey))
            next=desired.find(*warmupOnlyKey);
        if (next==desired.end()) return;
        particleClipAttempts_.insert(next->first);
        auto request=std::move(next->second);
        if (particleEffectClips_) request.protectedKeys.push_back(particleEffectClips_->key);
        // Reserve the worker's largest admitted result before scheduling it.
        // Active data is counted once and is never evicted to make room.
        const auto retainedBytes=[&] {
            std::size_t bytes{};
            bool activeCounted=false;
            for (const auto& [key,entry]:particleClips_) {
                bytes+=entry.clips->bytes();
                activeCounted=activeCounted || entry.clips==particleEffectClips_;
            }
            if (particleEffectClips_ && !activeCounted) bytes+=particleEffectClips_->bytes();
            return bytes;
        };
        while (retainedBytes()>particleClipBudget-particleClipSetBudget) {
            auto oldest=particleClips_.end();
            for (auto it=particleClips_.begin();it!=particleClips_.end();++it)
                if (it->second.clips!=particleEffectClips_ &&
                    (oldest==particleClips_.end() || it->second.used<oldest->second.used)) oldest=it;
            if (oldest==particleClips_.end()) return;
            particleClips_.erase(oldest);
        }
        const auto requestGeneration=++host.generation_;
        loadingParticleImageRequest_=ParticleImageRequest{request.config.imagePath,requestGeneration,request.key};
        try { host.loader_->requestParticleClips(requestGeneration,std::move(request)); }
        catch (...) { loadingParticleImageRequest_.reset(); }
    } catch (...) {
        // Decorative preparation never prevents an ordinary scene operation.
    }
}

bool ParticleSystem::receive(Probe& host,const ImageResult& result) {
    if (!loadingParticleImageRequest_ || result.generation!=loadingParticleImageRequest_->generation) return false;
    auto request=std::move(*loadingParticleImageRequest_);
    loadingParticleImageRequest_.reset();
    if (host.closing_ || !host.sceneEffects().particles || result.generation!=host.generation_) return true;
    try {
        if (!request.clipKey.empty()) {
            const auto& clips=result.particleClips;
            if (clips && clips->key==request.clipKey && clips->bytes()<=particleClipSetBudget) {
                auto retainedBytes=[&] {
                    std::size_t bytes{};
                    bool activeCounted=false;
                    for (const auto& [key,entry]:particleClips_) {
                        bytes+=entry.clips->bytes();
                        activeCounted=activeCounted || entry.clips==particleEffectClips_;
                    }
                    if (particleEffectClips_ && !activeCounted) bytes+=particleEffectClips_->bytes();
                    return bytes;
                };
                while (retainedBytes()>particleClipBudget-clips->bytes() ||
                    particleClips_.size()>=particleClipEntryLimit) {
                    auto oldest=particleClips_.end();
                    for (auto it=particleClips_.begin();it!=particleClips_.end();++it)
                        if (it->second.clips!=particleEffectClips_ &&
                            (oldest==particleClips_.end() || it->second.used<oldest->second.used)) oldest=it;
                    if (oldest==particleClips_.end()) break;
                    particleClips_.erase(oldest);
                }
                if (retainedBytes()<=particleClipBudget-clips->bytes())
                    particleClips_.insert_or_assign(request.clipKey,ParticleClipEntry{clips,++particleClipUse_,{}});
            }
        } else {
            auto image=result.image;
            if (!admittedParticleImage(image)) {
                image=missingResourceImage();
                try { HUD_LOG_EVENT(LogLevel::Warn,"particle","missing_image_fallback",{{"sceneId",host.workspaceSceneId_},
                    {"path",profile_detail::utf8(request.path)},{"message",profile_detail::utf8(result.error)}}); } catch (...) {}
                host.status(L"파티클 이미지를 대체 표시했습니다. 해당 경로와 설정은 보존했습니다.");
            }
            const bool admitted=particleImageFits(particleImages_,request.path,image,particleEffectImage_);
            particleImages_.insert_or_assign(request.path,admitted?
                std::optional<std::shared_ptr<const DecodedImage>>(std::move(image)):std::nullopt);
        }
    } catch (...) {
        if (request.clipKey.empty())
            try { particleImages_.insert_or_assign(request.path,std::nullopt); } catch (...) {}
    }
    const auto failPendingPlay=[&] {
        if (const auto pending=std::exchange(pendingPlay_,std::nullopt)) try {
            HUD_LOG_EVENT(LogLevel::Warn,"particle","particle_prepare_failed",{{"objectId",pending->objectId}});
        } catch (...) {}
    };
    if (!request.clipKey.empty() && request.clipKey==particleClipPriority_ &&
        !particleClips_.contains(request.clipKey)) {
        // End this play intent on its terminal worker result. A later input may retry.
        particleClipPriority_.clear();
        failPendingPlay();
    }
    try { host.synchronizeScene(); } catch (...) {}
    // synchronizeScene may already have queued an unrelated image or clip.
    if (pendingPlay_ && (!loadingParticleImageRequest_ || particleClips_.contains(particleClipPriority_))) {
        const auto pending=*pendingPlay_;pendingPlay_.reset();play(host,pending.objectId,pending.opening);
        if (pendingPlay_ && !loadingParticleImageRequest_) failPendingPlay();
    }
    return true;
}

void ParticleSystem::cancelDetailOpenPlayback(Probe& host) {
    if (playingDetailOpen_) {
        stop(host,true);
        return;
    }
    if (!pendingPlay_ || !pendingPlay_->opening) return;
    pendingPlay_.reset();
    particleClipPriority_.clear();
}

void ParticleSystem::play(Probe& host,ObjectId id,std::optional<DetailOpenPlayback> opening) {
    if (!host.sceneEffects().particles || host.closing_ || host.restoring_ || host.closeRequested_ ||
        host.isolationEnabled_ || host.uiFrozen_) return;
    try {
        const auto* object=host.sceneManager_.find(id);
        auto registered=definition(id);
        if (!registered && object && object->basic.particlePlayback) { registerScene(host);registered=definition(id); }
        if (object && object->basic.particlePlayback && !object->componentEnabled(ComponentType::ParticlePlayback)) return;
        if (!object || !object->basic.particlePlayback || !registered) {
            try { HUD_LOG_EVENT(LogLevel::Warn,"particle","particle_target_missing",{{"objectId",id},
                {"particleId",object && object->basic.particlePlayback?object->basic.particlePlayback->particleId:std::string{}}}); } catch (...) {}
            return;
        }
        const auto& config=registered->config;
        if (!config.valid()) return;
        const auto world=host.worldTransforms();
        if (!world) return;
        const auto local=world->find(id);
        const auto* playbackPose=opening?host.detailOpenPlaybackPose(id,*opening,*world,ComponentType::ParticlePlayback):
            (local!=world->end() && local->second.active?&local->second:nullptr);
        if (!playbackPose) return;
        const auto& pose=*playbackPose;
        const auto* monitor=host.screen_.monitor(pose.monitorId);
        if (host.desktopPlayback_.mode(monitor?monitor->id:pose.monitorId)!=FullscreenPlayback::Continue) return;
        pendingPlay_.reset();
        particleClipPriority_.clear();
        // A new emitter input replaces the current session and its end deadline.
        if (particleEffect_.active()) stop(host,true);
        if (!particleEmitterHasEffect(config)) return;
        const auto cached=particleImages_.find(config.imagePath);
        if (cached==particleImages_.end()) { pendingPlay_=PlayRequest{id,opening};synchronize(host);return; }
        if (!cached->second || !*cached->second) return;
        const auto bounds=monitor?monitor->pixels:host.screen_.pixels;
        auto request=particleClipRequest(config,bounds,monitor?monitor->dpi:host.screen_.dpi,*cached->second,config.tuning);
        if (!request) return;
        const auto ready=particleClips_.find(request->key);
        if (ready==particleClips_.end()) {
            pendingPlay_=PlayRequest{id,opening};
            particleClipPriority_=request->key;
            if (!loadingParticleImageRequest_ || loadingParticleImageRequest_->clipKey!=request->key)
                particleClipAttempts_.erase(request->key);
            synchronize(host);
            return;
        }
        const auto surface=sceneSurface(pose);
        const auto& hierarchy=host.sceneCache_.hierarchy(host.sceneManager_.objects(),host.sceneManager_.graph());
        const auto detailTier=opening?DetailPaintTier::Content:detailPaintTier(hierarchy,hierarchy.indices.at(id));
        if (!host.ensureHost(surface)) return;
        const auto now=ParticleEffectRuntime::Clock::now();
        auto random=(++particleEffectSeed_)^static_cast<std::uint64_t>(now.time_since_epoch().count());
        random^=random>>30;random*=0xbf58476d1ce4e5b9ull;random^=random>>27;
        const auto previous=ready->second.lastVariant;
        auto variant=std::size_t(random%(ParticleClipSet::variants-(previous?1:0)));
        if (previous && variant>=*previous) ++variant;
        ready->second.lastVariant=variant;ready->second.used=++particleClipUse_;
        playingDetailOpen_=opening.has_value();
        activeDefinition_=registered;
        particleEffectClips_=ready->second.clips;
        const auto& clip=particleEffectClips_->clips[variant];
        particleEffectImage_=*cached->second;
        particleEffectScene_=host.workspaceSceneId_;particleEffectEpoch_=host.workspaceEpoch_;
        particleEffectSurface_=surface;particleEffectBounds_=bounds;
        particleEffectMonitor_=monitor?monitor->id:pose.monitorId;particleEffectVariant_=variant;
        if (!particleEffect_.start(clip.duration,now)) { stop(host,false);return; }
        // One admission establishes display coverage and binds the saved curves.
        if (!host.synchronizeScene() || !host.renderer_ || !particleEffect_.active() ||
            host.renderer_->prepareParticleEffect(host.desktopSurfaces_.hostWindow(surface),particleEffectImage_,bounds,
                clip.tracks.size(),config.sortingLayer,config.orderInLayer,detailTier)!=S_OK) {
            stop(host,true);return;
        }
        LARGE_INTEGER begin{};
        if (!QueryPerformanceCounter(&begin)) { stop(host,true);return; }
        if (!particleEffect_.setBegin(clip.duration,ParticleEffectRuntime::Clock::now())) {
            stop(host,true);return;
        }
        if (host.renderer_->playParticleClip(clip,begin,false)!=S_OK ||
            host.renderer_->flushComposition()!=S_OK) { stop(host,true);return; }
        host.synchronizePlaybackDriver();
    } catch (...) { stop(host,true); }
}

bool ParticleSystem::advance(Probe& host,ParticleEffectRuntime::Clock::time_point now,bool commit) {
    if (!particleEffect_.active()) return false;
    if (host.closing_ || particleEffectScene_!=host.workspaceSceneId_ || particleEffectEpoch_!=host.workspaceEpoch_ ||
        !host.renderer_ || !host.renderer_->particleEffectActive() || !particleEffectImage_ || !particleEffectClips_ ||
        particleEffect_.expired(now)) {
        stop(host,false);
        if (commit && host.renderer_) host.renderer_->flushComposition();
        return true;
    }
    return false;
}

void ParticleSystem::cancelPendingPreparation(Probe& host) {
    if (!loadingParticleImageRequest_) return;
    // The shared image loader may already be serving a different consumer.
    if (loadingParticleImageRequest_->generation==host.generation_ && host.loader_) {
        host.loader_->cancel();
        ++host.generation_;
    }
    loadingParticleImageRequest_.reset();
}

void ParticleSystem::suspend(Probe& host) {
    const bool wasPlaying=particleEffect_.active() || (host.renderer_ && host.renderer_->particleEffectActive());
    stop(host,false);
    if (loadingParticleImageRequest_) particleClipAttempts_.erase(loadingParticleImageRequest_->clipKey);
    cancelPendingPreparation(host);
    particleClipPriority_.clear();
    // Commit the detach even if the following scene update cannot submit.
    if (wasPlaying && host.renderer_) host.renderer_->flushComposition();
}

void ParticleSystem::discardDisplayResources(Probe& host) {
    suspend(host);
    particleImages_.clear();particleClips_.clear();particleClipAttempts_.clear();
}

void ParticleSystem::synchronizeDisplayPlayback(Probe& host) {
    if (!particleEffect_.active() || !host.renderer_ || !particleEffectClips_) return;
    const auto mode=host.desktopPlayback_.mode(particleEffectMonitor_);
    const auto& clip=particleEffectClips_->clips[particleEffectVariant_];
    const auto now=ParticleEffectRuntime::Clock::now();
    if (mode==FullscreenPlayback::Stop || particleEffect_.expired(now)) {
        stop(host,false);
        if (mode==FullscreenPlayback::Stop) host.renderer_->releaseParticleEffect(false);
    } else if (mode==FullscreenPlayback::Pause && !particleEffect_.paused()) {
        if (FAILED(host.renderer_->freezeParticleClip(clip,particleEffect_.elapsed(now)))) stop(host,false);
        else particleEffect_.pause(now);
    } else if (mode==FullscreenPlayback::Continue && particleEffect_.paused()) {
        LARGE_INTEGER counter{},frequency{};
        if (!QueryPerformanceCounter(&counter) || !QueryPerformanceFrequency(&frequency)) { stop(host,false);return; }
        counter.QuadPart-=static_cast<LONGLONG>(particleEffect_.elapsed(now)*double(frequency.QuadPart));
        if (host.renderer_->playParticleClip(clip,counter,false)!=S_OK) stop(host,false);
        else particleEffect_.resume(now);
    }
}

void ParticleSystem::stop(Probe& host,bool refresh,bool cancelPreparation) {
    if (cancelPreparation && loadingParticleImageRequest_ && !loadingParticleImageRequest_->clipKey.empty() &&
        loadingParticleImageRequest_->generation==host.generation_ && host.loader_) {
        particleClipAttempts_.insert(loadingParticleImageRequest_->clipKey);
        cancelPendingPreparation(host);
    }
    const bool hadEffect=particleEffect_.active() || (host.renderer_ && host.renderer_->particleEffectActive());
    particleEffect_.cancel();
    playingDetailOpen_=false;
    pendingPlay_.reset();
    particleClipPriority_.clear();
    particleMaintenanceDirty_=true;
    particleEffectImage_.reset();particleEffectClips_.reset();activeDefinition_.reset();
    particleEffectScene_.clear();particleEffectEpoch_=0;
    particleEffectSurface_=0;particleEffectBounds_={};particleEffectMonitor_.clear();particleEffectVariant_=0;
    if (host.renderer_ && FAILED(host.renderer_->clearParticleEffect(false))) host.renderer_->releaseParticleEffect(false);
    if (refresh && hadEffect && !host.closing_ && !host.restoring_) {
        try { host.synchronizeScene(); } catch (...) {}
        try { host.synchronizePlaybackDriver(); } catch (...) {}
    }
}
