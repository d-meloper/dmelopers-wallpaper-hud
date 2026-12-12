// Included after Probe's declaration, inside namespace hud.
void Probe::bindNativeFields() {
    const auto feedback=[this](HWND,const std::wstring& error) { if (!error.empty()) status(error); };
    nativeFields_.bind(projectFps_,[this](const FieldTarget&,const std::wstring& input) {
        const auto code=queueSettingField({{"action","settings.edit"},{"requestId",libraryRequestId()},
            {"field","fps"},{"value",libraryUtf8(input)},{"internal",true}});
        return FieldCommitResult{code,FAILED(code)?L"공통 FPS는 "+std::to_wstring(PlaybackSettings::minimumFps)+L"~"+
            std::to_wstring(PlaybackSettings::maximumFps)+L" 사이 정수이며 저장 가능한 환경이 필요합니다.":L""};
    },feedback,[this](const FieldTarget&,const std::wstring& input) {
        return FieldCommitResult{previewFps(libraryUtf8(input)),{}};
    },[this](const FieldTarget&) { cancelFpsPreview("native"); });
    nativeFields_.refresh(projectFps_,{"environment",0,0,0},std::to_wstring(clock_.fps()));
}
