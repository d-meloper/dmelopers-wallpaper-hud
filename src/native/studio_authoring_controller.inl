// Included after Probe's declaration and shared controllers, inside namespace hud.
#if !defined(WALLPAPER_HUD_STUDIO) || !WALLPAPER_HUD_STUDIO || \
    (defined(HUD_USER_BUILD) && HUD_USER_BUILD)
#error "This file requires the Wallpaper HUD Studio host."
#endif

void Probe::prepareStudioStartup() {
    diagnostics_.configure(false);
    if (smokeImage_.empty() && stateFile_.empty()) {
        const auto profileBase=profile_detail::normalized(favoritesPath().parent_path());
        studioProfileRoot_=profileBase/L"studio";
        profile_detail::ordinaryPath(profileBase,studioProfileRoot_);
        stateFile_=(studioProfileRoot_/L"probe-state.bin").wstring();
        LoggingSystem::instance().initialize(studioProfileRoot_);
        if (!std::filesystem::exists(profile_detail::ioPath(studioProfileRoot_/studioBootstrap::sourceImportMarker))) {
            const auto sources=authoringSourceRoot();
            if (!sources.empty()) {
                studioSourceOptionalStart_=0;
                studioSourceImports_={{"asset.importSource",sources/L"content"/L"assets"/L"block-hud"/L"revisions"/L"r1.dev.40"},
                    {"asset.importSource",sources/L"content"/L"assets"/L"sponge-hud"/L"revisions"/L"r1.dev.40"},
                    {"asset.importSource",sources/L"content"/L"assets"/L"clock-text"/L"revisions"/L"r1.dev.40"}};
            }
        }
    }
}

void Probe::showProjectObjectMenu(const FieldTarget& target) {
    if (!sceneHistory_.previewApplying()) cancelProjectPreviews();
    if (!stateReady_ || !stateWritable_ || closing_ || closeRequested_ || restoring_ || loading_ ||
        libraryBusy_ || isolationEnabled_ || uiFrozen_ || input_.contextMenuOpen() || !IsWindowEnabled(controls_)) return;
    if (target.sceneId!=workspaceSceneId_ || target.epoch!=workspaceEpoch_ || target.generation>workspaceGeneration_) {
        status(L"장면이 변경되었습니다. 객체 추가를 다시 여세요."); return;
    }
    const auto parent=target.objectId?std::optional<ObjectId>{target.objectId}:std::nullopt;
    const auto scene=workspaceSceneId_; const auto revision=workspaceGeneration_,epoch=workspaceEpoch_;
    const auto menu=CreatePopupMenu(); if (!menu) return;
    UINT command{};
    {
        input_.setContextMenuOpen(true);
        struct MenuScope {
            InputSystem& input; HMENU menu; Probe& probe;
            ~MenuScope() { DestroyMenu(menu); input.setContextMenuOpen(false); probe.queueSelectionRefresh(); }
        } scope{input_,menu,*this};
        clearNormalHover(); setEditorHover({});
        constexpr std::array names{L"일반 객체",L"이미지",L"실행 객체",L"슬롯",L"객체 묶음",L"텍스트",L"호버 표시",L"표시 막대",
            L"Block 템플릿 · 공기 막대",L"Block 템플릿 · 방어력 막대",L"Block 템플릿 · 음식 막대",
            L"Block 템플릿 · 하트 막대",L"Block 템플릿 · 경험치 막대",L"Block 템플릿 · 슬롯"};
        for (std::size_t index=0;index<names.size();++index) AppendMenuW(menu,MF_STRING,index+1,names[index]);
        RECT anchor{};
#if WALLPAPER_HUD_STUDIO
        GetWindowRect(GetDlgItem(controls_,ProjectStatusPanel::objectAddId),&anchor);
#else
        GetWindowRect(controls_,&anchor);
#endif
        command=TrackPopupMenuEx(menu,TPM_RETURNCMD|TPM_NONOTIFY|TPM_RIGHTBUTTON,anchor.left,anchor.bottom,controls_,nullptr);
    }
    if (!command || command>14 || closing_ || closeRequested_) return;
    if (scene!=workspaceSceneId_ || revision!=workspaceGeneration_ || epoch!=workspaceEpoch_) {
        status(L"장면이 변경되었습니다. 객체 추가를 다시 여세요."); return;
    }
    const auto shortcut=[&]() -> std::optional<ComponentType> {
        switch (command) {
        case 2:return ComponentType::Image;
        case 3:return ComponentType::Item;
        case 4:return ComponentType::Slot;
        case 5:return ComponentType::ObjectGroup;
        case 7:return ComponentType::HoverReceive;
        case 8:return ComponentType::IndicatorBar;
        default:return {};
        }
    };
    std::string scriptId;
#if WALLPAPER_HUD_STUDIO
    scriptId=assetQuickPanel_.selectedScriptId();
#endif
    if (command==14) {
        const auto previousScript=assetCreationScript_;assetCreationScript_=scriptId;
        addSlot(parent);assetCreationScript_=previousScript;return;
    }
    const auto result=command>=9?applyProjectEdit(ProjectEditRequest{{},ProjectCreateIndicatorBar{static_cast<IndicatorBarStyle>(command-9)},
            FieldTarget{target.sceneId,target.generation,target.epoch,0},FieldEditIntent::Commit,scriptId}):
        command==6?applyProjectEdit(ProjectEditRequest{{},ProjectCreateText{TextComponent{},parent},target,FieldEditIntent::Commit,scriptId}):
        applyProjectEdit(ProjectEditRequest{{},ProjectCreateObject{shortcut(),parent},target,FieldEditIntent::Commit,scriptId});
    if (projectPanelReceipt_) consumeProjectCompletion(*projectPanelReceipt_);
    projectPanelReceipt_=result.receipt.operation?std::optional(result.receipt):std::nullopt;
    projectStatusDirty_=true; refreshProjectStatus();
    if (FAILED(result.code)) status(result.message);
    else if (command==6) openTextEditor();
}

bool Probe::createIndicatorBar(IndicatorBarStyle style) {
    if (style<IndicatorBarStyle::Air || style>IndicatorBarStyle::Experience) return false;
    const bool experience=style==IndicatorBarStyle::Experience;
    const bool singleImage=style==IndicatorBarStyle::Air;
    const unsigned count=10;
    const unsigned needed=experience?2:1+count*(singleImage?1:3);
    if (sceneManager_.objectCount()>stateLimits::objects-needed || !canAllocateObjects(needed)) return false;
    const wchar_t* names[][2]={{L"air empty.png",L"Air.png"},{L"armor empty.png",L"armor.png"},
        {L"food empty.png",L"food.png"},{L"heart empty.png",L"heart.png"},{L"exp empty.png",L"exp.png"}};
    const auto pair=names[static_cast<unsigned>(style)];
    const auto folder=projectResourceRoot()/L"content/assets/block-hud/authoring/resources/Defaults/Runtime/images/Indicators";
    const auto root=stateFile_.empty()?favoritesPath().parent_path():std::filesystem::path(stateFile_).parent_path();
    std::shared_ptr<const DecodedImage> emptyImage,filledImage;
    try {
        ImageCache cache(root/L"images");
        emptyImage=cache.load((folder/pair[0]).wstring());
        filledImage=cache.load((folder/pair[1]).wstring());
    } catch (const std::wstring& error) { status(error);return false; }
      catch (...) { status(L"표시 이미지 두 개를 준비하지 못했습니다.");return false; }
    if (!emptyImage || !filledImage) return false;
    const auto previousObjects=sceneManager_.copyObjects();
    const auto previousSelection=selectionManager_.ids();
    const auto previousGraph=sceneManager_.graph();const auto previousIndex=selectionManager_.primaryIndex();
    auto objects=previousObjects;auto graph=previousGraph;
    const auto rootId=sceneManager_.reserveId();
    auto bar=(experience?SceneObject::createImage(rootId):SceneObject::createGroup(rootId));
    bar.object.x=screen_.width()/2;bar.object.y=screen_.height()/2;
    if (const auto* primary=screen_.monitor({})) bar.object.monitorId=primary->id;
    bar.object.width=style==IndicatorBarStyle::Experience?182:300;
    bar.object.height=style==IndicatorBarStyle::Experience?5:30;bar.object.sizeExplicit=true;
    bar.custom.indicatorBar.emplace();
    bar.basic.animation.emplace();
    bar.basic.animation->value={Ease::Smoothstep,0,1000};
    if (experience) {
        bar.custom.indicatorBar->kind=IndicatorBarKind::Experience;
        bar.basic.image->width=182;bar.basic.image->height=5;
        bar.basic.image->image=emptyImage;bar.basic.image->path=emptyImage->storagePath;bar.basic.image->label=pair[0];
        auto filled=SceneObject::createImage(sceneManager_.reserveId());
        filled.object.width=182;filled.object.height=5;filled.object.sizeExplicit=true;
        filled.object.dragEnabled=false;filled.object.leftClickAllowed=false;filled.object.dragAllowed=false;filled.object.rightClickAllowed=false;filled.object.loadOrder=bar.object.loadOrder+1;
        filled.basic.image->width=182;filled.basic.image->height=5;
        filled.basic.image->image=filledImage;filled.basic.image->path=filledImage->storagePath;filled.basic.image->label=pair[1];
        bar.custom.indicatorBar->cells.push_back({rootId,rootId,filled.id});
        if (!graph.add(rootId) || !graph.add(filled.id) ||
            !graph.connect(rootId,filled.id)) return false;
        objects.push_back(std::move(filled));
    } else {
    auto& group=*bar.slotGroup();
    group.countX=count;group.countY=1;
    group.cellWidth=30;group.cellHeight=30;
    bar.custom.indicatorBar->cells.resize(count);
    if (singleImage) {
        bar.custom.indicatorBar->kind=IndicatorBarKind::Air;
        bar.basic.inputGroup.emplace();
        bar.custom.indicatorBar->emptyImagePath=emptyImage->storagePath;
        bar.basic.animation->value.ease=Ease::Off;
    }
    if (!graph.add(rootId)) return false;
    for (unsigned index=0;index<count;++index) {
        if (singleImage) {
            auto image=SceneObject::createImage(sceneManager_.reserveId());
            image.object.x=(double(index)-4.5)*30;
            image.object.width=30;
            image.object.height=30;image.object.sizeExplicit=true;
            image.object.dragEnabled=false;image.object.leftClickAllowed=false;image.object.dragAllowed=false;image.object.rightClickAllowed=false;
            image.basic.image->width=image.object.width;image.basic.image->height=image.object.height;
            image.basic.image->image=filledImage;image.basic.image->path=filledImage->storagePath;image.basic.image->label=pair[1];
            if (!graph.add(image.id) || !graph.connect(rootId,image.id)) return false;
            group.cells[{index,0}]=image.id;
            if (!index) group.templateId=image.id;
            bar.custom.indicatorBar->cells[index]={image.id,0,image.id};
            objects.push_back(std::move(image));
            continue;
        }
        auto cell=SceneObject::create(sceneManager_.reserveId());
        cell.object.x=(double(index)-4.5)*30;cell.object.width=30;cell.object.height=30;cell.object.sizeExplicit=true;
        auto empty=SceneObject::createImage(sceneManager_.reserveId());
        auto filled=SceneObject::createImage(sceneManager_.reserveId());
        for (auto* image:{&empty,&filled}) {
            image->object.width=30;image->object.height=30;image->object.sizeExplicit=true;
            image->object.dragEnabled=false;image->object.leftClickAllowed=false;image->object.dragAllowed=false;image->object.rightClickAllowed=false;
            image->basic.image->width=30;image->basic.image->height=30;
        }
        empty.basic.image->image=emptyImage;empty.basic.image->path=emptyImage->storagePath;empty.basic.image->label=pair[0];
        filled.basic.image->image=filledImage;filled.basic.image->path=filledImage->storagePath;filled.basic.image->label=pair[1];
        empty.object.loadOrder=0;filled.object.loadOrder=1;
        if (!graph.add(cell.id) || !graph.add(empty.id) ||
            !graph.add(filled.id) || !graph.connect(rootId,cell.id) ||
            !graph.connect(cell.id,empty.id) || !graph.connect(cell.id,filled.id)) return false;
        group.cells[{index,0}]=cell.id;
        if (index==0) group.templateId=cell.id;
        bar.custom.indicatorBar->cells[index]={cell.id,empty.id,filled.id};
        objects.push_back(std::move(cell));objects.push_back(std::move(empty));objects.push_back(std::move(filled));
    }
    }
    objects.push_back(std::move(bar));
    const auto rollback=[&] {
        sceneManager_.replaceScene(previousObjects,previousGraph);
        selectionManager_.setPrimaryIndex(previousIndex);selectionManager_.setIds(previousSelection);
        sceneCache_.invalidateStructure();synchronizeScene();fields();
    };
    sceneManager_.replaceScene(std::move(objects),std::move(graph));
    selectionManager_.setPrimaryIndex(sceneManager_.objectCount()-1);selectionManager_.setIds({rootId});
    sceneCache_.invalidateStructure();presentation_.invalidate();
    if (!synchronizeScene()) { rollback();status(L"표시 막대 후보를 화면에 적용하지 못했습니다.");return false; }
    selectionInformation();fields();actionFields();saveState();
    if (FAILED(projectEditSaveError_)) return false;
    status(style==IndicatorBarStyle::Experience?L"경험치 표시 막대를 추가했습니다.":L"표시 막대 10칸을 추가했습니다.");return true;
}

bool Probe::addSlot(std::optional<ObjectId> parent) {
    if (!sceneHistory_.previewApplying()) cancelProjectPreviews();
    if (packWorkspace()) { status(L"프리셋에서는 슬롯 객체를 추가할 수 없습니다. 에셋을 열어 새 개정으로 저장하세요."); return false; }
    if (closing_ || restoring_ || isolationEnabled_) return false;
    if (sceneManager_.objects().size()+1>4096) { status(L"슬롯을 추가할 객체 공간이 부족합니다(최대 4096개)."); return false; }
    if (!canAllocateObjects(1)) return false;
    const auto previousObjects=sceneManager_.copyObjects(); const auto previousGraph=sceneManager_.graph();
    const auto originalMetadata=workspaceLibraryMetadata_;
    const auto previousSelection=selectionManager_.ids(); const auto previousIndex=selectionManager_.primaryIndex();
    const auto rollback=[&] {
        sceneManager_.replaceScene(previousObjects,previousGraph); selectionManager_.setIds(previousSelection); selectionManager_.setPrimaryIndex(previousIndex);
        auto restored=workspaceSnapshot();restored.libraryMetadata=originalMetadata;
        asset_script::retainHighwater(restored,workspaceSnapshot());workspaceLibraryMetadata_=std::move(restored.libraryMetadata);
        restoring_=false; restoreQueue_.clear(); restorePendingRoots_.clear();
        sceneCache_.invalidateStructure(); synchronizeScene(); fields();
    };
    try {
        auto scene=minecraftSlot(projectResourceRoot(),screen_,sceneManager_.nextObjectId());
        cancelDrag(); ++generation_; loader_->cancel(); loadingAirEmptyRequest_.reset(); loadingBatchImage_.reset(); loading_=false;
        const auto first=sceneManager_.objects().size(); restoreCursor_=0; restoreSelection_=first; restoreQueue_.clear();
        for (const auto& saved:scene.objects) {
            auto object=restoreObject(saved); sceneManager_.observeNextObjectId(object.id+1);
            if (parent && object.id==scene.selectedId) { object.object.x=0; object.object.y=0; object.object.scale=1; }
            if (object.id==scene.selectedId) restoreSelection_=sceneManager_.objects().size();
            sceneManager_.appendObject(std::move(object));
        }
        for (const auto& link:scene.links) sceneManager_.connectObjects(link.parent,link.child);
        if (parent && !attachCreatedObject(scene.selectedId,*parent)) { rollback(); return false; }
        maintainSlots();
        if (FAILED(slotPreparationError_) || !resolveLiveChildSizes() || !synchronizeScene()) { rollback(); return false; }
        if (!synchronizeAssetScriptState()) {rollback();return false;}
        for (auto index:sceneCache_.order(sceneManager_.objects(),sceneManager_.graph(),false)) if (index>=first) restoreQueue_.push_back(index);
        restoring_=true; restoreFailures_=0; restoreImported_=true; prepareRestoreGroups(); stateUi(false); restoreNextImage(); return true;
    } catch (const std::wstring& error) { rollback(); status(error); return false; }
      catch (HRESULT hr) { rollback(); status(L"슬롯 후보를 준비하지 못했습니다. "+hresultText(hr)); return false; }
      catch (...) { rollback(); status(L"슬롯 후보를 준비하지 못했습니다."); return false; }
}
