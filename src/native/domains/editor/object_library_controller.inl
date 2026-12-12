bool Probe::objectLibraryEnglish() const {
    const auto language=appSettings_.value("language",std::string{"system"});
    return language=="en-US" || (language=="system" && PRIMARYLANGID(GetUserDefaultUILanguage())!=LANG_KOREAN);
}

const nlohmann::json* Probe::objectLibraryRows() const {
    const auto library=libraryModel_.find("objectLibrary");
    if (library==libraryModel_.end() || !library->is_object()) return nullptr;
    const auto rows=library->find("rows");
    return rows!=library->end() && rows->is_array() && !rows->empty()?&*rows:nullptr;
}

bool Probe::objectLibrarySourceReady() const {
    return stateReady_ && stateWritable_ && libraryInitialized_ && !workspaceSceneId_.empty() &&
        !isolationEnabled_ && !closing_ && !closeRequested_;
}

bool Probe::objectLibrarySceneAdmitted() const {
    return objectLibrarySourceReady() && !assetSceneActive();
}

bool Probe::objectLibrarySaveCurrent() const {
    const auto& snapshot=sceneHistory_.acceptedSnapshot();
    if (!objectLibrarySavePrompt_ || !snapshot || !objectLibrarySourceReady() || !editMode_) return false;
    const auto& prompt=*objectLibrarySavePrompt_;
    return prompt.scene==workspaceSceneId_ && prompt.epoch==workspaceEpoch_ &&
        prompt.generation==workspaceGeneration_ && prompt.detailRevision==detailSceneRevision_ &&
        prompt.scene==snapshot->header().sceneId && prompt.generation==snapshot->generation() &&
        prompt.visibleSelection==selectionManager_.ids();
}

void Probe::beginObjectLibrarySave(const std::set<ObjectId>& targets,bool grouped) {
    if (targets.empty() || !settingsWindow_ || !objectLibrarySourceReady() || !editModeChangeReady(true) ||
        libraryBusyAction_=="objectLibrary.save" || (objectLibrarySavePrompt_ && objectLibrarySavePrompt_->saveAfterPreview)) return;
    const auto& snapshot=sceneHistory_.acceptedSnapshot();
    const auto* object=snapshot->object(*targets.begin());
    if (!object) return;
    const auto english=objectLibraryEnglish();
    const std::wstring fallback=grouped?(english?L"Group":L"그룹"):(english?L"Object":L"객체");
    auto name=grouped?fallback:object->name;
    std::ranges::replace_if(name,[](wchar_t value){return value<L' ' || value==0x7f;},L' ');
    const auto first=name.find_first_not_of(L" \t\r\n"),last=name.find_last_not_of(L" \t\r\n");
    name=first==std::wstring::npos?fallback:name.substr(first,last-first+1);
    if (name.size()>240) {
        name.resize(240);
        if (name.back()>=0xd800 && name.back()<=0xdbff) name.pop_back();
    }
    const auto less=[](const std::wstring& left,const std::wstring& right) {
        return CompareStringOrdinal(left.c_str(),-1,right.c_str(),-1,TRUE)==CSTR_LESS_THAN;
    };
    std::set<std::wstring,decltype(less)> names(less);
    if (const auto* rows=objectLibraryRows()) for (const auto& row:*rows)
        names.insert(libraryWide(row.at("name").get_ref<const std::string&>()));
    auto suggestion=name;
    for (std::size_t number=2;names.contains(suggestion);++number)
        suggestion=name+L" "+std::to_wstring(number);
    objectLibrarySavePrompt_=ObjectLibrarySavePrompt{libraryRequestId(),workspaceSceneId_,libraryUtf8(suggestion),
        workspaceEpoch_,workspaceGeneration_,detailSceneRevision_,targets,selectionManager_.ids(),renderer_!=nullptr};
    settingsNavigation_["page"]="object-library";
    settingsWindow_->restoreNavigation(settingsNavigation_);
    openSettings();
    if (objectLibrarySavePrompt_ && objectLibrarySavePrompt_->previewPending) {
        queueSelectionRefresh();
        objectLibrarySavePrompt_->previewPending=selectionRefreshQueued_;
    }
}

nlohmann::json Probe::objectLibraryPlacement(std::optional<Point> cursor) const {
    if (!cursor) {
        MONITORINFO info{sizeof(info)};
        RECT area{};
        const auto window=settingsWindow_?settingsWindow_->handle():nullptr;
        if (window && GetMonitorInfoW(MonitorFromWindow(window,MONITOR_DEFAULTTONEAREST),&info)) area=info.rcWork;
        else {
            const auto primary=screen_.workArea({});
            area={primary.left,primary.top,primary.right,primary.bottom};
        }
        cursor=Point{(double(area.left)+area.right)/2,(double(area.top)+area.bottom)/2};
    }
    const auto* monitor=screen_.monitorAt(*cursor);
    std::wstring monitorId=monitor?monitor->id:std::wstring{};
    const auto detail=activeDetailSceneId();
    const auto point=screen_.forMonitor(monitorId).toLogical(*cursor);
    nlohmann::json result={{"x",point.x},{"y",point.y},{"monitor",libraryUtf8(monitorId)}};
    if (detail) result["detail"]=stateWireUnsigned(*detail);
    return result;
}

void Probe::recordObjectLibraryPreview(const std::array<std::vector<RenderItem>,sceneSurfaceCount>& layers) noexcept {
    auto& prompt=*objectLibrarySavePrompt_;
    prompt.previewPending=false;
    if (!objectLibrarySaveCurrent() || editModePointerActive() || sceneHistory_.hasPreview()) return;
    try {
        auto targets=prompt.targets;
        std::vector<ObjectId> pending(targets.begin(),targets.end());
        const auto& graph=sceneManager_.graph();
        for (std::size_t index=0;index<pending.size();++index)
            for (const auto child:graph.children(pending[index]))
                if (targets.insert(child).second) pending.push_back(child);
        std::vector<const RenderItem*> paint;
        constexpr std::array<unsigned,sceneSurfaceCount> backToFront{0,desktopFrontSurface,1,2};
        for (const auto surface:backToFront) for (const auto& item:layers[surface])
            if (item.part<64 && item.opacity>0 && targets.contains(item.id)) paint.push_back(&item);
        if (paint.empty()) return;
        auto pixels=std::make_shared<ImageDetailsPreviewPixels>();
        if (renderer_->renderSceneThumbnail(paint,screen_.dpi,*pixels)==S_OK) prompt.preview=std::move(pixels);
    } catch (...) {} // An unavailable preview does not block saving the object.
}

void Probe::finishObjectLibraryPreview() {
    if (!objectLibrarySavePrompt_) return;
    auto& prompt=*objectLibrarySavePrompt_;
    prompt.previewPending=false;
    if (auto command=std::exchange(prompt.saveAfterPreview,{})) settingsCommand(std::move(*command),true,true);
}
