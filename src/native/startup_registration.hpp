#pragma once
#include "profile_transaction.hpp"
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>
#include <array>

namespace hud {
// Windows owns this preference. Each host/profile has one startup shortcut;
// environment.json and preset declarations do not duplicate its state.
class StartupRegistration {
public:
    void initialize(const std::filesystem::path& profile,const std::wstring& stateFile) {
        try {
            std::vector<wchar_t> path(32768);
            const auto length=GetModuleFileNameW(nullptr,path.data(),static_cast<DWORD>(path.size()));
            if (!length || length>=path.size()) throw HRESULT_FROM_WIN32(GetLastError());
            executable_=std::wstring(path.data(),length);
#if WALLPAPER_HUD_STUDIO
            arguments_=L"--image-probe";
            if (!stateFile.empty()) arguments_+=L" --probe-state-file \""+std::filesystem::absolute(stateFile).wstring()+L"\"";
            const std::wstring name=L"DMeloper's Wallpaper HUD Studio ";
#else
            (void)stateFile;
            const std::wstring name=L"DMeloper's Wallpaper HUD ";
#endif
            const auto identity=profile_detail::utf8(std::filesystem::absolute(profile).lexically_normal().wstring());
            profile_detail::Digest digest; digest.add(identity.data(),identity.size());
            const auto hash=digest.finish();
            PWSTR folder{};
            const auto code=SHGetKnownFolderPath(FOLDERID_Startup,KF_FLAG_DONT_VERIFY,nullptr,&folder);
            const std::unique_ptr<wchar_t,decltype(&CoTaskMemFree)> owned(folder,CoTaskMemFree);
            if (FAILED(code)) throw code;
            shortcut_=std::filesystem::path(folder)/(name+std::wstring(hash.begin(),hash.end())+L".lnk");
            refresh();
            // Keep an already-enabled shortcut on the current installed/dev build.
            if (enabled()) setEnabled(true);
        } catch (...) { state_=State::unavailable; }
    }
    void refresh() {
        state_=State::unavailable;
        if (shortcut_.empty()) return;
        const auto attributes=GetFileAttributesW(profile_detail::ioPath(shortcut_).c_str());
        const bool shortcutExists=attributes!=INVALID_FILE_ATTRIBUTES;
        if (!shortcutExists) {
            const auto error=GetLastError();
            if (error!=ERROR_FILE_NOT_FOUND && error!=ERROR_PATH_NOT_FOUND) return;
        } else {
            if (attributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)) return;
#if !WALLPAPER_HUD_STUDIO && HUD_DISTRIBUTION_BUILD
            if (!ownsShortcut()) { state_=State::ownershipConflict; return; }
#endif
        }

        // Windows owns approval for this shortcut name, even after the link is removed.
        const auto approvedState=shortcutExists?State::enabled:State::disabled;
        std::array<BYTE,12> approval{};
        DWORD size=static_cast<DWORD>(approval.size());
        const auto result=RegGetValueW(HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\StartupFolder",
            shortcut_.filename().c_str(),RRF_RT_REG_BINARY|RRF_SUBKEY_WOW6464KEY,nullptr,approval.data(),&size);
        if (result==ERROR_FILE_NOT_FOUND || result==ERROR_PATH_NOT_FOUND) { state_=approvedState; return; }
        state_=State::unknownApproval;
        if (result!=ERROR_SUCCESS || size!=approval.size() || approval[1] || approval[2] || approval[3]) return;
        if (approval[0]==2) state_=approvedState;
        else if (approval[0]==3) state_=State::windowsDisabled;
    }
    bool available() const { return state_==State::enabled || state_==State::disabled; }
    bool enabled() const { return state_==State::enabled; }
    const char* status() const {
        switch (state_) {
        case State::enabled: return "enabled";
        case State::disabled: return "disabled";
        case State::windowsDisabled: return "windowsDisabled";
        case State::unknownApproval: return "unknownApproval";
        case State::ownershipConflict: return "ownershipConflict";
        default: return "unavailable";
        }
    }
    HRESULT setEnabled(bool enabled) {
        refresh();
        if (!available()) return E_ACCESSDENIED;
        if (!enabled) {
            if (!DeleteFileW(profile_detail::ioPath(shortcut_).c_str())) {
                const auto error=GetLastError();
                if (error!=ERROR_FILE_NOT_FOUND && error!=ERROR_PATH_NOT_FOUND) return HRESULT_FROM_WIN32(error);
            }
            state_=State::disabled; return S_OK;
        }
        std::filesystem::path temporary;
        try {
            Microsoft::WRL::ComPtr<IShellLinkW> link;
            auto code=CoCreateInstance(CLSID_ShellLink,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&link));
            if (FAILED(code)) return code;
            if (FAILED(code=link->SetPath(executable_.c_str())) ||
                FAILED(code=link->SetArguments(arguments_.c_str())) ||
                FAILED(code=link->SetWorkingDirectory(executable_.parent_path().c_str())) ||
                FAILED(code=link->SetShowCmd(SW_SHOWNORMAL))) return code;
            Microsoft::WRL::ComPtr<IPersistFile> file;
            if (FAILED(code=link.As(&file))) return code;
            GUID id{}; if (FAILED(code=CoCreateGuid(&id))) return code;
            wchar_t text[40]{}; if (!StringFromGUID2(id,text,40)) return E_FAIL;
            temporary=shortcut_.parent_path()/(std::wstring(text)+L".tmp");
            std::filesystem::create_directories(profile_detail::ioPath(shortcut_.parent_path()));
            if (FAILED(code=file->Save(profile_detail::ioPath(temporary).c_str(),TRUE))) throw code;
            profile_detail::flush(temporary);
            profile_detail::move(temporary,shortcut_);
            refresh();
            return this->enabled()?S_OK:E_ACCESSDENIED;
        } catch (HRESULT code) {
            if (!temporary.empty()) DeleteFileW(profile_detail::ioPath(temporary).c_str());
            return code;
        } catch (...) {
            if (!temporary.empty()) DeleteFileW(profile_detail::ioPath(temporary).c_str());
            return E_FAIL;
        }
    }
private:
#if !WALLPAPER_HUD_STUDIO && HUD_DISTRIBUTION_BUILD
    bool ownsShortcut() const noexcept try {
        Microsoft::WRL::ComPtr<IShellLinkW> link;
        if (FAILED(CoCreateInstance(CLSID_ShellLink,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&link)))) return false;
        Microsoft::WRL::ComPtr<IPersistFile> file;
        if (FAILED(link.As(&file)) || FAILED(file->Load(profile_detail::ioPath(shortcut_).c_str(),STGM_READ))) return false;
        std::vector<wchar_t> path(32768),arguments(32768);
        if (link->GetPath(path.data(),static_cast<int>(path.size()),nullptr,SLGP_RAWPATH)!=S_OK ||
            link->GetArguments(arguments.data(),static_cast<int>(arguments.size()))!=S_OK || arguments_!=arguments.data()) return false;
        const auto target=profile_detail::logicalPath(path.data());
        if (!target.is_absolute()) return false;
        const auto current=profile_detail::logicalPath(executable_);
        const auto matches=[&](const std::filesystem::path& expected) {
            return CompareStringOrdinal(target.c_str(),-1,expected.c_str(),-1,TRUE)==CSTR_EQUAL;
        };
        if (matches(current)) return true;
        // The loader can report an 8.3 alias while ShellLink returns the long name.
        // Expand the running executable only. The shortcut target remains untrusted data.
        std::vector<wchar_t> longPath(32768);
        const auto length=GetLongPathNameW(profile_detail::ioPath(current).c_str(),longPath.data(),static_cast<DWORD>(longPath.size()));
        return length>0 && length<longPath.size() && matches(profile_detail::logicalPath(longPath.data()));
    } catch (...) { return false; }
#endif
    enum class State { unavailable, disabled, enabled, windowsDisabled, unknownApproval, ownershipConflict };
    std::filesystem::path shortcut_,executable_;
    std::wstring arguments_;
    State state_{State::unavailable};
};
}
