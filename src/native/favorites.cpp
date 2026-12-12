#include "favorites.hpp"
#if defined(HUD_USER_BUILD) && HUD_USER_BUILD && defined(HUD_DISTRIBUTION_BUILD) && HUD_DISTRIBUTION_BUILD
#include "user_profile_paths.hpp"
#endif
#include <shlobj.h>
#include <algorithm>
#include <cstring>
#include <fstream>

namespace hud {
namespace {
constexpr std::uint32_t magic=0x56464857, version=1, maxBytes=8*1024*1024, maxString=32767;
struct Writer {
    std::vector<unsigned char> data;
    void number(std::uint32_t value) {
        const auto bytes=reinterpret_cast<const unsigned char*>(&value);
        data.insert(data.end(),bytes,bytes+sizeof(value));
    }
    void string(const std::wstring& value) {
        if (value.size()>maxString || value.find(L'\0')!=value.npos) throw E_INVALIDARG;
        number(static_cast<std::uint32_t>(value.size()));
        const auto bytes=reinterpret_cast<const unsigned char*>(value.data());
        data.insert(data.end(),bytes,bytes+value.size()*sizeof(wchar_t));
    }
};
struct Reader {
    const std::vector<unsigned char>& data;
    std::size_t cursor{};
    std::uint32_t number() {
        if (data.size()-cursor<sizeof(std::uint32_t)) throw E_INVALIDARG;
        std::uint32_t result{}; std::memcpy(&result,data.data()+cursor,sizeof(result));
        cursor+=sizeof(result); return result;
    }
    std::wstring string() {
        const auto size=number();
        if (size>maxString || size*sizeof(wchar_t)>data.size()-cursor) throw E_INVALIDARG;
        std::wstring result(size,L'\0');
        std::memcpy(result.data(),data.data()+cursor,size*sizeof(wchar_t));
        cursor+=size*sizeof(wchar_t);
        if (result.find(L'\0')!=result.npos) throw E_INVALIDARG;
        return result;
    }
};
bool validId(const std::vector<unsigned char>& id) {
    std::size_t at{};
    while (id.size()-at>=sizeof(USHORT)) {
        USHORT size{}; std::memcpy(&size,id.data()+at,sizeof(size));
        if (!size) return at+sizeof(size)==id.size();
        if (size<sizeof(size) || size>id.size()-at) return false;
        at+=size;
    }
    return false;
}
LaunchAction knownTarget(REFKNOWNFOLDERID folder,const wchar_t* name,bool filesystem) {
    LaunchAction action; action.path=name;
    if (filesystem) {
        PWSTR path{};
        if (SUCCEEDED(SHGetKnownFolderPath(folder,KF_FLAG_DONT_VERIFY,nullptr,&path))) {
            action.path=path; action.type=LaunchType::Folder; CoTaskMemFree(path);
        }
    } else {
        PIDLIST_ABSOLUTE id{};
        if (SUCCEEDED(SHGetKnownFolderIDList(folder,KF_FLAG_DEFAULT,nullptr,&id))) {
            const auto bytes=reinterpret_cast<const unsigned char*>(id);
            action.shellId.assign(bytes,bytes+ILGetSize(id));
            action.type=LaunchType::Application; CoTaskMemFree(id);
        }
    }
    return action;
}
}
std::vector<Favorite> builtInFavorites() {
    return {
        {L"내 컴퓨터",knownTarget(FOLDERID_ComputerFolder,L"내 컴퓨터",false),true},
        {L"휴지통",knownTarget(FOLDERID_RecycleBinFolder,L"휴지통",false),true},
        {L"컴퓨터 종료",LaunchAction{L"shutdown.exe /s /t 0"},true},
        {L"컴퓨터 재시작",LaunchAction{L"shutdown.exe /r /t 0"},true},
        {L"바탕화면",knownTarget(FOLDERID_Desktop,L"바탕화면",true),true},
        {L"다운로드",knownTarget(FOLDERID_Downloads,L"다운로드",true),true}
    };
}
std::filesystem::path favoritesPath() {
#if defined(HUD_USER_BUILD) && HUD_USER_BUILD && defined(HUD_DISTRIBUTION_BUILD) && HUD_DISTRIBUTION_BUILD
    return currentInstalledUserProfilePaths().durableRoot/L"favorites.bin";
#else
    PWSTR local{};
    const auto hr=SHGetKnownFolderPath(FOLDERID_LocalAppData,KF_FLAG_DONT_VERIFY,nullptr,&local);
    if (FAILED(hr)) throw hr;
    const auto root=std::filesystem::path(local); CoTaskMemFree(local);
    return root/L"DMeloper"/L"WallpaperHUD"/L"dev"/L"favorites.bin";
#endif
}
FavoriteCatalog loadFavorites(const std::filesystem::path& path) {
    FavoriteCatalog result;
    try {
        std::error_code error;
        if (!std::filesystem::exists(path,error)) {
            if (error) result.code=HRESULT_FROM_WIN32(error.value());
            return result;
        }
        const auto size=std::filesystem::file_size(path);
        if (size>maxBytes) throw E_INVALIDARG;
        std::vector<unsigned char> data(static_cast<std::size_t>(size));
        std::ifstream file(path,std::ios::binary);
        if (!file.read(reinterpret_cast<char*>(data.data()),data.size())) throw E_FAIL;
        Reader reader{data};
        if (reader.number()!=magic || reader.number()!=version) throw E_INVALIDARG;
        const auto count=reader.number();
        if (count>4096) throw E_INVALIDARG;
        for (std::uint32_t i=0;i<count;++i) {
            Favorite entry;
            entry.name=reader.string(); entry.action.path=reader.string();
            const auto type=reader.number(), confirm=reader.number(), bytes=reader.number();
            if (entry.name.empty() || entry.action.path.empty() ||
                type>static_cast<unsigned>(LaunchType::Application) || confirm>1 ||
                bytes>1024*1024 || bytes>data.size()-reader.cursor) throw E_INVALIDARG;
            entry.action.type=static_cast<LaunchType>(type); entry.action.confirmBeforeRun=confirm!=0;
            entry.action.shellId.assign(data.begin()+reader.cursor,data.begin()+reader.cursor+bytes);
            reader.cursor+=bytes;
            if (entry.action.type==LaunchType::Application && !validId(entry.action.shellId)) throw E_INVALIDARG;
            result.entries.push_back(std::move(entry));
        }
        if (reader.cursor!=data.size()) throw E_INVALIDARG;
    } catch (HRESULT hr) { result.code=hr; result.entries.clear(); }
      catch (...) { result.code=E_FAIL; result.entries.clear(); }
    return result;
}
HRESULT saveFavorites(const std::filesystem::path& path,const std::vector<Favorite>& entries) {
    std::filesystem::path temporary;
    HANDLE file=INVALID_HANDLE_VALUE;
    bool temporaryOwned{};
    HRESULT result=S_OK;
    try {
        Writer writer;
        writer.number(magic); writer.number(version);
        const auto count=std::count_if(entries.begin(),entries.end(),[](const auto& e){return !e.builtIn;});
        if (count>4096) throw E_INVALIDARG;
        writer.number(static_cast<std::uint32_t>(count));
        for (const auto& entry:entries) if (!entry.builtIn) {
            if (entry.name.empty() || entry.action.path.empty()) throw E_INVALIDARG;
            if (entry.action.type==LaunchType::Application && !validId(entry.action.shellId)) throw E_INVALIDARG;
            writer.string(entry.name); writer.string(entry.action.path);
            writer.number(static_cast<std::uint32_t>(entry.action.type));
            writer.number(entry.action.confirmBeforeRun?1:0);
            writer.number(static_cast<std::uint32_t>(entry.action.shellId.size()));
            writer.data.insert(writer.data.end(),entry.action.shellId.begin(),entry.action.shellId.end());
            if (writer.data.size()>maxBytes) throw E_INVALIDARG;
        }
        std::filesystem::create_directories(path.parent_path());
        temporary=path; temporary+=L".tmp."+std::to_wstring(GetCurrentProcessId())+L"."+std::to_wstring(GetTickCount64());
        file=CreateFileW(temporary.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
        if (file==INVALID_HANDLE_VALUE) throw HRESULT_FROM_WIN32(GetLastError());
        temporaryOwned=true;
        DWORD written{};
        if (!WriteFile(file,writer.data.data(),static_cast<DWORD>(writer.data.size()),&written,nullptr))
            throw HRESULT_FROM_WIN32(GetLastError());
        if (written!=writer.data.size()) throw HRESULT_FROM_WIN32(ERROR_WRITE_FAULT);
        if (!FlushFileBuffers(file)) throw HRESULT_FROM_WIN32(GetLastError());
        CloseHandle(file); file=INVALID_HANDLE_VALUE;
        if (!MoveFileExW(temporary.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
            throw HRESULT_FROM_WIN32(GetLastError());
        temporary.clear();
    } catch (HRESULT hr) { result=hr; } catch (...) { result=E_FAIL; }
    if (file!=INVALID_HANDLE_VALUE) CloseHandle(file);
    if (temporaryOwned && !temporary.empty()) DeleteFileW(temporary.c_str());
    return result;
}
}
