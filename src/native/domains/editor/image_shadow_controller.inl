// Included after Probe and common controllers, inside namespace hud.
#if !defined(WALLPAPER_HUD_STUDIO) || !WALLPAPER_HUD_STUDIO || \
    (defined(HUD_USER_BUILD) && HUD_USER_BUILD)
#error "This file requires the Wallpaper HUD Studio host."
#endif

// Included after Probe's declaration and native project-edit APIs, inside hud.
namespace {
ImageEditorProperties imageEditorPropertySnapshot(const SceneObject& object) {
    ImageEditorProperties result;
    if (!object.basic.image) return result;
    const auto& image=*object.basic.image;
    result.enabled=object.componentEnabled(ComponentType::Image);
    result.sharedAvailable=!image.path.empty();
    result.values={image.path,editableNumber(image.offsetX),editableNumber(image.offsetY),editableNumber(image.scale),
        editableNumber(image.cropTop),editableNumber(image.cropBottom),editableNumber(image.cropLeft),editableNumber(image.cropRight),
        std::to_wstring(image.pixelGrid),image.animation?L"1":L"0",editableNumber(image.animation?image.animation->playback.speed:1.0),image.flipX?L"1":L"0",image.flipY?L"1":L"0"};
    return result;
}
}
bool Probe::patchImageShadow(const ImageShadowPatch& patch) {
    const auto* current=editableImageObject();
    if (!current || !current->basic.image) return false;
    auto next=*current->basic.image;
    if (!hud::applyImageShadowPatch(next.shadow,patch)) {
        status(L"이미지 그림자 입력값과 범위를 확인하세요.");return false;
    }
    if (next.shadow==current->basic.image->shadow) return true;
    const auto id=current->id;
    const auto previous=*current->basic.image;
    if (sceneHistory_.previewApplying()) sceneHistory_.markPreviewChanged();
    sceneManager_.setVisual(id,std::move(next));
    const auto invalidate=[&] {
        sceneCache_.invalidateObject(id);sceneCache_.invalidateGeometry(id);
        presentation_.invalidate();editorRenderCache_.clear();
    };
    invalidate();
    if (!synchronizeScene()) {
        sceneManager_.setVisual(id,previous);invalidate();synchronizeScene();
        status(L"이미지 그림자를 표시하지 못했습니다. 기존 설정을 유지합니다.");return false;
    }
    fields();saveState();
    if (FAILED(projectEditSaveError_)) {refreshImageEditor();return false;}
    status(L"이미지 그림자 설정을 적용했습니다.");refreshImageEditor();return true;
}

bool Probe::setImageFilterMode(ImageFilterMode value) {
    const auto* current=editableImageObject();
    if (!current || !current->basic.image || !validImageFilterMode(value)) {
        status(L"이미지 축소 방식을 확인하세요.");return false;
    }
    if (current->basic.image->filterMode==value) return true;
    const auto id=current->id;
    const auto previous=*current->basic.image;
    auto next=previous;next.filterMode=value;
    sceneManager_.setVisual(id,std::move(next));
    const auto invalidate=[&] {
        sceneCache_.invalidateObject(id);sceneCache_.invalidateGeometry(id);
        presentation_.invalidate();editorRenderCache_.clear();
    };
    invalidate();
    if (!synchronizeScene()) {
        sceneManager_.setVisual(id,previous);invalidate();synchronizeScene();
        status(L"이미지 축소 방식을 표시하지 못했습니다. 기존 설정을 유지합니다.");return false;
    }
    fields();saveState();
    if (FAILED(projectEditSaveError_)) {refreshImageEditor();return false;}
    status(L"이미지 축소 방식을 적용했습니다.");refreshImageEditor();return true;
}

bool Probe::setImageNineSlice(const ImageNineSlice& value) {
    const auto* current=editableImageObject();
    if (!current || !current->basic.image) return false;
    const auto& visual=*current->basic.image;
    if (!validImageNineSliceDensity(value)) {
        status(L"9 슬라이스 모서리 밀도 배율은 0 이상 100 이하의 숫자로 입력하세요.");return false;
    }
    if (visual.nineSlice==value) return true;
    if (value.enabled && visual.image && !visual.image->atlas.empty()) {
        status(L"GIF에는 9 슬라이스를 사용할 수 없습니다.");return false;
    }
    if (value.enabled && (visual.pixelGrid!=0 || current->custom.clock ||
        (visual.image && visual.image->atlas.empty() &&
            !validImageNineSlice(value,visual.image->width,visual.image->height)) ||
        (!visual.image && !visual.nineSlice.enabled))) {
        status(L"9 슬라이스 경계와 원본 이미지 크기 또는 고정 픽셀 격자를 확인하세요.");return false;
    }
    const auto id=current->id;
    const auto previous=visual;
    auto next=previous;next.nineSlice=value;
    sceneManager_.setVisual(id,std::move(next));
    const auto invalidate=[&] {
        sceneCache_.invalidateObject(id);sceneCache_.invalidateGeometry(id);
        presentation_.invalidate();editorRenderCache_.clear();
    };
    invalidate();
    if (!synchronizeScene()) {
        sceneManager_.setVisual(id,previous);invalidate();synchronizeScene();
        status(L"9 슬라이스를 표시하지 못했습니다. 기존 설정을 유지합니다.");return false;
    }
    fields();saveState();
    if (FAILED(projectEditSaveError_)) {refreshImageEditor();return false;}
    status(L"9 슬라이스 설정을 적용했습니다.");refreshImageEditor();return true;
}

bool Probe::patchImageNineSlice(const ImageNineSlicePatch& patch) {
    const auto* current=editableImageObject();
    if (!current || !current->basic.image) return false;
    auto next=current->basic.image->nineSlice;
    if (!applyImageNineSlicePatch(next,patch)) return false;
    return setImageNineSlice(next);
}

void Probe::followImageEditorSelection(bool sceneSelection) {
    if (!imageEditor_.window()) return;
    std::optional<FieldTarget> target;
    if (sceneSelection || settingsTab_!=0) {
        if (hasSelection() && selected().basic.image) target=projectEditTarget(selected().id);
    } else target=projectStatus_.imageTarget();
    if (target && target->sceneId==workspaceSceneId_ && target->epoch==workspaceEpoch_) {
        if (imageEditorObject_==target->objectId && imageEditorScene_==target->sceneId && imageEditorEpoch_==target->epoch) {
            refreshImageEditor();return;
        }
        openImageEditor(*target,false);
        if (imageEditorObject_==target->objectId && imageEditorScene_==target->sceneId && imageEditorEpoch_==target->epoch) return;
    }
    const bool flush=imageEditorScene_==workspaceSceneId_ && imageEditorEpoch_==workspaceEpoch_;
    imageEditor_.showSelectionPrompt(flush);
    if (imageEditorReceipt_) {consumeProjectCompletion(*imageEditorReceipt_);imageEditorReceipt_.reset();}
    imageEditorObject_.reset();imageEditorScene_.clear();imageEditorEpoch_=0;
}

void Probe::openImageEditor(const FieldTarget& target,bool requireViewedTarget) {
    if (packWorkspace()) { status(L"프리셋에서는 에셋 이미지를 수정할 수 없습니다. 에셋을 열어 새 개정으로 저장하세요."); return; }
    if (!stateReady_ || !stateWritable_ || closing_ || closeRequested_ || restoring_ || loading_ ||
        libraryBusy_ || isolationEnabled_ || uiFrozen_ || !IsWindowEnabled(controls_) ||
        target.sceneId!=workspaceSceneId_ || target.epoch!=workspaceEpoch_ ||
        target.generation>workspaceGeneration_) return;
    if (requireViewedTarget) {
        const auto shown=projectStatus_.imageTarget();
        if (!shown || !shown->sameOwner(target) || shown->generation!=target.generation) return;
    }
    const auto object=std::find_if(sceneManager_.objects().begin(),sceneManager_.objects().end(),
        [&](const auto& current){return current.id==target.objectId;});
    if (object==sceneManager_.objects().end() || !object->basic.image) return;
    const auto owner=projectEditTarget(target.objectId);
    const bool sameOwner=imageEditorObject_==owner.objectId && imageEditorScene_==owner.sceneId && imageEditorEpoch_==owner.epoch;
    const auto label=object->basic.image->label.empty()?L"이미지가 없습니다.":L"현재 이미지: "+object->basic.image->label;
    const auto applyPropertyEdit=[this,owner](ProjectEditValue value)->FieldCommitResult {
        if (owner.sceneId!=workspaceSceneId_ || owner.epoch!=workspaceEpoch_ || imageEditorObject_!=owner.objectId ||
            imageEditorScene_!=owner.sceneId || imageEditorEpoch_!=owner.epoch)
            return {HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"편집 대상 장면이 변경되었습니다."};
        if (imageEditorReceipt_) {consumeProjectCompletion(*imageEditorReceipt_);imageEditorReceipt_.reset();}
        const auto result=applyProjectEdit(ProjectEditRequest{{owner.objectId},std::move(value),owner});
        if (SUCCEEDED(result.code)) imageEditorReceipt_=result.receipt;
        refreshImageEditor();
        return {result.code,result.message};
    };
    imageEditor_.open(controls_,owner,object->basic.image->shadow,object->basic.image->filterMode,
        object->basic.image->nineSlice,imageEditorPropertySnapshot(*object),object->basic.image->image?object->basic.image->image->width:0,
        object->basic.image->image?object->basic.image->image->height:0,object->basic.image->image,label,
        object->basic.image->image && !loading_,
        [this,owner](const ImageShadowPatch& patch,FieldEditIntent intent)->ImageEditResult {
            if (owner.sceneId!=workspaceSceneId_ || owner.epoch!=workspaceEpoch_ ||
                imageEditorObject_!=owner.objectId || imageEditorScene_!=owner.sceneId || imageEditorEpoch_!=owner.epoch)
                return {HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),{},L"편집 대상 장면이 변경되었습니다."};
            if (intent==FieldEditIntent::Commit && imageEditorReceipt_) {
                consumeProjectCompletion(*imageEditorReceipt_);imageEditorReceipt_.reset();
            }
            const auto result=applyProjectEdit(ProjectEditRequest{{owner.objectId},ProjectPatchImageShadow{patch},owner,intent});
            if (SUCCEEDED(result.code) && intent==FieldEditIntent::Commit) imageEditorReceipt_=result.receipt;
            std::optional<ImageShadow> accepted;
            if (owner.sceneId==workspaceSceneId_ && owner.epoch==workspaceEpoch_) {
                const auto found=std::find_if(sceneManager_.objects().begin(),sceneManager_.objects().end(),
                    [&](const auto& current){return current.id==owner.objectId;});
                if (found!=sceneManager_.objects().end() && found->basic.image) accepted=found->basic.image->shadow;
            }
            if (intent!=FieldEditIntent::Preview) refreshImageEditor();
            return {result.code,std::move(accepted),result.message};
        },[this,owner](ImageFilterMode value)->ImageFilterEditResult {
            if (owner.sceneId!=workspaceSceneId_ || owner.epoch!=workspaceEpoch_ ||
                imageEditorObject_!=owner.objectId || imageEditorScene_!=owner.sceneId || imageEditorEpoch_!=owner.epoch)
                return {HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),{},L"편집 대상 장면이 변경되었습니다."};
            if (imageEditorReceipt_) {consumeProjectCompletion(*imageEditorReceipt_);imageEditorReceipt_.reset();}
            const auto result=applyProjectEdit(ProjectEditRequest{{owner.objectId},ProjectSetImageFilterMode{value},owner});
            if (SUCCEEDED(result.code)) imageEditorReceipt_=result.receipt;
            std::optional<ImageFilterMode> accepted;
            if (owner.sceneId==workspaceSceneId_ && owner.epoch==workspaceEpoch_) {
                const auto found=std::find_if(sceneManager_.objects().begin(),sceneManager_.objects().end(),
                    [&](const auto& current){return current.id==owner.objectId;});
                if (found!=sceneManager_.objects().end() && found->basic.image) accepted=found->basic.image->filterMode;
            }
            refreshImageEditor();
            return {result.code,accepted,result.message};
        },[this,owner](const ImageNineSlicePatch& patch)->ImageNineSliceEditResult {
            if (owner.sceneId!=workspaceSceneId_ || owner.epoch!=workspaceEpoch_ ||
                imageEditorObject_!=owner.objectId || imageEditorScene_!=owner.sceneId || imageEditorEpoch_!=owner.epoch)
                return {HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),{},L"편집 대상 장면이 변경되었습니다."};
            if (imageEditorReceipt_) {consumeProjectCompletion(*imageEditorReceipt_);imageEditorReceipt_.reset();}
            const auto result=applyProjectEdit(ProjectEditRequest{{owner.objectId},ProjectPatchImageNineSlice{patch},owner});
            if (SUCCEEDED(result.code)) imageEditorReceipt_=result.receipt;
            std::optional<ImageNineSlice> accepted;
            if (owner.sceneId==workspaceSceneId_ && owner.epoch==workspaceEpoch_) {
                const auto found=std::find_if(sceneManager_.objects().begin(),sceneManager_.objects().end(),
                    [&](const auto& current){return current.id==owner.objectId;});
                if (found!=sceneManager_.objects().end() && found->basic.image) accepted=found->basic.image->nineSlice;
            }
            refreshImageEditor();
            return {result.code,accepted,result.message};
        },[this,owner] {
            return chooseImageFor(owner,L"선택한 객체에 불러올 이미지 / GIF",imageEditor_.window());
        },[this,owner]()->ImageEditResult {
            if (owner.sceneId!=workspaceSceneId_ || owner.epoch!=workspaceEpoch_ ||
                imageEditorObject_!=owner.objectId || imageEditorScene_!=owner.sceneId || imageEditorEpoch_!=owner.epoch)
                return {HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),{},L"편집 대상 장면이 변경되었습니다."};
            const auto found=std::find_if(sceneManager_.objects().begin(),sceneManager_.objects().end(),
                [&](const auto& current){return current.id==owner.objectId;});
            if (found==sceneManager_.objects().end() || !found->basic.image || !found->basic.image->image ||
                !found->basic.image->image->width || !found->basic.image->image->height ||
                isMissingResourceImage(*found->basic.image->image))
                return {HRESULT_FROM_WIN32(ERROR_NOT_FOUND),{},L"불러온 원본 이미지가 없습니다."};
            const auto& image=*found->basic.image->image;
            const auto size=imageAspectSize(found->object,image.width,image.height,activeChildSizeBinding(*found));
            if (!size) return {E_INVALIDARG,{},L"현재 객체에 원본 이미지 비율을 적용할 수 없습니다."};
            const auto [width,height]=*size;
            if (width==found->object.width && height==found->object.height) return {S_FALSE,{},{}};
            if (imageEditorReceipt_) {consumeProjectCompletion(*imageEditorReceipt_);imageEditorReceipt_.reset();}
            const auto result=applyProjectEdit(ProjectEditRequest{{owner.objectId},ProjectSetObjectSize{width,height},owner});
            if (SUCCEEDED(result.code)) {imageEditorReceipt_=result.receipt;status(L"객체의 가로세로 비율을 원본 이미지에 맞췄습니다.");}
            refreshImageEditor();
            return {result.code,{},result.message};
        },[this,owner,applyPropertyEdit](ProjectProperty property,const std::wstring& input)->FieldCommitResult {
            if (std::find(imageEditorPropertyFields.begin(),imageEditorPropertyFields.end(),property)==imageEditorPropertyFields.end())
                return {E_INVALIDARG,L"지원하지 않는 이미지 속성입니다."};
            std::wstring error;
            const auto patch=parseProjectProperty(property,input,error);
            if (!patch) return {E_INVALIDARG,error};
            if (property==ProjectProperty::ImagePath && !input.empty()) {
                if (owner.sceneId!=workspaceSceneId_ || owner.epoch!=workspaceEpoch_ || imageEditorObject_!=owner.objectId ||
                    imageEditorScene_!=owner.sceneId || imageEditorEpoch_!=owner.epoch)
                    return {HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"편집 대상 장면이 변경되었습니다."};
                const auto result=bindAssetImageSource({owner.objectId},projectEditTarget(owner.objectId),std::filesystem::path(input));
                return {result.code,result.message};
            }
            auto result=applyPropertyEdit(*patch);
            if (SUCCEEDED(result.code)) {
                const auto* current=sceneManager_.find(owner.objectId);
                if (current && current->basic.image) {
                    const auto index=static_cast<std::size_t>(std::find(imageEditorPropertyFields.begin(),imageEditorPropertyFields.end(),property)-imageEditorPropertyFields.begin());
                    result.confirmed=imageEditorPropertySnapshot(*current).values[index];
                }
            }
            return result;
        },[applyPropertyEdit](bool enabled)->FieldCommitResult {
            return applyPropertyEdit(ProjectEditComponent{ComponentType::Image,ComponentOperation::SetEnabled,enabled});
        },[this,owner]()->FieldCommitResult {
            if (owner.sceneId!=workspaceSceneId_ || owner.epoch!=workspaceEpoch_ ||
                imageEditorObject_!=owner.objectId || imageEditorScene_!=owner.sceneId || imageEditorEpoch_!=owner.epoch ||
                !stateReady_ || closing_ || closeRequested_ || restoring_ || loading_ || libraryBusy_ || uiFrozen_)
                return {HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"이미지 편집 대상이 변경되었습니다."};
            const auto* current=sceneManager_.find(owner.objectId);
            if (!current || !current->basic.image || current->basic.image->path.empty())
                return {HRESULT_FROM_WIN32(ERROR_NOT_FOUND),L"연결된 이미지가 없습니다."};
            const auto project=localProjectRoot(profile_detail::ioPath);
            const auto source=linkedAssetImageSource(project,workspaceLibraryMetadata_,owner.objectId,current->basic.image->path);
            if (!source) return {HRESULT_FROM_WIN32(ERROR_NOT_FOUND),L"원본 리소스 연결 정보가 없습니다."};
            const auto folder=source->parent_path();
            if (!std::filesystem::is_directory(profile_detail::ioPath(folder)))
                return {HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND),L"원본 리소스 폴더가 없습니다."};
            SHELLEXECUTEINFOW launch{sizeof(launch)};
            launch.fMask=SEE_MASK_FLAG_NO_UI|SEE_MASK_ASYNCOK;launch.hwnd=imageEditor_.window();
            launch.lpVerb=L"open";launch.lpFile=folder.c_str();launch.nShow=SW_SHOWNORMAL;
            if (ShellExecuteExW(&launch)) return {S_OK,{}};
            const auto error=GetLastError();
            return {HRESULT_FROM_WIN32(error?error:ERROR_OPEN_FAILED),L"원본 리소스 폴더를 열지 못했습니다."};
        });
    if (!sameOwner && imageEditorReceipt_) {consumeProjectCompletion(*imageEditorReceipt_);imageEditorReceipt_.reset();}
    if (!imageEditor_.window()) {
        imageEditorObject_.reset();imageEditorScene_.clear();imageEditorEpoch_=0;
        status(L"이미지 편집창을 열지 못했습니다.");return;
    }
    imageEditorObject_=owner.objectId;imageEditorScene_=owner.sceneId;imageEditorEpoch_=owner.epoch;
    imageEditorSceneSelection_=hasSelection()?std::optional(selected().id):std::nullopt;
    const auto clipboardCurrent=[this,owner] {
        return owner.sceneId==workspaceSceneId_ && owner.epoch==workspaceEpoch_ && imageEditorObject_==owner.objectId &&
            projectStatus_.viewedObjectId()==owner.objectId && projectStatus_.selectedObjectIds()==std::set<ObjectId>{owner.objectId};
    };
    ComponentClipboardActions clipboard;
    clipboard.copy=[this,clipboardCurrent]() -> std::wstring {
        if (!clipboardCurrent()) return L"장면 또는 선택이 변경되었습니다. 이미지 상세 설정을 다시 여세요.";
        return projectStatus_.componentClipboardActions(ComponentType::Image).copy();
    };
    clipboard.paste=[this,clipboardCurrent]() -> std::wstring {
        if (!clipboardCurrent()) return L"장면 또는 선택이 변경되었습니다. 이미지 상세 설정을 다시 여세요.";
        const auto error=projectStatus_.componentClipboardActions(ComponentType::Image).paste();refreshImageEditor();return error;
    };
    clipboard.canPaste=[this,clipboardCurrent] {
        if (!clipboardCurrent()) return false;
        return projectStatus_.componentClipboardActions(ComponentType::Image).canPaste();
    };
    imageEditor_.setClipboardActions(std::move(clipboard));
    refreshImageEditor();
}

void Probe::refreshImageEditor() {
    if (!studioValidationLive() || sceneHistory_.previewApplying()) return;
    if (imageEditorReceipt_) {
        const auto completion=projectEditCompletion(*imageEditorReceipt_);
        if (!imageEditor_.window() || completion.durable || FAILED(completion.code)) {
            consumeProjectCompletion(*imageEditorReceipt_);imageEditorReceipt_.reset();
        }
    }
    if (!imageEditor_.window()) {
        imageEditorObject_.reset();imageEditorScene_.clear();imageEditorEpoch_=0;return;
    }
    if (!imageEditorObject_ || imageEditorScene_!=workspaceSceneId_ || imageEditorEpoch_!=workspaceEpoch_) {
        imageEditor_.showSelectionPrompt(false);
        imageEditorObject_.reset();imageEditorScene_.clear();imageEditorEpoch_=0;return;
    }
    const auto target=std::find_if(sceneManager_.objects().begin(),sceneManager_.objects().end(),
        [&](const auto& current){return current.id==*imageEditorObject_;});
    if (target==sceneManager_.objects().end() || !target->basic.image) {
        imageEditor_.showSelectionPrompt(false);
        imageEditorObject_.reset();imageEditorScene_.clear();imageEditorEpoch_=0;return;
    }
    std::wstring saved;
    if (!stateWritable_) saved=L"저장 중단 · 읽기 전용";
    else if (FAILED(projectSaveError_)) saved=L"저장 실패 · 마지막 정상 장면을 유지합니다.";
    else if (stateDirty_) saved=L"저장 중";
    else saved=L"저장됨";
    auto confirmed=target->basic.image->shadow;
    auto confirmedFilter=target->basic.image->filterMode;
    auto confirmedSlice=target->basic.image->nineSlice;
    if (const auto* preview=sceneHistory_.previewBase())
        for (const auto& object:preview->objects) if (object.id==target->id && object.basic.image) {
            confirmed=object.basic.image->shadow;confirmedFilter=object.basic.image->filterMode;
            confirmedSlice=object.basic.image->nineSlice;break;
        }
    const auto label=target->basic.image->label.empty()?L"이미지가 없습니다.":L"현재 이미지: "+target->basic.image->label;
    imageEditor_.refresh(confirmed,confirmedFilter,confirmedSlice,imageEditorPropertySnapshot(*target),
        target->basic.image->image?target->basic.image->image->width:0,
        target->basic.image->image?target->basic.image->image->height:0,
        target->basic.image->image,label,target->basic.image->image && !loading_,saved);
    imageEditor_.setPreviewing(sceneHistory_.hasPreview());
}

ImageEditResult Probe::bindAssetImageSource(const std::set<ObjectId>& targets,const FieldTarget& target,
    const std::filesystem::path& supplied) {
    const auto reject=[](HRESULT code,std::wstring message)->ImageEditResult {return {code,{},std::move(message)};};
    if (!assetSceneActive() || !stateReady_ || !stateWritable_ || closing_ || closeRequested_ || restoring_ ||
        loading_ || libraryBusy_ || isolationEnabled_ || uiFrozen_ || !IsWindowEnabled(controls_) ||
        target.sceneId!=workspaceSceneId_ || target.epoch!=workspaceEpoch_ || target.generation!=workspaceGeneration_)
        return reject(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"이미지 편집 대상이 변경되었습니다.");
    if (targets.empty()) return reject(E_INVALIDARG,L"이미지 객체를 선택하세요.");
    for (const auto id:targets) {
        const auto* object=sceneManager_.find(id);
        if (!object || !object->basic.image) return reject(E_INVALIDARG,L"이미지 컴포넌트가 없는 객체가 있습니다.");
    }
    try {
        const auto project=localProjectRoot(profile_detail::ioPath);
        const auto original=assetResourceImagePath(project,supplied);
        const auto request=libraryRequestId();
        const auto assetId=libraryModel_.at("studioWorkspace").at("id").get<std::string>();
        nlohmann::json ids=nlohmann::json::array();for (const auto id:targets) ids.push_back(id);
        status(L"이미지 초안을 준비하는 중입니다. Studio 저장 시 기본 리소스에 반영됩니다.");
        settingsCommand({{"action","asset.setImageSource"},{"requestId",request},{"projectRoot",libraryUtf8(project.wstring())},
            {"assetId",assetId},{"path",libraryUtf8(original.wstring())},{"targetIds",std::move(ids)},
            {"sceneId",target.sceneId},{"expectedGeneration",target.generation}});
        if (libraryOperation_.value("requestId",std::string{})==request && libraryOperation_.value("terminal",false)) {
            const auto code=static_cast<HRESULT>(libraryOperation_.value("hresult",std::int32_t{}));
            if (FAILED(code)) return reject(code,libraryMessage_);
        }
        return {S_OK,{},{}};
    } catch (HRESULT code) {
        return reject(code,L"읽을 수 있는 PNG · JPEG · BMP · GIF 이미지 파일을 선택하세요.");
    } catch (...) { return reject(E_FAIL,L"이미지 초안을 준비하지 못했습니다."); }
}

ImageEditResult Probe::chooseAssetImageSource(const std::set<ObjectId>& targets,const FieldTarget& target,HWND owner) {
    if (!owner || !IsWindow(owner) || !assetSceneActive() || libraryBusy_ || loading_ || restoring_ || closing_ || closeRequested_ ||
        target.sceneId!=workspaceSceneId_ || target.epoch!=workspaceEpoch_ || target.generation!=workspaceGeneration_)
        return {HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),{},L"이미지 편집 대상이 변경되었습니다."};
    const auto ids=targets;
    const auto context=target;
    const bool editorOwner=owner==imageEditor_.window();
    const auto editorTarget=imageEditorObject_;
    try {
        const auto path=pickAssetResourceImage(owner,localProjectRoot(profile_detail::ioPath));
        if (!path) return {S_FALSE,{},{}};
        if ((editorOwner && (owner!=imageEditor_.window() || imageEditorObject_!=editorTarget ||
                imageEditorScene_!=context.sceneId || imageEditorEpoch_!=context.epoch)) ||
            (!editorOwner && projectStatus_.selectedObjectIds()!=ids))
            return {HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),{},L"이미지 편집 대상이 변경되어 불러오지 않았습니다."};
        return bindAssetImageSource(ids,context,*path);
    } catch (HRESULT code) {
        return {code,{},L"이미지 파일을 선택하지 못했습니다. "+hresultText(code)};
    } catch (...) { return {E_FAIL,{},L"이미지 원본 선택창을 열지 못했습니다."}; }
}

ImageEditResult Probe::chooseImageFor(FieldTarget target,const wchar_t*,HWND owner) {
    if (owner!=imageEditor_.window() || imageEditorObject_!=target.objectId || imageEditorScene_!=target.sceneId ||
        imageEditorEpoch_!=target.epoch || target.sceneId!=workspaceSceneId_ || target.epoch!=workspaceEpoch_)
        return {HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),{},L"이미지 편집 대상이 변경되었습니다."};
    return chooseAssetImageSource({target.objectId},projectEditTarget(target.objectId),owner);
}
