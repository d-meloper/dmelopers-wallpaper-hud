#pragma once
#include "profile_transaction.hpp"
#include "native/domains/assets/asset_library.hpp"
#include <shobjidl.h>
#include <shlobj.h>
#include <wrl/client.h>
#include <atomic>
#include <filesystem>
#include <memory>
#include <optional>

namespace hud {
class AssetResourcePickerEvents final : public IFileDialogEvents {
public:
    explicit AssetResourcePickerEvents(std::filesystem::path root):root_(std::move(root)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id,void** result) override {
        if (!result) return E_POINTER;
        *result=nullptr;
        if (id!=IID_IUnknown && id!=IID_IFileDialogEvents) return E_NOINTERFACE;
        *result=static_cast<IFileDialogEvents*>(this);AddRef();return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++references_; }
    ULONG STDMETHODCALLTYPE Release() override { const auto remaining=--references_;if (!remaining) delete this;return remaining; }
    HRESULT STDMETHODCALLTYPE OnFileOk(IFileDialog* picker) override {
        Microsoft::WRL::ComPtr<IShellItem> item;
        return SUCCEEDED(picker->GetResult(&item)) && allowed(item.Get(),true)?S_OK:S_FALSE;
    }
    HRESULT STDMETHODCALLTYPE OnFolderChanging(IFileDialog*,IShellItem* folder) override { return allowed(folder)?S_OK:E_ACCESSDENIED; }
    HRESULT STDMETHODCALLTYPE OnFolderChange(IFileDialog*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnSelectionChange(IFileDialog*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnShareViolation(IFileDialog*,IShellItem*,FDE_SHAREVIOLATION_RESPONSE* response) override {
        if (response) *response=FDESVR_DEFAULT;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnTypeChange(IFileDialog*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnOverwrite(IFileDialog*,IShellItem*,FDE_OVERWRITE_RESPONSE* response) override {
        if (response) *response=FDEOR_DEFAULT;return S_OK;
    }
private:
    bool allowed(IShellItem* item,bool file=false) const {
        if (!item) return false;
        PWSTR raw{};
        const auto code=item->GetDisplayName(SIGDN_FILESYSPATH,&raw);
        std::unique_ptr<wchar_t,decltype(&CoTaskMemFree)> text(raw,&CoTaskMemFree);
        if (FAILED(code) || !text) return false;
        try {
            const auto path=profile_detail::normalized(text.get());
            if (file) { (void)assetResourceImagePath(root_,path);return true; }
            profile_detail::ordinaryPath(path.root_path(),path);
            return std::filesystem::is_directory(profile_detail::ioPath(path));
        } catch (...) { return false; }
    }
    std::atomic<ULONG> references_{1};
    std::filesystem::path root_;
};

inline std::optional<std::filesystem::path> pickAssetResourceImage(HWND owner,const std::filesystem::path& project) {
    const auto root=profile_detail::normalized(project/L"@AssetResources");
    profile_detail::ordinaryPath(project,root);
    if (!std::filesystem::is_directory(profile_detail::ioPath(root))) throw HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND);
    const auto check=[](HRESULT code) {if (FAILED(code)) throw code;};
    Microsoft::WRL::ComPtr<IFileOpenDialog> picker;
    check(CoCreateInstance(CLSID_FileOpenDialog,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&picker)));
    const COMDLG_FILTERSPEC formats[]{{L"이미지 (PNG · JPEG · BMP · GIF)",L"*.png;*.jpg;*.jpeg;*.bmp;*.gif"}};
    check(picker->SetFileTypes(1,formats));
    check(picker->SetOptions(FOS_FILEMUSTEXIST|FOS_PATHMUSTEXIST|FOS_FORCEFILESYSTEM|FOS_NOCHANGEDIR|FOS_STRICTFILETYPES));
    check(picker->SetTitle(L"이미지 불러오기"));
    Microsoft::WRL::ComPtr<IShellItem> folder;
    check(SHCreateItemFromParsingName(root.c_str(),nullptr,IID_PPV_ARGS(&folder)));
    // Keep the native recent-folder history; this is only the initial fallback.
    check(picker->SetDefaultFolder(folder.Get()));
    Microsoft::WRL::ComPtr<IFileDialogEvents> events;events.Attach(new AssetResourcePickerEvents(project));
    DWORD cookie{};check(picker->Advise(events.Get(),&cookie));
    struct Subscription {IFileDialog* picker;DWORD cookie;~Subscription(){picker->Unadvise(cookie);}} subscription{picker.Get(),cookie};
    const auto code=picker->Show(owner);
    if (code==HRESULT_FROM_WIN32(ERROR_CANCELLED)) return {};
    check(code);Microsoft::WRL::ComPtr<IShellItem> selection;check(picker->GetResult(&selection));
    PWSTR raw{};check(selection->GetDisplayName(SIGDN_FILESYSPATH,&raw));
    std::unique_ptr<wchar_t,decltype(&CoTaskMemFree)> path(raw,&CoTaskMemFree);
    if (!path) throw E_FAIL;
    return assetResourceImagePath(project,std::filesystem::path(path.get()));
}
}
