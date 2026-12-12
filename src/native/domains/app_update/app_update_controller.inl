namespace {

const app_update::Policy& installedAppUpdatePolicy() {
    static const auto policy=app_update::compiledPolicy();
    return policy;
}

const char* appUpdateErrorCode(app_update::Error error) {
    using app_update::Error;
    switch (error) {
    case Error::disabled: return "APP_UPDATE_DISABLED";
    case Error::canceled: return "APP_UPDATE_CANCELED";
    case Error::transport: return "APP_UPDATE_TRANSPORT_FAILED";
    case Error::invalidFeed: return "APP_UPDATE_FEED_INVALID";
    case Error::replay: return "APP_UPDATE_REPLAY_REJECTED";
    case Error::stateUnavailable: return "APP_UPDATE_STATE_UNAVAILABLE";
    case Error::unchanged: return "APP_UPDATE_ALREADY_CURRENT";
    case Error::candidateChanged: return "APP_UPDATE_CANDIDATE_CHANGED";
    case Error::staging: return "APP_UPDATE_STAGING_FAILED";
    case Error::integrity: return "APP_UPDATE_INTEGRITY_FAILED";
    case Error::notInstalled: return "APP_UPDATE_INSTALLATION_REQUIRED";
    case Error::handoff: return "APP_UPDATE_HANDOFF_FAILED";
    case Error::busy: return "REQUEST_BUSY";
    }
    return "APP_UPDATE_FAILED";
}

std::string_view appUpdateHandoffStage(app_update::HandoffFailure failure) noexcept {
    using app_update::HandoffFailure;
    switch (failure) {
    case HandoffFailure::launch: return "launch";
    case HandoffFailure::readyTimeout: return "readyTimeout";
    case HandoffFailure::setupExited: return "setupExited";
    case HandoffFailure::waitError: return "waitError";
    case HandoffFailure::none: return {};
    }
    return {};
}

void logAppUpdateFailure(const char* code, std::string_view stage,
    const std::optional<app_update::Candidate>& candidate, std::optional<std::uint32_t> nativeCode = {}) noexcept try {
    const auto target = candidate ? app_update::versionText(candidate->version()) : std::string{};
    support_log::recordFailure(currentInstalledUserProfilePaths().logRoot, support_log::Operation::AppUpdate, code,
        {buildInfo::id, target, stage, nativeCode});
} catch (...) {}

const char* appUpdatePhaseName(update_outcome::Phase phase) {
    using update_outcome::Phase;
    switch (phase) {
    case Phase::planning: return "planning";
    case Phase::applying: return "applying";
    case Phase::registration: return "registration";
    case Phase::restart: return "restart";
    case Phase::complete: return "complete";
    }
    return "planning";
}

nlohmann::json loadAppUpdateRecovery() try {
    const auto outcome=update_outcome::read(currentInstalledUserProfilePaths().localRoot);
    if (!outcome || (outcome->state!=update_outcome::State::pending && outcome->state!=update_outcome::State::failed)) return nullptr;
    std::string target;
    for (const auto ch:outcome->targetVersion) target.push_back(static_cast<char>(ch));
    const auto installedVersion=app_update::parseVersion(buildInfo::id);
    const auto targetVersion=app_update::parseVersion(target);
    if (!installedVersion || !targetVersion || *targetVersion<*installedVersion) return nullptr;

    const char* state="failed";
    if (outcome->state==update_outcome::State::pending) state="interrupted";
    else if (outcome->phase==update_outcome::Phase::restart) state="restartRequired";
    return {{"state",state},{"phase",appUpdatePhaseName(outcome->phase)},{"targetVersion",target}};
} catch (...) { return nullptr; }

} // namespace

nlohmann::json Probe::appUpdateModel() const {
    // The setup maintenance gate serializes the installer and this app process.
    static const auto recovery=loadAppUpdateRecovery();
    nlohmann::json candidate;
    if (appUpdateCandidate_) candidate={{"version",app_update::versionText(appUpdateCandidate_->version())},
        {"sizeBytes",appUpdateCandidate_->sizeBytes()}};
    return {{"enabled",app_update::configured(installedAppUpdatePolicy())},{"currentVersion",buildInfo::id},
        {"candidate",std::move(candidate)},{"operation",appUpdateOperation_},{"rejection",appUpdateRejection_},
        {"recovery",recovery}};
}

bool Probe::routeAppUpdateCommand(const nlohmann::json& command) {
    const auto action=command.at("action").get<std::string>();
    if (action!="app.update.check" && action!="app.update.confirm" && action!="app.update.cancel") return false;
    const auto requestId=command.at("requestId").get<std::string>();
    if (!validRequestIdentity(requestId)) return true;
    const auto active=appUpdateOperation_.is_object() && !appUpdateOperation_.at("terminal").get<bool>();
    const auto reject=[&](const char* status, const char* code) {
        auto rejected=publicCatalogOperation(requestId,action,"terminal",status,true,false,false);
        rejected["errorCode"]=code;
        if (active) appUpdateRejection_=std::move(rejected);
        else appUpdateOperation_=std::move(rejected);
        updateSettings(false);
    };
    if (action=="app.update.cancel") {
        const auto target=command.find("targetRequestId");
        if (!active || target==command.end() || *target!=appUpdateOperation_.at("requestId") ||
            !appUpdateOperation_.at("cancelable").get<bool>()) return true;
        if (appUpdateHandoff_) {
            const bool resumeQuit=trayQuitRequested_;
            rejectAppUpdateShutdown("APP_UPDATE_CANCELED","canceled");
            if (resumeQuit) close(true);
        } else if (appUpdateWork_ && appUpdateWorker_.request_stop()) {
            appUpdateOperation_["cancelable"]=false;
            updateSettings(false);
        }
        return true;
    }
    if (active) {
        if (appUpdateOperation_.at("requestId")!=requestId) reject("busy","REQUEST_BUSY");
        return true;
    }
    appUpdateRejection_=nullptr;
    if (closing_ || closeRequested_ || libraryClosing_ || publicCatalogCloseDeferred_) {
        reject("busy","REQUEST_BUSY");
        return true;
    }
    const auto installed=app_update::parseVersion(buildInfo::id);
    if (!installed || !app_update::configured(installedAppUpdatePolicy())) {
        reject("unsupported","APP_UPDATE_DISABLED");
        return true;
    }
    const bool confirming=action=="app.update.confirm";
    if (confirming && (!appUpdateCandidate_ || !command.contains("version") ||
        command.at("version")!=app_update::versionText(appUpdateCandidate_->version()))) {
        reject("stale","APP_UPDATE_CANDIDATE_CHANGED");
        return true;
    }

    try {
        if (!appUpdateService_) {
            const auto roots=currentInstalledUserProfilePaths();
            appUpdateService_=std::make_shared<app_update::Service>(installedAppUpdatePolicy(),*installed,
                roots.localRoot,roots.cacheRoot);
        }
        auto work=std::make_shared<AppUpdateWork>();
        auto operation=publicCatalogOperation(requestId,action,confirming?"downloading":"checking","running",false,false,true);
        auto selected=confirming?appUpdateCandidate_:std::optional<app_update::Candidate>{};
        if (selected) {
            operation["sizeBytes"]=selected->sizeBytes();
            operation["receivedBytes"]=0;
        } else appUpdateCandidate_.reset();
        if (!SetTimer(controls_,appUpdateTimer,200,nullptr)) throw E_FAIL;
        std::jthread worker([service=appUpdateService_,work,selected=std::move(selected),window=controls_](std::stop_token stop) {
            try {
                app_update::Transfer transfer{[stop] { return stop.stop_requested(); },
                    [&work](std::uint64_t bytes) { work->receivedBytes.store(bytes,std::memory_order_relaxed); },
                    [&work] { work->startingInstaller.store(true,std::memory_order_release); }};
                if (selected) {
                    auto staged=service->stage(*selected,transfer);
                    auto handoff=service->prepareHandoff(std::move(staged),transfer);
                    handoff.waitReady(std::chrono::seconds(30),transfer.canceled);
                    work->handoff.emplace(std::move(handoff));
                } else work->candidate=service->check(transfer);
            } catch (const app_update::Failure& failure) { work->failure=failure; }
            catch (...) { work->failure=app_update::Failure{app_update::Error::handoff}; }
            work->finished.store(true,std::memory_order_release);
            PostMessageW(window,appUpdateReady,0,0);
        });
        appUpdateWorker_=std::move(worker);
        appUpdateWork_=std::move(work);
        appUpdateReportedBytes_=0;
        appUpdateOperation_=std::move(operation);
    } catch (...) {
        KillTimer(controls_,appUpdateTimer);
        if (confirming) logAppUpdateFailure("APP_UPDATE_FAILED","downloading",appUpdateCandidate_);
        else logAppUpdateFailure("APP_UPDATE_FAILED","checking",{});
        reject("failed","APP_UPDATE_FAILED");
        return true;
    }
    updateSettings(false);
    return true;
}

void Probe::receiveAppUpdateWork() {
    if (!appUpdateWork_) return;
    const auto transferPhase=[&](bool starting,std::uint64_t received) {
        const auto total=appUpdateOperation_.at("sizeBytes").get<std::uint64_t>();
        return starting?"startingInstaller":received==total?"verifying":"downloading";
    };
    if (!appUpdateWork_->finished.load(std::memory_order_acquire)) {
        if (!appUpdateOperation_.contains("sizeBytes")) return;
        const auto starting=appUpdateWork_->startingInstaller.load(std::memory_order_acquire);
        const auto received=appUpdateWork_->receivedBytes.load(std::memory_order_relaxed);
        const auto phase=transferPhase(starting,received);
        if (received!=appUpdateReportedBytes_ || appUpdateOperation_.at("phase").get_ref<const std::string&>()!=phase) {
            appUpdateReportedBytes_=received;
            appUpdateOperation_["receivedBytes"]=received;
            appUpdateOperation_["phase"]=phase;
            updateSettings(false);
        }
        return;
    }
    auto work=std::exchange(appUpdateWork_,{});
    const auto canceled=appUpdateWorker_.get_stop_token().stop_requested();
    appUpdateWorker_=std::jthread{};
    KillTimer(controls_,appUpdateTimer);
    const auto resumeClose=std::exchange(appUpdateCloseDeferred_,false);
    const auto finish=[&](const char* status, const char* error=nullptr) {
        appUpdateOperation_["phase"]="terminal";
        appUpdateOperation_["status"]=status;
        appUpdateOperation_["terminal"]=true;
        appUpdateOperation_["cancelable"]=false;
        if (error) appUpdateOperation_["errorCode"]=error;
    };
    if (canceled || resumeClose) {
        if (work->handoff) work->handoff->cancel();
        finish("canceled","APP_UPDATE_CANCELED");
    } else if (work->failure) {
        const auto failure = *work->failure;
        const auto code = appUpdateErrorCode(failure.error);
        if (failure.error != app_update::Error::canceled) {
            const auto handoffStage = appUpdateHandoffStage(failure.handoff);
            // Completion can arrive before the timer publishes the last progress sample.
            const auto stage=appUpdateOperation_.contains("sizeBytes") ?
                transferPhase(work->startingInstaller.load(std::memory_order_relaxed),
                    work->receivedBytes.load(std::memory_order_relaxed)) : "checking";
            logAppUpdateFailure(code, handoffStage.empty() ? std::string_view(stage) : handoffStage,
                appUpdateCandidate_, failure.nativeCode);
        }
        if (failure.error==app_update::Error::candidateChanged) appUpdateCandidate_.reset();
        finish(failure.error==app_update::Error::canceled?"canceled":"failed",code);
    } else if (!work->handoff) {
        appUpdateCandidate_=std::move(work->candidate);
        finish("completed");
    } else {
        appUpdateHandoff_.emplace(std::move(*work->handoff));
        appUpdateNavigationQueued_=false;
        appUpdateOperation_["phase"]="saving";
        updateSettings(false);
        close();
        return;
    }
    updateSettings(false);
    if (resumeClose) close();
}

void Probe::rejectAppUpdateShutdown(const char* errorCode, const char* status) {
    if (!appUpdateHandoff_ || closing_) return;
    appUpdateHandoff_->cancel();
    appUpdateHandoff_.reset();
    if (std::string_view(status)=="failed") logAppUpdateFailure(errorCode,"saving",appUpdateCandidate_);
    appUpdateOperation_["phase"]="terminal";
    appUpdateOperation_["status"]=status;
    appUpdateOperation_["terminal"]=true;
    appUpdateOperation_["cancelable"]=false;
    appUpdateOperation_["errorCode"]=errorCode;
    closeRequested_=libraryClosing_=trayQuitRequested_=false;
    stateUi(true);
    updateSettings(false);
}

bool Probe::permitAppUpdateShutdown() {
    if (!appUpdateHandoff_) return true;
    if (state_ && !state_->idle()) { closeRequested_=true; return false; }
    const auto& accepted=sceneHistory_.acceptedSnapshot();
    const auto& durable=sceneHistory_.durableSnapshot();
    if (!stateReady_ || !stateWritable_ || restoring_ || stateDirty_ || !libraryInitialized_ || !libraryService_ ||
        environmentQueue_.pending() || !libraryService_->idle() || libraryService_->gallerySaveStatus()!=S_OK ||
        (accepted && (!durable || accepted->header().sceneId!=durable->header().sceneId ||
            accepted->generation()!=durable->generation()))) {
        rejectAppUpdateShutdown("APP_UPDATE_SAVE_FAILED");
        return false;
    }
    if (!appUpdateHandoff_->permitAfterDurableSave()) {
        if (appUpdateHandoff_->canceled()) rejectAppUpdateShutdown("APP_UPDATE_CANCELED","canceled");
        else rejectAppUpdateShutdown("APP_UPDATE_HANDOFF_FAILED");
        return false;
    }
    try { HUD_LOG_EVENT(LogLevel::Info,"app","update_shutdown_permitted",{
        {"requestId",appUpdateOperation_.at("requestId")},{"sceneId",workspaceSceneId_},
        {"durableGeneration",sceneHistory_.durableGeneration()}}); } catch (...) {}
    return true;
}
