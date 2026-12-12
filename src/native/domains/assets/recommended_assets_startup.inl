namespace {

using RecommendedAssetsInstaller = std::function<void(std::function<void()>)>;

bool recommendedAssetsRequested() noexcept {
    const auto channel=app_update::installedChannel;
    if (channel!=app_update::Channel::stable) return false;
    wchar_t value[2]{};
    DWORD bytes=sizeof(value);
    return RegGetValueW(HKEY_CURRENT_USER,app_update::installedRegistrationKey(channel),L"RecommendedAssets",
        RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY,nullptr,value,&bytes)==ERROR_SUCCESS &&
        bytes==sizeof(value) && value[0]==L'1' && value[1]==L'\0' && app_update::isRunningInstalledApplication(channel);
}

bool recommendedAssetsCompleted(const std::filesystem::path& path) {
    profile_detail::ordinaryPath(path.parent_path(),path);
    const auto file=profile_detail::ioPath(path);
    if (!std::filesystem::exists(file)) return false;
    if (!std::filesystem::is_regular_file(file)) throw E_INVALIDARG;
    std::ifstream input(file,std::ios::binary);
    if (!input) throw E_FAIL;
    constexpr std::streamsize maxReceiptBytes=4096;
    std::array<char,maxReceiptBytes+1> bytes{};
    input.read(bytes.data(),std::ssize(bytes));
    if (input.bad() || (input.fail() && !input.eof())) throw E_FAIL;
    const auto size=input.gcount();
    if (size>maxReceiptBytes) return false;
    const auto receipt=nlohmann::json::parse(bytes.data(),bytes.data()+size,nullptr,false);
    const auto complete=receipt.find("recommendedAssetsCompleted");
    return complete!=receipt.end() && complete->is_boolean() && complete->get<bool>();
}

void beginRecommendedAssetsAtStartup(const RecommendedAssetsInstaller& install) noexcept {
    static bool checked{};
    if (std::exchange(checked,true) || !recommendedAssetsRequested()) return;
    try {
        const auto path=currentInstalledUserProfilePaths().durableRoot/L"recommended-assets.json";
        if (recommendedAssetsCompleted(path)) return;
        install([path]() noexcept {
            try {
                profile_detail::ordinaryPath(path.parent_path(),path);
                auto pending=path;
                pending+=L".pending";
                profile_detail::ordinaryPath(path.parent_path(),pending);
                profile_detail::journal(path,{{"recommendedAssetsCompleted",true}});
            } catch (...) {} // Leave the request pending if saving the receipt failed.
        });
    } catch (...) {} // Leave the request pending and continue normal startup.
}

} // namespace
