// Included after Probe and common controllers, inside namespace hud.
#if !defined(WALLPAPER_HUD_STUDIO) || !WALLPAPER_HUD_STUDIO || \
    (defined(HUD_USER_BUILD) && HUD_USER_BUILD)
#error "This file requires the Wallpaper HUD Studio host."
#endif

// Included after Probe's declaration and the text scene/editor APIs, inside hud.
bool Probe::applyText(const std::optional<TextComponent>& value) {
    if (!hasSelection() || !stateReady_ || !stateWritable_ || closing_ || closeRequested_ || restoring_ ||
        isolationEnabled_ || uiFrozen_ || (value && !value->valid())) return false;
    if (selected().basic.text==value) return true;
    const auto id=selected().id;
    auto candidate=selected(); candidate.basic.text=value;
    if (candidate.basic.text && candidate.basic.text->sizeMode==TextSizeMode::Automatic && candidate.basic.childSize) {
        status(L"자동 텍스트와 자식 크기 연결은 동시에 사용할 수 없습니다.");return false;
    }
    if (candidate.basic.text && candidate.basic.text->sizeMode==TextSizeMode::Fixed) {
        if (childSizeBlocksResize(candidate,selected().object,candidate.basic.text->width,candidate.basic.text->height)) {
            status(L"자식 크기에 연결된 축은 텍스트에서 직접 편집할 수 없습니다.");return false;
        }
        if (!adjustCentreForResize(candidate.object,selected().object.width,selected().object.height,
            candidate.basic.text->width,candidate.basic.text->height)) return false;
        setObjectSize(candidate,candidate.basic.text->width,candidate.basic.text->height,true);
    }
    std::wstring error;
    try {
        std::shared_ptr<std::recursive_mutex> fontMutex;
        std::unique_lock<std::recursive_mutex> fontLock;
        if (candidate.basic.text && !candidate.basic.text->font.path.empty() && (!sceneHistory_.previewApplying() || !selected().basic.text || candidate.basic.text->font!=selected().basic.text->font)) {
            const auto root=stateFile_.empty()?favoritesPath().parent_path():std::filesystem::path(stateFile_).parent_path();
            // GC uses this same recursive mutex. Keep publication and the
            // final PreparedText font lease in one ownership boundary.
            fontMutex=profileMutex(root); fontLock=std::unique_lock(*fontMutex);
            candidate.basic.text->font=custom_resources::importSelectedTextFont(root,candidate.basic.text->font);
        }
        // File import canonicalizes the resource path and family. A font picker
        // selecting the same file again must not redraw or save the scene.
        if (candidate.basic.text==selected().basic.text) return true;
        const auto prepared=prepareObjectText(candidate,error,false,true);
        if (FAILED(prepared)) {
            projectEditSaveError_=prepared;
            status(error.empty()?L"텍스트와 폰트를 준비하지 못했습니다.":std::move(error));
            return false;
        }
    } catch (HRESULT code) {
        projectEditSaveError_=code;
        status(L"폰트 리소스를 가져오지 못했습니다. 기존 텍스트를 유지합니다. "+hresultText(code));
        return false;
    } catch (const std::wstring& message) {
        projectEditSaveError_=E_FAIL; status(message); return false;
    } catch (const std::bad_alloc&) {
        projectEditSaveError_=E_OUTOFMEMORY; status(L"텍스트를 준비할 메모리가 부족합니다."); return false;
    } catch (...) {
        projectEditSaveError_=E_FAIL; status(L"텍스트와 폰트를 준비하지 못했습니다."); return false;
    }
    cancelDrag();
    if (!installSizedObject(std::move(candidate))) {
        status(L"텍스트를 표시하지 못했습니다. 기존 텍스트를 유지합니다.");
        return false;
    }
    fields(); saveState();
    if (FAILED(projectEditSaveError_)) { refreshTextEditor(); return false; }
    auto message=value?std::wstring(L"텍스트 설정을 적용했습니다."):std::wstring(L"텍스트 컴포넌트를 제거했습니다.");
    if (hasSelection() && selected().id==id && selected().preparedText && !selected().preparedText->warning.empty())
        message+=L" "+selected().preparedText->warning;
    status(std::move(message)); refreshTextEditor(); return true;
}

bool Probe::patchText(const TextPatch& patch) {
    if (!hasSelection()) return false;
    auto next=selected().basic.text.value_or(TextComponent{});
    if (!hud::applyTextPatch(next,patch)) {
        status(L"텍스트 입력값과 범위를 확인하세요."); return false;
    }
    if (patch.property==TextProperty::Width || patch.property==TextProperty::Height) next.sizeMode=TextSizeMode::Fixed;
    if (sceneHistory_.previewApplying() && selected().basic.text!=std::optional(next)) sceneHistory_.markPreviewChanged();
    return applyText(next);
}

void Probe::openTextEditor() {
    if (packWorkspace()) { status(L"프리셋에서는 에셋 텍스트를 수정할 수 없습니다. 에셋을 열어 새 개정으로 저장하세요."); return; }
    if (!hasSelection() || !stateReady_ || !stateWritable_ || closing_ || closeRequested_ || restoring_ ||
        isolationEnabled_ || uiFrozen_) return;
    const auto id=selected().id;
    const auto owner=projectEditTarget(id);
    const bool sameOwner=textEditorObject_==id && textEditorScene_==owner.sceneId && textEditorEpoch_==owner.epoch;
    if (textEditor_.window() && !sameOwner) {
        if (textEditorScene_==workspaceSceneId_ && textEditorEpoch_==workspaceEpoch_)
            textEditor_.close(); // A normal owner change finishes its focused field.
        else textEditor_.refresh(std::nullopt); // Never flush an obsolete scene's draft.
    }
    if (!sameOwner && textEditorReceipt_) {consumeProjectCompletion(*textEditorReceipt_);textEditorReceipt_.reset();}
    auto target=std::find_if(sceneManager_.objects().begin(),sceneManager_.objects().end(),[&](const auto& object){return object.id==id;});
    if (target==sceneManager_.objects().end()) return;
    if (!target->basic.text) {
        TextComponent initial;
        if (target->basic.childSize) {
            initial.sizeMode=TextSizeMode::Fixed;
            initial.width=target->object.width;
            initial.height=target->object.height;
        }
        const auto result=applyProjectEdit(ProjectEditRequest{{id},ProjectSetText{std::move(initial)},owner});
        if (FAILED(result.code)) { status(result.message); return; }
        target=std::find_if(sceneManager_.objects().begin(),sceneManager_.objects().end(),[&](const auto& object){return object.id==id;});
        if (target==sceneManager_.objects().end() || !target->basic.text) return;
    }
    textEditorObject_=id; textEditorScene_=owner.sceneId; textEditorEpoch_=owner.epoch;
    textEditor_.open(controls_,owner,*target->basic.text,[this,owner](const TextPatch& patch,FieldEditIntent intent)->TextEditResult {
        if (owner.sceneId!=workspaceSceneId_ || owner.epoch!=workspaceEpoch_ || !textEditorObject_ ||
            *textEditorObject_!=owner.objectId || textEditorScene_!=owner.sceneId || textEditorEpoch_!=owner.epoch)
            return {HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),{},L"편집 대상 장면이 변경되었습니다."};
        if (intent==FieldEditIntent::Commit && textEditorReceipt_) {consumeProjectCompletion(*textEditorReceipt_);textEditorReceipt_.reset();}
        const auto result=applyProjectEdit(ProjectEditRequest{{owner.objectId},ProjectPatchText{patch},owner,intent});
        if (SUCCEEDED(result.code) && intent==FieldEditIntent::Commit) textEditorReceipt_=result.receipt;
        std::optional<TextComponent> accepted;
        if (owner.sceneId==workspaceSceneId_ && owner.epoch==workspaceEpoch_) {
            const auto object=std::find_if(sceneManager_.objects().begin(),sceneManager_.objects().end(),[&](const auto& current){return current.id==owner.objectId;});
            if (object!=sceneManager_.objects().end()) accepted=object->basic.text;
        }
        if (intent!=FieldEditIntent::Preview) refreshTextEditor();
        return {result.code,std::move(accepted),result.message};
    });
    if (!textEditor_.window()) {
        textEditorObject_.reset(); textEditorScene_.clear(); textEditorEpoch_=0;
        status(L"텍스트 편집창을 열지 못했습니다."); return;
    }
    const auto* binding=activeChildSizeBinding(*target);
    textEditor_.setBoundAxes(binding && binding->widthEnabled,binding && binding->heightEnabled);
    refreshTextEditor();
}
void Probe::refreshTextEditor() {
    if (!studioValidationLive() || sceneHistory_.previewApplying()) return;
    if (textEditorReceipt_) {
        const auto completion=projectEditCompletion(*textEditorReceipt_);
        if (!textEditor_.window() || completion.durable || FAILED(completion.code)) {
            consumeProjectCompletion(*textEditorReceipt_);textEditorReceipt_.reset();
        }
    }
    if (!textEditor_.window()) {
        textEditorObject_.reset(); textEditorScene_.clear(); textEditorEpoch_=0; return;
    }
    if (!textEditorObject_ || textEditorScene_!=workspaceSceneId_ || textEditorEpoch_!=workspaceEpoch_) {
        textEditor_.refresh(std::nullopt);
        textEditorObject_.reset(); textEditorScene_.clear(); textEditorEpoch_=0; return;
    }
    const auto target=std::find_if(sceneManager_.objects().begin(),sceneManager_.objects().end(),[&](const auto& object){return object.id==*textEditorObject_;});
    if (target==sceneManager_.objects().end() || !target->basic.text) {
        textEditor_.refresh(std::nullopt);
        textEditorObject_.reset(); textEditorScene_.clear(); textEditorEpoch_=0; return;
    }
    std::wstring saved;
    if (!stateWritable_) saved=L"저장 중단 · 읽기 전용";
    else if (FAILED(projectSaveError_)) saved=L"저장 실패 · 마지막 정상 장면을 유지합니다.";
    else if (stateDirty_) saved=L"저장 중";
    else saved=L"저장됨";
    if (target->preparedText && !target->preparedText->warning.empty()) saved+=L" · "+target->preparedText->warning;
    auto confirmed=target->basic.text;
    if (const auto* preview=sceneHistory_.previewBase()) for (const auto& object:preview->objects) if (object.id==target->id) { confirmed=object.basic.text; break; }
    textEditor_.refresh(std::move(confirmed),saved);
    const auto* binding=activeChildSizeBinding(*target);
    textEditor_.setBoundAxes(binding && binding->widthEnabled,binding && binding->heightEnabled);
    textEditor_.setPreviewing(sceneHistory_.hasPreview());
}

void Probe::refreshStudioChildSizeEditor(const std::set<ObjectId>& changed) {
    if (!restoring_ && textEditorObject_ && changed.contains(*textEditorObject_)) refreshTextEditor();
}
