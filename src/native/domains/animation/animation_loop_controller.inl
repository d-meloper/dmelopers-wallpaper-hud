// Included after Probe's declaration, inside namespace hud. This adapter owns
// admission and calls; Presentation owns intent/phase, renderer owns bindings.
namespace {
using LoopClock=ScenePresentation::Clock;

bool loopDisplayWithinFps(const Screen& screen,unsigned fps) {
    if (screen.monitors.size()!=1 || GetSystemMetrics(SM_REMOTESESSION)) return false;
    const auto& area=screen.monitors.front().pixels;
    RECT bounds{area.left,area.top,area.right,area.bottom};
    const auto monitor=MonitorFromRect(&bounds,MONITOR_DEFAULTTONULL);
    MONITORINFOEXW info{};info.cbSize=sizeof(info);
    if (!monitor || !GetMonitorInfoW(monitor,&info)) return false;
    unsigned adapters=0,outputs=0;
    bool adapterEnd=false;
    for (DWORD index=0;index<64;++index) {
        DISPLAY_DEVICEW device{};device.cb=sizeof(device);
        if (!EnumDisplayDevicesW(nullptr,index,&device,0)) {adapterEnd=true;break;}
        if (!(device.StateFlags&DISPLAY_DEVICE_ATTACHED_TO_DESKTOP)) continue;
        if ((device.StateFlags&DISPLAY_DEVICE_MIRRORING_DRIVER) || ++adapters>1 ||
            std::wstring_view(device.DeviceName)!=info.szDevice) return false;
        bool outputEnd=false;
        for (DWORD child=0;child<64;++child) {
            DISPLAY_DEVICEW output{};output.cb=sizeof(output);
            if (!EnumDisplayDevicesW(device.DeviceName,child,&output,0)) {outputEnd=true;break;}
            if (output.StateFlags&DISPLAY_DEVICE_ACTIVE) ++outputs;
        }
        if (!outputEnd) return false;
    }
    if (!adapterEnd || adapters!=1 || outputs!=1) return false;
    DEVMODEW current{};current.dmSize=sizeof(current);
    if (!EnumDisplaySettingsExW(info.szDevice,ENUM_CURRENT_SETTINGS,&current,0) ||
        !(current.dmFields&DM_DISPLAYFREQUENCY) || current.dmDisplayFrequency<=1 ||
        !(current.dmFields&DM_DISPLAYFLAGS) || (current.dmDisplayFlags&DM_INTERLACED)) return false;
    unsigned maximum=0;
    bool modeEnd=false;
    for (DWORD index=0;index<4096;++index) {
        DEVMODEW mode{};mode.dmSize=sizeof(mode);
        if (!EnumDisplaySettingsExW(info.szDevice,index,&mode,0)) {modeEnd=true;break;}
        if (!(mode.dmFields&DM_DISPLAYFREQUENCY) || mode.dmDisplayFrequency<=1 ||
            mode.dmDisplayFrequency>=240 || !(mode.dmFields&DM_DISPLAYFLAGS)) return false;
        const auto frequency=mode.dmDisplayFrequency*((mode.dmDisplayFlags&DM_INTERLACED)?2u:1u);
        maximum=std::max(maximum,static_cast<unsigned>(frequency));
    }
    // DEVMODE reports integer Hz. Keep a conservative margin for fractional
    // modes rather than treating a rounded nominal rate as a measured bound.
    return modeEnd && maximum && maximum<fps && current.dmDisplayFrequency<fps;
}

const char* loopIntentName(LoopIntent value) {
    switch (value) {case LoopIntent::Play:return "play";case LoopIntent::Paused:return "paused";default:return "stopped";}
}
const char* loopBackendName(LoopBackend value) {
    switch (value) {case LoopBackend::Preparing:return "preparing";case LoopBackend::Compositor:return "compositor";default:return "cpu";}
}
const char* loopStateName(LoopExecutionState value) {
    switch (value) {
    case LoopExecutionState::Preparing:return "preparing";
    case LoopExecutionState::Running:return "running";
    case LoopExecutionState::Paused:return "paused";
    case LoopExecutionState::Stopped:return "stopped";
    case LoopExecutionState::Terminated:return "terminated";
    default:return "unprepared";
    }
}
nlohmann::json loopOwnerJson(const LoopOwnerKey& key) {
    return {{"sceneId",key.sceneId},{"sceneEpoch",stateWireUnsigned(key.sceneEpoch)},
        {"objectId",stateWireUnsigned(key.objectId)},{"configGeneration",stateWireUnsigned(key.configGeneration)},
        {"executionGeneration",stateWireUnsigned(key.executionGeneration)}};
}
LoopOwnerKey loopOwnerFromJson(const nlohmann::json& value) {
    if (!value.is_object() || value.size()!=5 || !value.at("sceneId").is_string()) throw E_INVALIDARG;
    LoopOwnerKey key{value.at("sceneId").get<std::string>(),stateUnsigned(value.at("sceneEpoch")),
        stateUnsigned(value.at("objectId")),stateUnsigned(value.at("configGeneration")),
        stateUnsigned(value.at("executionGeneration"))};
    if (!key.valid()) throw E_INVALIDARG;
    return key;
}
nlohmann::json loopSnapshotJson(const LoopSnapshot& value) {
    auto reasons=nlohmann::json::array();
    for (const auto& [reason,name]:std::initializer_list<std::pair<LoopBlocker,const char*>>{
        {LoopBlocker::Offscreen,"offscreen"},{LoopBlocker::Mode,"mode"},{LoopBlocker::Host,"host"},
        {LoopBlocker::Power,"power"},{LoopBlocker::Device,"device"},{LoopBlocker::DisplayPolicy,"displayPolicy"}})
        if (value.blockers&loopBlockerBit(reason)) reasons.push_back(name);
    return {{"owner",loopOwnerJson(value.owner)},{"intent",loopIntentName(value.intent)},
        {"state",loopStateName(value.state)},{"backend",loopBackendName(value.backend)},
        {"blockers",std::move(reasons)},{"periodMs",value.phase.periodMs},
        {"legElapsedMs",value.phase.legElapsedMs},{"reverse",value.phase.reverse},
        {"sampleTimeMs",value.phase.sampleTimeMs()},{"varying",value.varying},{"cpuFrames",value.cpuFrames},
        {"rendererGeneration",stateWireUnsigned(value.rendererGeneration)},
        {"preparationGeneration",stateWireUnsigned(value.preparationGeneration)},
        {"rejectedRendererGeneration",stateWireUnsigned(value.rejectedRendererGeneration)},
        {"sessionOnly",true}};
}
}

void Probe::refreshAnimationLoopAdmission() {
    if (!loopDisplayDirty_ && loopAdmissionFps_==clock_.fps()) return;
    loopAdmissionFps_=clock_.fps();loopDisplayDirty_=false;
    loopDisplayAllowed_=loopDisplayWithinFps(screen_,loopAdmissionFps_);
}

void Probe::queueAnimationLoopHostRefresh() {
    if (closing_ || !stateReady_ || loopHostRefreshQueued_) return;
    loopHostRefreshQueued_=PostMessageW(controls_,loopHostRefresh,0,0)!=FALSE;
}

bool Probe::animationLoopHostBlocked(const Object& position) const {
    const auto surface=sceneSurface(position);
    if (desktopSurface(surface) && !desktopSurfaceParentAlive(desktopParent_)) return true;
    const auto host=surface<DesktopSurfaceSystem::hostCount?desktopSurfaces_.hostWindow(surface):nullptr;
    return host && (!IsWindow(host) || !IsWindowVisible(host) || IsIconic(host));
}

void Probe::refreshAnimationLoopHosts() {
    if (!renderer_ || closing_ || restoring_ || !stateReady_) return;
    const auto world=worldTransforms();if (!world) return;
    const auto& hierarchy=sceneCache_.hierarchy(sceneManager_.objects(),sceneManager_.graph());
    const auto now=LoopClock::now();
    bool changed=false,resumed=false;
    for (const auto& object:sceneManager_.objects()) {
        const auto found=hierarchy.indices.find(object.id);
        if (found==hierarchy.indices.end() || !world->contains(object.id)) continue;
        const auto definition=presentation_.loopClip(object.id);
        if (!definition) continue;
        const bool blocked=animationLoopHostBlocked(world->at(object.id));
        const bool previous=(presentation_.loopLocalBlockers(object.id)&loopBlockerBit(LoopBlocker::Host))!=0;
        if (previous==blocked) continue;
        if (!changed && !clearAnimationLoopBindings(now,true)) return;
        const bool applied=presentation_.setLoopBlocker(object.id,LoopBlocker::Host,blocked,now);
        changed=applied || changed;resumed=(applied && !blocked) || resumed;
    }
    // A posted visibility message generated by our own normal positioning has
    // no state delta, so it never recursively rebuilds the scene.
    if (resumed) synchronizeScene();
    if (changed) synchronizePlaybackDriver();
}

bool Probe::clearAnimationLoopBindings(LoopClock::time_point now,bool commit) {
    const auto revokeOrphans=[&] {
        for (const auto& object:sceneManager_.objects()) {
            const auto status=presentation_.loopStatus(object.id,now);
            if (status && (status->backend==LoopBackend::Compositor || status->backend==LoopBackend::Preparing))
                presentation_.returnLoopCpu({status->owner,status->rendererGeneration,status->preparationGeneration},now);
        }
    };
    if (!renderer_) {revokeOrphans();return true;}
    if (renderer_->opacityLoopFaulted()) {
        loopNativeFaulted_=true;
        presentation_.setLoopBlocker(LoopBlocker::Device,true,now);
    }
    struct Binding {std::uint64_t epoch;std::size_t index;LoopNativeToken token;};
    std::vector<Binding> bindings;
    for (const auto& value:renderer_->opacityLoopBindings())
        bindings.push_back({value.epoch(),value.visualIndex(),value.token()});
    bool ok=true;
    for (const auto& value:bindings) {
        const auto status=presentation_.loopStatus(value.token.owner.objectId,now);
        float factor=1;
        if (status && status->owner==value.token.owner) {
            const auto& hierarchy=sceneCache_.hierarchy(sceneManager_.objects(),sceneManager_.graph());
            if (const auto found=hierarchy.indices.find(value.token.owner.objectId);found!=hierarchy.indices.end())
                factor=presentation_.loopBaseOpacity(found->second)*
                    static_cast<float>(presentation_.loopOpacity(value.token.owner.objectId,now));
        }
        const auto code=renderer_->clearOpacityLoop(value.epoch,value.index,value.token,factor,false);
        if (FAILED(code)) {
            ok=false;loopNativeFaulted_=true;
            presentation_.setLoopBlocker(LoopBlocker::Device,true,now);
        } else presentation_.returnLoopCpu(value.token,now);
    }
    if (!ok) renderer_->clearOpacityLoops(false);
    if (commit && !bindings.empty() && FAILED(renderer_->flushComposition())) {
        ok=false;loopNativeFaulted_=true;
        presentation_.setLoopBlocker(LoopBlocker::Device,true,now);
    }
    // A generic renderer registry invalidation may already have detached its
    // bindings. Logical ownership still needs revocation; an empty resource
    // list is not proof that the Presentation backend was changed.
    if (!loopNativeFaulted_) revokeOrphans();
    return ok;
}

void Probe::setAnimationLoopBlocker(LoopBlocker reason,bool blocked) {
    const auto now=LoopClock::now();
    // Detach the native property before changing its logical clock. Releasing
    // an animation COM builder alone does not remove DComp's copied function.
    clearAnimationLoopBindings(now,false);
    if (reason!=LoopBlocker::Device || blocked || !loopNativeFaulted_)
        presentation_.setLoopBlocker(reason,blocked,now);
    if (renderer_ && FAILED(renderer_->flushComposition())) {
        loopNativeFaulted_=true;presentation_.setLoopBlocker(LoopBlocker::Device,true,now);
    }
    synchronizePlaybackDriver();
}

void Probe::invalidateAnimationLoopAdmission(bool recover) {
    const auto now=LoopClock::now();
    clearAnimationLoopBindings(now,true);
    // Full registry/device replacement supplies a new native generation. Do
    // not toggle Host as a retry fence: a genuine host suspension may already
    // own that reason, independently of display/admission invalidation.
    loopDisplayDirty_=true;
    if (recover) loopRecoveryPending_=true;
    synchronizePlaybackDriver();
}

void Probe::completeAnimationLoopRecovery() {
    // Called only after the normal scene draw/admission Commit succeeded.
    // A failed detach never hands a still-running property to CPU animation.
    if (!loopRecoveryPending_) return;
    loopRecoveryPending_=false;loopNativeFaulted_=false;
    if (renderer_) renderer_->acknowledgeOpacityLoopRecovery();
    presentation_.setLoopBlocker(LoopBlocker::Device,false,LoopClock::now());
}

bool Probe::animationLoopStaticLeaf(std::size_t index,const TransformMap& world) const {
    const auto& objects=sceneManager_.objects();
    if (index>=objects.size()) return false;
    const auto& object=objects[index];
    if (sceneManager_.graph().parent(object.id) || !sceneManager_.graph().children(object.id).empty() ||
        object.object.hoverEnabled || object.object.leftClickAllowed || object.object.dragAllowed ||
        object.object.rightClickAllowed || !world.contains(object.id) || !presentation_.inputEnabled(index) ||
        !presentation_.present(index) || presentation_.held(index)) return false;
    unsigned visuals=0;
    for (const auto& descriptor:componentDescriptors) {
        if (!hasComponent(object,descriptor.type) || !object.componentEnabled(descriptor.type)) continue;
        switch (descriptor.type) {
        case ComponentType::Image:
            if (!object.image() || object.image()->animated()) return false;
            ++visuals;break;
        case ComponentType::Rectangle:++visuals;break;
        case ComponentType::Animation:case ComponentType::EditExposure:case ComponentType::HoverFeedback:case ComponentType::InputGroup:break;
        default:return false;
        }
    }
    if (visuals!=1 || !object.basic.animation) return false;
    const auto& animation=*object.basic.animation;
    if (animation.show.animated() || animation.release.animated()) return false;
    for (const auto& [trigger,clip]:animation.clips)
        if (trigger!=AnimationTrigger::Idle && clip.enabled &&
            std::any_of(clip.effects.begin(),clip.effects.end(),[](const auto& effect){return effect.enabled;})) return false;
    return index<presentationOwnedVisuals_.size() && presentationOwnedVisuals_[index].size()==1;
}

bool Probe::synchronizeAnimationLoopBindings() {
    if (!renderer_ || closing_ || restoring_ || !stateReady_) return true;
    refreshAnimationLoopAdmission();
    const bool allowed=loopAllowNativePromotion_ && !loopNativeFaulted_ && loopDisplayAllowed_ && sceneEffects().animation && !uiFrozen_;
    const auto clock=allowed?renderer_->opacityLoopClock():std::nullopt;
    const bool native=clock && clock->compositionRate.Numerator && clock->compositionRate.Denominator &&
        static_cast<double>(clock->compositionRate.Numerator)/clock->compositionRate.Denominator<=clock_.fps();
    const auto now=clock?clock->sampledAt:LoopClock::now();
    const auto world=worldTransforms();if (!world) return false;
    const auto& hierarchy=sceneCache_.hierarchy(sceneManager_.objects(),sceneManager_.graph());
    for (const auto& object:sceneManager_.objects()) {
        if (!presentation_.loopClip(object.id)) continue;
        const auto found=hierarchy.indices.find(object.id);
        if (found==hierarchy.indices.end()) continue;
        if (world->contains(object.id))
            presentation_.setLoopBlocker(object.id,LoopBlocker::Host,animationLoopHostBlocked(world->at(object.id)),now);
        if (screen_.monitors.size()!=1 || !animationLoopStaticLeaf(found->second,*world)) {
            presentation_.setLoopBlocker(object.id,LoopBlocker::Offscreen,false,now);continue;
        }
        const auto clip=presentation_.loopCompiledOpacity(object.id);
        if (!clip) {
            presentation_.setLoopBlocker(object.id,LoopBlocker::Offscreen,false,now);continue;
        }
        const auto visual=presentationVisualBindings_[presentationOwnedVisuals_[found->second].front()].visual;
        const auto views=renderer_->presentationVisuals();
        const auto host=visual<views.size()?views[visual].window:nullptr;
        const bool hostBlocked=host && (!IsWindowVisible(host) || IsIconic(host));
        const auto& position=world->at(object.id);
        const auto area=geometry(position,position.width,position.height,screen_);
        const auto& viewport=screen_.monitors.front().pixels;
        const bool offscreen=!area || area->window.right<=viewport.left || area->window.left>=viewport.right ||
            area->window.bottom<=viewport.top || area->window.top>=viewport.bottom;
        presentation_.setLoopBlocker(object.id,LoopBlocker::Offscreen,offscreen,now);
        auto status=presentation_.loopStatus(object.id,now);
        if (!native || !host || hostBlocked || renderer_->opacityLoopBindings().size()>=128 || !status || offscreen || status->backend==LoopBackend::Compositor ||
            status->intent!=LoopIntent::Play || status->blockers || !status->varying) continue;
        const auto token=presentation_.prepareLoopNative(status->owner,clock->rendererGeneration,clock->sampledAt);
        if (!token) continue;
        const auto phase=status->phase.legElapsedMs+(status->phase.reverse?status->phase.periodMs:0);
        const auto code=renderer_->bindOpacityLoop(presentationVisualEpoch_,visual,*token,*clip,phase,*clock,
            presentation_.loopBaseOpacity(found->second),true);
        if (code==S_OK && presentation_.publishLoopNative(*token,LoopClock::now())) continue;
        const auto factor=presentation_.loopBaseOpacity(found->second)*
            static_cast<float>(presentation_.loopOpacity(object.id,LoopClock::now()));
        const auto detached=renderer_->clearOpacityLoop(presentationVisualEpoch_,visual,*token,factor,true);
        presentation_.rejectLoopNative(*token,LoopClock::now());
        if (FAILED(detached)) {
            loopNativeFaulted_=true;presentation_.setLoopBlocker(LoopBlocker::Device,true,LoopClock::now());
            return false;
        }
    }
    return true;
}

bool Probe::animationLoopCommand(const nlohmann::json& command) {
    using nlohmann::json;
    if (command.value("action",std::string{})!="scene.animationLoop") return false;
    const auto request=command.at("requestId").get<std::string>();
    if (!validRequestIdentity(request) || !command.at("sceneId").is_string()) throw E_INVALIDARG;
    if (command.at("sceneId").get<std::string>()!=workspaceSceneId_ ||
        stateUnsigned(command.at("sceneEpoch"))!=workspaceEpoch_) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    const auto id=stateUnsigned(command.at("objectId"));
    const auto operation=command.at("operation").get<std::string>();
    const auto now=LoopClock::now();
    auto status=presentation_.loopStatus(id,now);
    if (!status) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    bool changed=false;
    if (operation!="query") {
        const auto owner=loopOwnerFromJson(command.at("owner"));
        const auto generation=stateUnsigned(command.at("commandGeneration"));
        if (owner!=status->owner || owner.objectId!=id) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
        if (!generation) throw E_INVALIDARG;
        std::optional<LoopCommand> control;
        if (operation=="start") control=LoopCommand::Start;
        else if (operation=="pause") control=LoopCommand::Pause;
        else if (operation=="resume") control=LoopCommand::Resume;
        else if (operation=="stop") control=LoopCommand::Stop;
        else if (operation=="restart") control=LoopCommand::Restart;
        if (!control) throw E_INVALIDARG;
        if (closing_ || restoring_ || !stateReady_) throw HRESULT_FROM_WIN32(ERROR_BUSY);
        // The state owner classifies admission and intent before touching a
        // native lease. A real no-op still consumes its command high-water
        // mark, but keeps the exact binding, phase and renderer registry.
        const auto willChange=presentation_.loopControlWouldChange(owner,*control,generation);
        if (willChange && !clearAnimationLoopBindings(now,true)) throw E_FAIL;
        changed=presentation_.loopControl(owner,*control,generation,now);
        if (changed && !synchronizeScene()) throw E_FAIL;
        status=presentation_.loopStatus(id,LoopClock::now());
        if (!status) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    }
    libraryOperation_={{"requestId",request},{"action","scene.animationLoop"},{"phase","terminal"},
        {"terminal",true},{"durable",false},{"status","completed"},{"hresult",0},
        {"changed",changed},{"loop",loopSnapshotJson(*status)}};
    if (changed) synchronizePlaybackDriver();
    updateSettings();return true;
}
