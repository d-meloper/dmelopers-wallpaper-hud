// Included inside ProjectStatusPanel; the host supplies this asset's choices.
void appendParticleDialogFields(std::vector<ProjectComponentDialogField>& fields) {
    if (!document_.object || document_.targets.size()!=1 || !document_.object->basic.particlePlayback) return;
    const auto& id=document_.object->basic.particlePlayback->particleId;
    std::wstring display=id.empty()?L"연결 없음":std::wstring(id.begin(),id.end());
    if (particlePlaybackOptions_) for (const auto& entry:particlePlaybackOptions_(document_.object->id))
        if (entry.first==id) { display=entry.second;break; }
    const std::wstring input(id.begin(),id.end());
    dialogValues_.push_back({Field::Name,0,0,input,L"대상 파티클",true,{}});
    fields.push_back({L"대상 파티클",display,input,true,false,false,L"파티클 선택…"});
    dialogValues_.push_back({Field::Name,0,0,L"",L"재생 호출",false,{}});
    fields.push_back({L"재생 호출",L"에셋 스크립트의 클릭 선언에서 재생합니다.",L"",false,false,false});
}

std::wstring applyParticleDialogTarget(const std::wstring& input) {
    if (!editHandler_ || !objectCommandsEnabled_ || !document_.object || document_.targets.size()!=1 ||
        !document_.object->basic.particlePlayback || pendingSelection_) return L"편집 대상을 다시 선택하세요.";
    auto particleId=narrowParticleId(input);
    if (!particleId) return L"파티클 식별자를 확인하세요.";
    ParticlePlaybackComponent component{std::move(*particleId)};
    if (!component.valid()) return L"파티클 식별자를 확인하세요.";
    const FieldTarget target{document_.scene,document_.generation,document_.epoch,document_.object->id};
    const auto result=editHandler_(ProjectEditRequest{document_.targets,
        ProjectEditComponent{ComponentType::ParticlePlayback,ComponentOperation::Update,std::move(component)},target},
        target.sceneId,target.generation);
    if (FAILED(result.code) || result.phase==ProjectEditPhase::Rejected)
        return result.message.empty()?L"재생 대상을 저장하지 못했습니다.":result.message;
    setText(hint_,result.durable?L"저장됨":L"적용됨 · 저장 결과는 상단 상태 확인");
    return {};
}

void chooseParticleDialogTarget(std::size_t index) {
    if (!componentDialog_.isOpen() || !dialogGroup_ || *dialogGroup_!=DialogGroup::ParticlePlayback ||
        !document_.object || document_.targets.size()!=1 || index>=dialogValues_.size() ||
        dialogValues_[index].label!=L"대상 파티클" || !particlePlaybackOptions_) return;
    const FieldTarget target{document_.scene,document_.generation,document_.epoch,document_.object->id};
    const auto choices=particlePlaybackOptions_(target.objectId);
    const auto menu=CreatePopupMenu();if (!menu) return;
    AppendMenuW(menu,MF_STRING,1,L"연결 없음");
    for (std::size_t i=0;i<choices.size();++i) AppendMenuW(menu,MF_STRING,i+2,choices[i].second.c_str());
    POINT point{};GetCursorPos(&point);
    const auto selected=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_NONOTIFY,point.x,point.y,0,componentDialog_.handle(),nullptr);
    DestroyMenu(menu);
    if (!selected || !document_.object || document_.scene!=target.sceneId || document_.epoch!=target.epoch ||
        document_.object->id!=target.objectId) return;
    const auto chosen=static_cast<std::size_t>(selected-1);
    if (chosen>choices.size()) return;
    const auto id=chosen?choices[chosen-1].first:std::string{};
    componentDialog_.applyPickedValue(index,std::wstring(id.begin(),id.end()));
}
