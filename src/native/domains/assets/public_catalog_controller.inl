#if !WALLPAPER_HUD_STUDIO && HUD_DISTRIBUTION_BUILD
#include "recommended_assets_startup.inl"
#endif

namespace {

std::string publicAssetThumbnail(std::string& bytes) {
    if (bytes.empty() || bytes.size()>ULONG_MAX) return {};
    using Microsoft::WRL::ComPtr;
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICBitmapScaler> scaler;
    UINT width{},height{};
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory))) ||
        FAILED(factory->CreateStream(&stream)) ||
        FAILED(stream->InitializeFromMemory(reinterpret_cast<BYTE*>(bytes.data()),static_cast<DWORD>(bytes.size()))) ||
        FAILED(factory->CreateDecoderFromStream(stream.Get(),nullptr,WICDecodeMetadataCacheOnDemand,&decoder)) ||
        FAILED(decoder->GetFrame(0,&frame)) || FAILED(frame->GetSize(&width,&height)) ||
        !width || !height || width>4096 || height>4096) return {};
    const auto longest=std::max(width,height);
    if (longest<=256) return hud::encodeObjectEditorPng(*factory.Get(),*frame.Get(),320*1024);
    if (FAILED(factory->CreateBitmapScaler(&scaler)) ||
        FAILED(scaler->Initialize(frame.Get(),std::max(1u,width*256/longest),std::max(1u,height*256/longest),
            WICBitmapInterpolationModeFant))) return {};
    return hud::encodeObjectEditorPng(*factory.Get(),*scaler.Get(),320*1024);
}

nlohmann::json publicCatalogOperation(const std::string& requestId, const std::string& action,
    const char* phase, const char* status, bool terminal, bool durable, bool cancelable) {
    return {{"requestId",requestId},{"action",action},{"phase",phase},{"status",status},
        {"terminal",terminal},{"durable",durable},{"cancelable",cancelable}};
}

nlohmann::json stagedPresetCommand(const content::StagedPublicPackage& preset,const char* action) {
    const auto& identity=preset.identity();
    return {{"action",action},{"publisherId",identity.publisherId},{"packageId",identity.packageId},
        {"packageVersion",identity.packageVersion},{"packageRevision",preset.pin().revision}};
}

nlohmann::json publicCatalogUiSnapshot(nlohmann::json snapshot) {
    using nlohmann::json;
    const auto keep=[](const json& source, std::initializer_list<const char*> keys) {
        auto output=json::object();
        for (const auto* key:keys)
            if (const auto value=source.find(key);value!=source.end()) output[key]=*value;
        return output;
    };
    auto view=keep(snapshot,{"enabled","status","error","generation","generatedAt"});
    auto items=json::array();
    for (const auto& source:snapshot.at("items")) {
        auto item=keep(source,{"publisherId","packageId","kind","displayName","summary","latestCompatibleVersion",
            "latestCompatibleRevision","hasPreview"});
        auto versions=json::array();
        for (const auto& version:source.at("versions"))
            versions.push_back(keep(version,{"packageVersion","status","publishedAt","releaseUrl","sizeBytes","pin","compatibility"}));
        item["versions"]=std::move(versions);
        items.push_back(std::move(item));
    }
    view["items"]=std::move(items);
    return view;
}

constexpr unsigned installingOverallStart=30;

} // namespace

bool Probe::publicCatalogEnabled() const {
#if WALLPAPER_HUD_STUDIO
    return content::publicContentConfigured();
#else
    return app_update::installedChannel==app_update::Channel::stable && content::publicContentConfigured();
#endif
}

nlohmann::json Probe::publicCatalogModel(bool includeSnapshot) const {
    return {{"enabled",publicCatalogEnabled()},{"previewOnly",static_cast<bool>(WALLPAPER_HUD_STUDIO)},{"snapshot",includeSnapshot?publicCatalogSnapshot_:nlohmann::json{}},{"operation",publicCatalogUiOperation()},
        {"rejection",publicCatalogRejection_}};
}

nlohmann::json Probe::publicCatalogUiOperation() const {
    auto operation=publicCatalogOperation_;
    if (!publicPresetFlow_ || !operation.is_object()) return operation;
    const auto& flow=*publicPresetFlow_;
    const auto action=operation.value("action",std::string{});
    const bool recommended=flow.kind==PublicPresetFlow::Kind::recommended;
    const auto childPercent=std::min(100u,operation.value("overall",0u));
    const auto total=static_cast<unsigned>(flow.dependencies.size());
    const auto completed=static_cast<unsigned>(flow.completedDependencies.size());
    const auto dependencyProgress=[&](unsigned percent) {
        return total?35+(completed*100+percent)*55/(total*100):35u;
    };
    unsigned overall=childPercent;
    if (operation.value("presetDependency",false)) {
        overall=dependencyProgress(flow.stepId.empty()?0u:childPercent);
    } else if (action=="preset.apply") overall=99;
    else if (flow.registeredPreset && (action=="preset.installPublished" || action=="preset.planApply")) overall=98;
    else if (action=="preset.installPublished" && flow.stagedPreset) overall=90+childPercent*8/100;
    else if (action=="preset.planApply" || action=="preset.planStagedDependencies") overall=dependencyProgress(0);
    else if (flow.kind==PublicPresetFlow::Kind::importPreset || (recommended && !flow.sceneId.empty()))
        overall=childPercent*35/100;
    operation["requestId"]=flow.requestId;
    operation["presetOperationId"]=flow.requestId;
    operation["presetStepId"]=flow.stepId;
    operation["overall"]=std::min(99u,overall);
    if (recommended) {
        operation["recommended"]=true;
        operation["recommendationGroup"]=flow.requestId;
    } else if (flow.kind==PublicPresetFlow::Kind::importPreset) {
        operation.update(flow.importIdentity);
        operation["action"]="preset.installPublished";
    } else operation["action"]="preset.applyWithDependencies";
    return operation;
}

bool Probe::routePublicCatalogCommand(const nlohmann::json& command,bool presetStep) {
    const auto action=command.at("action").get<std::string>();
    if (action!="content.refresh" && !isPublishedPackageInstallAction(action) && action!="content.cancel" &&
        action!="content.preview" && action!="preset.applyWithDependencies") return false;
    const auto requestId=command.at("requestId").get<std::string>();
    if (!validRequestIdentity(requestId)) return true;
    if (action=="content.preview") {
        const auto reply=[&] { settingsWindow_->postThumbnail({{"kind","publicAssetPreview"},{"requestId",requestId}}); };
        if (!publicCatalogService_ || !publicCatalogSnapshot_.is_object() || closing_ || closeRequested_ ||
            !publicCatalogEnabled()) { reply(); return true; }
        if (publicCatalogPreview_) {
            settingsWindow_->postThumbnail({{"kind","publicAssetPreview"},{"requestId",requestId},
                {"busyRequestId",publicCatalogPreview_->requestId}});
            return true;
        }
        try {
            const auto publisher=command.at("publisherId").get<std::string>();
            const auto package=command.at("packageId").get<std::string>();
            const auto& generation=command.at("generation");
            if (publisher!=content::publicCatalogPublisher || !validRequestIdentity(package) ||
                generation!=publicCatalogSnapshot_.at("generation")) { reply(); return true; }
            auto work=std::make_shared<PublicCatalogPreview>();
            work->requestId=requestId;
            publicCatalogPreviewWorker_=std::jthread([service=publicCatalogService_, work, publisher, package,
                generation=generation.get<std::uint64_t>(), window=controls_](std::stop_token stop) {
                const auto com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
                if (SUCCEEDED(com)) {
                    try {
                        auto bytes=service->fetchPreview(publisher,package,generation,stop);
                        if (!stop.stop_requested()) work->source=publicAssetThumbnail(bytes);
                    } catch (...) {}
                    CoUninitialize();
                }
                work->finished.store(true,std::memory_order_release);
                PostMessageW(window,publicCatalogReady,0,0);
            });
            publicCatalogPreview_=std::move(work);
        } catch (...) { reply(); }
        return true;
    }
    const auto active=publicCatalogOperation_.is_object() && !publicCatalogOperation_.at("terminal").get<bool>();
    const auto reject=[&](const char* status, const char* code) {
        auto rejected=publicCatalogOperation(requestId,action,"terminal",status,true,false,false);
        rejected["errorCode"]=code;
        if (active) publicCatalogRejection_=std::move(rejected);
        else publicCatalogOperation_=std::move(rejected);
        updateSettings(false);
    };
    if (action=="content.cancel") {
        const auto target=command.find("targetRequestId");
        if (!active || target==command.end() ||
            (publicPresetFlow_?*target!=publicPresetFlow_->requestId:*target!=publicCatalogOperation_.at("requestId")) ||
            !publicCatalogOperation_.at("cancelable").get<bool>()) return true;
        const bool canceled=publicCatalogWork_?publicCatalogWorker_.request_stop():
            libraryService_ && libraryService_->cancel(publicCatalogOperation_.at("requestId").get_ref<const std::string&>());
        publicCatalogOperation_["cancelable"]=false;
        publicCatalogOperation_["cancelRequested"]=canceled;
        updateSettings(false);
        return true;
    }
    if (active) {
        if (publicCatalogOperation_.at("requestId")!=requestId) reject("busy","REQUEST_BUSY");
        return true;
    }
    publicCatalogRejection_=nullptr;
    if (!publicCatalogEnabled() || (WALLPAPER_HUD_STUDIO &&
        (isPublishedPackageInstallAction(action) || action=="preset.applyWithDependencies"))) {
        reject("unsupported","PUBLIC_CATALOG_DISABLED");
        return true;
    }
    if (closing_ || closeRequested_ || libraryClosing_ || publicCatalogCloseDeferred_
#if !WALLPAPER_HUD_STUDIO && HUD_DISTRIBUTION_BUILD
        || appUpdateCloseDeferred_
#endif
        ) {
        reject("busy","REQUEST_BUSY");
        return true;
    }

    if (!presetStep && (action=="preset.installPublished" || action=="preset.applyWithDependencies")) {
        if (publicPresetFlow_ || libraryBusy_ || !libraryInitialized_ || !stateReady_ || loading_ || restoring_) {
            reject("busy","REQUEST_BUSY");
            return true;
        }
        PublicPresetFlow flow;
        flow.requestId=requestId;
        try {
            if (action=="preset.installPublished") {
                flow.kind=PublicPresetFlow::Kind::importPreset;
                flow.importIdentity={{"publisherId",command.at("publisherId")},{"packageId",command.at("packageId")},
                    {"packageVersion",command.at("packageVersion")}};
                if (command.contains("packageRevision")) flow.importIdentity["packageRevision"]=command.at("packageRevision");
                flow.nextCommand=command;
            } else {
                flow.kind=PublicPresetFlow::Kind::applyPreset;
                flow.sceneId=command.at("sceneId").get<std::string>();
                flow.generation=stateUnsigned(command.at("expectedGeneration"));
                flow.epoch=stateUnsigned(command.at("targetEpoch"));
                const auto id=command.at("id").get<std::string>();
                const auto revision=command.at("devRevision").get<std::string>();
                const auto hash=command.at("hash").get<std::string>();
                if (flow.sceneId.empty() || !validRequestIdentity(id) || !validRequestIdentity(revision) || !validRequestIdentity(hash))
                    throw E_INVALIDARG;
                flow.preset={{"id",id},{"devRevision",revision},{"hash",hash},{"requirePublishedPreset",true}};
                flow.nextCommand=flow.preset;
                flow.nextCommand["action"]="preset.planApply";
            }
        } catch (...) {
            reject("invalid","REQUEST_INVALID");
            return true;
        }
        publicPresetFlow_=std::move(flow);
        publicCatalogOperation_=publicCatalogOperation(requestId,action,"checking","running",false,false,false);
        startRecommendedAssets();
        return true;
    }
    const bool recommended=presetStep && publicPresetFlow_ && publicPresetFlow_->kind==PublicPresetFlow::Kind::recommended;
    const auto stagedPreset=presetStep && action=="preset.installPublished" && publicPresetFlow_ &&
        publicPresetFlow_->stepId==requestId?publicPresetFlow_->stagedPreset:nullptr;
    std::optional<content::PublicationIdentity> selection;
    std::optional<unsigned> revision;
    std::optional<content::PublicPackagePin> expectedPin;
    try {
        if (isPublishedPackageInstallAction(action) && (!recommended || command.contains("packageVersion"))) {
            selection=content::PublicationIdentity{command.at("publisherId").get<std::string>(),
                command.at("packageId").get<std::string>(),command.at("packageVersion").get<std::string>()};
            if (selection->publisherId!=content::publicCatalogPublisher ||
                !validRequestIdentity(selection->packageId) || !validRequestIdentity(selection->packageVersion)) throw E_INVALIDARG;
            if (const auto number=command.find("packageRevision");number!=command.end()) {
                const auto value=stateUnsigned(*number);
                if (value<content::firstPublicRevision || value>content::lastPublicRevision) throw E_INVALIDARG;
                revision=static_cast<unsigned>(value);
            } else if (action=="asset.installPublished" && content::revisionedPublicAsset(selection->publisherId,selection->packageId))
                throw E_INVALIDARG;
            if (const auto pin=command.find("expectedPin"); pin!=command.end()) {
                if (action!="asset.installPublished" || !revision) throw E_INVALIDARG;
                expectedPin=content::PublicPackagePin{pin->at("assetId").get<std::string>(),*revision,
                    pin->at("devRevision").get<std::string>(),pin->at("hash").get<std::string>()};
                if (!validRequestIdentity(expectedPin->id) || !validRequestIdentity(expectedPin->devRevision) ||
                    !validRequestIdentity(expectedPin->hash)) throw E_INVALIDARG;
            }
        }
    } catch (...) {
        reject("invalid","REQUEST_INVALID");
        return true;
    }

    try {
        if (!publicCatalogService_) {
#if WALLPAPER_HUD_STUDIO
            const auto root=stateFile_.empty()?favoritesPath().parent_path():std::filesystem::path(stateFile_).parent_path();
            const auto roots=content::PublicCatalogServiceConfig{root/L"cache"/L"content",root/L"content-trust"};
#else
            const auto profile=currentInstalledUserProfilePaths();
            const auto roots=content::PublicCatalogServiceConfig{profile.cacheRoot/L"content",profile.durableRoot/L"content-trust"};
#endif
            publicCatalogService_=std::make_shared<content::PublicCatalogService>(roots);
        }
        auto work=std::make_shared<PublicCatalogWork>();
        auto operation=publicCatalogOperation(requestId,action,"checking","running",false,false,true);
        operation["overall"]=2;
        const bool preferStarter=recommended && !publicPresetFlow_->sceneId.empty() && !publicPresetFlow_->registeredPreset && !selection;
        if (selection) {
            operation["publisherId"]=selection->publisherId;
            operation["packageId"]=selection->packageId;
            operation["packageVersion"]=selection->packageVersion;
            if (revision) operation["packageRevision"]=*revision;
            operation["sceneId"]=workspaceSceneId_;
            operation["sceneEpoch"]=stateWireUnsigned(workspaceEpoch_);
        }
        if (recommended) {
            operation["recommended"]=true;
            operation["recommendationGroup"]=publicPresetFlow_->requestId;
            if (!preferStarter) operation["recommendationStage"]="asset";
            if (!selection && !preferStarter) {
                operation["publisherId"]=content::publicCatalogPublisher;
                operation["packageId"]="sponge-hud";
            }
        }
        if (expectedPin) {
            operation["presetDependency"]=true;
            operation["dependencyAssetId"]=expectedPin->id;
        }
        if (stagedPreset) operation["recommendationStage"]="preset";
        if (!SetTimer(controls_,publicCatalogTimer,200,nullptr)) throw E_FAIL;
        std::jthread worker([service=publicCatalogService_,work,selection=std::move(selection),revision,
            expectedPin=std::move(expectedPin),recommended,preferStarter,stagedPreset,window=controls_](std::stop_token stop) {
            try {
                if (stagedPreset) {
                    service->recheckPrepared(*stagedPreset,stop);
                    work->package=stagedPreset;
                    work->snapshot=publicCatalogUiSnapshot(service->snapshot());
                } else if (selection || recommended) {
                    const auto progress=[&](std::optional<int> percent) {
                        if (percent) work->downloadPercent.store(*percent,std::memory_order_release);
                        else work->verifying.store(true,std::memory_order_release);
                    };
                    if (selection) work->package=service->prepare(*selection,stop,progress,revision);
                    else if (preferStarter) work->package=service->prepareRecommendedStarter(stop,progress,
                        [work](content::ArtifactKind kind) {
                            work->recommendationPreset.store(kind==content::ArtifactKind::Preset,std::memory_order_relaxed);
                        });
                    else work->package=service->prepareRecommendedAsset(stop,progress);
                    if (expectedPin && (!work->package || work->package->pin()!=*expectedPin))
                        throw content::PublicCatalogFailure("PUBLIC_CONTENT_PIN_MISMATCH");
                    work->snapshot=publicCatalogUiSnapshot(service->snapshot());
                } else {
                    work->snapshot=publicCatalogUiSnapshot(service->refresh(stop));
                    work->errorCode=work->snapshot.value("error",std::string{});
                }
            } catch (const content::PublicCatalogFailure& error) {
                work->errorCode=error.what();
                try { work->snapshot=publicCatalogUiSnapshot(service->snapshot()); }
                catch (...) {}
            } catch (...) { work->errorCode="PUBLIC_CONTENT_OPERATION_FAILED"; }
            work->finished.store(true,std::memory_order_release);
            PostMessageW(window,publicCatalogReady,0,0);
        });
        publicCatalogWorker_=std::move(worker);
        publicCatalogWork_=std::move(work);
        publicCatalogOperation_=std::move(operation);
    } catch (...) {
        KillTimer(controls_,publicCatalogTimer);
        reject("failed","PUBLIC_CONTENT_OPERATION_FAILED");
        return true;
    }
    updateSettings(false);
    return true;
}

void Probe::receivePublicCatalogWork() {
    if (publicCatalogPreview_ && publicCatalogPreview_->finished.load(std::memory_order_acquire)) {
        auto preview=std::exchange(publicCatalogPreview_,{});
        publicCatalogPreviewWorker_=std::jthread{};
        if (settingsWindow_) settingsWindow_->postThumbnail({{"kind","publicAssetPreview"},
            {"requestId",preview->requestId},{"source",std::move(preview->source)}});
    }
    if (!publicCatalogWork_) {
        // Installing: the library worker reports the weighted share of its install stages.
        if (publicCatalogOperation_.is_object() && libraryService_ && !publicCatalogOperation_.value("terminal",true) &&
            publicCatalogOperation_.value("phase",std::string{})=="installing") {
            const auto status=libraryService_->operation(publicCatalogOperation_.at("requestId").get<std::string>());
            if (status.value("terminal",true)) {
                // The terminal summary has no progress sample. Drain the receipt even if its wake message was missed.
                receiveLibrary();
                return;
            }
            const auto progress=std::min(100u,status.value("installPercent",0u));
            const bool progressChanged=publicCatalogOperation_.value("percent",-1)!=static_cast<int>(progress);
            if (progressChanged) {
                publicCatalogOperation_["percent"]=progress;
                publicCatalogOperation_["overall"]=installingOverallStart+progress*(100-installingOverallStart)/100;
            }
            if (status.value("phase",std::string{})=="committing" && publicCatalogOperation_.value("cancelable",false)) {
                publicCatalogOperation_["cancelable"]=false;
                updateSettings(false);
            } else if (progressChanged && settingsWindow_)
                settingsWindow_->postThumbnail({{"kind","publicContentProgress"},{"operation",publicCatalogUiOperation()}});
        }
        return;
    }
    if (!publicCatalogWork_->finished.load(std::memory_order_acquire)) {
        const auto verifying=publicCatalogWork_->verifying.load(std::memory_order_acquire);
        const auto percent=publicCatalogWork_->downloadPercent.load(std::memory_order_acquire);
        if (percent<0) return;
        const auto* phase=verifying?"verifying":"downloading";
        if (publicCatalogOperation_["phase"]==phase && publicCatalogOperation_.value("percent",-1)==percent) return;
        publicCatalogOperation_["phase"]=phase;
        publicCatalogOperation_["percent"]=percent;
        if (publicCatalogOperation_.value("recommended",false))
            publicCatalogOperation_["recommendationStage"]=publicCatalogWork_->recommendationPreset.load(std::memory_order_relaxed)?"preset":"asset";
        // Whole-flow share: checking 0-4, download 4-24, verify 24-30, install 30-100.
        publicCatalogOperation_["overall"]=verifying?27:4+percent*20/100;
        if (settingsWindow_) settingsWindow_->postThumbnail({{"kind","publicContentProgress"},{"operation",publicCatalogUiOperation()}});
        return;
    }
    const auto work=std::exchange(publicCatalogWork_,{});
    const auto canceled=publicCatalogWorker_.get_stop_token().stop_requested();
    publicCatalogWorker_=std::jthread{};
    if (work->snapshot.is_object()) publicCatalogSnapshot_=std::move(work->snapshot);
    const auto resumeClose=std::exchange(publicCatalogCloseDeferred_,false);
    const auto requestId=publicCatalogOperation_.at("requestId").get<std::string>();
    auto action=publicCatalogOperation_.at("action").get<std::string>();
    if (publicCatalogOperation_.value("recommended",false) && work->downloadPercent.load(std::memory_order_relaxed)>=0)
        publicCatalogOperation_["recommendationStage"]=work->recommendationPreset.load(std::memory_order_relaxed)?"preset":"asset";
    if (publicPresetFlow_ && publicPresetFlow_->kind==PublicPresetFlow::Kind::recommended && !publicPresetFlow_->registeredPreset &&
        publicPresetFlow_->stepId==requestId &&
        work->package && work->package->kind()==content::ArtifactKind::Preset)
        action="preset.installPublished";
    auto* presetFlow=publicPresetFlow_ && publicPresetFlow_->stepId==requestId?&*publicPresetFlow_:nullptr;
    const bool installingPreset=action=="preset.installPublished";
    const bool recheckedPreset=installingPreset && presetFlow && presetFlow->stagedPreset;
    const auto finish=[&](const char* status, const std::string& error) {
        KillTimer(controls_,publicCatalogTimer);
        publicCatalogOperation_.update(publicCatalogOperation(requestId,action,"terminal",status,true,false,false));
        if (!error.empty()) publicCatalogOperation_["errorCode"]=error;
        if (publicPresetFlow_ && publicPresetFlow_->stepId==requestId) finishPublicPresetFlow(status,error);
    };
    if (canceled || resumeClose) finish("canceled","PUBLIC_CONTENT_CANCELLED");
    else if (!work->errorCode.empty()) finish("failed",work->errorCode);
    else if (action=="content.refresh") finish("completed",{});
    else if (!work->package || work->package->kind()!=(installingPreset?
        content::ArtifactKind::Preset:content::ArtifactKind::Asset)) finish("unsupported","PUBLIC_CONTENT_ARTIFACT_MISMATCH");
    else if (!libraryService_ || !libraryInitialized_ || closing_ || closeRequested_ || libraryClosing_)
        finish("busy","REQUEST_BUSY");
    else if (installingPreset && (!presetFlow || (recheckedPreset && presetFlow->stagedPreset!=work->package)))
        finish("stale","STATE_CHANGED");
    else if (recheckedPreset && !presetFlow->sceneId.empty() && (!stateWritable_ || presetFlow->sceneId!=workspaceSceneId_ ||
        presetFlow->generation!=workspaceGeneration_ || presetFlow->epoch!=workspaceEpoch_ || editMode_ ||
        sceneHistory_.interactiveDirty() || sceneHistory_.interactiveSaveInFlight()))
        finish("stale","STARTER_SCENE_CHANGED");
    else if (installingPreset && !recheckedPreset) {
        auto& flow=*presetFlow;
        flow.stagedPreset=work->package;
        flow.nextCommand=stagedPresetCommand(*flow.stagedPreset,"preset.planStagedDependencies");
        flow.stepId.clear();
        publicCatalogOperation_.update(publicCatalogOperation(requestId,"preset.planStagedDependencies","checking","running",false,false,false));
        publicCatalogOperation_.erase("percent");
        publicCatalogOperation_["recommendationStage"]="preset";
        KillTimer(controls_,publicCatalogTimer);
    } else {
        try {
            const auto& id=work->package->identity();
            nlohmann::json install{{"action",action},{"requestId",requestId},{"publisherId",id.publisherId},
                {"packageId",id.packageId},{"packageVersion",id.packageVersion},{"packageRevision",work->package->pin().revision}};
            if (recheckedPreset) install["requireReadyDependencies"]=true;
            auto operation=publicCatalogOperation_;
            operation.update(publicCatalogOperation(requestId,action,"installing","running",false,false,true));
            operation.erase("percent");
            operation["overall"]=installingOverallStart;
            operation["publisherId"]=id.publisherId;
            operation["packageId"]=id.packageId;
            operation["packageVersion"]=id.packageVersion;
            operation["packageRevision"]=work->package->pin().revision;
            if (libraryService_->submit(std::move(install),{},{},{},{},{},{},std::move(work->package)))
                publicCatalogOperation_=std::move(operation);
            else finish("failed","PUBLIC_CONTENT_INSTALL_REJECTED");
        } catch (...) { finish("failed","PUBLIC_CONTENT_INSTALL_REJECTED"); }
    }
    updateSettings(false);
    if (resumeClose && (trayQuitRequested_ || restartOnClose_
#if !WALLPAPER_HUD_STUDIO && HUD_DISTRIBUTION_BUILD
        || appUpdateHandoff_
#endif
        )) close();
    else startRecommendedAssets();
}

void Probe::startRecommendedAssets() try {
#if !WALLPAPER_HUD_STUDIO
    if (!libraryInitialized_ || !stateReady_ || libraryBusy_ || loading_ || restoring_ ||
        closing_ || closeRequested_ || libraryClosing_) return;
    if (!publicPresetFlow_) {
        if (!recommendedAssetsCompletion_ ||
            (publicCatalogOperation_.is_object() && !publicCatalogOperation_.value("terminal",true))) return;
        auto& flow=publicPresetFlow_.emplace();
        flow.kind=PublicPresetFlow::Kind::recommended;
        flow.requestId=newStateIdentity();
        flow.nextCommand={{"action","asset.installPublished"}};
        if (stateWritable_ && !editMode_ && workspaceGeneration_<=1 && sceneManager_.nextObjectId()==1 &&
            sceneManager_.objects().empty() && !workspaceSceneId_.empty()) {
            flow.sceneId=workspaceSceneId_;
            flow.generation=workspaceGeneration_;
            flow.epoch=workspaceEpoch_;
        }
        publicCatalogOperation_=publicCatalogOperation(flow.requestId,"asset.installPublished","checking","running",false,false,false);
    }
    auto& flow=*publicPresetFlow_;
    if (!flow.stepId.empty()) {
        if (libraryOperation_.is_object() && libraryOperation_.value("requestId",std::string{})==flow.stepId &&
            libraryOperation_.value("terminal",false) && !publicCatalogWork_ && !libraryBusy_ &&
            libraryOperation_.value("status",std::string{})!="completed") {
            const auto status=libraryOperation_.value("status",std::string{"failed"});
            finishPublicPresetFlow(status.c_str(),libraryOperation_.value("errorCode",std::string{"PUBLIC_PRESET_PREPARATION_FAILED"}));
            updateSettings(false);
        }
        return;
    }
    if (!flow.nextCommand.is_object()) return;
    const bool recommended=flow.kind==PublicPresetFlow::Kind::recommended;
    if (!flow.sceneId.empty() &&
        (!stateWritable_ || flow.sceneId!=workspaceSceneId_ || flow.generation!=workspaceGeneration_ || flow.epoch!=workspaceEpoch_ ||
            (recommended && (editMode_ || sceneHistory_.interactiveDirty() || sceneHistory_.interactiveSaveInFlight())))) {
        finishPublicPresetFlow("stale",recommended?"STARTER_SCENE_CHANGED":"STATE_CHANGED");
        updateSettings(false);
        return;
    }
    auto command=std::exchange(flow.nextCommand,nlohmann::json{});
    const auto requestId=newStateIdentity();
    flow.stepId=requestId;
    command["requestId"]=requestId;
    const auto action=command.at("action").get<std::string>();
    if (flow.stagedPreset && action=="preset.planStagedDependencies") {
        publicCatalogOperation_=publicCatalogOperation(requestId,action,"checking","running",false,false,false);
        publicCatalogOperation_["recommendationStage"]="preset";
        if (libraryService_ && libraryService_->submit(std::move(command),{},{},{},{},{},{},flow.stagedPreset)) {
            updateSettings(false);
            return;
        }
        finishPublicPresetFlow("failed","PUBLIC_CONTENT_INSTALL_REJECTED");
        updateSettings(false);
        return;
    }
    if (isPublishedPackageInstallAction(action)) {
        publicCatalogOperation_["terminal"]=true;
        routePublicCatalogCommand(command,true);
        if (!publicCatalogWork_ || publicCatalogOperation_.value("requestId",std::string{})!=requestId) {
            const auto error=publicCatalogOperation_.value("errorCode",std::string{"REQUEST_BUSY"});
            finishPublicPresetFlow("failed",error);
            updateSettings(false);
        } else if (recommended && settingsWindow_ && !settingsWindow_->isOpen()) openSettings();
        return;
    }
    if (!flow.sceneId.empty()) {
        command["sceneId"]=flow.sceneId;
        command["targetEpoch"]=stateWireUnsigned(flow.epoch);
        command["expectedGeneration"]=stateWireUnsigned(flow.generation);
        command["selection"]=nlohmann::json::array();
    }
    const bool applying=action=="preset.apply";
    publicCatalogOperation_=publicCatalogOperation(requestId,action,applying?"applying":"checking","running",false,false,false);
    if (applying) publicCatalogOperation_["recommendationStage"]="apply";
    settingsCommand(std::move(command));
    const bool saving=interactiveBarrierCommand_ && interactiveBarrierCommand_->command.at("requestId")==requestId;
    if (libraryBusyRequest_!=requestId && !saving) {
        const bool rejected=libraryOperation_.is_object() && libraryOperation_.value("requestId",std::string{})==requestId;
        finishPublicPresetFlow("failed",rejected?libraryOperation_.value("errorCode","REQUEST_BUSY"):"REQUEST_BUSY");
        updateSettings(false);
    }
#endif
} catch (...) {
    if (publicPresetFlow_) finishPublicPresetFlow("failed","PUBLIC_PRESET_PREPARATION_FAILED");
    updateSettings(false);
}

void Probe::finishPublicPresetFlow(const char* status,const std::string& error,nlohmann::json diagnostics,
    [[maybe_unused]] std::optional<HRESULT> nativeCode) {
    if (!publicPresetFlow_) return;
    const bool recommended=publicPresetFlow_->kind==PublicPresetFlow::Kind::recommended;
    const bool installed=std::string_view(status)=="completed";
#if !WALLPAPER_HUD_STUDIO && HUD_DISTRIBUTION_BUILD
    if (!publicPresetFlow_->sceneId.empty()) {
        const auto child=publicCatalogOperation_.find("action");
        const auto* action=child==publicCatalogOperation_.end()?nullptr:child->get_ptr<const std::string*>();
        logPresetApplyFailure(status,error,action?std::string_view(*action):"preset.applyWithDependencies",nativeCode);
    }
#endif
    publicCatalogOperation_=publicCatalogUiOperation();
    publicPresetFlow_.reset();
    publicCatalogOperation_["phase"]="terminal";
    publicCatalogOperation_["status"]=status;
    publicCatalogOperation_["terminal"]=true;
    publicCatalogOperation_["durable"]=installed;
    publicCatalogOperation_["cancelable"]=false;
    publicCatalogOperation_["hresult"]=static_cast<std::int32_t>(installed?S_OK:E_FAIL);
    if (installed) publicCatalogOperation_["overall"]=100;
    if (!error.empty()) publicCatalogOperation_["errorCode"]=error;
    else publicCatalogOperation_.erase("errorCode");
    if (!diagnostics.empty()) publicCatalogOperation_["diagnostics"]=std::move(diagnostics);
    if (recommended) {
        auto complete=std::exchange(recommendedAssetsCompletion_,{});
        if (installed && complete) complete();
    }
}

#if !WALLPAPER_HUD_STUDIO && HUD_DISTRIBUTION_BUILD
void Probe::receivePublicCatalogInstallResult(const LibraryWorkResult& result) {
    const auto action=result.command.value("action",std::string{});
    if (action=="app.initialize" && result.internal && result.terminal && result.durable && SUCCEEDED(result.result.code) &&
        !closing_ && !closeRequested_) {
        beginRecommendedAssetsAtStartup([this](std::function<void()> complete) {
            recommendedAssetsCompletion_=std::move(complete);
        });
    }
    if (!result.terminal || result.internal || !publicCatalogOperation_.is_object() ||
        publicCatalogOperation_.at("requestId")!=result.requestId) return;
    const auto installAction=publicCatalogOperation_.at("action").get<std::string>();
    const bool presetResult=publicPresetFlow_ && result.requestId==publicPresetFlow_->stepId;
    const bool packageInstall=isPublishedPackageInstallAction(installAction);
    if ((!packageInstall && !presetResult) ||
        (action!=installAction && (action!="app.workerFailure" ||
            (packageInstall && publicCatalogOperation_.at("phase")!="installing")))) return;
    KillTimer(controls_,publicCatalogTimer);
    const auto installed=SUCCEEDED(result.result.code) && result.durable;
    const auto error=result.result.errorCode.empty()?"PUBLIC_CONTENT_INSTALL_FAILED":result.result.errorCode;
    if (presetResult) {
        try {
            auto& flow=*publicPresetFlow_;
            const auto plan=[&] {
                if (flow.stagedPreset) return stagedPresetCommand(*flow.stagedPreset,"preset.planStagedDependencies");
                auto command=flow.preset;
                command["action"]="preset.planApply";
                return command;
            };
            if (installAction=="preset.installPublished" && installed) {
                const auto& receipt=result.result.diagnostics.at(0);
                if (receipt.at("kind")!="published-preset-install") throw E_FAIL;
                flow.preset={{"id",receipt.at("presetId")},{"devRevision",receipt.at("devRevision")},
                    {"hash",receipt.at("hash")},{"requirePublishedPreset",true}};
                flow.registeredPreset=true;
                if (flow.kind==PublicPresetFlow::Kind::importPreset) {
                    flow.importIdentity["packageRevision"]=receipt.at("revision");
                    finishPublicPresetFlow("completed");
                    return;
                }
                flow.stagedPreset.reset();
                flow.nextCommand=plan();
            } else if (installAction=="asset.installPublished" && installed &&
                publicCatalogOperation_.value("presetDependency",false)) {
                const auto& pin=publicCatalogOperation_.at("dependencyAssetId").get_ref<const std::string&>();
                if (!flow.dependencies.contains(pin) || !flow.completedDependencies.insert(pin).second) throw E_FAIL;
                flow.nextCommand=plan();
            } else if (installAction=="preset.planApply" || installAction=="preset.planStagedDependencies") {
                if (error=="PRESET_PUBLIC_DEPENDENCY_MISSING") {
                    const bool initialDependencies=flow.dependencies.empty();
                    for (const auto& row:result.result.diagnostics) {
                        if (row.at("kind")!="preset-public-dependency") throw E_FAIL;
                        const auto id=row.at("assetId").get<std::string>();
                        if (flow.completedDependencies.contains(id)) throw E_FAIL;
                        const auto [entry,added]=flow.dependencies.emplace(id,row);
                        if ((added && !initialDependencies) || (!added && entry->second!=row)) throw E_FAIL;
                    }
                    const auto next=std::ranges::find_if(flow.dependencies,[&](const auto& entry) {
                        return !flow.completedDependencies.contains(entry.first);
                    });
                    if (next==flow.dependencies.end()) throw E_FAIL;
                    const auto& row=next->second;
                    flow.nextCommand={{"action","asset.installPublished"},{"publisherId",row.at("publisherId")},
                        {"packageId",row.at("packageId")},{"packageVersion",row.at("packageVersion")},
                        {"packageRevision",row.at("revision")},{"expectedPin",{{"assetId",row.at("assetId")},
                        {"devRevision",row.at("devRevision")},{"hash",row.at("hash")}}}};
                } else if (SUCCEEDED(result.result.code)) {
                    if (installAction=="preset.planStagedDependencies") {
                        if (!flow.stagedPreset) throw E_FAIL;
                        flow.nextCommand=stagedPresetCommand(*flow.stagedPreset,"preset.installPublished");
                    } else {
                        const auto& summary=result.result.diagnostics.at(0);
                        if (summary.at("kind")!="preset-plan" || !summary.contains("publishedDependencies")) throw E_FAIL;
                        if (summary.value("intentionalEmpty",true) || summary.value("skippedPlacements",0u) ||
                            summary.value("skippedDetailReferences",0u)) {
                            const auto recommended=flow.kind==PublicPresetFlow::Kind::recommended;
                            finishPublicPresetFlow(recommended?"failed":"confirmation_required",
                                recommended?"RECOMMENDED_STARTER_PLAN_FAILED":"PRESET_CONFIRM_REQUIRED",result.result.diagnostics);
                            return;
                        }
                        flow.nextCommand=flow.preset;
                        flow.nextCommand["action"]="preset.apply";
                        flow.nextCommand["planToken"]=summary.at("planToken");
                    }
                }
            }
            if (flow.nextCommand.is_object()) {
                flow.stepId.clear();
                publicCatalogOperation_["cancelable"]=false;
                return;
            }
            finishPublicPresetFlow(installed?"completed":result.result.status=="canceled"?"canceled":"failed",
                installed?std::string{}:error,result.result.diagnostics,result.result.code);
        } catch (...) {
            finishPublicPresetFlow("failed","PUBLIC_PRESET_PREPARATION_FAILED");
        }
        return;
    }
    auto operation=publicCatalogOperation(result.requestId,installAction,"terminal",
        installed?"completed":result.result.status=="canceled"?"canceled":"failed",true,result.durable,false);
    if (!installed) operation["errorCode"]=error;
    publicCatalogOperation_.update(operation);
    if (installed) {
        publicCatalogOperation_.erase("errorCode");
        publicCatalogOperation_["overall"]=100;
    }
}
#endif
