#include "probe_state.hpp"
#include "persistence_system.hpp"
#include "native/domains/editor/object_group_defaults.hpp"
#include "native/domains/scene/component_contract.hpp"
#include "native/favorites.hpp"
#include "native/domains/scene/object_action.hpp"
#include "state_core.hpp"
#include "core/transforms.hpp"
#include "state_resources.hpp"
#include "native/profile_transaction.hpp"
#include "native/resource_layer_storage.hpp"
#include "native/logging_system.hpp"
#include "text_state.hpp"
#include "scene_snapshot.hpp"
#include "native/domains/editor/interactive_edit_metrics.hpp"
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>
#include <map>
#include <set>

namespace hud {
static void normalizeRetiredPlacementMetadata(ProbeState& state,nlohmann::json* parsed=nullptr) {
    if (state.libraryMetadata.find("\"keepOnScreen\"")==std::string::npos &&
        state.libraryMetadata.find("\"placementGroups\"")==std::string::npos) return;
    std::optional<nlohmann::json> local;
    if (!parsed) parsed=&local.emplace(parseSceneLibraryMetadata(state.libraryMetadata));
    auto instances=parsed->find("instances");
    if (instances==parsed->end() || !instances->is_array()) return;
    bool changed=false;
    for (auto& instance:*instances) {
        auto baseline=instance.find("baseline");
        if (baseline==instance.end() || !baseline->is_object()) continue;
        changed|=baseline->erase("placementGroups")!=0;
        if (auto objects=baseline->find("objects");objects!=baseline->end() && objects->is_array())
            for (auto& object:*objects) changed|=discardRetiredPlacementFields(object);
    }
    if (changed) state.libraryMetadata=parsed->dump();
}

void pruneImageVisuals(ProbeState& state) {
    pruneImageVisuals(state,nullptr);
}
void pruneImageVisuals(ProbeState& state,const nlohmann::json* parsedMetadata) {
    if (state.imageVisuals.empty()) return;
    std::set<std::wstring> referenced;
    for (const auto& object:state.objects) if (object.basic.image && !object.basic.image->path.empty())
        referenced.insert(imageVisualIdentity(object.basic.image->path));
    if (state.libraryMetadata.find(personalGalleryMetadataKey)!=std::string::npos) {
        std::optional<nlohmann::json> localMetadata;
        if (!parsedMetadata) parsedMetadata=&localMetadata.emplace(parseSceneLibraryMetadata(state.libraryMetadata));
        const auto& metadata=*parsedMetadata;
        if (const auto layer=metadata.find(personalGalleryMetadataKey);layer!=metadata.end()) {
            const auto keys=layer->find("visualKeys");
            if (keys!=layer->end()) {
                if (!keys->is_object() || keys->size()>stateLimits::objects) throw E_INVALIDARG;
                for (const auto& value:*keys) {
                    const auto& key=value.get_ref<const std::string&>();
                    if (!resource_layers::hash(key)) throw E_INVALIDARG;
                    referenced.emplace(key.begin(),key.end());
                }
            }
        }
    }
    std::erase_if(state.imageVisuals,[&](const auto& entry) {
        return !referenced.contains(entry.first) || entry.second.isDefault();
    });
}

namespace {
constexpr std::uint32_t magic=0x53504857,maxBytes=stateLimits::sceneBytes;
struct Writer {
    std::vector<unsigned char> data;
    template<class T> void pod(T value) {
        const auto bytes=reinterpret_cast<const unsigned char*>(&value);
        data.insert(data.end(),bytes,bytes+sizeof(value));
    }
    void string(const std::wstring& value) {
        if (value.size()>stateLimits::stringUnits || value.find(L'\0')!=value.npos) throw E_INVALIDARG;
        pod(static_cast<std::uint32_t>(value.size()));
        const auto bytes=reinterpret_cast<const unsigned char*>(value.data());
        data.insert(data.end(),bytes,bytes+value.size()*sizeof(wchar_t));
    }
};
struct Reader {
    const std::vector<unsigned char>& data;
    std::size_t at{};
    template<class T> T pod() {
        if (data.size()-at<sizeof(T)) throw E_INVALIDARG;
        T value{}; std::memcpy(&value,data.data()+at,sizeof(value)); at+=sizeof(value); return value;
    }
    std::wstring string() {
        const auto size=pod<std::uint32_t>();
        if (size>stateLimits::stringUnits || size*sizeof(wchar_t)>data.size()-at) throw E_INVALIDARG;
        std::wstring value(size,L'\0');
        std::memcpy(value.data(),data.data()+at,size*sizeof(wchar_t)); at+=size*sizeof(wchar_t);
        if (value.find(L'\0')!=value.npos) throw E_INVALIDARG;
        return value;
    }
};
#include "probe_state_codec_v50.inl"
std::size_t savedObjectEncodedBytes(const SavedObject& object) {
    Writer writer; writeObject(writer,object); return writer.data.size();
}
namespace {
struct SceneFileStamp {
    bool exists{};
    DWORD volume{},indexHigh{},indexLow{},sizeHigh{},sizeLow{},writeHigh{},writeLow{};
    bool operator==(const SceneFileStamp&) const=default;
};
SceneFileStamp sceneFileStamp(const std::filesystem::path& path) {
    const auto file=CreateFileW(profile_detail::ioPath(path).c_str(),FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if (file==INVALID_HANDLE_VALUE) {
        const auto error=GetLastError();
        if (error==ERROR_FILE_NOT_FOUND || error==ERROR_PATH_NOT_FOUND) return {};
        throw HRESULT_FROM_WIN32(error);
    }
    BY_HANDLE_FILE_INFORMATION info{};
    const auto valid=GetFileInformationByHandle(file,&info);
    const auto error=valid?ERROR_SUCCESS:GetLastError(); CloseHandle(file);
    if (!valid) throw HRESULT_FROM_WIN32(error);
    return {true,info.dwVolumeSerialNumber,info.nFileIndexHigh,info.nFileIndexLow,
        info.nFileSizeHigh,info.nFileSizeLow,info.ftLastWriteTime.dwHighDateTime,info.ftLastWriteTime.dwLowDateTime};
}
}
static HRESULT writePreparedProbeState(const std::filesystem::path& path,const ProbeState& state,
    const std::vector<unsigned char>& bytes,SceneFileStamp* preparedStamp=nullptr,bool verifyReadBack=false) {
    HANDLE file=INVALID_HANDLE_VALUE;
    std::filesystem::path temporary;
    std::unique_ptr<ProfileTransaction> own;
    try {
        if (!activeProfileTransaction()) own=std::make_unique<ProfileTransaction>(path.parent_path(),newStateIdentity());
        // Layer publication participates in the exact same journal as the
        // accepted scene; a failure rolls both back without changing defaults.
        if (path.filename()!=L"scene.bin") resource_layers::persistCustom(path.parent_path(),state);
        const auto destination=profileWritePath(path);
        std::filesystem::create_directories(profile_detail::ioPath(destination.parent_path()));
        temporary=destination; temporary+=L".writing";
        file=CreateFileW(profile_detail::ioPath(temporary).c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
        if (file==INVALID_HANDLE_VALUE) throw HRESULT_FROM_WIN32(GetLastError());
        DWORD written{};
        if (!WriteFile(file,bytes.data(),static_cast<DWORD>(bytes.size()),&written,nullptr) || written!=bytes.size())
            throw HRESULT_FROM_WIN32(ERROR_WRITE_FAULT);
        if (!FlushFileBuffers(file)) throw HRESULT_FROM_WIN32(GetLastError());
        CloseHandle(file); file=INVALID_HANDLE_VALUE;
        if (!MoveFileExW(profile_detail::ioPath(temporary).c_str(),profile_detail::ioPath(destination).c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
            throw HRESULT_FROM_WIN32(GetLastError());
        temporary.clear();
        if (preparedStamp) {
            // The journal renames this staged file within the profile volume.
            // Its identity, size and last-write time survive that rename.
            const auto stamp=sceneFileStamp(destination);
            if (!stamp.exists) throw HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
            *preparedStamp=stamp;
        }
        if (verifyReadBack) {
            const auto reopened=loadProbeState(destination);
            if (FAILED(reopened.code)) throw reopened.code;
            auto expected=state;
            normalizeRetiredPlacementMetadata(expected);
            if (expected.libraryMetadata.find("\"editMode\"")!=std::string::npos) edit_mode::pruneSceneEdits(expected);
            if (!reopened.found || reopened.state.sceneId!=expected.sceneId || reopened.state.generation!=expected.generation ||
                reopened.state.objects.size()!=expected.objects.size() || reopened.state.libraryMetadata!=expected.libraryMetadata)
                throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
        }
        if (own) { own->generations(state.sceneId,state.generation,state.generation); own->prepare(); own->commit(); }
        return S_OK;
    } catch (HRESULT hr) {
        if (file!=INVALID_HANDLE_VALUE) CloseHandle(file);
        if (!temporary.empty()) DeleteFileW(profile_detail::ioPath(temporary).c_str());
        return hr;
    } catch (...) {
        if (file!=INVALID_HANDLE_VALUE) CloseHandle(file);
        if (!temporary.empty()) DeleteFileW(profile_detail::ioPath(temporary).c_str());
        return E_FAIL;
    }
}
static HRESULT saveProbeStateImpl(const std::filesystem::path& path,const ProbeState& state,bool verifyReadBack) {
    std::vector<unsigned char> bytes;
    const auto code=encodeProbeState(state,bytes);
    const auto result=FAILED(code)?code:writePreparedProbeState(path,state,bytes,nullptr,verifyReadBack);
    try { HUD_LOG_EVENT(FAILED(result)?LogLevel::Error:LogLevel::Info,"scene","save",
        {{"path",profile_detail::utf8(path.wstring())},{"sceneId",state.sceneId},
         {"generation",state.generation},{"hresult",static_cast<std::int32_t>(result)},
         {"errorCode",FAILED(result)?"SCENE_SAVE_FAILED":""}}); } catch (...) {}
    return result;
}
HRESULT saveProbeState(const std::filesystem::path& path,const ProbeState& state) {
    return saveProbeStateImpl(path,state,false);
}
HRESULT saveVerifiedProbeState(const std::filesystem::path& path,const ProbeState& state) {
    return saveProbeStateImpl(path,state,true);
}
PersistenceSystem::PersistenceSystem(HWND window,UINT loaded,UINT saved,UINT stopped,
    std::filesystem::path path,AfterLoad afterLoad)
    :PersistenceSystem(std::move(path),[window,loaded,saved,stopped](Notification event) {
        if (window) PostMessageW(window,event==Notification::Loaded?loaded:event==Notification::Saved?saved:stopped,0,0);
    },{},std::move(afterLoad)) {}
PersistenceSystem::PersistenceSystem(std::filesystem::path path,Notify notify,BeforeWrite beforeWrite,AfterLoad afterLoad)
    :notify_(std::move(notify)),beforeWrite_(std::move(beforeWrite)),afterLoad_(std::move(afterLoad)),
    path_(std::move(path)),worker_([this](std::stop_token stop){run(stop);}) {}
PersistenceSystem::~PersistenceSystem() { stop(); }
std::optional<ProbeStateLoad> PersistenceSystem::takeLoad() {
    std::lock_guard lock(mutex_); auto result=std::move(load_); load_.reset(); return result;
}
std::optional<ProbeStateSave> PersistenceSystem::takeSave() {
    std::lock_guard lock(mutex_); if (saves_.empty()) return {};
    auto result=std::move(saves_.front()); saves_.pop_front(); --admitted_; return result;
}
std::uint64_t PersistenceSystem::request(ProbeState state) {
    return enqueue(std::move(state),{});
}
std::uint64_t PersistenceSystem::requestPrepared(ProbeState state,std::vector<unsigned char> bytes) {
    if (bytes.empty()) return 0;
    return enqueue(std::move(state),std::move(bytes));
}
std::uint64_t PersistenceSystem::requestSnapshot(std::shared_ptr<const SceneSnapshot> snapshot) {
    if (!snapshot) return 0;
    ProbeState identity; identity.sceneId=snapshot->header().sceneId; identity.generation=snapshot->generation();
    return enqueue(std::move(identity),{},std::move(snapshot));
}
void PersistenceSystem::acknowledgeDurable(std::string sceneId,std::uint64_t generation) {
    {
        std::lock_guard lock(mutex_);
        if (worker_.get_stop_token().stop_requested()) return;
        acknowledgedDurable_=std::pair{std::move(sceneId),generation};
    }
    wake_.notify_all();
}
std::uint64_t PersistenceSystem::enqueue(ProbeState state,std::vector<unsigned char> bytes,
    std::shared_ptr<const SceneSnapshot> snapshot) {
    std::uint64_t sequence{}; bool replaced=false;
    {
        std::lock_guard lock(mutex_);
        if (worker_.get_stop_token().stop_requested() || sequence_==UINT64_MAX || admitted_>=64) return 0;
        if (pending_) {
            saves_.push_back({pending_->sequence,HRESULT_FROM_WIN32(ERROR_CANCELLED),pending_->state.generation,pending_->state.sceneId,true});
            replaced=true;
        }
        sequence=++sequence_; pending_=SaveJob{sequence,std::move(state),std::move(bytes),std::move(snapshot)}; ++admitted_;
    }
    wake_.notify_all();
    if (replaced) HUD_LOG_EVENT(LogLevel::Info,"scene","save_superseded");
    if (replaced && notify_) notify_(Notification::Saved);
    return sequence;
}
bool PersistenceSystem::idle() const {
    std::lock_guard lock(mutex_); return !working_ && !pending_ && !acknowledgedDurable_ && saves_.empty();
}
void PersistenceSystem::stop() { worker_.request_stop(); wake_.notify_all(); }
void PersistenceSystem::run(std::stop_token stop) {
    std::filesystem::path path;
    ProbeStateLoad initial;
    std::optional<SceneFileStamp> knownStamp;
    HRESULT domainCode{S_OK};
    try {
        path=path_.empty()?favoritesPath().parent_path()/L"probe-state.bin":path_;
        const auto writerMutex=profileMutex(path.parent_path());
        std::lock_guard writerLock(*writerMutex);
        const auto recovered=recoverProfile(path.parent_path());
        if (FAILED(recovered.code) || recovered.readOnly) {
            initial.code=FAILED(recovered.code)?recovered.code:E_ACCESSDENIED;
            initial.writable=false; initial.status=StateDomainStatus::RecoveryRequired;
            initial.diagnostics=recovered.diagnostics;
        } else initial=loadProbeState(path);
        if (SUCCEEDED(initial.code) && initial.found && initial.writable && afterLoad_ && !stop.stop_requested())
            afterLoad_(path,initial.state,stop);
        if (SUCCEEDED(initial.code) && initial.writable) knownStamp=sceneFileStamp(path);
    } catch (HRESULT hr) { initial.code=hr; initial.writable=false; }
      catch (...) { initial.code=E_FAIL; initial.writable=false; }
    if (FAILED(initial.code) || !initial.writable)
        domainCode=initial.status==StateDomainStatus::Corrupt || initial.status==StateDomainStatus::Incompatible ||
            initial.status==StateDomainStatus::RecoveryRequired?HRESULT_FROM_WIN32(ERROR_INVALID_DATA):
            FAILED(initial.code)?initial.code:E_ACCESSDENIED;
    try { HUD_LOG_EVENT(FAILED(initial.code)?LogLevel::Error:LogLevel::Info,"scene","load",
        {{"path",profile_detail::utf8(path.wstring())},{"found",initial.found},
         {"writable",initial.writable},{"hresult",static_cast<std::int32_t>(initial.code)},
         {"errorCode",FAILED(initial.code)?"SCENE_LOAD_FAILED":""}}); } catch (...) {}
    if (!path.empty()) {
        std::vector<std::wstring> roots;
        bool readable=SUCCEEDED(initial.code);
        if (readable) try { roots=sceneResourcePaths(initial.state); } catch (...) { readable=false; }
        registerProfileResources(path.parent_path(),"scene",std::move(roots),initial.state.generation,readable);
    }
    { std::lock_guard lock(mutex_); load_=std::move(initial); working_=false; }
    if (notify_) notify_(Notification::Loaded);
    for (;;) {
        std::optional<SaveJob> next;
        std::optional<std::pair<std::string,std::uint64_t>> acknowledged;
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock,stop,[this]{return pending_.has_value() || acknowledgedDurable_.has_value();});
            if (!pending_ && !acknowledgedDurable_ && stop.stop_requested()) break;
            acknowledged=std::move(acknowledgedDurable_); acknowledgedDurable_.reset();
            next=std::move(pending_); pending_.reset(); working_=true;
        }
        if (acknowledged) {
            try {
                const auto writerMutex=profileMutex(path.parent_path()); std::lock_guard writerLock(*writerMutex);
                const auto durable=loadProbeState(path);
                if (SUCCEEDED(durable.code) && durable.found && durable.state.sceneId==acknowledged->first &&
                    durable.state.generation==acknowledged->second) {
                    knownStamp=sceneFileStamp(path); domainCode=S_OK;
                } else domainCode=FAILED(durable.code)?durable.code:HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
            } catch (HRESULT hr) { domainCode=hr; } catch (...) { domainCode=E_FAIL; }
        }
        if (!next) {
            { std::lock_guard lock(mutex_); working_=false; }
            if (notify_) notify_(Notification::Saved);
            continue;
        }
        HRESULT code=S_OK;
        {
            std::shared_ptr<std::recursive_mutex> writerMutex;
            std::unique_lock<std::recursive_mutex> writerLock;
            std::optional<ResourceLifetimeSystem::PreparedDomain> sceneResources;
            SceneFileStamp preparedStamp;
            try {
                // Both interactive snapshots and pre-encoded history edits
                // depend on the last durable scene accepted by this worker.
                const bool requiresKnownScene=next->snapshot || !next->bytes.empty();
                if (requiresKnownScene && FAILED(domainCode)) code=domainCode;
                if (SUCCEEDED(code) && next->snapshot) next->state=next->snapshot->materialize();
                if (SUCCEEDED(code) && next->bytes.empty()) code=encodeProbeState(next->state,next->bytes);
                if (SUCCEEDED(code) && beforeWrite_) code=beforeWrite_(next->state);
                if (SUCCEEDED(code) && !path.empty()) {
                    writerMutex=profileMutex(path.parent_path());
                    writerLock=std::unique_lock(*writerMutex);
                    const auto previous=loadProbeState(path);
                    const auto currentStamp=sceneFileStamp(path);
                    if (FAILED(previous.code)) code=requiresKnownScene &&
                        (previous.status==StateDomainStatus::Corrupt || previous.status==StateDomainStatus::Incompatible ||
                         previous.status==StateDomainStatus::RecoveryRequired)?HRESULT_FROM_WIN32(ERROR_INVALID_DATA):previous.code;
                    else if (requiresKnownScene && knownStamp && *knownStamp!=currentStamp)
                        code=HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
                    else if (requiresKnownScene && previous.found && previous.state.sceneId!=next->state.sceneId)
                        code=HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
                    else if (previous.found && previous.state.sceneId==next->state.sceneId && previous.state.generation>next->state.generation)
                        code=HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
                    else {
                        sceneResources.emplace(ResourceLifetimeSystem::instance().prepareDomain(path.parent_path(),"scene",
                            sceneResourcePaths(next->state),next->state.generation,true));
                        code=writePreparedProbeState(path,next->state,next->bytes,&preparedStamp);
                    }
                }
            } catch (HRESULT hr) { code=hr; }
              catch (const nlohmann::json::exception&) { code=HRESULT_FROM_WIN32(ERROR_INVALID_DATA); }
              catch (...) { code=E_FAIL; }
            if (SUCCEEDED(code) && sceneResources) {
                knownStamp=preparedStamp;
                std::move(*sceneResources).publish();
            }
        }
        try { HUD_LOG_EVENT(FAILED(code)?LogLevel::Error:LogLevel::Info,"scene","save_worker_terminal",
            {{"path",profile_detail::utf8(path.wstring())},{"sequence",next->sequence},
             {"generation",next->state.generation},{"hresult",static_cast<std::int32_t>(code)},
             {"errorCode",FAILED(code)?"SCENE_SAVE_FAILED":""}}); } catch (...) {}
        {
            std::lock_guard lock(mutex_);
            saves_.push_back({next->sequence,code,next->state.generation,next->state.sceneId}); working_=false;
        }
        if (notify_) notify_(Notification::Saved);
    }
    HUD_LOG_EVENT(LogLevel::Info,"scene","store_worker_stopped");
    if (notify_) notify_(Notification::Stopped);
}
}
