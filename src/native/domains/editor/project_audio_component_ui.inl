// Included inside ProjectStatusPanel. File work remains on LibraryService.
static std::optional<std::wstring> pickProjectAudioFile(HWND owner) {
    Microsoft::WRL::ComPtr<IFileOpenDialog> dialog;
    if (!owner || !IsWindow(owner) ||
        FAILED(CoCreateInstance(CLSID_FileOpenDialog,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&dialog)))) return {};
    const COMDLG_FILTERSPEC filters[]{{L"오디오",L"*.wav;*.mp3;*.flac;*.aac;*.m4a"},{L"모든 파일",L"*.*"}};
    if (FAILED(dialog->SetTitle(L"객체에 등록할 오디오 선택")) ||
        FAILED(dialog->SetOptions(FOS_FILEMUSTEXIST|FOS_PATHMUSTEXIST|FOS_FORCEFILESYSTEM|FOS_NOCHANGEDIR)) ||
        FAILED(dialog->SetFileTypes(2,filters)) || FAILED(dialog->Show(owner))) return {};
    Microsoft::WRL::ComPtr<IShellItem> item;
    if (FAILED(dialog->GetResult(&item))) return {};
    PWSTR raw{};
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH,&raw))) return {};
    std::wstring path=raw?raw:L"";
    CoTaskMemFree(raw);
    return path.empty()?std::nullopt:std::optional(std::move(path));
}

void appendAudioDialogFields(std::vector<ProjectComponentDialogField>& fields) {
    if (!document_.object || document_.targets.size()!=1 || !document_.object->basic.audioPlayback) return;
    const auto& audio=*document_.object->basic.audioPlayback;
    if (!audio.playlistId.empty()) {
        dialogValues_.push_back({Field::Name,0,0,L"",L"재생목록",false,{}});
        fields.push_back({L"재생목록",textWide(audio.playlistId),L"",false,false,false});
        return;
    }
    const auto& path=audio.path;
    dialogValues_.push_back({Field::Name,0,0,path,L"오디오 파일",true,{}});
    fields.push_back({L"오디오 파일",path.empty()?L"연결 없음":path,path,true,false,false,L"오디오 선택…"});
    dialogValues_.push_back({Field::Name,0,0,L"",L"재생 방식",false,{}});
    fields.push_back({L"재생 방식",L"명시적 재생 요청으로 재생 · 등록만으로 소리가 나지 않습니다.",L"",false,false,false});
}

std::wstring applyAudioDialogPath(const std::wstring& input) {
    if (!editHandler_ || !objectCommandsEnabled_ || !document_.object ||
        document_.targets.size()!=1 || !document_.object->basic.audioPlayback || pendingSelection_)
        return L"오디오 대상이 변경되었습니다. 편집창을 다시 여세요.";
    AudioPlaybackComponent audio{input};
    if (!audio.valid()) return L"오디오 파일 경로를 확인하세요.";
    const FieldTarget target{document_.scene,document_.generation,document_.epoch,document_.object->id};
    const auto result=editHandler_(ProjectEditRequest{document_.targets,
        ProjectEditComponent{ComponentType::AudioPlayback,ComponentOperation::Update,std::move(audio)},target},
        target.sceneId,target.generation);
    if (FAILED(result.code) || result.phase==ProjectEditPhase::Rejected)
        return result.message.empty()?L"음원을 등록하지 못했습니다. 기존 연결을 유지합니다.":result.message;
    setText(hint_,result.durable?L"저장됨":result.phase==ProjectEditPhase::Queued?
        L"음원 준비 중 · 저장 결과는 상단 상태 확인":L"적용됨 · 저장 결과는 상단 상태 확인");
    return {};
}

void chooseAudioDialogFile(std::size_t index) {
    if (!componentDialog_.isOpen() || !dialogGroup_ || *dialogGroup_!=DialogGroup::AudioPlayback ||
        !document_.object || document_.targets.size()!=1 || index>=dialogValues_.size() ||
        dialogValues_[index].label!=L"오디오 파일") return;
    const FieldTarget target{document_.scene,document_.generation,document_.epoch,document_.object->id};
    const auto path=pickProjectAudioFile(componentDialog_.handle());
    if (!path) return;
    if (!document_.object || document_.scene!=target.sceneId || document_.epoch!=target.epoch ||
        document_.object->id!=target.objectId || !dialogGroup_ || *dialogGroup_!=DialogGroup::AudioPlayback ||
        index>=dialogValues_.size() || dialogValues_[index].label!=L"오디오 파일") {
        componentDialog_.showError(L"장면 또는 대상이 변경되었습니다. 음원을 다시 선택하세요.");return;
    }
    componentDialog_.applyPickedValue(index,*path);
}
