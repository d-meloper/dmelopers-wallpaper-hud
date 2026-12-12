#pragma once

#include "profile_paths.hpp"
#include <windows.h>
#include <objbase.h>
#include <bcrypt.h>
#include "third_party/nlohmann/json.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <type_traits>
#include <vector>

#pragma comment(lib,"bcrypt.lib")
#pragma comment(lib,"ole32.lib")

namespace hud {
inline thread_local std::function<bool()> profileCancellationProbe;
inline void profileCancellationPoint() {
    if (profileCancellationProbe && profileCancellationProbe()) throw HRESULT_FROM_WIN32(ERROR_CANCELLED);
}
// Stages of a package install, reported to the job's thread-local sink (stage, done, total).
enum class ProfileProgressStage : unsigned { extract, verify, retain, prepare, commit };
inline thread_local std::function<void(ProfileProgressStage,std::size_t,std::size_t)> profileProgressSink;
inline void profileProgress(ProfileProgressStage stage,std::size_t done,std::size_t total) {
    if (profileProgressSink) profileProgressSink(stage,done,total);
}
namespace profile_detail {
using Json=nlohmann::json;
inline std::string utf8(const std::wstring& value) {
    if (value.empty()) return {};
    const auto count=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,value.data(),static_cast<int>(value.size()),nullptr,0,nullptr,nullptr);
    if (!count) throw HRESULT_FROM_WIN32(GetLastError());
    std::string result(count,'\0');
    if (!WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,value.data(),static_cast<int>(value.size()),result.data(),count,nullptr,nullptr)) throw HRESULT_FROM_WIN32(GetLastError());
    return result;
}
inline Path path(const std::string& text) {
    if (text.empty()) return {};
    const auto count=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,text.data(),static_cast<int>(text.size()),nullptr,0);
    if (!count) throw E_INVALIDARG;
    std::wstring result(count,L'\0');
    if (!MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,text.data(),static_cast<int>(text.size()),result.data(),count)) throw E_INVALIDARG;
    return Path(result);
}
inline void ordinaryPath(const Path& root,const Path& value) {
    if (!within(root,value) || same(root,value)) throw E_ACCESSDENIED;
    auto at=value;
    while (!same(at,root)) {
        const auto attributes=GetFileAttributesW(ioPath(at).c_str());
        if (attributes!=INVALID_FILE_ATTRIBUTES && (attributes&FILE_ATTRIBUTE_REPARSE_POINT)) throw E_ACCESSDENIED;
        const auto parent=at.parent_path(); if (parent==at) throw E_ACCESSDENIED; at=parent;
    }
    const auto attributes=GetFileAttributesW(ioPath(root).c_str());
    if (attributes!=INVALID_FILE_ATTRIBUTES && (attributes&FILE_ATTRIBUTE_REPARSE_POINT)) throw E_ACCESSDENIED;
}
inline std::string token() {
    GUID value{}; if (FAILED(CoCreateGuid(&value))) throw E_FAIL;
    wchar_t text[40]{}; StringFromGUID2(value,text,40);
    std::wstring result=text; return utf8(result.substr(1,result.size()-2));
}
inline std::shared_ptr<std::recursive_mutex> mutexFor(const Path& root) {
    static std::mutex registryMutex;
    static std::map<std::wstring,std::weak_ptr<std::recursive_mutex>> registry;
    auto key=normalized(root).wstring(); std::transform(key.begin(),key.end(),key.begin(),[](wchar_t c){return static_cast<wchar_t>(towlower(c));});
    std::lock_guard lock(registryMutex); auto value=registry[key].lock();
    if (!value) { value=std::make_shared<std::recursive_mutex>(); registry[key]=value; }
    return value;
}
inline void flush(const Path& value) {
    const auto file=CreateFileW(ioPath(value).c_str(),GENERIC_WRITE,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if (file==INVALID_HANDLE_VALUE) throw HRESULT_FROM_WIN32(GetLastError());
    const bool success=FlushFileBuffers(file); const auto error=GetLastError(); CloseHandle(file);
    if (!success) throw HRESULT_FROM_WIN32(error?error:ERROR_WRITE_FAULT);
}
inline void write(const Path& value,const std::string& bytes) {
    std::filesystem::create_directories(ioPath(value.parent_path()));
    const auto file=CreateFileW(ioPath(value).c_str(),GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
    if (file==INVALID_HANDLE_VALUE) throw HRESULT_FROM_WIN32(GetLastError());
    bool success=true; std::size_t at{};
    while (at<bytes.size()) {
        const auto amount=static_cast<DWORD>(std::min<std::size_t>(bytes.size()-at,65536)); DWORD written{};
        if (!WriteFile(file,bytes.data()+at,amount,&written,nullptr) || written!=amount) { success=false; break; }
        at+=written;
    }
    if (success) success=FlushFileBuffers(file)!=FALSE;
    const auto error=GetLastError(); CloseHandle(file);
    if (!success) throw HRESULT_FROM_WIN32(error?error:ERROR_WRITE_FAULT);
}
inline void move(const Path& source,const Path& target,bool replace=true) {
    std::filesystem::create_directories(ioPath(target.parent_path()));
    if (!MoveFileExW(ioPath(source).c_str(),ioPath(target).c_str(),MOVEFILE_WRITE_THROUGH|(replace?MOVEFILE_REPLACE_EXISTING:0))) throw HRESULT_FROM_WIN32(GetLastError());
}
inline void journal(const Path& target,const Json& value) {
    auto pending=target; pending+=L".pending"; write(pending,value.dump(2));
    const auto sourcePath=ioPath(pending),targetPath=ioPath(target);
    for (unsigned attempt=0;attempt<3;++attempt) {
        if (MoveFileExW(sourcePath.c_str(),targetPath.c_str(),MOVEFILE_WRITE_THROUGH|MOVEFILE_REPLACE_EXISTING)) return;
        const auto error=GetLastError();
        if (attempt==2 || (error!=ERROR_ACCESS_DENIED && error!=ERROR_SHARING_VIOLATION))
            throw HRESULT_FROM_WIN32(error);
        Sleep(10);
    }
}
struct Digest {
    BCRYPT_ALG_HANDLE algorithm{}; BCRYPT_HASH_HANDLE handle{}; std::vector<unsigned char> storage;
    Digest() {
        if (BCryptOpenAlgorithmProvider(&algorithm,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0) throw E_FAIL;
        ULONG size{},used{};
        if (BCryptGetProperty(algorithm,BCRYPT_OBJECT_LENGTH,reinterpret_cast<PUCHAR>(&size),sizeof(size),&used,0)<0) { BCryptCloseAlgorithmProvider(algorithm,0); algorithm=nullptr; throw E_FAIL; }
        try { storage.resize(size); }
        catch (...) { BCryptCloseAlgorithmProvider(algorithm,0); algorithm=nullptr; throw; }
        if (BCryptCreateHash(algorithm,&handle,storage.data(),size,nullptr,0,0)<0) { BCryptCloseAlgorithmProvider(algorithm,0); algorithm=nullptr; throw E_FAIL; }
    }
    ~Digest() { if (handle) BCryptDestroyHash(handle); if (algorithm) BCryptCloseAlgorithmProvider(algorithm,0); }
    void add(const char* bytes,std::size_t count) {
        while (count) { const auto amount=static_cast<ULONG>(std::min<std::size_t>(count,65536)); if (BCryptHashData(handle,reinterpret_cast<PUCHAR>(const_cast<char*>(bytes)),amount,0)<0) throw E_FAIL; bytes+=amount; count-=amount; }
    }
    void file(const Path& value) {
        std::ifstream input(ioPath(value),std::ios::binary); if (!input) throw E_FAIL;
        std::array<char,65536> bytes{};
        while (input) { profileCancellationPoint(); input.read(bytes.data(),bytes.size()); add(bytes.data(),static_cast<std::size_t>(input.gcount())); }
        if (!input.eof()) throw E_FAIL;
    }
    std::string finish() {
        std::array<unsigned char,32> bytes{}; if (BCryptFinishHash(handle,bytes.data(),static_cast<ULONG>(bytes.size()),0)<0) throw E_FAIL;
        constexpr char digits[]="0123456789abcdef"; std::string result;
        for (auto byte:bytes) { result+=digits[byte>>4]; result+=digits[byte&15]; } return result;
    }
};
inline std::string hash(const Path& value,bool makeDurable=false) {
    Digest digest;
    if (std::filesystem::is_directory(ioPath(value))) {
        std::vector<Path> files;
        for (const auto& entry:std::filesystem::recursive_directory_iterator(ioPath(value))) {
            ordinaryPath(value,normalized(entry.path()));
            if (entry.is_regular_file()) files.push_back(normalized(entry.path()));
            else if (!entry.is_directory()) throw E_INVALIDARG;
        }
        std::sort(files.begin(),files.end());
        for (const auto& file:files) {
            const auto name=utf8(file.lexically_relative(value).generic_wstring());
            const auto size=std::filesystem::file_size(ioPath(file));
            digest.add(name.data(),name.size()); digest.add("\0",1); digest.add(reinterpret_cast<const char*>(&size),sizeof(size));
            digest.file(file); if (makeDurable) flush(file);
        }
    } else { digest.file(value); if (makeDurable) flush(value); }
    return digest.finish();
}
inline void removeOwned(const Path& root,const Path& value) {
    ordinaryPath(root,value);
    if (std::filesystem::is_directory(ioPath(value))) {
        for (const auto& entry:std::filesystem::recursive_directory_iterator(ioPath(value))) ordinaryPath(root,normalized(entry.path()));
        std::filesystem::remove_all(ioPath(value));
    } else std::filesystem::remove(ioPath(value));
}
inline Path checkedRelative(const Path& root,const Json& value) {
    if (!value.is_string()) throw E_INVALIDARG;
    const auto relative=path(value.get<std::string>());
    if (relative.empty() || relative.is_absolute()) throw E_INVALIDARG;
    const auto result=(root/relative).lexically_normal(); ordinaryPath(root,result); return result;
}
inline bool validProjectOwner(const std::string& owner) {
    if (owner.size()!=36) return false;
    for (std::size_t index=0;index<owner.size();++index) {
        if (index==8 || index==13 || index==18 || index==23) { if (owner[index]!='-') return false; }
        else if (!((owner[index]>='0'&&owner[index]<='9') || (owner[index]>='a'&&owner[index]<='f') || (owner[index]>='A'&&owner[index]<='F'))) return false;
    }
    return true;
}
inline Path projectSourceRoot(const Path& supplied) {
    if (!supplied.is_absolute() || supplied.wstring().find(L'\0')!=std::wstring::npos) throw E_INVALIDARG;
    const auto root=normalized(supplied);
    for (const auto* marker:{L"CMakeLists.txt",L"contracts/content/source.json"}) {
        const auto file=root/marker; ordinaryPath(root,file);
        if (!std::filesystem::is_regular_file(ioPath(file))) throw E_ACCESSDENIED;
    }
    ordinaryPath(root,root/L".cache"/L"asset-resources");
    return root;
}
inline Path checkedProjectSourceTarget(const Path& project,const Json& relative) {
    const auto target=checkedRelative(project,relative);
    const auto relativePath=target.lexically_relative(project);
    std::vector<std::wstring> parts;
    for (const auto& part:relativePath) parts.push_back(part.wstring());
    if (parts.size()==3 && parts[0]==L"@AssetResources" && parts[2]==L"resources.json" && !parts[1].empty() &&
        std::all_of(parts[1].begin(),parts[1].end(),[](wchar_t c){return (c>=L'a'&&c<=L'z') || (c>=L'0'&&c<=L'9') || c==L'-';})) return target;
    const auto slug=[](const std::wstring& value) {
        return !value.empty() && std::all_of(value.begin(),value.end(),[](wchar_t c){
            return (c>=L'a'&&c<=L'z') || (c>=L'0'&&c<=L'9') || c==L'-';});
    };
    const bool content=parts.size()>=5 && parts[0]==L"content" && (parts[1]==L"assets" || parts[1]==L"presets") &&
        slug(parts[2]) && parts[3]==L"revisions" && parts[4]==L"r1.dev.40";
    // Authoring defaults join the same explicit Studio source transaction.
    // User custom data is profile-local and can never enlist the repo custom folder.
    const bool defaults=parts.size()>=4 && parts[0]==L"@AssetResources" && slug(parts[1]) && parts[2]==L"default";
    if (!content && !defaults) throw E_ACCESSDENIED;
    for (const auto& part:parts) if (part.empty() || part.find_first_of(L"\0:<>\"|?*",0,8)!=std::wstring::npos ||
        part.back()==L'.' || part.back()==L' ') throw E_ACCESSDENIED;
    return target;
}
inline bool projectEditorLayoutTarget(const Path& project,const Path& target) {
    const auto relative=target.lexically_relative(project);
    auto part=relative.begin();
    return std::distance(part,relative.end())==6 && *part++==L"content" && *part++==L"assets" &&
        !(*part++).empty() && *part++==L"revisions" && *part++==L"r1.dev.40" && *part==L"object-editor-layouts.json";
}
inline bool projectSourceEntry(const Json& entry) {
    if (!entry.contains("projectSource")) return false;
    if (!entry["projectSource"].is_boolean()) throw E_INVALIDARG;
    return entry["projectSource"].get<bool>();
}
inline Path journalProjectRoot(const Json& saved) {
    if (saved.value("version",0)!=2 || !saved.contains("projectRoot") || !saved["projectRoot"].is_string()) throw E_INVALIDARG;
    return projectSourceRoot(path(saved["projectRoot"].get<std::string>()));
}
inline Path entryRoot(const Path& root,const Json& saved,const Json& entry) {
    return projectSourceEntry(entry)?journalProjectRoot(saved):root;
}
inline Path entryTarget(const Path& root,const Json& saved,const Json& entry) {
    return projectSourceEntry(entry)?checkedProjectSourceTarget(journalProjectRoot(saved),entry.at("target")):checkedRelative(root,entry.at("target"));
}
inline Path entryStorage(const Path& root,const Json& saved,const Json& entry,const char* field) {
    return checkedRelative(entryRoot(root,saved,entry),entry.at(field));
}
inline Path projectParticipantDirectory(const Path& project,const std::string& owner) {
    if (!validProjectOwner(owner)) throw E_INVALIDARG;
    const auto directory=project/L".cache"/L"asset-resources"/L"transactions"/path(owner);
    ordinaryPath(project,directory); return directory;
}
class ProjectSourceLock {
public:
    explicit ProjectSourceLock(const Path& supplied,DWORD waitMs=30000):root_(projectSourceRoot(supplied)) {
        auto identity=root_.wstring();
        std::transform(identity.begin(),identity.end(),identity.begin(),[](wchar_t c){return static_cast<wchar_t>(towlower(c));});
        const auto text=utf8(identity); Digest digest; digest.add(text.data(),text.size());
        const auto name=L"Local\\WallpaperHUD.ProjectSources."+path(digest.finish()).wstring();
        handle_=CreateMutexW(nullptr,FALSE,name.c_str());
        if (!handle_) throw HRESULT_FROM_WIN32(GetLastError());
        const auto waited=WaitForSingleObject(handle_,waitMs);
        if (waited!=WAIT_OBJECT_0 && waited!=WAIT_ABANDONED) {
            const auto error=waited==WAIT_TIMEOUT?ERROR_BUSY:GetLastError(); CloseHandle(handle_);handle_=nullptr;
            throw HRESULT_FROM_WIN32(error);
        }
    }
    ~ProjectSourceLock() { if (handle_) {ReleaseMutex(handle_);CloseHandle(handle_);} }
    ProjectSourceLock(const ProjectSourceLock&)=delete;
    ProjectSourceLock& operator=(const ProjectSourceLock&)=delete;
private:
    Path root_; HANDLE handle_{};
};
inline Json readProjectParticipant(const Path& project,const Path& file) {
    ordinaryPath(project,file);
    if (!std::filesystem::is_regular_file(ioPath(file)) || std::filesystem::file_size(ioPath(file))>8*1024*1024) throw E_INVALIDARG;
    std::ifstream input(ioPath(file),std::ios::binary); const auto value=Json::parse(input);
    if (!value.is_object() || value.value("format",std::string{})!="WallpaperHUD.ProjectSourceParticipant" ||
        value.value("version",0)!=1 || !value.contains("projectRoot") || !value["projectRoot"].is_string() ||
        !path(value["projectRoot"].get<std::string>()).is_absolute() || !same(project,normalized(path(value["projectRoot"].get<std::string>()))) ||
        !value.contains("profileRoot") || !value["profileRoot"].is_string() || value["profileRoot"].get_ref<const std::string&>().find('\0')!=std::string::npos ||
        !path(value["profileRoot"].get<std::string>()).is_absolute() ||
        !value.contains("owner") || !value["owner"].is_string() || !validProjectOwner(value["owner"].get<std::string>()) ||
        !value.contains("journal") || !value["journal"].is_object()) throw E_INVALIDARG;
    return value;
}
inline Path projectParticipantMarker(const Path& project) { return project/L".cache"/L"asset-resources"/L"transaction-owner.json"; }
inline void checkProjectParticipant(const Path& project,const Path& profile,const std::string& owner) {
    const auto marker=projectParticipantMarker(project);
    for (const auto& file:{marker,Path(marker.wstring()+L".pending")}) if (std::filesystem::exists(ioPath(file))) {
        const auto value=readProjectParticipant(project,file);
        if (value.at("owner")!=owner || !same(normalized(path(value.at("profileRoot").get<std::string>())),profile)) throw E_ACCESSDENIED;
    }
}
inline void writeProjectParticipant(const Path& profile,const Json& saved) {
    const auto project=journalProjectRoot(saved); const auto owner=saved.at("owner").get<std::string>();
    checkProjectParticipant(project,profile,owner);
    journal(projectParticipantMarker(project),{{"format","WallpaperHUD.ProjectSourceParticipant"},{"version",1},
        {"projectRoot",utf8(project.wstring())},{"profileRoot",utf8(profile.wstring())},{"owner",owner},{"journal",saved}});
}
inline void clearProjectParticipant(const Path& profile,const Json& saved) {
    const auto project=journalProjectRoot(saved); const auto owner=saved.at("owner").get<std::string>();
    checkProjectParticipant(project,profile,owner);
    const auto marker=projectParticipantMarker(project);
    for (const auto& file:{Path(marker.wstring()+L".pending"),marker}) if (std::filesystem::exists(ioPath(file))) removeOwned(project,file);
}
inline void validateJournal(const Path& root,const Path& directory,const Json& saved) {
    if (!saved.is_object() || saved.value("format",std::string{})!="WallpaperHUD.ProfileTransaction" ||
        !saved.contains("version") || !saved["version"].is_number_integer() || (saved["version"]!=1 && saved["version"]!=2) || !saved.contains("owner") || !saved["owner"].is_string() ||
        saved["owner"].get<std::string>()!=utf8(directory.filename().wstring()) ||
        !saved.contains("operation") || !saved["operation"].is_string() || saved["operation"].get_ref<const std::string&>().size()>1024 ||
        saved["operation"].get_ref<const std::string&>().find('\0')!=std::string::npos ||
        !saved.contains("phase") || !saved["phase"].is_string() || !saved.contains("entries") || !saved["entries"].is_array()) throw E_INVALIDARG;
    const bool enlisted=saved["version"]==2;
    if (enlisted) (void)journalProjectRoot(saved);
    else if (saved.contains("projectRoot")) throw E_INVALIDARG;
    const auto owner=saved["owner"].get<std::string>();
    if (owner.size()!=36) throw E_INVALIDARG;
    for (std::size_t index=0;index<owner.size();++index) {
        if (index==8 || index==13 || index==18 || index==23) { if (owner[index]!='-') throw E_INVALIDARG; }
        else if (!((owner[index]>='0'&&owner[index]<='9') || (owner[index]>='a'&&owner[index]<='f') || (owner[index]>='A'&&owner[index]<='F'))) throw E_INVALIDARG;
    }
    const auto phase=saved["phase"].get<std::string>();
    if (phase!="building" && phase!="prepared" && phase!="committing" && phase!="committed" && phase!="rolled_back") throw E_INVALIDARG;
    const auto validHash=[](const std::string& value) {
        return value.size()==64 && std::all_of(value.begin(),value.end(),[](char c){return (c>='0'&&c<='9') || (c>='a'&&c<='f');});
    };
    std::vector<Path> targets,stages,backups;
    const auto distinct=[](std::vector<Path>& paths,const Path& candidate) {
        for (const auto& existing:paths) if (within(existing,candidate) || within(candidate,existing)) throw E_INVALIDARG;
        paths.push_back(candidate);
    };
    for (const auto& entry:saved["entries"]) {
        if (!entry.is_object() || !entry.contains("immutable") || !entry["immutable"].is_boolean() ||
            !entry.contains("hadBefore") || !entry["hadBefore"].is_boolean() || !entry.contains("beforeHash") || !entry["beforeHash"].is_string() ||
            !entry.contains("afterHash") || !entry["afterHash"].is_string()) throw E_INVALIDARG;
        const bool external=projectSourceEntry(entry);
        const bool remove=entry.value("remove",false);
        if ((external && !enlisted) || (remove && entry.at("immutable").get<bool>())) throw E_INVALIDARG;
        const auto target=entryTarget(root,saved,entry),stage=entryStorage(root,saved,entry,"staged"),backup=entryStorage(root,saved,entry,"backup");
        if (external && remove && !projectEditorLayoutTarget(journalProjectRoot(saved),target)) throw E_INVALIDARG;
        const auto storage=external?projectParticipantDirectory(journalProjectRoot(saved),owner):directory;
        if ((!external && within(root/L".transactions",target)) || !within(storage/L"stage",stage) || same(storage/L"stage",stage) ||
            !within(storage/L"backup",backup) || same(storage/L"backup",backup)) throw E_INVALIDARG;
        distinct(targets,target); distinct(stages,stage); distinct(backups,backup);
        const auto before=entry["beforeHash"].get<std::string>(),after=entry["afterHash"].get<std::string>();
        if ((!before.empty() && !validHash(before)) || (!after.empty() && !validHash(after))) throw E_INVALIDARG;
        if (phase=="prepared" || phase=="committing" || phase=="committed") {
            if ((remove?!after.empty():!validHash(after)) ||
                (entry["hadBefore"].get<bool>()?!validHash(before):!before.empty()) ||
                (external && remove && !entry.at("hadBefore").get<bool>())) throw E_INVALIDARG;
        }
    }
    if (enlisted) {
        for (const auto& target:targets) {
            for (const auto& stage:stages) if (within(target,stage) || within(stage,target)) throw E_INVALIDARG;
            for (const auto& backup:backups) if (within(target,backup) || within(backup,target)) throw E_INVALIDARG;
        }
        const auto project=journalProjectRoot(saved),participant=projectParticipantDirectory(project,owner);
        if (std::filesystem::exists(ioPath(participant))) for (const auto& item:std::filesystem::recursive_directory_iterator(ioPath(participant))) {
            const auto candidate=normalized(item.path()); ordinaryPath(project,candidate);
            const auto relative=candidate.lexically_relative(participant);
            const auto first=relative.begin()->wstring();
            if (first!=L"stage" && first!=L"backup") throw E_INVALIDARG;
        }
    }
    if (saved.contains("sceneId") || saved.contains("beforeGeneration") || saved.contains("afterGeneration")) {
        if (!saved.contains("sceneId") || !saved["sceneId"].is_string() || saved["sceneId"].get_ref<const std::string&>().size()>128 ||
            !saved.contains("beforeGeneration") || !saved["beforeGeneration"].is_number_unsigned() ||
            !saved.contains("afterGeneration") || !saved["afterGeneration"].is_number_unsigned()) throw E_INVALIDARG;
    }
    // An operation record owns these workspaces. Unknown sibling evidence is
    // preserved rather than inferred to be disposable from a directory name.
    if (std::filesystem::exists(ioPath(directory))) for (const auto& item:std::filesystem::recursive_directory_iterator(ioPath(directory))) {
        const auto path=normalized(item.path()); ordinaryPath(root,path);
        const auto relative=path.lexically_relative(directory); const auto first=relative.begin()->wstring();
        if (first==L"stage" || first==L"backup" || first==L"scratch") continue;
        if (!item.is_regular_file() || (relative!=Path(L"journal.json") && relative!=Path(L"journal.json.pending"))) throw E_INVALIDARG;
    }
}
inline void rollbackJournal(const Path& root,const Path& directory,const Json& journalValue) {
    const auto& entries=journalValue.at("entries"); if (!entries.is_array()) throw E_INVALIDARG;
    for (auto iterator=entries.rbegin();iterator!=entries.rend();++iterator) {
        const auto& entry=*iterator;
        const auto target=entryTarget(root,journalValue,entry),targetRoot=entryRoot(root,journalValue,entry);
        if (!projectSourceEntry(entry) && within(root/L".transactions",target)) throw E_ACCESSDENIED;
        const auto staged=entryStorage(root,journalValue,entry,"staged"),backup=entryStorage(root,journalValue,entry,"backup");
        const auto storage=projectSourceEntry(entry)?projectParticipantDirectory(targetRoot,journalValue.at("owner").get<std::string>()):directory;
        if (!within(storage,staged) || !within(storage,backup)) throw E_ACCESSDENIED;
        const bool hadBefore=entry.at("hadBefore").get<bool>();
        const auto before=entry.at("beforeHash").get<std::string>(),after=entry.at("afterHash").get<std::string>();
        const bool stageAvailable=std::filesystem::exists(ioPath(staged));
        if (entry.value("remove",false)) {
            if (std::filesystem::exists(ioPath(backup))) {
                if (!hadBefore || hash(backup)!=before || std::filesystem::exists(ioPath(target)))
                    throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
                move(backup,target,false);
            } else if (hadBefore && (!std::filesystem::exists(ioPath(target)) || hash(target)!=before))
                throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
            continue;
        }
        if (std::filesystem::exists(ioPath(backup))) {
            if (!hadBefore || hash(backup)!=before) throw E_INVALIDARG;
            if (std::filesystem::exists(ioPath(target))) {
                // With both stage and backup present, publication is still
                // pending or rollback is already restoring the previous target.
                if (stageAvailable || hash(target)!=after) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
                move(target,staged,false);
            }
            move(backup,target,false);
        } else if (stageAvailable) {
            // An unconsumed or restored stage with no backup leaves the
            // current final path outside this rollback's ownership.
            continue;
        } else if (hadBefore) {
            // Accept the restored target from older rollback implementations,
            // which removed published data without returning it to stage.
            if (!std::filesystem::exists(ioPath(target)) || hash(target)!=before) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
        } else if (std::filesystem::exists(ioPath(target))) {
            if (hash(target)!=after) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
            move(target,staged,false);
        }
    }
}
inline void verifyCommittedJournal(const Path& root,const Json& saved) {
    for (const auto& entry:saved.at("entries")) {
        const auto target=entryTarget(root,saved,entry);
        if (!projectSourceEntry(entry) && within(root/L".transactions",target)) throw E_ACCESSDENIED;
        const bool exists=std::filesystem::exists(ioPath(target));
        if (entry.value("remove",false)?exists:(!exists || hash(target)!=entry.at("afterHash").get<std::string>()))
            throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    }
}
inline void cleanupFinishedJournal(const Path& root,const Path& directory,const Json& saved) {
    if (saved.value("version",0)==2) {
        // Keep a validated final journal snapshot until both participants have
        // been cleaned. A crash between journal removal and marker removal can
        // therefore still prove the committed/rolled-back outcome.
        const auto project=journalProjectRoot(saved);
        writeProjectParticipant(root,saved);
        const auto participant=projectParticipantDirectory(project,saved.at("owner").get<std::string>());
        if (std::filesystem::exists(ioPath(participant))) removeOwned(project,participant);
    }
    if (std::filesystem::exists(ioPath(directory))) {
        ordinaryPath(root,directory);
        // Keep the settled journal until all potentially locked work data has
        // been removed. Only an empty operation directory can outlive it.
        for (const auto* name:{L"stage",L"backup",L"scratch"}) {
            const auto child=directory/name;
            if (std::filesystem::exists(ioPath(child))) removeOwned(root,child);
        }
        for (const auto& item:std::filesystem::directory_iterator(ioPath(directory))) {
            const auto name=item.path().filename();
            if ((name!=L"journal.json" && name!=L"journal.json.pending") || !item.is_regular_file()) throw E_INVALIDARG;
        }
        for (const auto* name:{L"journal.json.pending",L"journal.json"}) {
            const auto file=directory/name;
            if (std::filesystem::exists(ioPath(file))) removeOwned(root,file);
        }
        std::filesystem::remove(ioPath(directory));
    }
    if (saved.value("version",0)==2) clearProjectParticipant(root,saved);
}
inline void recoverJournal(const Path& root,const Path& directory,Json saved) {
    validateJournal(root,directory,saved);
    const auto phase=saved.at("phase").get<std::string>();
    if (phase=="committed") verifyCommittedJournal(root,saved);
    else if (phase=="prepared" || phase=="committing") {
        rollbackJournal(root,directory,saved); saved["phase"]="rolled_back";
    } else if (phase=="building") saved["phase"]="rolled_back";
    else if (phase!="rolled_back") throw E_INVALIDARG;
    if (std::filesystem::exists(ioPath(directory))) journal(directory/L"journal.json",saved);
    cleanupFinishedJournal(root,directory,saved);
}
inline void recoverProjectSourcesLocked(const Path& project,const Path& alreadyLockedProfile={}) {
    const auto marker=projectParticipantMarker(project),pending=Path(marker.wstring()+L".pending");
    const auto pointerFile=std::filesystem::exists(ioPath(marker))?marker:pending;
    if (!std::filesystem::exists(ioPath(pointerFile))) return;
    const auto pointer=readProjectParticipant(project,pointerFile);
    const auto root=normalized(path(pointer.at("profileRoot").get<std::string>()));
    const auto owner=pointer.at("owner").get<std::string>();
    const auto directory=root/L".transactions"/path(owner),file=directory/L"journal.json";
    ordinaryPath(root,directory); ordinaryPath(root,file); ordinaryPath(root,root/L"runtime.lock");
    // A different profile must never repair a journal still owned by a live
    // app. Try rather than wait for its mutex, avoiding profile->project versus
    // project->profile lock inversion with an app that is starting a write.
    auto mutex=mutexFor(root); std::unique_lock ownerLock(*mutex,std::try_to_lock);
    if (!ownerLock.owns_lock()) throw HRESULT_FROM_WIN32(ERROR_BUSY);
    HANDLE runtime=INVALID_HANDLE_VALUE;
    if (alreadyLockedProfile.empty() || !same(root,normalized(alreadyLockedProfile))) {
        runtime=CreateFileW(ioPath(root/L"runtime.lock").c_str(),GENERIC_READ|GENERIC_WRITE,0,nullptr,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
        if (runtime==INVALID_HANDLE_VALUE) throw HRESULT_FROM_WIN32(GetLastError());
    }
    struct Close {HANDLE value;~Close(){if(value!=INVALID_HANDLE_VALUE)CloseHandle(value);}} close{runtime};
    Json saved;
    if (std::filesystem::exists(ioPath(file))) {
        if (!std::filesystem::is_regular_file(ioPath(file)) || std::filesystem::file_size(ioPath(file))>4*1024*1024) throw E_INVALIDARG;
        std::ifstream input(ioPath(file),std::ios::binary); saved=Json::parse(input);
    } else {
        saved=pointer.at("journal");
        const auto phase=saved.value("phase",std::string{});
        if (phase!="committed" && phase!="rolled_back") throw HRESULT_FROM_WIN32(ERROR_RECOVERY_FAILURE);
    }
    if (saved.value("version",0)!=2 || saved.value("owner",std::string{})!=owner || !same(journalProjectRoot(saved),project)) throw E_ACCESSDENIED;
    recoverJournal(root,directory,std::move(saved));
}
}

struct ProfileRecovery {
    HRESULT code{S_OK}; bool readOnly{}; std::vector<std::string> diagnostics;
};
inline std::shared_ptr<std::recursive_mutex> profileMutex(const std::filesystem::path& root) { return profile_detail::mutexFor(root); }
// alreadyLockedProfile is supplied only by the native host which already owns
// that profile's RuntimeLock; another profile always needs an exclusive handle.
inline ProfileRecovery recoverProjectSources(const std::filesystem::path& suppliedProject,const std::filesystem::path& alreadyLockedProfile={}) {
    using namespace profile_detail;
    ProfileRecovery result;
    try {
        const auto project=projectSourceRoot(suppliedProject); ProjectSourceLock lock(project);
        recoverProjectSourcesLocked(project,alreadyLockedProfile);
    } catch (HRESULT code) {result.code=code;result.readOnly=true;result.diagnostics.push_back("project_source_transaction_requires_recovery");}
      catch (...) {result.code=E_FAIL;result.readOnly=true;result.diagnostics.push_back("project_source_transaction_requires_recovery");}
    return result;
}
inline ProfileRecovery recoverProfile(const std::filesystem::path& suppliedRoot) {
    using namespace profile_detail;
    ProfileRecovery result;
    try {
        const auto root=normalized(suppliedRoot); auto mutex=mutexFor(root); std::lock_guard lock(*mutex);
        const auto operations=root/L".transactions";
        if (!std::filesystem::exists(ioPath(operations))) return result;
        ordinaryPath(root,operations);
        for (const auto& directory:std::filesystem::directory_iterator(ioPath(operations))) {
            const auto directoryPath=normalized(directory.path());
            try {
                ordinaryPath(root,directoryPath);
                if (!directory.is_directory()) throw E_INVALIDARG;
                const auto file=directoryPath/L"journal.json";
                ordinaryPath(root,file);
                if (!std::filesystem::exists(ioPath(file))) {
                    // A restart can see the empty shell between removing the
                    // settled journal and removing the operation directory.
                    if (!validProjectOwner(utf8(directoryPath.filename().wstring())) ||
                        !std::filesystem::is_empty(ioPath(directoryPath))) throw E_INVALIDARG;
                    std::error_code error;
                    std::filesystem::remove(ioPath(directoryPath),error);
                    if (error && !std::filesystem::is_empty(ioPath(directoryPath))) throw E_INVALIDARG;
                    continue;
                }
                if (std::filesystem::file_size(ioPath(file))>4*1024*1024) throw E_INVALIDARG;
                std::ifstream input(ioPath(file),std::ios::binary); const auto saved=Json::parse(input); input.close();
                validateJournal(root,directoryPath,saved);
                std::unique_ptr<ProjectSourceLock> projectLock;
                if (saved.value("version",0)==2) projectLock=std::make_unique<ProjectSourceLock>(journalProjectRoot(saved));
                recoverJournal(root,directoryPath,saved); result.diagnostics.push_back("recovered_operation");
            } catch (...) { result.code=E_FAIL; result.readOnly=true; result.diagnostics.push_back("transaction_requires_recovery:"+utf8(directoryPath.filename().wstring())); }
        }
    } catch (...) { result.code=E_FAIL; result.readOnly=true; result.diagnostics.push_back("transaction_storage_unavailable"); }
    return result;
}

class ProfileTransaction;
inline thread_local ProfileTransaction* currentProfileTransaction{};
inline ProfileTransaction* activeProfileTransaction() { return currentProfileTransaction; }

class ProfileTransaction {
public:
    explicit ProfileTransaction(std::filesystem::path root,std::string operation={})
        :root_(profile_detail::normalized(root)),mutex_(profileMutex(root_)),lock_(*mutex_),previous_(currentProfileTransaction) {
        using namespace profile_detail;
        if (previous_) throw E_UNEXPECTED;
        const auto recovery=recoverProfile(root_); if (recovery.readOnly) throw E_ACCESSDENIED;
        owner_=token(); directory_=root_/L".transactions"/path(owner_);
        saved_={{"format","WallpaperHUD.ProfileTransaction"},{"version",1},{"owner",owner_},{"operation",operation},{"phase","building"},{"entries",Json::array()}};
        try { std::filesystem::create_directories(ioPath(directory_)); journal(directory_/L"journal.json",saved_); }
        catch (...) { try { if (std::filesystem::exists(ioPath(directory_))) removeOwned(root_,directory_); } catch (...) {} throw; }
        currentProfileTransaction=this;
    }
    ~ProfileTransaction() {
        profileCancellationProbe={};
        if (!finished_) { try { rollback(); } catch (...) {} }
        if (currentProfileTransaction==this) currentProfileTransaction=previous_;
    }
    ProfileTransaction(const ProfileTransaction&)=delete;
    ProfileTransaction& operator=(const ProfileTransaction&)=delete;
    void generations(const std::string& scene,std::uint64_t before,std::uint64_t after) {
        saved_["sceneId"]=scene; saved_["beforeGeneration"]=before; saved_["afterGeneration"]=after;
    }
    void cancellation(std::function<bool()> probe) { profileCancellationProbe=std::move(probe); }
    void onFailure(std::function<void(const profile_detail::Json&)> callback) { failure_=std::move(callback); }
    void enlistProjectSources(const std::filesystem::path& suppliedProject) {
        using namespace profile_detail;
        if (prepared_ || finished_) throw E_UNEXPECTED;
        const auto project=projectSourceRoot(suppliedProject);
        if (same(project,root_)) throw E_ACCESSDENIED;
        if (projectLock_) {if (!same(project,journalProjectRoot(saved_))) throw E_ACCESSDENIED;return;}
        auto projectLock=std::make_unique<ProjectSourceLock>(project);
        recoverProjectSourcesLocked(project,root_);
        saved_["version"]=2;saved_["projectRoot"]=utf8(project.wstring());
        journal(directory_/L"journal.json",saved_);
        projectLock_=std::move(projectLock);
        writeProjectParticipant(root_,saved_);
    }
    std::filesystem::path writePath(const std::filesystem::path& supplied,bool immutable=false) {
        using namespace profile_detail;
        const auto target=normalized(supplied);
        if (projectLock_) {
            const auto project=journalProjectRoot(saved_),participant=projectParticipantDirectory(project,owner_);
            if (within(participant/L"stage",target)) {ordinaryPath(project,target);return target;}
        }
        const bool external=projectLock_ && within(journalProjectRoot(saved_),target) &&
            (!within(root_,target) || within(journalProjectRoot(saved_)/L"content"/L"assets",target) ||
                within(journalProjectRoot(saved_)/L"content"/L"presets",target));
        const auto targetRoot=external?journalProjectRoot(saved_):root_;
        if (external) (void)checkedProjectSourceTarget(targetRoot,utf8(target.lexically_relative(targetRoot).generic_wstring()));
        else ordinaryPath(root_,target);
        if (within(directory_,target)) return target;
        if (within(root_/L".transactions",target)) throw E_ACCESSDENIED;
        if (prepared_ || finished_) throw E_UNEXPECTED;
        if (const auto* match=findStagedTarget(target)) {
            if (saved_.at("entries").at(match->second).value("remove",false)) throw E_ACCESSDENIED;
            return stagedPath(target,*match);
        }
        const auto descendant=stagedTargets_.lower_bound(target);
        if (descendant!=stagedTargets_.end() && within(target,descendant->first)) throw E_INVALIDARG;
        auto& entries=saved_["entries"];
        const auto slot=std::to_wstring(entries.size());
        const auto storage=external?projectParticipantDirectory(targetRoot,owner_):directory_;
        const auto stage=storage/L"stage"/slot/target.filename(),backup=storage/L"backup"/slot/target.filename();
        Json entry={{"target",utf8(target.lexically_relative(targetRoot).generic_wstring())},
            {"staged",utf8(stage.lexically_relative(targetRoot).generic_wstring())},{"backup",utf8(backup.lexically_relative(targetRoot).generic_wstring())},
            {"immutable",immutable},{"hadBefore",false},{"beforeHash",""},{"afterHash",""}};
        if (external) entry["projectSource"]=true;
        const auto indexed=stagedTargets_.emplace(target,entries.size()).first;
        try { entries.push_back(std::move(entry)); }
        catch (...) { stagedTargets_.erase(indexed); throw; }
        journal(directory_/L"journal.json",saved_); std::filesystem::create_directories(ioPath(stage.parent_path())); return stage;
    }
    void retirePath(const std::filesystem::path& supplied) {
        using namespace profile_detail;
        const auto target=normalized(supplied);
        const auto project=projectLock_?journalProjectRoot(saved_):Path{};
        const bool editorLayout=!project.empty() && projectEditorLayoutTarget(project,target);
        if (editorLayout) {
            checkedProjectSourceTarget(project,utf8(target.lexically_relative(project).generic_wstring()));
            if (!std::filesystem::is_regular_file(ioPath(target))) throw E_INVALIDARG;
        } else ordinaryPath(root_,target);
        const auto* match=findStagedTarget(target);
        if (match && !same(target,match->first)) throw E_INVALIDARG;
        const auto stage=writePath(target);
        auto& entry=saved_["entries"].at(stagedTargets_.at(target));
        if (projectSourceEntry(entry) && !editorLayout) throw E_ACCESSDENIED;
        // A superseded copy staged by this operation never needs publication.
        if (std::filesystem::exists(ioPath(stage))) removeOwned(editorLayout?project:root_,stage);
        entry["immutable"]=false;
        entry["remove"]=true;
        journal(directory_/L"journal.json",saved_);
    }
    std::vector<std::filesystem::path> retiringPaths() const {
        std::vector<std::filesystem::path> paths;
        for (const auto& entry:saved_.at("entries"))
            if (entry.value("remove",false)) paths.push_back(profile_detail::entryTarget(root_,saved_,entry));
        return paths;
    }
    std::filesystem::path readPath(const std::filesystem::path& supplied) const {
        using namespace profile_detail;
        const auto target=normalized(supplied);
        if (const auto* match=findStagedTarget(target)) {
            const auto staged=stagedPath(target,*match);
            if (saved_.at("entries").at(match->second).value("remove",false) ||
                std::filesystem::exists(ioPath(staged))) return staged;
        }
        return supplied;
    }
    void prepare() {
        using namespace profile_detail;
        if (prepared_ || finished_) throw E_UNEXPECTED;
        std::size_t preparedEntries=0;
        for (auto& entry:saved_["entries"]) {
            profileProgress(ProfileProgressStage::prepare,preparedEntries++,saved_["entries"].size());
            const auto target=step("prepare","resolve-target",&entry,[&]{return entryTarget(root_,saved_,entry);});
            const auto stage=step("prepare","resolve-stage",&entry,[&]{return entryStorage(root_,saved_,entry,"staged");});
            const bool remove=entry.value("remove",false);
            const bool exists=step("prepare","entry-check",&entry,[&]{
                if (!remove && !std::filesystem::exists(ioPath(stage))) throw HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
                const bool found=std::filesystem::exists(ioPath(target));
                if (remove && projectSourceEntry(entry) && !std::filesystem::is_regular_file(ioPath(target)))
                    throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
                if (found && entry.at("immutable").get<bool>()) throw HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
                return found;
            });
            entry["hadBefore"]=exists;
            entry["beforeHash"]=step("prepare","before-hash",&entry,[&]{return exists?hash(target):std::string{};});
            if (!remove) entry["afterHash"]=step("prepare","after-hash-flush",&entry,[&]{return hash(stage,true);});
        }
        saved_["phase"]="prepared";
        step("prepare","final-journal",nullptr,[&]{journal(directory_/L"journal.json",saved_);});prepared_=true;
    }
    void commit() {
        using namespace profile_detail;
        if (!prepared_ || finished_) throw E_UNEXPECTED;
        // Commit has one durable outcome; cancellation after this point only affects delivery.
        profileCancellationProbe={};
        saved_["phase"]="committing";
        step("commit","begin-journal",nullptr,[&]{journal(directory_/L"journal.json",saved_);});
        try {
            std::size_t committedEntries=0;
            for (const auto& entry:saved_["entries"]) {
                profileProgress(ProfileProgressStage::commit,committedEntries++,saved_["entries"].size());
                const auto target=step("commit","resolve-target",&entry,[&]{return entryTarget(root_,saved_,entry);});
                const auto stage=step("commit","resolve-stage",&entry,[&]{return entryStorage(root_,saved_,entry,"staged");});
                const auto backup=step("commit","resolve-backup",&entry,[&]{return entryStorage(root_,saved_,entry,"backup");});
                const bool exists=step("commit","entry-check",&entry,[&]{
                    const bool found=std::filesystem::exists(ioPath(target));
                    if (found!=entry.at("hadBefore").get<bool>()) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
                    return found;
                });
                step("commit","before-hash",&entry,[&]{if (exists && hash(target)!=entry.at("beforeHash").get<std::string>()) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);});
                const bool remove=entry.value("remove",false);
                if (!remove) step("commit","after-hash",&entry,[&]{if (hash(stage)!=entry.at("afterHash").get<std::string>()) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);});
                if (exists) step("commit","move-before",&entry,[&]{move(target,backup,false);});
                if (!remove) step("commit","move-after",&entry,[&]{move(stage,target,false);});
            }
            auto committed=saved_; committed["phase"]="committed";
            step("commit","final-journal",nullptr,[&]{journal(directory_/L"journal.json",committed);});
            saved_=std::move(committed); committed_=true; finished_=true;
        } catch (...) { try { rollback(); } catch (...) {} throw; }
        // Cleanup failure is recovered from the durable committed journal on the next start.
        try { cleanupFinishedJournal(root_,directory_,saved_); } catch (...) {}
        projectLock_.reset();
    }
    void rollback() {
        using namespace profile_detail;
        if (committed_ || finished_) return;
        profileCancellationProbe={};
        const auto phase=saved_.value("phase",std::string{});
        if (phase=="prepared" || phase=="committing" || phase=="committed") rollbackJournal(root_,directory_,saved_);
        saved_["phase"]="rolled_back"; journal(directory_/L"journal.json",saved_); finished_=true;
        cleanupFinishedJournal(root_,directory_,saved_); projectLock_.reset();
    }
    bool committed() const { return committed_; }
    const std::filesystem::path& root() const { return root_; }
    std::filesystem::path scratchDirectory() {
        if (prepared_ || finished_) throw E_UNEXPECTED;
        const auto result=directory_/L"scratch"/profile_detail::path(profile_detail::token());
        std::filesystem::create_directories(profile_detail::ioPath(result)); return result;
    }
private:
    struct TargetPathLess {
        bool operator()(const profile_detail::Path& left,const profile_detail::Path& right) const {
            auto a=left.begin(),b=right.begin();
            for (;a!=left.end() && b!=right.end();++a,++b) {
                const auto order=_wcsicmp(a->c_str(),b->c_str());
                if (order!=0) return order<0;
            }
            return a==left.end() && b!=right.end();
        }
    };
    using StagedTargets=std::map<profile_detail::Path,std::size_t,TargetPathLess>;

    const StagedTargets::value_type* findStagedTarget(const profile_detail::Path& target) const {
        if (stagedTargets_.empty()) return nullptr;
        for (auto candidate=target;;) {
            const auto found=stagedTargets_.find(candidate);
            if (found!=stagedTargets_.end()) return &*found;
            const auto parent=candidate.parent_path();
            if (parent==candidate) return nullptr;
            candidate=parent;
        }
    }
    profile_detail::Path stagedPath(const profile_detail::Path& target,const StagedTargets::value_type& match) const {
        using namespace profile_detail;
        const auto& entry=saved_.at("entries").at(match.second);
        const auto existing=entryTarget(root_,saved_,entry);
        auto result=entryStorage(root_,saved_,entry,"staged");
        // Paths match by case-insensitive components. Append the unmatched
        // components without comparing the prefix again with different rules.
        auto suffix=target.begin();
        for (auto part=existing.begin();part!=existing.end();++part) ++suffix;
        for (;suffix!=target.end();++suffix) result/=*suffix;
        return result;
    }
    void reportFailure(const char* phase,const char* action,const profile_detail::Json* entry,HRESULT code,const char* error=nullptr) noexcept {
        using namespace profile_detail;
        if (!failure_) return;
        try {
            Json fields={{"kind","profile-transaction-failed"},{"phase",phase},{"step",action},{"hresult",static_cast<std::int32_t>(code)},
                {"owner",owner_},{"requestId",saved_.value("operation",std::string{})},{"profileRoot",utf8(root_.wstring())},
                {"journal",utf8((directory_/L"journal.json").wstring())}};
            if (error) fields["error"]=error;
            if (entry) {
                fields["entry"]=*entry;
                try {fields["target"]=utf8(entryTarget(root_,saved_,*entry).wstring());}catch(...){}
                try {fields["staged"]=utf8(entryStorage(root_,saved_,*entry,"staged").wstring());}catch(...){}
                try {fields["backup"]=utf8(entryStorage(root_,saved_,*entry,"backup").wstring());}catch(...){}
            }
            failure_(fields);
        } catch (...) {}
    }
    template<class Work> std::invoke_result_t<Work&> step(const char* phase,const char* action,const profile_detail::Json* entry,Work&& work) {
        try {return work();}
        catch (HRESULT code) {reportFailure(phase,action,entry,code);throw;}
        catch (const std::filesystem::filesystem_error& error) {reportFailure(phase,action,entry,HRESULT_FROM_WIN32(error.code().value()),error.what());throw;}
        catch (const std::exception& error) {reportFailure(phase,action,entry,E_FAIL,error.what());throw;}
        catch (...) {reportFailure(phase,action,entry,E_FAIL);throw;}
    }
    std::filesystem::path root_,directory_;
    std::shared_ptr<std::recursive_mutex> mutex_;
    std::unique_lock<std::recursive_mutex> lock_;
    ProfileTransaction* previous_{};
    profile_detail::Json saved_;
    std::function<void(const profile_detail::Json&)> failure_;
    std::unique_ptr<profile_detail::ProjectSourceLock> projectLock_;
    // Only in-process lookup uses this index. The journal remains the authority
    // for validation, publication and recovery.
    StagedTargets stagedTargets_;
    std::string owner_;
    bool prepared_{},finished_{},committed_{};
};

inline std::filesystem::path profileWritePath(const std::filesystem::path& target,bool immutable=false) {
    return activeProfileTransaction()?activeProfileTransaction()->writePath(target,immutable):target;
}
inline std::filesystem::path profileReadPath(const std::filesystem::path& target) {
    return activeProfileTransaction()?activeProfileTransaction()->readPath(target):target;
}
inline std::filesystem::path profileWriteDirectory(const std::filesystem::path& target,bool immutable=false) {
    const auto result=profileWritePath(target,immutable); std::filesystem::create_directories(profile_detail::ioPath(result)); return result;
}
inline void profileStageDirectory(const std::filesystem::path& source,const std::filesystem::path& target,bool immutable=true) {
    const auto destination=profileWritePath(target,immutable);
    if (std::filesystem::exists(profile_detail::ioPath(destination))) throw HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
    profile_detail::move(source,destination,false);
}
inline std::filesystem::path profileScratchDirectory() {
    if (!activeProfileTransaction()) throw E_UNEXPECTED;
    return activeProfileTransaction()->scratchDirectory();
}
}
