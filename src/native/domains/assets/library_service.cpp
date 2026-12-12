#include "library_service.hpp"
#include "core/playback.hpp"
#include "detail_scene_thumbnail.hpp"
#include "preset_thumbnail.hpp"
#include "native/domains/editor/user_edit_bindings.hpp"
#include "native/image.hpp"
#include "native/image_assets.hpp"
#include "native/json_wire_unsigned.hpp"
#include "native/scene_image_source_policy.hpp"
#include "native/domains/editor/image_selection_geometry.hpp"
#include "native/resource_layer_storage.hpp"
#include "native/gallery_profile.hpp"
#include "native/domains/editor/edit_save_timing.hpp"
#include "native/domains/editor/object_editor_png.hpp"
#include "content/content_contract.hpp"
#include "content/public_catalog_service.hpp"
#include "native/profile_transaction.hpp"
#if defined(HUD_BUILTIN_ASSET_EMBEDDED) && HUD_BUILTIN_ASSET_EMBEDDED
#include "native/resource.h"
#endif
#include "preset_upload_session.hpp"
#include "native/domains/persistence/state_core.hpp"
#include "native/domains/persistence/scene_snapshot.hpp"
#include "native/domains/animation/animation_clip_json.hpp"
#include "native/hover_feedback_json.hpp"
#include "native/domains/scene/edit_exposure_json.hpp"
#include "native/domains/persistence/state_resources.hpp"
#include "native/scene_opening.hpp"
#include "native/text_codec.hpp"
#include "native/particle_emitter_json.hpp"
#include "native/domains/editor/object_component_edit.hpp"
#include "native/domains/editor/object_group_edit.hpp"
#include "native/domains/scene/object_action.hpp"
#include "native/domains/editor/batch_component_command.hpp"
#include "native/domains/rendering/text_runtime.hpp"
#include "native/domains/rendering/rendering_system.hpp"
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
#include "native/resource_layer_custom.hpp"
#include "asset_script_edit.hpp"
#include "asset_common_options_runtime.hpp"
#include "native/asset_particle_authoring.hpp"
#include "native/asset_audio_authoring.hpp"
#include "native/domains/editor/indicator_bar_edit.hpp"
#include "native/inventory_slot_highlights.hpp"
#include "native/domains/editor/object_order_edit.hpp"
#include "native/domains/editor/slot_item_component_edit.hpp"
#include "native/domains/editor/copy_image_component_edit.hpp"
#include "native/domains/editor/scene_edit_system.hpp"
#include "native/clock_scene_setup.hpp"
#include "native/monitor_environment.hpp"
#endif
#include "native/logging_system.hpp"
#include "native/audio_assets.hpp"
#include <wincodec.h>
#include <wrl/client.h>
#include <fstream>
#include <sstream>
#include <atomic>
#include <cmath>
#include <limits>
#include <map>

namespace hud {
namespace {
using nlohmann::json;
using Microsoft::WRL::ComPtr;
std::string initializationRequestId() {
    static std::atomic<std::uint64_t> sequence{};
    return "native.initialize."+std::to_string(GetCurrentProcessId())+"."+std::to_string(++sequence);
}
std::string libraryOperationKey(const std::string& requestId,bool internal=false) {
    return internal?std::string(1,'\0')+"native:"+requestId:requestId;
}
bool libraryPreviewJob(std::string_view action) {
    return action=="objectLibrary.thumbnail" || detail_scene_thumbnail::job(action);
}
bool presetPlanQuery(std::string_view action) {
    return action=="preset.planApply" || action=="preset.planStagedDependencies";
}

std::string encodeLibraryPreview(ImageDetailsPreviewPixels& preview) {
    using namespace detail_scene_thumbnail;
    if (!preview.width || !preview.height || preview.width>sideLimit || preview.height>sideLimit ||
        preview.premultipliedBgra.size()!=std::size_t(preview.width)*preview.height*4) return {};
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICBitmap> source;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory))) ||
        FAILED(factory->CreateBitmapFromMemory(preview.width,preview.height,
            GUID_WICPixelFormat32bppPBGRA,preview.width*4,static_cast<UINT>(preview.premultipliedBgra.size()),
            preview.premultipliedBgra.data(),&source))) return {};
    return encodePreviewPng(*factory.Get(),*source.Get(),byteLimit);
}

bool assetUpdateAllCommand(std::string_view action) {
    return action=="asset.planUpdateAll" || action=="asset.updateAll";
}
void requireAssetUpdateAllTarget(const json& command) {
    const auto& id=command.at("id").get_ref<const std::string&>();
    const auto& pin=command.at("targetPin");
    if (!resource_layers::segment(id) || !pin.is_object() || pin.size()!=3 || pin.at("assetId")!=id ||
        !resource_layers::revision(pin.at("devRevision").get_ref<const std::string&>()) ||
        !resource_layers::hash(pin.at("hash").get_ref<const std::string&>()) ||
        !validRequestIdentity(command.at("sceneId").get_ref<const std::string&>()) ||
        !command.contains("expectedGeneration") ||
        (command.at("action")=="asset.updateAll" &&
            !resource_layers::hash(command.at("planToken").get_ref<const std::string&>()))) throw E_INVALIDARG;
}
json assetUpdateAllIdentity(const json& command) {
    return {{"id",command.at("id")},{"sceneId",command.at("sceneId")},
        {"expectedGeneration",stateWireUnsigned(stateUnsigned(command.at("expectedGeneration")))},
        {"targetPin",command.at("targetPin")},{"planToken",command.at("planToken")}};
}

bool permanentAssetDeleteCommand(std::string_view action) {
    return action==planPermanentAssetDeleteAction || action==permanentAssetDeleteAction;
}

void requirePermanentAssetDeleteTarget(const json& command) {
    const auto& id=command.at("id").get_ref<const std::string&>();
    if (!resource_layers::segment(id) ||
        !validRequestIdentity(command.at("sceneId").get_ref<const std::string&>()) ||
        !command.contains("expectedGeneration") ||
        (command.at("action")==permanentAssetDeleteAction ?
            !resource_layers::hash(command.at("planToken").get_ref<const std::string&>()) : command.contains("planToken")))
        throw E_INVALIDARG;
}

json permanentAssetDeleteIdentity(const json& command) {
    return {{"action",command.at("action")},{"id",command.at("id")},{"sceneId",command.at("sceneId")},
        {"expectedGeneration",stateWireUnsigned(stateUnsigned(command.at("expectedGeneration")))},
        {"planToken",command.value("planToken",std::string{})}};
}

bool pristineUnsavedScene(const ProbeState& scene) {
    return scene.generation==0 && scene.nextObjectId==1 && scene.objects.empty() && scene.links.empty() &&
        scene.libraryMetadata.empty() && !scene.responsiveLayout && scene.imageVisuals.empty() &&
        scene.particleDefinitions.empty() && scene.eventBindings.empty() && scene.audio.empty();
}

void waitForRetiringAssetMedia(const std::filesystem::path& root,const std::vector<std::filesystem::path>& retirementPaths) {
    using namespace std::chrono;
    const auto deadline=steady_clock::now()+seconds(2);
    const auto audio=root/L"audio",fonts=root/L"fonts";
    for (const auto& path:retirementPaths) {
        if (!profile_detail::same(path.parent_path(),audio) && !profile_detail::same(path.parent_path(),fonts)) continue;
        const auto physical=profile_detail::ioPath(path);
        for (;;) {
            profileCancellationPoint();
            const auto probe=CreateFileW(physical.c_str(),DELETE,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
                nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
            if (probe!=INVALID_HANDLE_VALUE) { CloseHandle(probe); break; }
            const auto error=GetLastError();
            if (error!=ERROR_SHARING_VIOLATION || steady_clock::now()>=deadline) throw HRESULT_FROM_WIN32(error);
            std::this_thread::sleep_for(milliseconds(25));
        }
    }
}
constexpr std::size_t assetUpdateReceiptLimit=64;
std::filesystem::path assetUpdateReceiptPath(const std::filesystem::path& root) {
    return root/L"library"/L"asset-update-receipts.json";
}
json readAssetUpdateReceipts(const std::filesystem::path& root) {
    const auto file=profileReadPath(assetUpdateReceiptPath(root));
    profile_detail::ordinaryPath(root,profile_detail::normalized(file));
    const auto readable=profile_detail::ioPath(file);
    if (!std::filesystem::exists(readable)) return json::array();
    if (!std::filesystem::is_regular_file(readable) || std::filesystem::file_size(readable)>1024*1024)
        throw HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    std::ifstream input(readable,std::ios::binary);
    const auto stored=json::parse(input);
    const auto& receipts=stored.at("receipts");
    if (stored.at("version")!=1 || !receipts.is_array() || receipts.size()>assetUpdateReceiptLimit)
        throw HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    return receipts;
}
std::optional<std::string> installedAssetUpdateFingerprint(const std::filesystem::path& root,
    const json& targetPin,const AssetLibrary& catalog) {
    if (!catalog.catalogWritable()) return {};
    const auto model=catalog.model();
    const auto& assets=model.at("assets");
    const auto& id=targetPin.at("assetId").get_ref<const std::string&>();
    const auto& revision=targetPin.at("devRevision").get_ref<const std::string&>();
    const auto& hash=targetPin.at("hash");
    if (!resource_layers::segment(id) || !resource_layers::revision(revision)) return {};
    const auto asset=std::ranges::find_if(assets,[&](const json& row) { return row.at("id")==id; });
    if (asset==assets.end() || std::ranges::none_of(asset->at("revisions"),[&](const json& row) {
        return row.value("devRevision",std::string{})==revision && row.at("hash")==hash;
    })) return {};

    const auto package=root/L"library"/L"assets"/profile_detail::path(id)/L"versions"/profile_detail::path(revision.substr(7));
    const auto source=profile_detail::normalized(profileReadPath(package));
    profile_detail::ordinaryPath(root,source);
    if (!std::filesystem::is_directory(profile_detail::ioPath(source))) return {};
    profile_detail::ordinaryPath(root,source/L"manifest.json");
    const auto manifest=resource_layers::read(package/L"manifest.json");
    if (!manifest.is_object() || manifest.value("assetId",std::string{})!=id ||
        manifest.value("devRevision",std::string{})!=revision || !manifest.contains("hash") || manifest.at("hash")!=hash)
        return {};
    return profile_detail::hash(source);
}
std::optional<std::uint64_t> completedAssetUpdate(const std::filesystem::path& root,
    const std::filesystem::path& sceneFile,const json& identity,const ProbeState& current,
    std::string_view previousInstalledHash,const AssetLibrary* library) {
    const auto expected=stateUnsigned(identity.at("expectedGeneration"));
    if (identity.at("sceneId")!=current.sceneId || expected>current.generation) return {};
    const auto mutex=profileMutex(root);
    const std::lock_guard lock(*mutex);
    for (const auto& receipt:readAssetUpdateReceipts(root)) {
        if (receipt.at("identity")!=identity) continue;
        const auto committed=stateUnsigned(receipt.at("committedGeneration"));
        const auto catalogOnly=receipt.find("previousInstalledHash");
        if (catalogOnly!=receipt.end()) {
            const auto fingerprint=receipt.find("installedFingerprint");
            if (!library || !catalogOnly->is_string() || !resource_layers::hash(previousInstalledHash) ||
                fingerprint==receipt.end() || !fingerprint->is_string() ||
                catalogOnly->get_ref<const std::string&>()!=previousInstalledHash || committed!=expected) continue;
            const auto& expectedFingerprint=fingerprint->get_ref<const std::string&>();
            if (!resource_layers::hash(expectedFingerprint)) continue;
            try {
                const auto durableCatalog=library->reopenCatalog();
                if (installedAssetUpdateFingerprint(root,identity.at("targetPin"),*durableCatalog)!=expectedFingerprint) continue;
            } catch (const std::bad_alloc&) { throw; }
              catch (...) { continue; }
        } else if (expected>=current.generation || committed!=expected+1 || committed>current.generation) continue;
        const auto disk=loadProbeState(sceneFile);
        if (SUCCEEDED(disk.code) && disk.found && disk.state.sceneId==current.sceneId &&
            disk.state.generation>=committed) return committed;
        return {};
    }
    return {};
}
void stageAssetUpdateReceipt(const std::filesystem::path& root,const json& identity,std::uint64_t committed,
    std::string_view previousInstalledHash={},const AssetLibrary* library=nullptr) {
    auto receipts=readAssetUpdateReceipts(root);
    if (receipts.size()==assetUpdateReceiptLimit) receipts.erase(receipts.begin());
    receipts.push_back({{"identity",identity},{"committedGeneration",stateWireUnsigned(committed)}});
    if (!previousInstalledHash.empty()) {
        if (!library) throw E_UNEXPECTED;
        const auto fingerprint=installedAssetUpdateFingerprint(root,identity.at("targetPin"),*library);
        if (!fingerprint) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
        receipts.back()["previousInstalledHash"]=std::string(previousInstalledHash);
        receipts.back()["installedFingerprint"]=*fingerprint;
    }
    const auto staged=profileWritePath(assetUpdateReceiptPath(root));
    profile_detail::write(staged,json{{"version",1},{"receipts",std::move(receipts)}}.dump(2));
}
std::wstring wide(const std::string& value) {
    const auto size=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,value.data(),static_cast<int>(value.size()),nullptr,0);
    if (!size && !value.empty()) throw E_INVALIDARG;
    std::wstring result(size,L'\0');
    MultiByteToWideChar(CP_UTF8,0,value.data(),static_cast<int>(value.size()),result.data(),size); return result;
}
constexpr char recoverySceneResourceDomain[]="scene.recovery-originals";
struct RecoverySceneResources {
    std::vector<std::wstring> paths;
    bool readable{true};
};
RecoverySceneResources readRecoverySceneResources(const std::filesystem::path& root,std::stop_token stop,
    const std::filesystem::path& staged={}) {
    RecoverySceneResources result;
    const auto readOriginal=[&](const std::filesystem::path& path) {
        profile_detail::ordinaryPath(root,path);
        const auto loaded=loadProbeState(path);
        if (FAILED(loaded.code)) {
            // Raw originals may be preserved precisely because their format or bytes are unusable.
            if (loaded.code!=E_INVALIDARG && loaded.code!=HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED)) result.readable=false;
            return;
        }
        if (!loaded.found) return;
        for (const auto& text:sceneResourcePaths(loaded.state)) {
            const std::filesystem::path reference(text);
            if (!reference.is_absolute()) continue;
            const auto managed=profile_detail::normalized(reference);
            if (profile_detail::within(root,managed) && !profile_detail::same(root,managed)) result.paths.push_back(managed.wstring());
        }
    };
    try {
        const auto directory=root/L"library/recovery-scenes";
        profile_detail::ordinaryPath(root,directory);
        const auto readable=profile_detail::ioPath(directory);
        if (std::filesystem::exists(readable)) for (const auto& entry:std::filesystem::directory_iterator(readable)) {
            if (stop.stop_requested()) { result.readable=false; break; }
            const auto name=entry.path().filename();
            if (name.extension()==L".bin" && profile_detail::validProjectOwner(profile_detail::utf8(name.stem().wstring())))
                readOriginal(directory/name);
        }
        if (!staged.empty() && !stop.stop_requested()) readOriginal(staged);
    } catch (...) { result.readable=false; }
    std::sort(result.paths.begin(),result.paths.end());
    result.paths.erase(std::unique(result.paths.begin(),result.paths.end()),result.paths.end());
    return result;
}
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
#include "studio_library_service_helpers.inl"

std::filesystem::path importCustomAudio(const std::filesystem::path& root,
    const std::filesystem::path& source,std::stop_token stop) {
    const auto managed=importAudioAsset(root,source,stop);
    // Playlist saves also carry their existing managed tracks.
    if (managedAudioKey(root,source)) return managed;
    return custom_resources::registerImported(root,"audio",managed,
        profile_detail::utf8(source.filename().wstring()),stop).path;
}
#endif
void writeJson(const std::filesystem::path& path,const json& value) {
    std::filesystem::create_directories(profile_detail::ioPath(path.parent_path()));
    const auto data=value.dump(2); auto temporary=path; temporary+=L".pending";
    if (data.size()>1024*1024) throw E_INVALIDARG;
    const auto file=CreateFileW(profile_detail::ioPath(temporary).c_str(),GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
    if (file==INVALID_HANDLE_VALUE) throw HRESULT_FROM_WIN32(GetLastError());
    DWORD written{};
    const bool success=WriteFile(file,data.data(),static_cast<DWORD>(data.size()),&written,nullptr) &&
        written==data.size() && FlushFileBuffers(file);
    const auto error=GetLastError(); CloseHandle(file);
    if (!success) { DeleteFileW(profile_detail::ioPath(temporary).c_str()); throw HRESULT_FROM_WIN32(error?error:ERROR_WRITE_FAULT); }
    if (!MoveFileExW(profile_detail::ioPath(temporary).c_str(),profile_detail::ioPath(path).c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) {
        const auto hr=HRESULT_FROM_WIN32(GetLastError()); DeleteFileW(profile_detail::ioPath(temporary).c_str()); throw hr;
    }
}
std::string base64(const std::string& bytes) {
    constexpr char alphabet[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string result; result.reserve((bytes.size()+2)/3*4);
    for (std::size_t at=0;at<bytes.size();at+=3) {
        const auto remaining=bytes.size()-at;
        const auto n=(static_cast<unsigned>(static_cast<unsigned char>(bytes[at]))<<16) |
            (remaining>1?static_cast<unsigned>(static_cast<unsigned char>(bytes[at+1]))<<8:0) |
            (remaining>2?static_cast<unsigned char>(bytes[at+2]):0);
        result+=alphabet[(n>>18)&63]; result+=alphabet[(n>>12)&63];
        result+=remaining>1?alphabet[(n>>6)&63]:'='; result+=remaining>2?alphabet[n&63]:'=';
    }
    return result;
}
void checked(HRESULT hr) { if (FAILED(hr)) throw hr; }
std::string thumbnail(ImageCache& cache,const std::wstring& path) {
    const auto image=cache.load(path);
    const auto frame=image->frames.empty()?AtlasFrame{}:image->frames.front();
    const auto page=image->atlas.empty()?nullptr:&image->atlas.at(frame.page);
    const auto stride=page?page->stride:image->stride;
    const auto& pixels=page?page->pixels:image->pixels;
    const auto offset=static_cast<std::size_t>(frame.y)*stride+static_cast<std::size_t>(frame.x)*4;
    if (!image->width || !image->height || pixels.size()<offset+static_cast<std::size_t>(image->height-1)*stride+image->width*4) return {};
    ComPtr<IWICImagingFactory> factory;
    checked(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory)));
    ComPtr<IWICBitmap> bitmap;
    checked(factory->CreateBitmapFromMemory(image->width,image->height,GUID_WICPixelFormat32bppPBGRA,stride,
        static_cast<UINT>(pixels.size()-offset),const_cast<BYTE*>(pixels.data()+offset),&bitmap));
    const auto factor=std::min(1.0,256.0/std::max(image->width,image->height));
    ComPtr<IWICBitmapScaler> scaler; checked(factory->CreateBitmapScaler(&scaler));
    checked(scaler->Initialize(bitmap.Get(),std::max(1u,static_cast<unsigned>(image->width*factor)),
        std::max(1u,static_cast<unsigned>(image->height*factor)),WICBitmapInterpolationModeFant));
    ComPtr<IWICFormatConverter> converter; checked(factory->CreateFormatConverter(&converter));
    checked(converter->Initialize(scaler.Get(),GUID_WICPixelFormat32bppBGRA,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom));
    ComPtr<IStream> stream; checked(CreateStreamOnHGlobal(nullptr,TRUE,&stream));
    ComPtr<IWICBitmapEncoder> encoder; checked(factory->CreateEncoder(GUID_ContainerFormatPng,nullptr,&encoder));
    checked(encoder->Initialize(stream.Get(),WICBitmapEncoderNoCache));
    ComPtr<IWICBitmapFrameEncode> output; checked(encoder->CreateNewFrame(&output,nullptr)); checked(output->Initialize(nullptr));
    checked(output->WriteSource(converter.Get(),nullptr)); checked(output->Commit()); checked(encoder->Commit());
    STATSTG stat{}; checked(stream->Stat(&stat,STATFLAG_NONAME));
    if (stat.cbSize.QuadPart>1024*1024) return {};
    std::string bytes(static_cast<std::size_t>(stat.cbSize.QuadPart),'\0'); LARGE_INTEGER zero{};
    checked(stream->Seek(zero,STREAM_SEEK_SET,nullptr)); ULONG count{};
    checked(stream->Read(bytes.data(),static_cast<ULONG>(bytes.size()),&count));
    return "data:image/png;base64,"+base64(bytes);
}
}
LibraryOperationSystem::LibraryOperationSystem(HWND window,UINT ready,std::filesystem::path root,std::filesystem::path sceneFilePath,
    bool studioPanelProjection)
    :initializationRequestId_(initializationRequestId()),studioPanelProjectionEnabled_(studioPanelProjection),window_(window),
      ready_(ready),root_(profile_detail::normalized(root)),sceneFilePath_(sceneFilePath.empty()?root_/L"probe-state.bin":profile_detail::normalized(sceneFilePath)) {
    admittedRequests_.insert(libraryOperationKey(initializationRequestId_,true));
    try { worker_=std::jthread([this](std::stop_token stop){
        try { run(stop); }
        catch (...) {
            std::vector<LibraryWorkResult> failures;
            {
                std::lock_guard lock(mutex_);
                for (const auto& [id,state]:operations_) if (!state.value("terminal",false)) {
                    LibraryWorkResult failed; failed.requestId=state.value("requestId",id); failed.internal=state.value("internal",false);
                    failed.command={{"requestId",failed.requestId},{"action",failed.internal?"app.initialize":"app.workerFailure"}};
                    failed.result.code=E_FAIL; failed.result.message=L"라이브러리 작업이 중단되었습니다. 원본 자료를 유지합니다.";
                    failed.result.status="failed";
                    failures.push_back(std::move(failed));
                }
                if (!operations_.contains(libraryOperationKey(initializationRequestId_,true))) {
                    LibraryWorkResult failed; failed.internal=true; failed.requestId=initializationRequestId_; failed.command={{"requestId",failed.requestId},{"action","app.initialize"}};
                    failed.result.code=E_FAIL; failed.result.status="failed"; failed.result.message=L"라이브러리를 초기화하지 못했습니다."; failures.push_back(std::move(failed));
                }
                jobs_.clear(); activeResourcePaths_.clear(); activeResourcesReadable_=true;
                working_=false; stopped_=true; waitingRequest_.clear();
            }
            for (auto& failed:failures) {
                failed.model={{"assets",json::array()},{"presets",json::array()},{"writable",false},{"error","worker_failed"}};
                publish(std::move(failed));
            }
            wake_.notify_all();
        }
    }); }
    catch (...) {
        LibraryWorkResult failed; failed.internal=true; failed.requestId=initializationRequestId_; failed.command={{"action","app.initialize"},{"requestId",failed.requestId}};
        failed.result.code=E_FAIL; failed.result.message=L"라이브러리 작업 스레드를 시작하지 못했습니다.";
        failed.result.status="failed";
        failed.model={{"assets",json::array()},{"presets",json::array()},{"writable",false},{"error","worker_start_failed"}};
        stopped_=true; working_=false; publish(std::move(failed));
    }
}
LibraryOperationSystem::~LibraryOperationSystem() {
    worker_.request_stop();
    { std::lock_guard lock(mutex_); for (auto& [_,source]:cancellationSources_) source.request_stop(); }
    wake_.notify_all();
}
void LibraryOperationSystem::publish(LibraryWorkResult result) {
    const std::string_view action=result.command.is_object() && result.command.contains("action") && result.command.at("action").is_string()
        ?result.command.at("action").get_ref<const std::string&>():std::string_view{};
    const bool galleryLayout=gallery_profile::isLayoutMutation(action);
    const bool thumbnailRequest=libraryPreviewJob(action);
    const bool tracksResources=!galleryLayout && !thumbnailRequest && !result.environmentOnly;
    const bool terminalPresetPlan=result.terminal && !result.internal && presetPlanQuery(action);
    if (FAILED(result.result.code) && result.result.errorCode.empty())
        result.result.errorCode=fallbackLibraryErrorCode(result.result.code);
    const auto terminalLog=[&] {
        const auto level=result.result.status=="canceled"?LogLevel::Warn:
            FAILED(result.result.code)?LogLevel::Error:LogLevel::Info;
        return std::pair{level,json{{"requestId",result.requestId},{"action",action},{"phase",result.phase},
            {"status",result.result.status},{"durable",result.durable},
            {"hresult",static_cast<std::int32_t>(result.result.code)},{"errorCode",result.result.errorCode},
            {"committedRevision",result.committedRevision}}};
    };
    if constexpr (developmentLoggingAvailable) if (result.terminal && !terminalPresetPlan) try {
        if ((!thumbnailRequest && action!="ui.navigation" && action!="app.snapshot" && action!="app.operation") ||
            FAILED(result.result.code)) {
            const auto [level,fields]=terminalLog();
            HUD_LOG_EVENT(level,"library","request.terminal",fields);
        }
    } catch (...) {}
    std::optional<std::pair<LogLevel,json>> presetPlanLog;
    {
        std::lock_guard lock(mutex_);
        // An accepted cancel and publication of a plan token use the same lock.
        if (terminalPresetPlan && canceled_.contains(result.requestId)) {
            const auto code=HRESULT_FROM_WIN32(ERROR_CANCELLED);
            result.result={code,L"작업을 취소했습니다.",{},json::array(),json::array(),"canceled",fallbackLibraryErrorCode(code)};
            result.durable=false;
        }
        if constexpr (developmentLoggingAvailable) if (terminalPresetPlan) try { presetPlanLog=terminalLog(); } catch (...) {}
        if (result.environmentOnly) {
            publishedSettings_=result.settings;
            publishedNavigation_=result.navigation;
        } else if (result.objectLibraryCatalogOnly) {
            // Keep the durable shelf projection in the worker's published model
            // for inspections and replay. The GUI can apply just these fields.
            for (const auto& [key,value]:result.model.items()) publishedModel_[key]=value;
            publishedPins_=result.pins;
            if (!window_) result.model=publishedModel_;
            result.settings=publishedSettings_; result.navigation=publishedNavigation_;
        } else if (!galleryLayout && !thumbnailRequest && (result.terminal || !window_)) {
            if (!result.model.is_object() || !result.model.contains("assets")) {
                const auto additions=result.model;
                result.model=publishedModel_.is_object()?publishedModel_:json{{"assets",json::array()},{"presets",json::array()},{"writable",false}};
                if (additions.is_object()) for (const auto& [key,value]:additions.items()) result.model[key]=value;
                result.settings=publishedSettings_; result.navigation=publishedNavigation_; result.pins=publishedPins_;
            } else {
                publishedModel_=result.model; publishedSettings_=result.settings; publishedNavigation_=result.navigation; publishedPins_=result.pins;
            }
        }
        const auto key=libraryOperationKey(result.requestId,result.internal);
        auto& operation=operations_[key];
        auto summary=json{{"requestId",result.requestId},{"internal",result.internal},{"phase",result.phase},{"terminal",result.terminal},
            {"durable",result.durable},{"status",result.result.status},{"committedRevision",stateWireUnsigned(result.committedRevision)},
            {"hresult",static_cast<std::int32_t>(result.result.code)},{"errorCode",result.result.errorCode}};
        if (operation.contains("assetUpdateIdentity")) summary["assetUpdateIdentity"]=operation.at("assetUpdateIdentity");
        if (operation.contains("permanentAssetDeleteIdentity"))
            summary["permanentAssetDeleteIdentity"]=operation.at("permanentAssetDeleteIdentity");
        if (operation.contains("publicInstallIdentity")) {
            summary["publicInstallIdentity"]=operation.at("publicInstallIdentity");
            if (result.durable && SUCCEEDED(result.result.code)) {
                for (const auto& row:result.result.diagnostics) if (row.is_object() &&
                    (row.value("kind",std::string{})=="published-asset-install" || row.value("kind",std::string{})=="published-preset-install")) {
                    summary["publicInstallReceipt"]=row;
                    break;
                }
            }
        }
        operation=std::move(summary);
        retained_[key]=std::move(result);
        if (queuedResults_.insert(key).second) results_.push_back(key);
        if (tracksResources) refreshInflightResourcesLocked();
    }
    if (presetPlanLog) HUD_LOG_EVENT(presetPlanLog->first,"library","request.terminal",presetPlanLog->second);
    wake_.notify_all(); if (window_) PostMessageW(window_,ready_,0,0);
}
void LibraryOperationSystem::refreshInflightResourcesLocked() {
    auto roots=activeResourcePaths_;
    bool readable=activeResourcesReadable_;
    for (const auto& [_,result]:retained_) {
        roots.insert(roots.end(),result.pins.begin(),result.pins.end());
        for (const auto& path:result.resourceRoots) roots.push_back(path.wstring());
        for (const auto& [path,image]:result.images) if (image) roots.push_back(path);
        if (result.result.scene) {
            try { const auto paths=sceneResourcePaths(*result.result.scene); roots.insert(roots.end(),paths.begin(),paths.end()); }
            catch (...) { readable=false; }
        }
    }
    for (const auto& job:jobs_) {
        if (libraryPreviewJob(job.command.at("action").get_ref<const std::string&>())) continue;
        try {
            if (job.snapshot) job.snapshot->appendResourcePaths(roots);
            else {
                const auto paths=sceneResourcePaths(job.current);
                roots.insert(roots.end(),paths.begin(),paths.end());
            }
        }
        catch (...) { readable=false; }
    }
    registerProfileResources(root_,"library.inflight",std::move(roots),0,readable);
}
bool LibraryOperationSystem::submit(json command,ProbeState current,std::vector<ObjectId> selection,
    std::map<std::wstring,std::shared_ptr<const DecodedImage>> images,
    std::shared_ptr<const StagedPresetUpload> stagedPreset,std::shared_ptr<const SceneSnapshot> snapshot,
    std::shared_ptr<ImageDetailsPreviewPixels> preview,
    std::shared_ptr<const content::StagedPublicPackage> publishedAsset,bool scenePreviouslyPersisted) {
    LibraryWorkResult rejected;
    std::optional<json> publicInstallIdentity;
    if (!command.is_object()) command=json::object();
    try {
        if (!command.contains("requestId")) command["requestId"]=profile_detail::token();
        if (!command["requestId"].is_string() || !validRequestIdentity(command["requestId"].get_ref<const std::string&>())) throw E_INVALIDARG;
        rejected.requestId=command["requestId"].get<std::string>();
        if (!command.contains("action") || !command["action"].is_string()) throw E_INVALIDARG;
        const auto& action=command.at("action").get_ref<const std::string&>();
        if (snapshot && action!="app.snapshot" && action!="objectLibrary.save" && !permanentAssetDeleteCommand(action)) throw E_INVALIDARG;
        if (preview && action!="objectLibrary.save" && action!="detailScene.thumbnailWrite" && action!="preset.save")
            throw E_INVALIDARG;
        command.erase("objectLibraryPng");
        command.erase("presetThumbnailPng");
        if (stagedPreset && (command["action"]!="preset.importLocal" || command.contains("path"))) throw E_INVALIDARG;
        if ((isPublishedPackageInstallAction(action) || action=="preset.planStagedDependencies")!=static_cast<bool>(publishedAsset) ||
            (publishedAsset && (command.contains("path") || command.contains("url") || command.contains("contentContract"))))
            throw E_INVALIDARG;
        if (publishedAsset) {
            const auto& identity=publishedAsset->identity();
            const auto kind=command.at("action")=="asset.installPublished"?content::ArtifactKind::Asset:content::ArtifactKind::Preset;
            if (command.at("publisherId").get_ref<const std::string&>()!=identity.publisherId ||
                command.at("packageId").get_ref<const std::string&>()!=identity.packageId ||
                command.at("packageVersion").get_ref<const std::string&>()!=identity.packageVersion ||
                (command.contains("packageRevision") && stateUnsigned(command.at("packageRevision"))!=publishedAsset->pin().revision) ||
                publishedAsset->kind()!=kind) throw E_INVALIDARG;
            if (isPublishedPackageInstallAction(action))
                publicInstallIdentity=json{{"action",command.at("action")},{"publisherId",identity.publisherId},{"packageId",identity.packageId},
                    {"packageVersion",identity.packageVersion},{"archiveSha256",publishedAsset->archiveSha256()}};
        }
        if (command["action"]=="asset.importLocal" && command.contains("catalogOnly") &&
            !command.at("catalogOnly").is_boolean()) throw E_INVALIDARG;
        if (assetUpdateAllCommand(command.at("action").get_ref<const std::string&>())) requireAssetUpdateAllTarget(command);
        if (permanentAssetDeleteCommand(action)) requirePermanentAssetDeleteTarget(command);
        // Runtime-only input intents belong to the UI/project edit adapter and
        // must never be silently treated as a durable CLI/worker command.
        if (command.contains("intent") && command["intent"]!="commit") throw E_INVALIDARG;
#if defined(WALLPAPER_HUD_STUDIO) && WALLPAPER_HUD_STUDIO
        if ((command["action"]=="studio.planEditOrigins" || command["action"]=="studio.applyEditOrigins") &&
            (!command.contains("sceneId") || !command.at("sceneId").is_string() ||
                command.at("sceneId").get_ref<const std::string&>().empty() ||
                !command.contains("expectedGeneration"))) throw E_INVALIDARG;
#endif
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
        if ((command["action"].get<std::string>().rfind("asset.script.",0)==0 || command["action"]=="asset.editorLayouts.apply") &&
            (!command.contains("sceneId") || !command.contains("expectedGeneration"))) throw E_INVALIDARG;
        if (command["action"]=="asset.refreshResources" && command.contains("expectedEditModeBaseHash") &&
            (!command.contains("sceneId") || !command.contains("expectedGeneration"))) throw E_INVALIDARG;
        if ((command["action"]=="scene.audioPlaylist" || command["action"]=="scene.audioPlayback" || command["action"]=="scene.particleDefinition" || command["action"]=="scene.particlePlayback" || command["action"]=="scene.component" || command["action"]=="scene.removeObjects" || command["action"]=="scene.setOrdersInLayer" || command["action"]=="scene.reorderObjects" || command["action"]=="scene.setSlotItemComponents" || command["action"]=="scene.copyImageComponent" || command["action"]=="scene.editComponents" || command["action"]=="scene.setImageFilterMode" || command["action"]=="scene.setImageNineSlice" ||
            command["action"]=="scene.setupClock" ||
            command["action"]=="scene.assignAirIndicator") &&
            (!command.contains("sceneId") || !command.contains("expectedGeneration"))) throw E_INVALIDARG;
        if ((command["action"]=="scene.audioPlaylist" || command["action"]=="scene.audioPlayback" || command["action"]=="scene.particleDefinition" || command["action"]=="scene.particlePlayback" || command["action"]=="scene.component" || command["action"]=="scene.removeObjects" || command["action"]=="scene.setSlotItemComponents" || command["action"]=="scene.copyImageComponent" || command["action"]=="scene.editComponents") &&
            (!command.at("sceneId").is_string() || command.at("sceneId").get_ref<const std::string&>().empty())) throw E_INVALIDARG;
#endif
        if ((command["action"]=="app.operation" || command["action"]=="app.cancel") && (!command.contains("targetRequestId") || !command["targetRequestId"].is_string())) throw E_INVALIDARG;
        const auto& context=snapshot?snapshot->header():current;
        if (!command.contains("expectedGeneration")) command["expectedGeneration"]=context.generation;
        else command["expectedGeneration"]=stateUnsigned(command["expectedGeneration"]);
        if (!command.contains("sceneId")) command["sceneId"]=context.sceneId;
        command["frozenSelection"]=selection;
    } catch (...) {
        publicInstallIdentity.reset();
        if (rejected.requestId.empty()) rejected.requestId=profile_detail::token(); rejected.result.code=E_INVALIDARG;
        rejected.result.message=L"요청 식별자 또는 대상이 올바르지 않습니다.";
    }
    rejected.command=command; bool immediate=false;
    try {
        const auto action=command.contains("action") && command["action"].is_string()?command["action"].get<std::string>():std::string{};
        if (!libraryPreviewJob(action) && action!="ui.navigation" && action!="app.snapshot" && action!="app.operation")
            HUD_LOG_EVENT(LogLevel::Info,"library","request.received",{{"requestId",rejected.requestId},{"action",action},
                {"sceneId",current.sceneId},{"generation",current.generation}});
    } catch (...) {}
    {
        std::lock_guard lock(mutex_);
        const auto action=command.contains("action") && command["action"].is_string()?command["action"].get<std::string>():std::string{};
        std::optional<json> assetUpdateIdentity;
        if (action=="asset.updateAll" && SUCCEEDED(rejected.result.code))
            assetUpdateIdentity=assetUpdateAllIdentity(command);
        if (const auto previous=operations_.find(rejected.requestId);previous!=operations_.end() &&
            (action=="asset.updateAll" || previous->second.contains("assetUpdateIdentity")) &&
            (!assetUpdateIdentity || previous->second.value("assetUpdateIdentity",json{})!=*assetUpdateIdentity))
            throw E_INVALIDARG;
        std::optional<json> deleteIdentity;
        if (permanentAssetDeleteCommand(action) && SUCCEEDED(rejected.result.code))
            deleteIdentity=permanentAssetDeleteIdentity(command);
        if (const auto previous=operations_.find(rejected.requestId);previous!=operations_.end() &&
            (permanentAssetDeleteCommand(action) || previous->second.contains("permanentAssetDeleteIdentity")) &&
            (!deleteIdentity || previous->second.value("permanentAssetDeleteIdentity",json{})!=*deleteIdentity))
            throw E_INVALIDARG;
        if (const auto previous=operations_.find(rejected.requestId);previous!=operations_.end() &&
            (isPublishedPackageInstallAction(action) || previous->second.contains("publicInstallIdentity")) &&
            (!publicInstallIdentity || previous->second.value("publicInstallIdentity",json{})!=*publicInstallIdentity))
            throw E_INVALIDARG;
        // Reserve response ownership before accepting work or constructing a
        // retained rejection. An unadmitted overflow has no asynchronous owner.
        if (!admittedRequests_.contains(rejected.requestId)) {
            if (admittedRequests_.size()>=64) throw HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA);
            admittedRequests_.insert(rejected.requestId);
        }
        if (operations_.contains(rejected.requestId)) {
            if (const auto found=retained_.find(rejected.requestId);found!=retained_.end()) {
                if (queuedResults_.insert(rejected.requestId).second) results_.push_back(rejected.requestId);
            }
            else if (operations_[rejected.requestId].value("terminal",false)) {
                const auto& previous=operations_[rejected.requestId];
                rejected.result.code=static_cast<HRESULT>(previous.value("hresult",static_cast<std::int32_t>(S_OK)));
                rejected.result.status=previous.value("status",std::string(SUCCEEDED(rejected.result.code)?"completed":"failed"));
                rejected.result.errorCode=previous.value("errorCode",fallbackLibraryErrorCode(rejected.result.code));
                rejected.durable=previous.value("durable",false); rejected.committedRevision=previous.contains("committedRevision")?stateUnsigned(previous.at("committedRevision")):std::uint64_t{};
                rejected.result.message=L"이미 완료한 요청입니다. 저장 작업을 다시 실행하지 않았습니다.";
                if (previous.contains("publicInstallReceipt"))
                    rejected.result.diagnostics.push_back(previous.at("publicInstallReceipt"));
                if (!libraryPreviewJob(action)) {
                    rejected.model=publishedModel_; rejected.settings=publishedSettings_;
                    rejected.navigation=publishedNavigation_; rejected.pins=publishedPins_;
                }
                retained_[rejected.requestId]=rejected;
                if (queuedResults_.insert(rejected.requestId).second) results_.push_back(rejected.requestId);
                operations_[rejected.requestId]["consumed"]=false;
                if (!libraryPreviewJob(action)) refreshInflightResourcesLocked();
            }
            wake_.notify_all(); if (window_) PostMessageW(window_,ready_,0,0); return false;
        }
        if (SUCCEEDED(rejected.result.code) && (action=="app.operation" || action=="app.cancel")) {
            const auto target=command.value("targetRequestId",std::string{}); const auto found=operations_.find(target);
            if (action=="app.operation") rejected.model["operation"]=found==operations_.end()?json{{"requestId",target},{"phase","unknown"},{"terminal",true},{"error","request_not_found"}}:found->second;
            else {
                const bool allowed=found!=operations_.end() && !found->second.value("terminal",false) && found->second.value("phase",std::string{})!="committing";
                if (allowed) {
                    canceled_.insert(target);
                    if (const auto source=cancellationSources_.find(target);source!=cancellationSources_.end()) source->second.request_stop();
                }
                rejected.model["cancelRequested"]=allowed;
            }
            immediate=true; rejected.durable=true;
        } else if (SUCCEEDED(rejected.result.code) && !stopped_ && !worker_.get_stop_token().stop_requested() && jobs_.size()<64) {
            operations_[rejected.requestId]={{"requestId",rejected.requestId},{"phase","queued"},{"terminal",false},{"durable",false}};
            if (assetUpdateIdentity) operations_[rejected.requestId]["assetUpdateIdentity"]=std::move(*assetUpdateIdentity);
            if (deleteIdentity) operations_[rejected.requestId]["permanentAssetDeleteIdentity"]=std::move(*deleteIdentity);
            if (publicInstallIdentity) operations_[rejected.requestId]["publicInstallIdentity"]=std::move(*publicInstallIdentity);
            cancellationSources_.try_emplace(rejected.requestId);
            jobs_.push_back({std::move(command),std::move(current),std::move(selection),std::move(images),
                std::move(stagedPreset),std::move(snapshot),std::move(preview),std::move(publishedAsset),scenePreviouslyPersisted});
            if (!libraryPreviewJob(action) && !gallery_profile::isLayoutMutation(action)) refreshInflightResourcesLocked();
            wake_.notify_all(); return true;
        }
        if (!immediate && SUCCEEDED(rejected.result.code)) rejected.result.code=HRESULT_FROM_WIN32(stopped_?ERROR_OPERATION_ABORTED:ERROR_NOT_ENOUGH_QUOTA);
    }
    if (immediate) { publish(std::move(rejected)); return true; }
    if (rejected.result.message.empty()) rejected.result.message=L"작업 대기열이 가득 찼거나 종료 중입니다. 다시 시도하세요.";
    rejected.result.status="rejected";
    publish(std::move(rejected)); return false;
}
std::optional<LibraryWorkResult> LibraryOperationSystem::take() {
    std::lock_guard lock(mutex_);
    while (!results_.empty()) {
        auto key=std::move(results_.front()); results_.pop_front(); queuedResults_.erase(key);
        if (const auto found=retained_.find(key);found!=retained_.end()) return found->second;
    }
    return {};
}
bool LibraryOperationSystem::ack(const std::string& requestId,HRESULT consumerResult) {
    std::lock_guard lock(mutex_);
    if (waitingRequest_!=requestId || acknowledgements_.contains(requestId)) return false;
    acknowledgements_[requestId]=consumerResult; operations_[requestId]["phase"]="activated"; wake_.notify_all(); return true;
}
bool LibraryOperationSystem::consume(const std::string& requestId,bool internal) {
    std::lock_guard lock(mutex_); const auto key=libraryOperationKey(requestId,internal); const auto found=retained_.find(key);
    if (found==retained_.end() || !found->second.terminal) return false;
    const auto& command=found->second.command;
    const std::string_view action=command.is_object() && command.contains("action") && command.at("action").is_string()
        ?command.at("action").get_ref<const std::string&>():std::string_view{};
    const bool tracksResources=!found->second.environmentOnly && !gallery_profile::isLayoutMutation(action) &&
        !libraryPreviewJob(action);
    retained_.erase(found);
    admittedRequests_.erase(key); queuedResults_.erase(key); std::erase(results_,key);
    if (!internal) { canceled_.erase(requestId); cancellationSources_.erase(requestId); }
    operations_[key]["consumed"]=true;
    // Consumed scalar summaries preserve same-service request idempotency. They
    // own no candidate, images, prepared/ack result or resource lease.
    if (tracksResources) refreshInflightResourcesLocked();
    wake_.notify_all(); return true;
}
bool LibraryOperationSystem::cancel(const std::string& requestId) {
    std::lock_guard lock(mutex_); const auto found=operations_.find(requestId);
    if (found==operations_.end() || found->second.value("terminal",false) || found->second.value("phase",std::string{})=="committing") return false;
    canceled_.insert(requestId);
    if (const auto source=cancellationSources_.find(requestId);source!=cancellationSources_.end()) source->second.request_stop();
    wake_.notify_all(); return true;
}
json LibraryOperationSystem::operation(const std::string& requestId) const {
    std::lock_guard lock(mutex_); const auto found=operations_.find(requestId);
    return found==operations_.end()?json{{"requestId",requestId},{"phase","unknown"},{"terminal",true},{"error","request_not_found"}}:found->second;
}
bool LibraryOperationSystem::waitForResult(std::chrono::milliseconds timeout) {
    std::unique_lock lock(mutex_); return wake_.wait_for(lock,timeout,[&]{return !results_.empty() || stopped_;});
}
bool LibraryOperationSystem::workerIdle() const { std::lock_guard lock(mutex_); return !working_ && jobs_.empty() && waitingRequest_.empty(); }
bool LibraryOperationSystem::idle() const { std::lock_guard lock(mutex_); return !working_ && jobs_.empty() && waitingRequest_.empty() && results_.empty() && retained_.empty() && !galleryFlushRequested_; }
bool LibraryOperationSystem::stopped() const { std::lock_guard lock(mutex_); return stopped_; }
std::shared_ptr<const json> LibraryOperationSystem::galleryLayout(const std::string& asset) const {
    std::lock_guard lock(mutex_);
    const auto found=galleryLayouts_.find(asset);
    return found==galleryLayouts_.end()?nullptr:found->second.state;
}
HRESULT LibraryOperationSystem::replaceGalleryLayout(const std::string& asset,
    const std::shared_ptr<const json>& expected,std::shared_ptr<const json> replacement) {
    std::lock_guard lock(mutex_);
    if (stopped_ || workingGalleryLayout_) return HRESULT_FROM_WIN32(ERROR_BUSY);
    const auto found=galleryLayouts_.find(asset);
    if (!expected || !replacement || found==galleryLayouts_.end() || !found->second.state ||
        (found->second.state!=expected && *found->second.state!=*expected))
        return HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    found->second.state=std::move(replacement);
    found->second.due=Clock::now()+interactiveSaveQuietPeriod;
    wake_.notify_all();
    return S_OK;
}
HRESULT LibraryOperationSystem::gallerySaveStatus() const {
    std::lock_guard lock(mutex_);
    HRESULT status=S_OK;
    for (const auto& [_,layout]:galleryLayouts_) {
        if (FAILED(layout.error)) return layout.error;
        if (layout.due!=Clock::time_point::max()) status=S_FALSE;
    }
    return status;
}
bool LibraryOperationSystem::flushGalleryLayouts() {
    std::lock_guard lock(mutex_);
    if (stopped_) return false;
    // Keep the flush behind mutations already admitted by the editor.
    galleryFlushRequested_=workingGalleryLayout_ ||
        std::ranges::any_of(jobs_,[](const Job& job) {
            return gallery_profile::isLayoutMutation(job.command.at("action").get_ref<const std::string&>());
        }) || std::ranges::any_of(galleryLayouts_,[](const auto& entry) {
            return entry.second.due!=Clock::time_point::max();
        });
    if (galleryFlushRequested_) wake_.notify_all();
    return galleryFlushRequested_;
}
HRESULT LibraryOperationSystem::saveGalleryLayout(const std::string& asset,const json& layout) {
    try {
        ProfileTransaction transaction(root_,"object-editor-gallery-save");
        auto state=gallery_profile::read(root_,asset);
        gallery_profile::mergeLayout(state,layout);
        gallery_profile::write(root_,asset,state);
        transaction.prepare();
        transaction.commit();
        return S_OK;
    } catch (HRESULT code) { return code; }
      catch (...) { return E_FAIL; }
}
void LibraryOperationSystem::run(std::stop_token stop) {
    const auto com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    std::unique_ptr<AssetLibrary> library;
    ImageCache imageCache(root_/L"images");
    struct AssetPreview { std::string source; std::uint64_t lastModel{}; };
    std::map<std::string,AssetPreview> previews;
    std::uint64_t previewModel{};
    std::map<std::string,std::string> presetThumbnails;
    json settings={{"language",PRIMARYLANGID(GetUserDefaultUILanguage())==LANG_KOREAN?"ko-KR":"en-US"},
        {"appearance","system"},{fullscreenPlaybackField,fullscreenPlaybackDefaultValue}};
    if constexpr (developmentLoggingAvailable) settings["debugLogging"]=defaultDebugLogging();
    json navigation=json::object(); bool settingsWritable=true,debugLoggingExplicit=false;
    json publishedUserEdit={{"instances",json::array()},{"diagnostics",json::array()}};
    json publishedActiveHudPack=nullptr;
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
    json publishedStudioWorkspace;
#endif
    auto persistedSettings=[&]([[maybe_unused]] bool writesLegacyGalleryFavorites=false) {
#if defined(WALLPAPER_HUD_STUDIO) && WALLPAPER_HUD_STUDIO
        // The scene load worker can remove the verified legacy value after the
        // environment worker reads it. An unrelated write preserves the disk
        // field's current value or its retirement while holding the transaction.
        if (!writesLegacyGalleryFavorites) try {
            const auto path=profile_detail::ioPath(root_/L"environment.json");
            if (std::filesystem::exists(path) && std::filesystem::file_size(path)<=1024*1024) {
                std::ifstream input(path,std::ios::binary);
                const auto disk=json::parse(input);
                const auto saved=disk.value("settings",json::object());
                if (hasCurrentEnvironmentVersion(disk) && saved.is_object()) {
                    const auto favorites=saved.find(objectEditorGalleryFavoritesField);
                    if (favorites==saved.end()) settings.erase(objectEditorGalleryFavoritesField);
                    else if (validObjectEditorGalleryFavorites(*favorites)) settings[objectEditorGalleryFavoritesField]=*favorites;
                }
            }
        } catch (...) {}
#endif
        auto stored=settings;
        if (!debugLoggingExplicit) stored.erase("debugLogging");
        return stored;
    };
    ProfileRecovery recovery;
    std::wstring startupError,environmentError;
    auto minimalModel=[] {
        return json{{"assets",json::array()},{"presets",json::array()},{"writable",false},{"error","library_data_unavailable"}};
    };
    const auto activePackFor=[&](const ProbeState& scene) -> json {
        json activePack;
        if (library) try { (void)library->hudSettingsLayout(scene,&activePack); }
        catch (...) { activePack=nullptr; }
        return activePack;
    };
    auto enrich=[&](LibraryWorkResult& result,const ProbeState* current,const json* preparedActivePack) {
        auto additions=std::move(result.model);
        result.settings=settings; result.navigation=navigation;
        try { result.model=library?library->model():minimalModel(); }
        catch (...) { result.model=minimalModel(); result.model["error"]="library_model_unavailable"; }
        bool pinsAvailable=false;
        try {
            result.pins=library?library->pinnedImages():std::vector<std::wstring>{};
            pinsAvailable=true;
        } catch (...) { result.model["resourcePinsAvailable"]=false; }
        try {
            if (library) {
                const ProbeState empty;
                const auto& scene=result.result.scene?*result.result.scene:empty;
                auto roots=pinsAvailable?library->resourceRoots(scene,result.pins):library->resourceRoots(scene);
                result.resourceRoots.insert(result.resourceRoots.end(),roots.begin(),roots.end());
            }
        } catch (...) { result.model["resourcePinsAvailable"]=false; }
        registerProfileResources(root_,"library",result.pins,0,result.model.value("writable",false) && result.model.value("resourcePinsAvailable",true));
        result.model["environment"]={{"writable",settingsWritable && !recovery.readOnly},{"available",environmentError.empty()}};
        result.model["recovery"]={{"required",recovery.readOnly},{"hresult",static_cast<std::int32_t>(recovery.code)},{"diagnostics",recovery.diagnostics}};
        if (recovery.readOnly) {
            result.model["writable"]=false;
            if (result.model.contains("domain") && result.model["domain"].is_object()) result.model["domain"]["writable"]=false;
        }
        if (additions.is_object()) for (auto& [key,value]:additions.items()) result.model[key]=std::move(value);
        if (const auto* scene=result.result.scene?&*result.result.scene:current) {
            publishedActiveHudPack=preparedActivePack?*preparedActivePack:activePackFor(*scene);
            if (library) try {
                if (!preparedActivePack)
                    result.userEditBindings=library->compileUserEditBindings(*scene,&publishedActiveHudPack);
                if (!result.userEditBindings) throw E_UNEXPECTED;
                publishedUserEdit=result.userEditBindings->model;
            }
            catch (...) { publishedUserEdit={{"instances",json::array()},{"diagnostics",json::array({{{"kind","safe-skip"},{"warningCode","USER_EDIT_MODEL_UNAVAILABLE"},{"message","공개 옵션을 읽지 못했습니다."}}})}}; }
        }
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
        const bool panelDetails=studioPanelProjectionEnabled_.load();
        if (library && (result.result.scene || current || publishedStudioWorkspace.is_null())) {
            try {
                const auto& scene=result.result.scene?*result.result.scene:current?*current:ProbeState{};
                publishedStudioWorkspace=library->studioWorkspaceModel(scene,panelDetails);
                if (panelDetails) result.studioWorkspaceDirty=library->compileStudioWorkspaceDirtyProjection(scene);
            }
            catch (...) { publishedStudioWorkspace={{"kind","unsaved-preset"},{"id","studio-draft"},{"baseDevRevision",""},{"name","미저장 프리셋"},{"dirty",true},{"scriptSummary",{{"objects",0},{"components",0},{"links",0}}}}; }
        }
        if (!panelDetails) omitStudioPanelDetails(publishedStudioWorkspace);
        if (publishedStudioWorkspace.is_object()) result.model["studioWorkspace"]=publishedStudioWorkspace;
#endif
        result.model["userEdit"]=publishedUserEdit;
        result.model["activePreset"]=publishedActiveHudPack;
        if (!environmentError.empty()) result.model["environment"]["error"]="environment_data_unavailable";
        ++previewModel;
        std::size_t visiblePreviews{};
        for (const auto* list:{"assets","presets"}) if (result.model.contains(list) && result.model[list].is_array()) for (auto& entry:result.model[list]) {
            if (!entry.is_object()) continue;
            const auto path=entry.value("previewPath",std::string{});
            if (!path.empty() && window_) {
                try {
                    auto found=previews.find(path);
                    if (found==previews.end()) found=previews.emplace(path,AssetPreview{thumbnail(imageCache,profileReadPath(wide(path)).wstring())}).first;
                    if (found->second.lastModel!=previewModel) {
                        found->second.lastModel=previewModel;
                        ++visiblePreviews;
                    }
                    entry["thumbnail"]=found->second.source;
                } catch (...) { entry["thumbnail"]=""; }
            }
            if (entry.contains("latestRevision")) {
                entry["revision"]=entry["latestRevision"];
                if (entry.contains("revisions") && entry["revisions"].is_array() && !entry["revisions"].empty()) entry["layouts"]=entry["revisions"].back().value("layouts",json::array());
            }
            entry.erase("previewPath");
        }
        // Replacing a head can drop its preview without retiring the underlying image file.
        // Only a complete catalog can retire paths, and multiple cards may share one path.
        if (visiblePreviews!=previews.size() && result.terminal && SUCCEEDED(result.result.code) &&
            !result.model.contains("error") && !additions.contains("assets") && !additions.contains("presets") &&
            result.model.contains("assets") && result.model["assets"].is_array() &&
            result.model.contains("presets") && result.model["presets"].is_array())
            std::erase_if(previews,[&](const auto& entry) { return entry.second.lastModel!=previewModel; });
        if (window_ && result.model.contains("presets")) for (auto& entry:result.model["presets"]) {
            try {
                const auto& id=entry.at("id").get_ref<const std::string&>();
                const auto [preview,inserted]=presetThumbnails.try_emplace(id);
                if (inserted) preview->second=preset_thumbnail::display(preset_thumbnail::read(root_,id));
                if (!preview->second.empty()) entry["customThumbnail"]=preview->second;
            } catch (...) {}
        }
    };
    auto send=[&](LibraryWorkResult result,const ProbeState* current=nullptr,const json* preparedActivePack=nullptr) {
        try { enrich(result,current,preparedActivePack); }
        catch (...) {
            result.model=minimalModel(); result.settings=settings; result.navigation=navigation;
            result.model["error"]="result_model_unavailable";
        }
        publish(std::move(result));
    };
    const auto refreshRecoverySceneResources=[&] {
        const auto mutex=profileMutex(root_); std::lock_guard lock(*mutex);
        auto originals=recovery.readOnly?RecoverySceneResources{{},false}:readRecoverySceneResources(root_,stop);
        registerProfileResources(root_,recoverySceneResourceDomain,std::move(originals.paths),0,originals.readable);
    };
    try { recovery=recoverProfile(root_); }
    catch (...) { recovery={E_FAIL,true,{"transaction_recovery_unavailable"}}; }
    try {
        if (std::filesystem::exists(profile_detail::ioPath(root_)) && !std::filesystem::is_directory(profile_detail::ioPath(root_))) {
            recovery.code=HRESULT_FROM_WIN32(ERROR_DIRECTORY); recovery.readOnly=true;
            recovery.diagnostics.push_back("profile_root_not_directory");
            startupError=L"프로필 저장 위치가 디렉터리가 아닙니다. 원본을 유지합니다.";
        }
    } catch (...) { recovery.code=E_ACCESSDENIED; recovery.readOnly=true; recovery.diagnostics.push_back("profile_root_unavailable"); }
    refreshRecoverySceneResources();
    try { library=std::make_unique<AssetLibrary>(root_); }
    catch (...) { startupError=L"라이브러리 자료를 읽지 못했습니다. 원본을 유지합니다."; }
    const auto reopenLibrary=[&] {return library?library->reopenCatalog():std::make_unique<AssetLibrary>(root_);};
    // Environment has its own read/write status even when the catalog is unavailable.
    try {
        const auto environmentMutex=profileMutex(root_);
        std::lock_guard environmentLock(*environmentMutex);
        const auto path=root_/L"environment.json";
        if (std::filesystem::exists(profile_detail::ioPath(path))) {
            if (std::filesystem::file_size(profile_detail::ioPath(path))>1024*1024) throw E_INVALIDARG;
            std::ifstream input(profile_detail::ioPath(path),std::ios::binary); const auto saved=json::parse(input);
            if (!hasCurrentEnvironmentVersion(saved)) throw E_INVALIDARG;
            auto values=saved.value("settings",json::object()); if (!values.is_object()) throw E_INVALIDARG;
            if (values.contains("language") && values["language"]!="system" && values["language"]!="ko-KR" && values["language"]!="en-US") throw E_INVALIDARG;
            if (values.contains("appearance") && values["appearance"]!="system" && values["appearance"]!="light" && values["appearance"]!="dark") throw E_INVALIDARG;
            if (const auto fps=values.find("fps");fps!=values.end()) {
                if (!fps->is_number_integer()) throw E_INVALIDARG;
                const auto normalized=PlaybackSettings::normalizeSavedFps(stateUnsigned(*fps));
                if (!normalized) throw E_INVALIDARG;
                *fps=*normalized;
            }
            if constexpr (developmentLoggingAvailable) {
                if (values.contains("debugLogging") && !values["debugLogging"].is_boolean()) throw E_INVALIDARG;
            }
            if (const auto favorites=values.find(objectEditorGalleryFavoritesField);favorites!=values.end()) {
                if (!validObjectEditorGalleryFavorites(*favorites)) throw E_INVALIDARG;
                settings[objectEditorGalleryFavoritesField]=*favorites;
            }
            if (const auto panel=values.find(editModePanelPositionField);panel!=values.end() && validEditModePanelPosition(*panel))
                settings[editModePanelPositionField]=*panel;
            const auto savedNavigation=saved.value("navigation",json::object()); if (!savedNavigation.is_object()) throw E_INVALIDARG;
            for (const auto* field:{"language","appearance","fps"}) if (values.contains(field)) settings[field]=values[field];
            if (auto playback=values.value(fullscreenPlaybackField,json{});
                SUCCEEDED(validateSettingField(fullscreenPlaybackField,playback))) settings[fullscreenPlaybackField]=std::move(playback);
            if constexpr (developmentLoggingAvailable) {
                if (const auto debug=values.find("debugLogging");debug!=values.end()) {
                    settings["debugLogging"]=*debug;
                    debugLoggingExplicit=true;
                }
            }
            navigation=savedNavigation;
        }
    } catch (...) { settingsWritable=false; environmentError=L"앱 환경 자료를 읽지 못했습니다. 원본을 유지합니다."; }
    if constexpr (developmentLoggingAvailable)
        LoggingSystem::instance().setDebugLogging(settings.value("debugLogging",defaultDebugLogging()));
    if (library && !recovery.readOnly) try {
        const auto mutex=profileMutex(root_);
        std::lock_guard lock(*mutex);
        library->initializeAssetInstallOrder();
    } catch (...) {
        HUD_LOG_EVENT(LogLevel::Warn,"library","asset_install_order_bootstrap_failed",{});
    }
    bool previouslyMissingScene=false;
    if (library && !recovery.readOnly) try {
        const auto writerMutex=profileMutex(root_);
        std::lock_guard writerLock(*writerMutex);
        library->initializeAssetResourceRepository();
        const auto saved=loadProbeState(sceneFilePath_);
        previouslyMissingScene=SUCCEEDED(saved.code) && !saved.found && saved.writable;
        if (SUCCEEDED(saved.code) && saved.found && saved.writable && !saved.state.libraryMetadata.empty()) {
            ProfileTransaction bootstrap(root_,"asset-resource-layer-bootstrap");
            resource_layers::persistCustom(root_,saved.state);
            bootstrap.prepare();bootstrap.commit();
        }
    } catch (HRESULT code) {
        HUD_LOG_EVENT(LogLevel::Warn,"asset-resource","layer_bootstrap_failed",{{"hresult",static_cast<std::int32_t>(code)}});
        if (startupError.empty()) startupError=L"에셋 리소스 계층을 준비하지 못했습니다. 기존 장면과 원본은 보존했습니다.";
    } catch (...) {
        HUD_LOG_EVENT(LogLevel::Warn,"asset-resource","layer_bootstrap_failed",{{"hresult",static_cast<std::int32_t>(E_FAIL)}});
        if (startupError.empty()) startupError=L"에셋 리소스 계층을 준비하지 못했습니다. 기존 장면과 원본은 보존했습니다.";
    }
#if defined(HUD_BUILTIN_ASSET_EMBEDDED) && HUD_BUILTIN_ASSET_EMBEDDED
    const auto initializeEmbeddedBuiltinAsset=[&](AssetLibrary& target) {
        const auto module=GetModuleHandleW(nullptr);
        const auto readResource=[module](int id) -> std::string_view {
            const auto resource=FindResourceW(module,MAKEINTRESOURCEW(id),RT_RCDATA);
            const auto size=resource?SizeofResource(module,resource):0;
            const auto loaded=size?LoadResource(module,resource):nullptr;
            const auto* data=loaded?static_cast<const char*>(LockResource(loaded)):nullptr;
            if (!data) throw HRESULT_FROM_WIN32(ERROR_RESOURCE_DATA_NOT_FOUND);
            return {data,size};
        };
        target.initializeBuiltinAsset(readResource(IDR_HUD_BUILTIN_ASSET),readResource(IDR_HUD_BUILTIN_ASSET_PIN));
    };
    if (library && !recovery.readOnly) try {
        const auto mutex=profileMutex(root_);
        std::lock_guard lock(*mutex);
        initializeEmbeddedBuiltinAsset(*library);
    } catch (...) {
        HUD_LOG_EVENT(LogLevel::Warn,"asset-resource","builtin_bootstrap_failed",{});
        if (startupError.empty()) startupError=L"기본 에셋을 준비하지 못했습니다. 기존 장면과 원본은 보존했습니다.";
    }
#endif
    LibraryWorkResult initial; initial.internal=true; initial.requestId=initializationRequestId_; initial.command={{"action","app.initialize"},{"requestId",initial.requestId}};
    initial.result.message=!startupError.empty()?startupError:environmentError;
    // Partial domain failure remains readable; individual writes use their domain status.
    if (!library) initial.result.code=E_FAIL;
    if (recovery.readOnly) initial.result.code=FAILED(recovery.code)?recovery.code:E_ACCESSDENIED;
    if (FAILED(com)) { initial.result.code=com; initial.result.message=L"라이브러리 실행 환경을 초기화하지 못했습니다."; }
    { std::lock_guard lock(mutex_); working_=false; }
    initial.durable=SUCCEEDED(initial.result.code);
    if (FAILED(initial.result.code)) initial.result.status="failed";
    send(std::move(initial));
    for (;;) {
        Job job;
        std::string gallerySaveAsset;
        std::shared_ptr<const json> gallerySaveLayout;
        {
            std::unique_lock lock(mutex_); working_=false;
            if (jobs_.empty()) {
                const auto nextDeadline=[&] {
                    const auto next=std::ranges::min_element(galleryLayouts_,{},[](const auto& entry){return entry.second.due;});
                    return next==galleryLayouts_.end()?Clock::time_point::max():next->second.due;
                };
                const auto due=nextDeadline();
                const auto ready=[&]{return !jobs_.empty() || galleryFlushRequested_ || nextDeadline()!=due;};
                if (due==Clock::time_point::max()) wake_.wait(lock,stop,ready);
                else wake_.wait_until(lock,stop,due,ready);
            }
            if (jobs_.empty() && stop.stop_requested()) break;
            if (jobs_.empty()) {
                const auto now=Clock::now();
                const bool flush=std::exchange(galleryFlushRequested_,false);
                auto nextSave=galleryLayouts_.end();
                for (auto it=galleryLayouts_.begin();it!=galleryLayouts_.end();++it) {
                    if (it->second.due==Clock::time_point::max()) continue;
                    if (flush) it->second.due=now;
                    if (it->second.due<=now && (nextSave==galleryLayouts_.end() || it->second.due<nextSave->second.due))
                        nextSave=it;
                }
                if (nextSave!=galleryLayouts_.end()) {
                    gallerySaveAsset=nextSave->first;
                    gallerySaveLayout=nextSave->second.state;
                    working_=true;
                } else {
                    if (flush && window_) PostMessageW(window_,ready_,0,0);
                }
            } else {
                auto next=jobs_.begin();
                if (libraryPreviewJob(next->command.at("action").get_ref<const std::string&>())) {
                    // Thumbnail reads use persisted previews and own no scene inputs.
                    // Keep FIFO order within both sets and let commands pass queued reads.
                    const auto command=std::ranges::find_if(jobs_,[](const Job& pending) {
                        return !libraryPreviewJob(pending.command.at("action").get_ref<const std::string&>());
                    });
                    if (command!=jobs_.end()) next=command;
                }
                working_=true; job=std::move(*next); jobs_.erase(next);
                const auto& action=job.command.at("action").get_ref<const std::string&>();
                workingGalleryLayout_=gallery_profile::isLayoutMutation(action);
                if (!workingGalleryLayout_ && !libraryPreviewJob(action)) {
                    activeResourcePaths_.clear(); activeResourcesReadable_=true;
                    try {
                        if (job.snapshot) job.snapshot->appendResourcePaths(activeResourcePaths_);
                        else activeResourcePaths_=sceneResourcePaths(job.current);
                    }
                    catch (...) { activeResourcesReadable_=false; }
                    for (const auto& [path,image]:job.images) if (image) activeResourcePaths_.push_back(path);
                    refreshInflightResourcesLocked();
                }
            }
        }
        if (gallerySaveLayout) {
            const auto code=recovery.readOnly?(FAILED(recovery.code)?recovery.code:E_ACCESSDENIED):
                saveGalleryLayout(gallerySaveAsset,*gallerySaveLayout);
            bool changedError=false;
            {
                std::lock_guard lock(mutex_);
                auto& layout=galleryLayouts_.at(gallerySaveAsset);
                if (layout.state==gallerySaveLayout) {
                    changedError=layout.error!=code;
                    layout.error=code;
                    layout.due=SUCCEEDED(code)?Clock::time_point::max():Clock::now()+interactiveSaveQuietPeriod;
                }
                working_=false;
            }
            if (changedError && FAILED(code)) try {
                HUD_LOG_EVENT(LogLevel::Error,"object_editor","gallery_save_failed",
                    {{"assetId",gallerySaveAsset},{"hresult",static_cast<std::int32_t>(code)}});
            } catch (...) {}
            wake_.notify_all(); if (window_) PostMessageW(window_,ready_,0,0);
            continue;
        }
        if (job.command.is_null()) continue;
        LibraryWorkResult output; output.command=job.command; output.requestId=job.command.at("requestId").get<std::string>();
        const auto previewStopToken=[&] {
            std::lock_guard lock(mutex_);
            const auto found=cancellationSources_.find(output.requestId);
            return found==cancellationSources_.end()?std::stop_token{}:found->second.get_token();
        };
        const auto failPreview=[&](HRESULT code) {
            output.result.code=code;
            output.result.status=code==HRESULT_FROM_WIN32(ERROR_CANCELLED)?"canceled":"failed";
        };
        if (job.command.value("action",std::string{})=="objectLibrary.thumbnail") {
            std::string source;
            const auto requestStop=previewStopToken();
            const auto canceled=[&] { return stop.stop_requested() || requestStop.stop_requested(); };
            try {
                if (canceled()) throw HRESULT_FROM_WIN32(ERROR_CANCELLED);
                if (!library) throw E_FAIL;
                const auto png=library->objectLibraryPreview(job.command.at("id").get_ref<const std::string&>());
                if (!png.empty()) source="data:image/png;base64,"+base64(
                    std::string(reinterpret_cast<const char*>(png.data()),png.size()));
                if (canceled()) { source.clear(); throw HRESULT_FROM_WIN32(ERROR_CANCELLED); }
            } catch (HRESULT code) { failPreview(code); }
              catch (...) { failPreview(E_FAIL); }
            output.model={{"source",std::move(source)}};
            {
                std::lock_guard lock(mutex_);
                working_=false;
            }
            publish(std::move(output));
            continue;
        }
        if (detail_scene_thumbnail::job(job.command.at("action").get_ref<const std::string&>())) {
            using namespace detail_scene_thumbnail;
            const auto requestStop=previewStopToken();
            const auto canceled=[&] { return stop.stop_requested() || requestStop.stop_requested(); };
            try {
                if (canceled()) throw HRESULT_FROM_WIN32(ERROR_CANCELLED);
                const auto action=job.command.at("action").get<std::string>();
                const auto scene=directory(root_,job.command.at("sceneId").get_ref<const std::string&>());
                const auto mutex=profile_detail::mutexFor(root_);
                std::lock_guard lock(*mutex);
                if (canceled()) throw HRESULT_FROM_WIN32(ERROR_CANCELLED);
                if (action=="detailScene.thumbnailIndex") {
                    output.model={{"versions",index(root_,scene)}};
                } else {
                    const auto id=stateUnsigned(job.command.at("id"));
                    if (!id) throw E_INVALIDARG;
                    const auto item=scene/std::to_wstring(id);
                    profile_detail::ordinaryPath(root_,item);
                    if (action=="detailScene.thumbnailDelete") clean(root_,item);
                    else {
                        const auto& version=job.command.at("thumbnailVersion").get_ref<const std::string&>();
                        if (!decimal(wide(version))) throw E_INVALIDARG;
                        const auto file=item/(wide(version)+L".png");
                        if (action=="detailScene.thumbnailWrite") {
                            if (!job.preview) throw E_INVALIDARG;
                            write(root_,file,encodeLibraryPreview(*job.preview));
                            try { clean(root_,item,file); } catch (...) {}
                        } else {
                            const auto png=read(root_,file);
                            if (canceled()) throw HRESULT_FROM_WIN32(ERROR_CANCELLED);
                            output.model={{"source",png.empty()?std::string{}:"data:image/png;base64,"+base64(png)}};
                        }
                    }
                }
            } catch (HRESULT code) { failPreview(code); }
              catch (const std::filesystem::filesystem_error& error) { failPreview(HRESULT_FROM_WIN32(error.code().value())); }
              catch (...) { failPreview(E_FAIL); }
            {
                std::lock_guard lock(mutex_);
                working_=false;
            }
            publish(std::move(output));
            continue;
        }
        if (gallery_profile::isLayoutMutation(job.command.value("action",std::string{}))) {
            const auto canceled=[&] {
                std::lock_guard lock(mutex_);
                return stop.stop_requested() || canceled_.contains(output.requestId);
            };
            try {
                if (recovery.readOnly) throw FAILED(recovery.code)?recovery.code:E_ACCESSDENIED;
                if (canceled()) throw HRESULT_FROM_WIN32(ERROR_CANCELLED);
                const auto& asset=job.command.at("assetId").get_ref<const std::string&>();
                if (!window_) {
                    ProfileTransaction transaction(root_,output.requestId);
                    transaction.cancellation(canceled);
                    bool sceneChanged=false;
                    output.galleryState=gallery_profile::mutate(root_,job.command,job.current,sceneChanged);
                    transaction.prepare();
                    {
                        std::lock_guard lock(mutex_);
                        if (stop.stop_requested() || canceled_.contains(output.requestId)) throw HRESULT_FROM_WIN32(ERROR_CANCELLED);
                        operations_.at(output.requestId)["phase"]="committing";
                    }
                    transaction.commit();
                    output.durable=true;
                    output.phase="durable";
                } else {
                    auto previous=galleryLayout(asset);
                    if (!previous) {
                        const auto profile=profileMutex(root_);
                        std::lock_guard lock(*profile);
                        previous=std::make_shared<const json>(gallery_profile::layout(gallery_profile::read(root_,asset)));
                    }
                    auto state=*previous;
                    gallery_profile::applyLayout(state,job.command);
                    auto accepted=std::make_shared<const json>(std::move(state));
                    output.galleryState=*accepted;
                    output.phase="applied";
                    {
                        std::lock_guard lock(mutex_);
                        if (stop.stop_requested() || canceled_.contains(output.requestId)) throw HRESULT_FROM_WIN32(ERROR_CANCELLED);
                        operations_.at(output.requestId)["phase"]="committing";
                        if (*previous!=*accepted) {
                            auto& layout=galleryLayouts_[asset];
                            output.galleryLayoutBefore=std::move(previous);
                            output.galleryLayoutAfter=accepted;
                            layout.state=std::move(accepted);
                            layout.due=Clock::now()+interactiveSaveQuietPeriod;
                        }
                    }
                }
            } catch (HRESULT hr) { output.result.code=hr; }
              catch (...) { output.result.code=E_FAIL; }
            if (FAILED(output.result.code)) {
                output.phase="terminal";
                output.result.status=output.result.code==HRESULT_FROM_WIN32(ERROR_CANCELLED)?"canceled":"failed";
            }
            output.terminal=true;
            { std::lock_guard lock(mutex_); working_=false; workingGalleryLayout_=false; }
            publish(std::move(output));
            continue;
        }
        const auto oldSettings=settings,oldNavigation=navigation;
        const auto oldEnvironmentError=environmentError; const bool oldSettingsWritable=settingsWritable,oldDebugLoggingExplicit=debugLoggingExplicit;
        bool activated=false,assetUpdateWithoutScene=false; std::unique_ptr<ProfileTransaction> transaction;
        const auto action=job.command.value("action",std::string{});
        const bool environmentReceipt=window_ && job.current.sceneId.empty() &&
            (action=="ui.navigation" || action=="settings.edit");
        const bool objectLibraryPlacement=action=="objectLibrary.add" || action==edit_mode::placeInstalledPrefabAction;
        const bool objectLibraryCatalogMutation=action=="objectLibrary.save" || action=="objectLibrary.rename" ||
            action=="objectLibrary.delete" || (action=="objectLibrary.migrateSharedHelpers" && !job.command.value("dryRun",false));
        std::optional<json> preparedPlacementPack;
        std::optional<LibraryManager::PlacementPackages> placementPackages;
        std::vector<std::filesystem::path> retiredAssetPaths;
        const bool planningAssetUpdate=action=="asset.planUpdateAll",applyingAssetUpdate=action=="asset.updateAll";
        const bool planningAssetDelete=action==planPermanentAssetDeleteAction,applyingAssetDelete=action==permanentAssetDeleteAction;
        bool missingAssetDeleteScene=false;
        std::optional<json> assetUpdateIdentity;
        std::string_view assetUpdateStage="validation";
        std::wstring resetCompletionMessage;
        std::wstring reorderCompletionMessage;
        std::string durablePhase="durable";
        std::shared_ptr<const json> deletedGalleryLayout;
        std::optional<ResourceLifetimeSystem::PreparedDomain> durableSceneResources,durableLibraryResources;
        std::optional<ResourceLifetimeSystem::PreparedDomain> durableRecoverySceneResources;
        std::unique_ptr<AssetLibrary> recoveredCatalog;
        bool recoveredEnvironment=false;
        std::optional<bool> durableDebugLogging;
        json finalResourceLeaseWarning;
        std::optional<ProjectBatchComponentEdit> normalizedBatchEdit;
        std::shared_ptr<std::recursive_mutex> batchFontMutex;
        std::unique_lock<std::recursive_mutex> batchFontLock;
        std::map<std::wstring,std::shared_ptr<const DecodedImage>> batchImages;
        std::vector<std::shared_ptr<DecodedImage>> stagedImages;
        auto canceled=[&] { std::lock_guard lock(mutex_); return stop.stop_requested() || canceled_.contains(output.requestId); };
        std::stop_token jobStop;
        { std::lock_guard lock(mutex_); jobStop=cancellationSources_[output.requestId].get_token(); }
        try {
            { std::lock_guard lock(mutex_); operations_[output.requestId]["phase"]="running"; }
            profileProgressSink={};
            if (isPublishedPackageInstallAction(job.command.at("action").get_ref<const std::string&>())) {
                // Weighted share of each install stage; the controller shows it as the installing percent.
                profileProgressSink=[this,requestId=output.requestId,reported=0u](ProfileProgressStage stage,std::size_t done,std::size_t total) mutable {
                    constexpr unsigned begin[]{0,8,38,63,83},span[]{8,30,25,20,17};
                    const auto index=static_cast<std::size_t>(stage);
                    const auto fraction=total?std::min<std::size_t>(done,total):0;
                    const auto percent=begin[index]+(total?static_cast<unsigned>(span[index]*fraction/total):0u);
                    if (percent<=reported) return;
                    reported=percent;
                    std::lock_guard lock(mutex_);
                    if (const auto found=operations_.find(requestId);found!=operations_.end()) found->second["installPercent"]=percent;
                };
            }
            if (canceled()) throw HRESULT_FROM_WIN32(ERROR_CANCELLED);
            if (job.snapshot) {
                job.current=job.snapshot->materialize();
                job.snapshot.reset();
            }
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
            if (library && ((action.rfind("scene.",0)==0 && action!="scene.reorderObjects") ||
                action.rfind("asset.script.",0)==0 || action=="asset.editorLayouts.apply")) {
                const auto workspace=library->studioWorkspaceModel(job.current);
                const auto kind=workspace.value("kind",std::string{});
                if (kind=="preset" || kind=="unsaved-preset") {
                    output.result.message=L"프리셋 장면에서는 에셋 내용과 컴포넌트를 수정할 수 없습니다. 에셋을 열어 수정하세요.";
                    output.result.errorCode="WORKSPACE_PACK_CONTENT_READ_ONLY";
                    throw E_ACCESSDENIED;
                }
            }
#endif
#if defined(HUD_USER_BUILD) && HUD_USER_BUILD
            if (action.rfind("scene.",0)==0) throw E_ACCESSDENIED;
            if (action=="asset.editorLayouts.apply" || action=="studio.openBlankScene") throw E_NOTIMPL;
#endif
            const bool retryRecovery=action=="app.recover" && job.command.value("source",std::string{})=="journal";
            const bool exportingPreset=action=="preset.exportLocal" || action=="preset.exportBundle";
            const bool planningEditOrigins=
#if defined(WALLPAPER_HUD_STUDIO) && WALLPAPER_HUD_STUDIO
                action=="studio.planEditOrigins";
#else
                false;
#endif
            const bool planningPreset=presetPlanQuery(action);
            const bool query=action=="app.operation" || action=="app.cancel" || action=="app.recovery" || action=="app.snapshot" ||
                planningPreset || action=="preset.planExport" ||
                planningAssetUpdate || planningAssetDelete || planningEditOrigins || retryRecovery ||
                (action=="objectLibrary.migrateSharedHelpers" && job.command.value("dryRun",false))
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
                || action=="asset.inspectEditable" || action=="asset.validatePrepared" || action=="asset.recompileSource"
#endif
                ;
            std::optional<std::uint64_t> completedRevision;
            if (applyingAssetUpdate) {
                assetUpdateIdentity=assetUpdateAllIdentity(job.command);
                if (!recovery.readOnly)
                    completedRevision=completedAssetUpdate(root_,sceneFilePath_,*assetUpdateIdentity,job.current,
                        job.command.value("expectedInstalledHash",std::string{}),library.get());
            }
            const bool catalogOnly=action=="asset.favorite" || action=="asset.delete" ||
                isPublishedPackageInstallAction(action) || action=="preset.importLocal" ||
                action=="preset.duplicate" || action=="preset.changeThumbnail" || exportingPreset || objectLibraryCatalogMutation ||
                (action=="asset.importLocal" && job.command.value("catalogOnly",false));
            if (!completedRevision && ((job.command.contains("expectedGeneration")?
                stateUnsigned(job.command.at("expectedGeneration")):job.current.generation)!=job.current.generation ||
                job.command.value("sceneId",job.current.sceneId)!=job.current.sceneId)) {
                if (planningAssetDelete || applyingAssetDelete) output.result.errorCode="ASSET_PERMANENT_DELETE_PLAN_CHANGED";
                throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
            }
            if (!completedRevision && !query && !catalogOnly && !objectLibraryPlacement && action!="ui.navigation" &&
                !(action=="settings.edit" && !job.command.contains("field"))) {
                const auto disk=loadProbeState(sceneFilePath_);
                if (SUCCEEDED(disk.code) && disk.found && disk.state.sceneId==job.current.sceneId && disk.state.generation>job.current.generation) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
            }
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
            if (action=="scene.editComponents") {
                normalizedBatchEdit=batch_command::parse(job.command);
                if (batchImagePathPatchCount(*normalizedBatchEdit)>1) {
                    output.result.message=L"한 요청에는 이미지 경로를 한 번만 지정하세요.";
                    throw E_INVALIDARG;
                }
                if (batchHasFileFont(*normalizedBatchEdit)) {
                    if (recovery.readOnly) throw E_ACCESSDENIED;
                    if (canceled()) throw HRESULT_FROM_WIN32(ERROR_CANCELLED);
                    // The UI thread prepares text before acknowledging this scene transaction.
                    // Publish the font first so that thread can open the final managed path.
                    batchFontMutex=profileMutex(root_);
                    batchFontLock=std::unique_lock(*batchFontMutex);
                    importBatchTextFonts(root_,*normalizedBatchEdit);
                }
            }
#endif
            if (completedRevision) {
                assetUpdateWithoutScene=true;
                output.durable=true; output.phase="durable"; output.committedRevision=*completedRevision;
                output.result.message=L"이미 완료된 에셋 업데이트입니다.";
                output.result.diagnostics.push_back({{"kind","asset-update-all-already-applied"},
                    {"id",assetUpdateIdentity->at("id")},{"targetPin",assetUpdateIdentity->at("targetPin")},
                    {"committedGeneration",stateWireUnsigned(*completedRevision)}});
            } else if (exportingPreset) {
                if (!library) throw E_FAIL;
                struct ResetCancellation {
                    ~ResetCancellation() { profileCancellationProbe={}; }
                } resetCancellation;
                profileCancellationProbe=canceled;
                // The owner atomically installs the external output file and
                // checks cancellation before that rename. No profile commit
                // should invalidate a successfully written export.
                output.result=library->execute(job.command,job.current,job.selection);
                if (FAILED(output.result.code)) throw output.result.code;
                output.durable=true;
                output.phase="durable";
            } else if (query) {
                if (action=="app.operation") output.model["operation"]=operation(job.command.value("targetRequestId",std::string{}));
                else if (action=="app.cancel") output.model["cancelRequested"]=cancel(job.command.value("targetRequestId",std::string{}));
                else if (planningAssetUpdate || action=="objectLibrary.migrateSharedHelpers") {
                    if (!library) throw E_FAIL;
                    if (recovery.readOnly) throw E_ACCESSDENIED;
                    // Package verification may materialize resources or a supplied archive.
                    // Keep the live catalog and all durable files outside the plan.
                    transaction=std::make_unique<ProfileTransaction>(root_,output.requestId);
                    transaction->cancellation(canceled);
                    AssetLibrary planner(root_);
                    output.result=planner.execute(job.command,job.current,job.selection);
                    transaction->rollback(); transaction.reset();
                    if (FAILED(output.result.code)) throw output.result.code;
                    if (output.result.scene) throw E_UNEXPECTED;
                }
                else if (planningAssetDelete) {
                    if (!library) throw E_FAIL;
                    if (recovery.readOnly) throw E_ACCESSDENIED;
                    const auto mutex=profileMutex(root_);
                    std::lock_guard lock(*mutex);
                    if (previouslyMissingScene) {
                        const auto attributes=GetFileAttributesW(profile_detail::ioPath(sceneFilePath_).c_str());
                        const auto error=GetLastError();
                        if (job.scenePreviouslyPersisted || attributes!=INVALID_FILE_ATTRIBUTES ||
                            (error!=ERROR_FILE_NOT_FOUND && error!=ERROR_PATH_NOT_FOUND)) previouslyMissingScene=false;
                    }
                    struct ResetCancellation {
                        ~ResetCancellation() { profileCancellationProbe={}; }
                    } resetCancellation;
                    profileCancellationProbe=canceled;
                    output.result=library->execute(job.command,job.current,job.selection,nullptr,sceneFilePath_);
                    if (FAILED(output.result.code)) throw output.result.code;
                    if (output.result.scene) throw E_UNEXPECTED;
                }
                else if (planningPreset) {
                    if (!library) throw E_FAIL;
                    struct ResetCancellation {
                        ~ResetCancellation() { profileCancellationProbe={}; }
                    } resetCancellation;
                    profileCancellationProbe=canceled;
                    output.result=library->execute(job.command,job.current,job.selection,job.publishedAsset.get());
                    profileCancellationPoint();
                    if (FAILED(output.result.code)) throw output.result.code;
                }
                else if (action=="preset.planExport" || planningEditOrigins
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
                    || action=="asset.inspectEditable" || action=="asset.validatePrepared" || action=="asset.recompileSource"
#endif
                    ) {
                    if (!library) throw E_FAIL;
                    output.result=library->execute(job.command,job.current,job.selection,job.publishedAsset.get());
                    if (FAILED(output.result.code)) throw output.result.code;
                }
                else if (retryRecovery) {
                    const auto mutex=profileMutex(root_); std::lock_guard lock(*mutex);
                    recovery=recoverProfile(root_);
                    refreshRecoverySceneResources();
                    if (recovery.readOnly) throw recovery.code;
                    library=reopenLibrary();
                    output.result.message=L"미완료 저장 복구를 다시 처리했습니다.";
                }
                output.durable=!planningPreset &&
                    action!="preset.planExport" && action!="objectLibrary.migrateSharedHelpers" &&
                    !planningAssetUpdate && !planningAssetDelete && !planningEditOrigins
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
                    && action!="asset.inspectEditable" && action!="asset.validatePrepared" && action!="asset.recompileSource"
#endif
                    ;
            } else {
                if (recovery.readOnly) throw E_ACCESSDENIED;
                assetUpdateStage="candidate";
                transaction=std::make_unique<ProfileTransaction>(root_,output.requestId);
                transaction->onFailure([&](const json& diagnostic) {
                    try {HUD_LOG_EVENT(LogLevel::Error,"transaction","entry_failed",diagnostic);}catch(...){}
                    if (applyingAssetUpdate)
                        output.result.diagnostics.push_back({{"kind","profile-transaction-failed"},
                            {"phase",diagnostic.at("phase")},{"step",diagnostic.at("step")},{"hresult",diagnostic.at("hresult")}});
                    else output.result.diagnostics.push_back(diagnostic);
                });
                if (batchFontLock.owns_lock()) batchFontLock.unlock();
                transaction->cancellation(canceled);
                if (applyingAssetDelete) {
                    const auto saved=loadProbeState(sceneFilePath_);
                    if (job.scenePreviouslyPersisted || saved.found || FAILED(saved.code) || !saved.writable) previouslyMissingScene=false;
                    if (FAILED(saved.code)) throw saved.code;
                    missingAssetDeleteScene=!saved.found && previouslyMissingScene && pristineUnsavedScene(job.current);
                    if (!missingAssetDeleteScene && (!saved.found || saved.state.sceneId!=job.current.sceneId ||
                        saved.state.generation!=job.current.generation)) {
                        output.result.errorCode="ASSET_PERMANENT_DELETE_PLAN_CHANGED";
                        throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
                    }
                    // Catalog-only deletion still verifies the current durable scene.
                    output.committedRevision=job.current.generation;
                }
                if (gallery_profile::isMutation(action)) {
                    auto candidate=job.current;
                    bool sceneChanged=false;
                    const auto& asset=job.command.at("assetId").get_ref<const std::string&>();
                    const auto latest=galleryLayout(asset);
                    output.galleryState=gallery_profile::mutate(root_,job.command,candidate,sceneChanged,latest.get());
                    if (latest) deletedGalleryLayout=std::make_shared<const json>(gallery_profile::layout(output.galleryState));
                    if (sceneChanged) output.result.scene=std::move(candidate);
                } else if (action=="app.recover" && job.command.value("source",std::string{})=="environment") {
                    const auto source=root_/L"environment.json";
                    if (std::filesystem::exists(profile_detail::ioPath(source))) {
                        const auto archive=root_/L"library"/L"recovery-environment"/(wide(profile_detail::token())+L".json");
                        const auto staged=profileWritePath(archive,true); std::filesystem::create_directories(profile_detail::ioPath(staged.parent_path()));
                        if (!CopyFileW(profile_detail::ioPath(source).c_str(),profile_detail::ioPath(staged).c_str(),TRUE)) throw HRESULT_FROM_WIN32(GetLastError());
                        output.result.diagnostics.push_back({{"code","original_environment_preserved"},{"path",profile_detail::utf8(archive.wstring())}});
                    }
                    const auto recovered=job.command.value("settings",settings);
                    const auto recoveredNavigation=job.command.value("navigation",json::object());
                    if (!recovered.is_object() || !recoveredNavigation.is_object()) throw E_INVALIDARG;
                    if (recovered.contains("language") && recovered["language"]!="system" && recovered["language"]!="ko-KR" && recovered["language"]!="en-US") throw E_INVALIDARG;
                    if (recovered.contains("appearance") && recovered["appearance"]!="system" && recovered["appearance"]!="light" && recovered["appearance"]!="dark") throw E_INVALIDARG;
                    auto playback=recovered.value(fullscreenPlaybackField,json{});
                    if (recovered.contains(fullscreenPlaybackField) && FAILED(validateSettingField(fullscreenPlaybackField,playback)))
                        throw E_INVALIDARG;
                    if (const auto fps=recovered.find("fps");fps!=recovered.end() &&
                        (!fps->is_number_integer() || !PlaybackSettings::valid(stateUnsigned(*fps)))) throw E_INVALIDARG;
                    if constexpr (developmentLoggingAvailable) {
                        if (const auto debug=recovered.find("debugLogging");debug!=recovered.end()) {
                            if (!debug->is_boolean()) throw E_INVALIDARG;
                            settings["debugLogging"]=*debug;
                            if (job.command.contains("settings")) debugLoggingExplicit=true;
                        }
                    }
                    if (const auto favorites=recovered.find(objectEditorGalleryFavoritesField);favorites!=recovered.end()) {
                        if (!validObjectEditorGalleryFavorites(*favorites)) throw E_INVALIDARG;
                        settings[objectEditorGalleryFavoritesField]=*favorites;
                    }
                    if (const auto panel=recovered.find(editModePanelPositionField);panel!=recovered.end() && validEditModePanelPosition(*panel))
                        settings[editModePanelPositionField]=*panel;
                    for (const auto* field:{"language","appearance","fps"}) if (recovered.contains(field)) settings[field]=recovered[field];
                    if (!playback.is_null()) settings[fullscreenPlaybackField]=std::move(playback);
                    navigation=recoveredNavigation;
                    const bool writesFavorites=job.command.contains("settings") && recovered.contains(objectEditorGalleryFavoritesField);
                    writeJson(profileWritePath(source),{{"version",1},{"settings",persistedSettings(writesFavorites)},{"navigation",navigation}});
                    output.result.message=L"보존한 원본과 별도로 앱 환경을 복구했습니다.";
                } else if (action=="ui.navigation" || action=="settings.edit") {
                    if (!settingsWritable) throw E_ACCESSDENIED;
                    bool writesFavorites=false;
                    if (action=="ui.navigation") {
                        const auto value=job.command.value("navigation",json::object()); if (!value.is_object()) throw E_INVALIDARG; navigation=value;
                    } else {
                        auto fields=job.command.value("fields",json::object());
                        if (!fields.is_object()) throw E_INVALIDARG;
                        if (job.command.contains("field")) fields[job.command.at("field").get<std::string>()]=job.command.at("value");
                        writesFavorites=fields.contains(objectEditorGalleryFavoritesField);
                        for (auto& [field,value]:fields.items()) {
                            const auto valid=validateSettingField(field,value); if (FAILED(valid)) throw valid;
                            settings[field]=value;
                            if constexpr (developmentLoggingAvailable) {
                                if (field=="debugLogging") debugLoggingExplicit=true;
                            }
                        }
                        // FPS is an environment preference. A field save must not
                        // replace a newer scene snapshot merely to persist it.
                        if (job.command.contains("navigation")) {
                            if (!job.command["navigation"].is_object()) throw E_INVALIDARG;
                            navigation=job.command["navigation"];
                        }
                    }
                    writeJson(profileWritePath(root_/L"environment.json"),{{"version",1},{"settings",persistedSettings(writesFavorites)},{"navigation",navigation}});
                } else if (action=="app.recover" && job.command.value("source",std::string{})=="snapshot") {
                    const auto source=std::filesystem::path(wide(job.command.at("path").get<std::string>()));
                    if (!source.is_absolute()) throw E_INVALIDARG;
                    auto restored=loadProbeState(source);
                    if (FAILED(restored.code)) throw restored.code;
                    if (!restored.found) throw HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
#if defined(WALLPAPER_HUD_STUDIO) && WALLPAPER_HUD_STUDIO
                    if (library) library->resolveRecoveryPackages(restored.state);
#endif
                    output.result.scene=std::move(restored.state);
                    output.result.message=L"선택한 장면 사본으로 복구했습니다. 교체 전 원본은 보존했습니다.";
                }
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
                else if (action.rfind("asset.script.",0)==0) {
                    auto declaration=asset_script::commandEdit(job.command);
                    if (declaration.operation==AssetScriptOperation::SetUserControls)
                        declaration.userControls=LibraryManager::canonicalUserControls(job.current,declaration.userControls);
                    if (declaration.operation==AssetScriptOperation::SetComponentControls)
                        declaration.componentControls=LibraryManager::canonicalComponentControls(declaration.componentControls);
                    auto candidate=asset_script::editWorkspace(job.current,declaration);
                    if (declaration.operation==AssetScriptOperation::SetCommonOptions) {
                        asset_common::validateEditedDefaults(declaration.commonOptions);
                        asset_common::applyDefaults(candidate,asset_script::readWorkspace(candidate).at("scripts"));
                    }
                    if (candidate.libraryMetadata!=job.current.libraryMetadata) output.result.scene=std::move(candidate);
                    else output.committedRevision=job.current.generation;
                    output.result.message=L"에셋 스크립트 구성을 적용했습니다.";
                }
                else if (action=="scene.removeObjects") {
                    if (!library) throw E_ACCESSDENIED;
                    const auto kind=library->model().value("studioWorkspace",json::object()).value("kind",std::string{});
                    if (kind=="preset" || kind=="unsaved-preset") throw E_ACCESSDENIED;
                    const auto& supplied=job.command.at("targetIds");
                    if (!supplied.is_array() || supplied.empty() || supplied.size()>stateLimits::objects) throw E_INVALIDARG;
                    std::set<ObjectId> targets,removed;
                    for (const auto& value:supplied) if (!targets.insert(stateUnsigned(value)).second) throw E_INVALIDARG;
                    auto candidate=job.current;
                    const auto code=SceneEditSystem::removeObjects(candidate,targets,removed,output.result.message);
                    if (FAILED(code)) throw code;
                    output.result.scene=std::move(candidate);
                    output.result.message=L"지정한 객체와 하위 객체를 삭제했습니다.";
                    json roots=json::array(),ids=json::array();
                    for (const auto id:targets) roots.push_back(stateWireUnsigned(id));
                    for (const auto id:removed) ids.push_back(stateWireUnsigned(id));
                    output.result.diagnostics.push_back({{"code","objects_removed"},{"targetIds",std::move(roots)},
                        {"removedObjectIds",std::move(ids)}});
                }
                else if (action=="scene.audioPlaylist") {
                    auto command=job.command;
                    if (command.value("operation",std::string{})=="save") {
                        const auto& tracks=command.at("tracks");
                        if (!tracks.is_array() || tracks.empty() || tracks.size()>256) throw E_INVALIDARG;
                        auto imported=json::array();
                        for (const auto& track:tracks) {
                            const auto source=std::filesystem::path(textWide(track.get<std::string>()));
                            if (!source.is_absolute()) throw E_INVALIDARG;
                            imported.push_back(textUtf8(importCustomAudio(root_,source,jobStop).wstring()));
                            if (canceled()) throw HRESULT_FROM_WIN32(ERROR_CANCELLED);
                        }
                        command["tracks"]=std::move(imported);
                    }
                    auto candidate=editAudioPlaylist(job.current,command);
                    if (candidate.audio!=job.current.audio) output.result.scene=std::move(candidate);
                    else output.committedRevision=job.current.generation;
                    output.result.message=L"오디오 재생목록을 저장했습니다.";
                }
                else if (action=="scene.audioPlayback") {
                    output.result.scene=editAudioPlayback(job.current,job.command);
                    output.result.message=L"오디오 재생목록 참조와 클릭 호출을 저장했습니다.";
                }
                else if (action=="scene.particleDefinition") {
                    auto command=job.command;
                    if (command.value("operation",std::string{})=="save") {
                        auto config=jsonParticleEmitter(command.at("config"));
                        if (!config.imagePath.empty()) {
                            if (!std::filesystem::path(config.imagePath).is_absolute()) throw E_INVALIDARG;
                            const auto image=imageCache.load(config.imagePath,jobStop);
                            if (canceled()) throw HRESULT_FROM_WIN32(ERROR_CANCELLED);
                            if (!image || image->storagePath.empty() || !managedImageKey(root_/L"images",image->storagePath) ||
                                image->animated() || !image->atlas.empty() || !image->width || !image->height ||
                                image->width>512 || image->height>512 || image->decodedBytes()>16ull*1024*1024) throw E_INVALIDARG;
                            config.imagePath=image->storagePath;batchImages.insert_or_assign(config.imagePath,image);
                        }
                        command["config"]=particleEmitterJson(config);
                    }
                    auto candidate=editAssetParticleDefinition(job.current,command);
                    if (candidate.particleDefinitions!=job.current.particleDefinitions) output.result.scene=std::move(candidate);
                    else output.committedRevision=job.current.generation;
                    output.result.message=L"에셋 파티클 정의를 저장했습니다.";
                }
                else if (action=="scene.particlePlayback") {
                    output.result.scene=editParticlePlayback(job.current,job.command);
                    output.result.message=L"파티클 재생 참조와 클릭 호출을 저장했습니다.";
                }
                else if (action=="scene.component") {
                    const auto id=stateUnsigned(job.command.at("objectId"));
                    const auto type=commandComponentType(job.command.at("type").get<std::string>());
                    const auto operationName=job.command.at("operation").get<std::string>();
                    ComponentOperation operation;
                    if (operationName=="add") operation=ComponentOperation::Add;
                    else if (operationName=="update") operation=ComponentOperation::Update;
                    else if (operationName=="remove") operation=ComponentOperation::Remove;
                    else if (operationName=="set-enabled") operation=ComponentOperation::SetEnabled;
                    else throw E_INVALIDARG;
                    ComponentValue value;
                    if (operation==ComponentOperation::SetEnabled) {
                        const auto& componentSettings=job.command.at("value");
                        if (!componentSettings.is_object() || componentSettings.size()!=1 || !componentSettings.contains("enabled") ||
                            !componentSettings.at("enabled").is_boolean()) throw E_INVALIDARG;
                        value=componentSettings.at("enabled").get<bool>();
                    } else if (operation!=ComponentOperation::Remove && job.command.contains("value"))
                        value=commandComponentValue(type,job.command.at("value"));
                    if (const auto* audio=std::get_if<AudioPlaybackComponent>(&value);audio && !audio->playlistId.empty() &&
                        !findAudioPlaylist(job.current.audio,assetParticleContext(job.current,id),audio->playlistId))
                        throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
                    if (auto* audio=std::get_if<AudioPlaybackComponent>(&value);audio && !audio->path.empty()) {
                        const auto source=std::filesystem::path(audio->path);
                        if (!source.is_absolute()) throw E_INVALIDARG;
                        audio->path=importCustomAudio(root_,source,jobStop).wstring();
                        if (canceled()) throw HRESULT_FROM_WIN32(ERROR_CANCELLED);
                    }
                    std::optional<std::int32_t> updateMs;
                    if (job.command.contains("updateMs")) {
                        std::wstring error;
                        const auto patch=parseProjectProperty(ProjectProperty::UpdateMs,
                            batch_command::inputText(job.command.at("updateMs")),error);
                        if (!patch) throw E_INVALIDARG;
                        updateMs=static_cast<std::int32_t>(std::get<std::int64_t>(patch->value));
                    }
                    auto edited=editObjectComponent(job.current,id,type,operation,value,updateMs);
                    if (FAILED(edited.code)) {output.result.message=edited.message;throw edited.code;}
                    if (edited.changed) output.result.scene=std::move(edited.candidate);
                    else output.committedRevision=job.current.generation;
                    output.result.message=edited.message.empty()?L"컴포넌트 변경을 적용했습니다.":edited.message;
                    output.result.diagnostics.push_back({{"code","component_edited"},
                        {"objectId",stateWireUnsigned(id)},{"type",componentTypeKey(type)},
                        {"operation",operationName},{"changed",edited.changed}});
                } else if (action=="scene.setImageFilterMode") {
                    const auto id=stateUnsigned(job.command.at("objectId"));
                    const auto mode=job.command.at("mode").get<std::string>();
                    if (mode!="smooth" && mode!="nearest") throw E_INVALIDARG;
                    auto candidate=job.current;
                    const auto found=std::find_if(candidate.objects.begin(),candidate.objects.end(),
                        [&](const SavedObject& object){return object.id==id;});
                    if (found==candidate.objects.end() || !found->basic.image) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
                    const auto next=mode=="nearest"?ImageFilterMode::Nearest:ImageFilterMode::Smooth;
                    const bool changed=found->basic.image->filterMode!=next;
                    if (changed) {
                        found->basic.image->filterMode=next;
                        if (const auto code=prepareSceneCandidate(candidate);FAILED(code)) throw code;
                        output.result.scene=std::move(candidate);
                    } else output.committedRevision=job.current.generation;
                    output.result.message=L"이미지 축소 방식을 적용했습니다.";
                    output.result.diagnostics.push_back({{"code","image_filter_mode_set"},
                        {"objectId",stateWireUnsigned(id)},{"mode",mode},{"changed",changed}});
                } else if (action=="scene.setImageNineSlice") {
                    const auto id=stateUnsigned(job.command.at("objectId"));
                    if (!job.command.at("enabled").is_boolean()) throw E_INVALIDARG;
                    ImageNineSlice next{job.command.at("enabled").get<bool>(),
                        textJsonUnsigned(job.command.at("left")),textJsonUnsigned(job.command.at("top")),
                        textJsonUnsigned(job.command.at("right")),textJsonUnsigned(job.command.at("bottom"))};
                    auto candidate=job.current;
                    const auto found=std::find_if(candidate.objects.begin(),candidate.objects.end(),
                        [&](const SavedObject& object){return object.id==id;});
                    if (found==candidate.objects.end() || !found->basic.image) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
                    next.borderMode=found->basic.image->nineSlice.borderMode;
                    if (job.command.contains("borderDensity")) {
                        const auto& supplied=job.command.at("borderDensity");
                        if (!supplied.is_number()) throw E_INVALIDARG;
                        next.borderDensity=supplied.get<double>();
                    } else next.borderDensity=found->basic.image->nineSlice.borderDensity;
                    if (!validImageNineSliceDensity(next)) throw E_INVALIDARG;
                    if (next.enabled && found->basic.image->pixelGrid!=0) throw E_INVALIDARG;
                    const bool changed=found->basic.image->nineSlice!=next;
                    if (changed && next.enabled) {
                        const auto& path=found->basic.image->path;
                        if (path.empty()) {
                            if (!found->basic.image->nineSlice.enabled) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
                        } else {
                            const auto actual=profileReadPath(path);
                            if (std::filesystem::exists(profile_detail::ioPath(actual))) {
                                const auto image=imageCache.load(actual.wstring(),jobStop);
                                if (!image->atlas.empty() || !validImageNineSlice(next,image->width,image->height))
                                    throw E_INVALIDARG;
                                job.images[path]=image;
                            } else if (!found->basic.image->nineSlice.enabled) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
                        }
                    }
                    if (changed) {
                        found->basic.image->nineSlice=next;
                        if (const auto code=prepareSceneCandidate(candidate);FAILED(code)) throw code;
                        output.result.scene=std::move(candidate);
                    } else output.committedRevision=job.current.generation;
                    output.result.message=L"9 슬라이스 설정을 적용했습니다.";
                    output.result.diagnostics.push_back({{"code","image_nine_slice_set"},
                        {"objectId",stateWireUnsigned(id)},{"enabled",next.enabled},
                        {"left",next.left},{"top",next.top},{"right",next.right},{"bottom",next.bottom},
                        {"borderDensity",next.borderDensity},
                        {"changed",changed}});
                } else if (action=="scene.reorderObjects") {
                    if (!job.command.contains("sceneId") || !job.command.contains("expectedGeneration")) throw E_INVALIDARG;
                    const auto& input=job.command.at("targetIds");
                    if (!input.is_array() || input.empty() || input.size()>stateLimits::objects) throw E_INVALIDARG;
                    std::vector<ObjectId> ids;ids.reserve(input.size());for (const auto& id:input) ids.push_back(stateUnsigned(id));
                    const auto operation=job.command.at("operation").get<std::string>();
                    ObjectReorderOperation kind;
                    if (operation=="step-forward") kind=ObjectReorderOperation::Forward;
                    else if (operation=="to-front") kind=ObjectReorderOperation::Front;
                    else if (operation=="step-backward") kind=ObjectReorderOperation::Backward;
                    else if (operation=="to-back") kind=ObjectReorderOperation::Back;
                    else throw E_INVALIDARG;
                    auto edited=reorderObjects(job.current,ids,kind);
                    if (FAILED(edited.code)) { output.result.errorCode=edited.errorCode;output.result.message=edited.message;throw edited.code; }
                    if (!edited.changedIds.empty()) output.result.scene=std::move(edited.candidate);
                    else output.committedRevision=job.current.generation;
                    if (output.result.scene) reorderCompletionMessage=std::move(edited.message);
                    else output.result.message=std::move(edited.message);
                    json affected=json::array(),changed=json::array();
                    for (const auto id:edited.affectedIds) affected.push_back(stateWireUnsigned(id));
                    for (const auto id:edited.changedIds) changed.push_back(stateWireUnsigned(id));
                    output.result.diagnostics.push_back({{"code","objects_reordered"},
                        {"affectedIds",std::move(affected)},{"changedIds",std::move(changed)}});
                } else if (action=="scene.setOrdersInLayer") {
                    if (!job.command.contains("sceneId") || !job.command.contains("expectedGeneration")) throw E_INVALIDARG;
                    const auto assignments=objectOrderAssignments(job.command.at("assignments"));
                    auto edited=setObjectsOrdersInLayer(job.current,assignments);
                    if (FAILED(edited.code)) { output.result.errorCode=edited.errorCode;output.result.message=edited.message; throw edited.code; }
                    if (const auto code=prepareSceneCandidate(edited.candidate);FAILED(code)) throw code;
                    if (!edited.changedIds.empty()) output.result.scene=std::move(edited.candidate);
                    else output.committedRevision=job.current.generation;
                    output.result.message=edited.message;
                    json affected=json::array(),changed=json::array();
                    for (const auto id:edited.affectedIds) affected.push_back(stateWireUnsigned(id));
                    for (const auto id:edited.changedIds) changed.push_back(stateWireUnsigned(id));
                    output.result.diagnostics.push_back({{"code","orders_in_layer_set"},
                        {"affectedIds",std::move(affected)},{"changedIds",std::move(changed)}});
                } else if (action=="scene.setSlotItemComponents") {
                    if (!job.command.contains("sceneId") || !job.command.contains("expectedGeneration") ||
                        !job.command.contains("containerId") || !job.command.contains("pairs")) throw E_INVALIDARG;
                    const auto& input=job.command.at("pairs");
                    if (!input.is_array() || input.empty() || input.size()>stateLimits::objects/2) throw E_INVALIDARG;
                    std::vector<SlotItemComponentPair> pairs; pairs.reserve(input.size());
                    for (const auto& pair:input) {
                        if (!pair.is_object() || pair.size()!=2 || !pair.contains("slotId") || !pair.contains("itemId")) throw E_INVALIDARG;
                        pairs.push_back({stateUnsigned(pair.at("slotId")),stateUnsigned(pair.at("itemId"))});
                    }
                    const auto containerId=stateUnsigned(job.command.at("containerId"));
                    auto edited=setSlotItemComponents(job.current,containerId,pairs);
                    if (FAILED(edited.code)) { output.result.message=edited.message; throw edited.code; }
                    if (!edited.changedSlotIds.empty() || !edited.changedItemIds.empty()) output.result.scene=std::move(edited.candidate);
                    else output.committedRevision=job.current.generation;
                    output.result.message=edited.message;
                    json slots=json::array(),items=json::array(),changedSlots=json::array(),changedItems=json::array();
                    for (const auto id:edited.slotIds) slots.push_back(stateWireUnsigned(id));
                    for (const auto id:edited.itemIds) items.push_back(stateWireUnsigned(id));
                    for (const auto id:edited.changedSlotIds) changedSlots.push_back(stateWireUnsigned(id));
                    for (const auto id:edited.changedItemIds) changedItems.push_back(stateWireUnsigned(id));
                    output.result.diagnostics.push_back({{"code","slot_item_components_set"},
                        {"containerId",stateWireUnsigned(containerId)},{"slotIds",std::move(slots)},
                        {"itemIds",std::move(items)},{"changedSlotIds",std::move(changedSlots)},
                        {"changedItemIds",std::move(changedItems)}});
                } else if (action=="scene.copyImageComponent") {
                    if (!job.command.contains("sceneId") || !job.command.contains("expectedGeneration") ||
                        !job.command.contains("sourceId") ||
                        !job.command.contains("targetIds")) throw E_INVALIDARG;
                    const auto& input=job.command.at("targetIds");
                    if (!input.is_array() || input.empty() || input.size()>stateLimits::objects-1) throw E_INVALIDARG;
                    std::vector<ObjectId> targetIds; targetIds.reserve(input.size());
                    for (const auto& id:input) targetIds.push_back(stateUnsigned(id));
                    const auto sourceId=stateUnsigned(job.command.at("sourceId"));
                    std::optional<ObjectId> containerId;
                    if (job.command.contains("containerId")) containerId=stateUnsigned(job.command.at("containerId"));
                    bool complete=false;
                    if (job.command.contains("requireCompleteSiblingScope")) {
                        if (!job.command.at("requireCompleteSiblingScope").is_boolean()) throw E_INVALIDARG;
                        complete=job.command.at("requireCompleteSiblingScope").get<bool>();
                    }
                    auto edited=copyImageComponent(job.current,sourceId,targetIds,containerId,complete);
                    if (FAILED(edited.code)) { output.result.message=edited.message; throw edited.code; }
                    if (!edited.changedIds.empty()) output.result.scene=std::move(edited.candidate);
                    else output.committedRevision=job.current.generation;
                    output.result.message=edited.message;
                    json targets=json::array(),changed=json::array();
                    for (const auto id:edited.targetIds) targets.push_back(stateWireUnsigned(id));
                    for (const auto id:edited.changedIds) changed.push_back(stateWireUnsigned(id));
                    json diagnostic={{"code","image_component_copied"},{"sourceId",stateWireUnsigned(sourceId)},
                        {"targetIds",std::move(targets)},{"changedIds",std::move(changed)},
                        {"requireCompleteSiblingScope",complete}};
                    if (containerId) diagnostic["containerId"]=stateWireUnsigned(*containerId);
                    output.result.diagnostics.push_back(std::move(diagnostic));
                } else if (action=="scene.editComponents") {
                    if (!job.command.contains("targetIds")) throw E_INVALIDARG;
                    const auto& input=job.command.at("targetIds");
                    if (!input.is_array() || input.empty() || input.size()>stateLimits::objects) throw E_INVALIDARG;
                    std::vector<ObjectId> targetIds; targetIds.reserve(input.size());
                    std::set<ObjectId> unique;
                    for (const auto& id:input) {
                        const auto parsed=stateUnsigned(id);
                        if (!parsed || !unique.insert(parsed).second) throw E_INVALIDARG;
                        targetIds.push_back(parsed);
                    }
                    json imageSource;
                    std::optional<std::wstring> selectedImagePath;
                    const auto loadImagePath=[&](BatchPatchField& field) {
                        if (field.patch.property!=ProjectProperty::ImagePath) return;
                        auto* path=std::get_if<std::wstring>(&field.patch.value);
                        if (!path || path->find(L'\0')!=path->npos ||
                            (!path->empty() && !std::filesystem::path(*path).is_absolute())) throw E_INVALIDARG;
                        if (path->empty()) {selectedImagePath=std::wstring{};return;}
                        imageSource=resource_layers::captureImageOriginal(root_,*path,jobStop);
                        std::shared_ptr<const DecodedImage> image;
                        if (const auto found=job.images.find(*path);found!=job.images.end() && found->second &&
                            !found->second->storagePath.empty() &&
                            managedImageKey(root_/L"images",found->second->storagePath)) image=found->second;
                        else image=imageCache.load(resource_layers::preparationImagePath(root_,imageSource).wstring(),
                            jobStop,nullptr,ImageDecodeIntent::SceneDisplay);
                        if (canceled()) throw HRESULT_FROM_WIN32(ERROR_CANCELLED);
                        if (!image || image->storagePath.empty() ||
                            !managedImageKey(root_/L"images",image->storagePath)) throw E_INVALIDARG;
                        *path=image->storagePath;
                        selectedImagePath=*path;
                        imageSource["managedFile"]=profile_detail::utf8(std::filesystem::path(*path).filename().wstring());
                        batchImages.insert_or_assign(*path,std::move(image));
                    };
                    forEachBatchPatchOf<BatchPatchField>(*normalizedBatchEdit,loadImagePath);
                    auto edited=editComponentsBatch(job.current,std::span<const ObjectId>(targetIds),*normalizedBatchEdit);
                    if (FAILED(edited.code)) { output.result.message=edited.message; throw edited.code; }
                    bool sourceIntentChanged=false;
                    if (selectedImagePath && !asset_script::readWorkspace(job.current).is_null()) {
                        auto metadata=json::parse(edited.candidate.libraryMetadata);
                        json sourceCommand={{"value",profile_detail::utf8(*selectedImagePath)}};
                        if (!selectedImagePath->empty()) sourceCommand["sourceImage"]=imageSource;
                        sourceIntentChanged=resource_layers::recordImageSelection(metadata,unique,sourceCommand,true);
                        if (sourceIntentChanged) edited.candidate.libraryMetadata=metadata.dump();
                    }
                    if (!edited.changedIds.empty() || sourceIntentChanged) output.result.scene=std::move(edited.candidate);
                    else output.committedRevision=job.current.generation;
                    output.result.message=edited.message;
                    json targets=json::array(),changed=json::array();
                    for (const auto id:edited.targetIds) targets.push_back(stateWireUnsigned(id));
                    for (const auto id:edited.changedIds) changed.push_back(stateWireUnsigned(id));
                    output.result.diagnostics.push_back({{"code","components_batch_edited"},
                        {"operation",job.command.at("operation")},{"targetIds",std::move(targets)},
                        {"changedIds",std::move(changed)}});
                } else if (action=="scene.configureSlotHighlights") {
                    if (!job.command.at("ensureSlotComponents").is_boolean()) throw E_INVALIDARG;
                    const auto groupId=stateUnsigned(job.command.at("groupId"));
                    const auto highlightId=stateUnsigned(job.command.at("highlightId"));
                    auto configured=configureInventorySlotHighlights(job.current,groupId,highlightId,
                        job.command.at("ensureSlotComponents").get<bool>());
                    if (FAILED(configured.code)) { output.result.message=configured.message; throw configured.code; }
                    output.result.scene=std::move(configured.candidate); output.result.message=configured.message;
                    json affected=json::array(),created=json::array();
                    for (const auto id:configured.affectedSlotIds) affected.push_back(stateWireUnsigned(id));
                    for (const auto id:configured.createdObjectIds) created.push_back(stateWireUnsigned(id));
                    output.result.diagnostics.push_back({{"code","inventory_slot_highlights_configured"},
                        {"groupId",stateWireUnsigned(groupId)},{"highlightId",stateWireUnsigned(highlightId)},
                        {"affectedSlotIds",std::move(affected)},{"createdObjectIds",std::move(created)}});
                } else if (action=="scene.assignAirIndicator") {
                    const auto rootId=stateUnsigned(job.command.at("rootId"));
                    auto assigned=assignAirIndicator(job.current,rootId);
                    if (FAILED(assigned.code)) {output.result.message=assigned.message;throw assigned.code;}
                    if (assigned.changed) output.result.scene=std::move(assigned.candidate);
                    else output.committedRevision=job.current.generation;
                    output.result.message=assigned.message;
                    json removed=json::array();
                    for (const auto id:assigned.removedIds) removed.push_back(stateWireUnsigned(id));
                    output.result.diagnostics.push_back({{"code","air_indicator_assigned"},
                        {"rootId",stateWireUnsigned(rootId)},{"changed",assigned.changed},
                        {"removedImageIds",std::move(removed)}});
                } else if (action=="scene.configureObjectGroup") {
                    const auto groupId=stateUnsigned(job.command.at("groupId"));
                    const auto templateId=stateUnsigned(job.command.at("templateId"));
                    const auto count=[](const json& value)->unsigned {
                        if (!value.is_number_integer()) throw E_INVALIDARG;
                        const auto parsed=stateUnsigned(value);
                        if (!parsed || parsed>(std::numeric_limits<unsigned>::max)()) throw E_INVALIDARG;
                        return static_cast<unsigned>(parsed);
                    };
                    const auto spacing=[](const json& value)->double {
                        if (!value.is_number()) throw E_INVALIDARG;
                        const auto parsed=value.get<double>(); if (!std::isfinite(parsed)) throw E_INVALIDARG;
                        return parsed;
                    };
                    if (job.command.contains("templateAsObject") && !job.command.at("templateAsObject").is_boolean()) throw E_INVALIDARG;
                    auto configured=configureObjectGroup(job.current,groupId,templateId,
                        count(job.command.at("countX")),count(job.command.at("countY")),
                        spacing(job.command.at("spaceX")),spacing(job.command.at("spaceY")),
                        job.command.value("templateAsObject",false));
                    if (FAILED(configured.code)) { output.result.message=configured.message; throw configured.code; }
                    output.result.scene=std::move(configured.candidate); output.result.message=configured.message;
                    json created=json::array(),removed=json::array();
                    for (const auto id:configured.createdObjects) created.push_back(stateWireUnsigned(id));
                    for (const auto id:configured.removedObjects) removed.push_back(stateWireUnsigned(id));
                    output.result.diagnostics.push_back({{"code","object_group_configured"},{"groupId",stateWireUnsigned(groupId)},
                        {"templateId",stateWireUnsigned(templateId)},{"createdObjectIds",std::move(created)},
                        {"removedObjectIds",std::move(removed)}});
                } else if (action=="scene.setupClock") {
                    const auto contentPath=wide(job.command.at("contentPath").get<std::string>());
                    const auto panelPath=wide(job.command.at("panelPath").get<std::string>());
                    if (contentPath.find(L'\0')!=contentPath.npos || panelPath.find(L'\0')!=panelPath.npos ||
                        !std::filesystem::path(contentPath).is_absolute() ||
                        !std::filesystem::path(panelPath).is_absolute()) throw E_INVALIDARG;
                    const auto content=imageCache.load(contentPath,jobStop);
                    const auto panel=imageCache.load(panelPath,jobStop);
                    if (canceled()) throw HRESULT_FROM_WIN32(ERROR_CANCELLED);
                    if (!content || !panel || content->animated() || panel->animated() ||
                        content->width!=panel->width || content->height!=panel->height ||
                        content->width==0 || content->height==0) throw E_INVALIDARG;
                    const auto native=readMonitorEnvironment(); if (!native) throw E_FAIL;
                    const auto reference=job.current.responsiveLayout.value_or(ResponsiveLayout::capture(*native));
                    const auto screen=reference.resolve(*native); if (!screen) throw E_INVALIDARG;
                    auto candidate=job.current;candidate.responsiveLayout=reference;
                    const auto managedContent=content->storagePath.empty()?contentPath:content->storagePath;
                    const auto managedPanel=panel->storagePath.empty()?panelPath:panel->storagePath;
                    const auto assembled=setupClockScene(candidate,*screen,managedContent,managedPanel);
                    if (FAILED(assembled.code)) {output.result.message=assembled.message;throw assembled.code;}
                    if (assembled.changed) {
                        if (const auto code=prepareSceneCandidate(candidate);FAILED(code)) throw code;
                        output.result.scene=std::move(candidate);
                    } else output.committedRevision=job.current.generation;
                    output.result.message=assembled.message;
                    output.result.diagnostics.push_back({{"code","clock_scene_setup"},
                        {"rootId",stateWireUnsigned(assembled.root)},
                        {"contentId",stateWireUnsigned(assembled.content)},
                        {"panelId",stateWireUnsigned(assembled.panel)},
                        {"changed",assembled.changed}});
                }
#endif
                else if (library) {
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
                    if (action=="asset.setImageSource") {
#if defined(WALLPAPER_HUD_STUDIO) && WALLPAPER_HUD_STUDIO
                        const auto original=assetResourceImagePath(profile_detail::path(job.command.at("projectRoot").get<std::string>()),
                            profile_detail::path(job.command.at("path").get<std::string>()));
                        auto provenance=resource_layers::captureImageOriginal(root_,original,jobStop);
                        resource_layers::recordProjectImageSource(provenance,profile_detail::path(job.command.at("projectRoot").get<std::string>()),original);
                        const auto captured=resource_layers::preparationImagePath(root_,provenance);
                        const auto image=imageCache.load(captured.wstring(),jobStop);if (canceled()) throw HRESULT_FROM_WIN32(ERROR_CANCELLED);
                        provenance["managedFile"]=profile_detail::utf8(std::filesystem::path(image->storagePath).filename().wstring());
                        auto command=job.command;command["sourcePath"]=profile_detail::utf8(original.wstring());
                        command["path"]=profile_detail::utf8(image->storagePath);
                        batchImages.insert_or_assign(image->storagePath,image);
                        output.result=library->execute(command,job.current,job.selection);
                        if (SUCCEEDED(output.result.code) && output.result.scene) {
                            auto metadata=json::parse(output.result.scene->libraryMetadata);
                            std::set<ObjectId> targets;for (const auto& value:command.at("targetIds")) targets.insert(stateUnsigned(value));
                            const json input={{"value",command.at("path")},{"sourceImage",std::move(provenance)}};
                            resource_layers::recordImageSelection(metadata,targets,input,true);
                            output.result.scene->libraryMetadata=metadata.dump();
                            fitSavedImageSelection(job.current,*output.result.scene,targets,image->originalWidth(),image->originalHeight());
                        }
#else
                        throw E_NOTIMPL;
#endif
                    } else if (action=="asset.importImage") {
                        const auto path=wide(job.command.at("path").get<std::string>());
                        const auto image=imageCache.load(path,jobStop,nullptr,ImageDecodeIntent::SceneDisplay);
                        if (canceled()) throw HRESULT_FROM_WIN32(ERROR_CANCELLED);
                        auto command=job.command; const auto& managed=image->storagePath.empty()?path:image->storagePath;
                        command["path"]=profile_detail::utf8(managed); command["width"]=image->originalWidth();
                        command["height"]=image->originalHeight(); command["animated"]=image->animated();
                        command["originalPath"]=job.command["path"];
                        output.result=library->execute(command,job.current,job.selection);
                    } else
#endif
                    {
                        auto command=job.command;
                        if (job.stagedPreset) command["path"]=profile_detail::utf8(job.stagedPreset->path().wstring());
                        bool imageOption=false;
                        bool resetImageOption=false;
                        if (action=="userEdit.set") {
                            std::shared_ptr<const UserEditBindingPlan> resetBindings;
                            if (command.value("editorResourceReset",false)) {
                                if (!command.value("resetResourceOverride",false)) throw E_ACCESSDENIED;
                                resetBindings=library->compileUserEditBindings(job.current);if (!resetBindings) throw E_ACCESSDENIED;
                                const auto view=SceneSnapshot::fromState(job.current);
                                const std::set<ObjectId> selected(job.selection.begin(),job.selection.end());
                                const auto model=objectEditorModel(*resetBindings,*view,selected);
                                const auto target=command.value("target",std::string{});
                                const auto& rows=model.at("rows");const auto row=std::find_if(rows.begin(),rows.end(),[&](const auto& value) {
                                    return value.value("field",std::string{})=="image.path" &&
                                        value.value("target",std::string{})==target;
                                });
                                if (row==rows.end() || row->value("disabled",false) || row->at("targets")!=command.at("targets")) throw E_ACCESSDENIED;
                            }
                            const auto editable=library->userEditModel(job.current);
                            const auto instanceId=command.at("instanceId").get<std::string>();
                            const auto controlId=command.at("controlId").get<std::string>();
                            std::string kind;
                            for (const auto& instance:editable.at("instances")) if (instance.at("instanceId")==instanceId)
                                for (const auto& control:instance.at("controls")) if (control.at("id")==controlId && !control.value("disabled",false))
                                    kind=control.at("kind").get<std::string>();
                            if (kind.empty() && resetBindings) kind="imageFile";
                            if (kind.empty()) {
                                output.result.code=HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
                                output.result.errorCode="USER_EDIT_CONTROL_UNAVAILABLE";
                                output.result.message=L"이 공개 옵션은 현재 사용할 수 없습니다.";
                                throw output.result.code;
                            }
                            if (kind=="imageFile") {
                                imageOption=true;command.erase("sourceImage");
                                resetImageOption=command.value("resetResourceOverride",false);
                                if (resetImageOption) {
                                    const auto bindings=library->compileUserEditBindings(job.current);if (!bindings) throw E_ACCESSDENIED;
                                    auto candidate=resource_layers::resetImageOverride(job.current,*bindings,command);
                                    if (resetBindings && job.selection.size()==1) {
                                        const auto view=SceneSnapshot::fromState(job.current);
                                        const auto id=job.selection.front();
                                        if (const auto group=objectEditorPublicGroup(*resetBindings,*view,id)) {
                                            std::set<ObjectId> targets;
                                            if (!resource_layers::imageField(*bindings,command,targets) ||
                                                !std::ranges::all_of(targets,[&](ObjectId target) {
                                                    return objectEditorPublicGroupDefaultTarget(*view,group->group->templateId,target);
                                                })) throw E_ACCESSDENIED;
                                            const auto change=resetPublicObjectGroup(candidate,id);
                                            reconcilePublicObjectGroupStructure(job.current,candidate,id,change);
                                        }
                                    }
                                    if (const auto code=prepareSceneCandidate(candidate);FAILED(code)) throw code;
                                    output.result={S_OK,{},std::move(candidate)};
                                    resetCompletionMessage=L"이미지 리소스의 개별 변경을 지우고 기본값을 복원했습니다.";
                                } else {
                                const auto path=wide(command.at("value").get<std::string>());
                                if (!path.empty()) {
                                if (path.find(L'\0')!=path.npos || !std::filesystem::path(path).is_absolute()) throw E_INVALIDARG;
                                auto provenance=resource_layers::captureImageOriginal(root_,path,jobStop);
                                const auto captured=resource_layers::preparationImagePath(root_,provenance);
                                const auto image=imageCache.load(captured.wstring(),jobStop,nullptr,ImageDecodeIntent::SceneDisplay);
                                if (canceled()) throw HRESULT_FROM_WIN32(ERROR_CANCELLED);
                                const auto& managed=image->storagePath.empty()?path:image->storagePath;
                                provenance["managedFile"]=profile_detail::utf8(std::filesystem::path(managed).filename().wstring());
                                command["sourceImage"]=std::move(provenance);
                                command["value"]=profile_detail::utf8(managed);
                                batchImages.insert_or_assign(managed,image);
                                }
                                }
                            }
                        }
                        if (action=="app.recover") {
                            const auto source=command.value("source",std::string{});
                            if (source=="catalog") command["action"]="library.recoverCatalog";
                            else throw E_INVALIDARG;
                        }
                        if (job.preview) {
                            try {
                                const auto png=encodeLibraryPreview(*job.preview);
                                if (!png.empty()) command[action=="preset.save"?"presetThumbnailPng":"objectLibraryPng"]=json::binary(
                                    std::vector<std::uint8_t>(png.begin(),png.end()));
                            } catch (...) {}
                            job.preview.reset();
                        }
                        if (!resetImageOption) {
                            if (applyingAssetDelete || applyingAssetUpdate || action=="studio.applyEditOrigins")
                                output.result=library->execute(command,job.current,job.selection,
                                    applyingAssetDelete?nullptr:job.publishedAsset.get(),sceneFilePath_);
                            else if (objectLibraryPlacement && transaction) {
                                placementPackages.emplace(*transaction);
                                output.result=library->execute(command,job.current,job.selection,job.publishedAsset.get(),{},
                                    &*placementPackages);
                            } else output.result=library->execute(command,job.current,job.selection,job.publishedAsset.get());
                        }
                        if (imageOption && !resetImageOption && SUCCEEDED(output.result.code)) {
                            auto candidate=output.result.scene?*output.result.scene:job.current;
                            const auto bindings=library->compileUserEditBindings(job.current);
                            std::set<ObjectId> targets;
                            if (!bindings || !resource_layers::imageField(*bindings,command,targets)) throw E_ACCESSDENIED;
                            auto metadata=json::parse(candidate.libraryMetadata);
                            const bool recorded=resource_layers::recordImageSelection(metadata,targets,command,resource_layers::studioHost);
                            if (recorded) candidate.libraryMetadata=metadata.dump();
                            if (output.result.scene) {
                                const auto source=batchImages.find(wide(command.at("value").get_ref<const std::string&>()));
                                if (source!=batchImages.end())
                                    fitSavedImageSelection(job.current,candidate,targets,source->second->originalWidth(),source->second->originalHeight());
                            }
                            if (output.result.scene || recorded) output.result.scene=std::move(candidate);
                        }
                    }
#if defined(WALLPAPER_HUD_STUDIO) && WALLPAPER_HUD_STUDIO
                    // Draft links already identify their editable original, even
                    // before Save adds them to the default resource index.
                    if (action=="asset.refreshResources" && SUCCEEDED(output.result.code) &&
                        !job.command.value("sourceOnly",false) && job.command.contains("projectRoot") && job.command.contains("assetId")) {
                        auto candidate=output.result.scene?*output.result.scene:job.current;
                        auto metadata=json::parse(candidate.libraryMetadata);
                        const auto selections=metadata.value("resourceLayerSelections",json::object());
                        const auto assetId=job.command.at("assetId").get<std::string>();
                        const auto project=profile_detail::path(job.command.at("projectRoot").get<std::string>());
                        std::map<std::wstring,std::set<ObjectId>> originals;
                        const auto collectOriginal=[&](ObjectId objectId,const json& choice) {
                            if (choice.value("layer",std::string{})!="default-draft" || choice.value("state",std::string{})!="selected" ||
                                !choice.contains("sourceImage")) return;
                            const auto& source=choice.at("sourceImage");
                            if (!source.contains("assetResourceSource") || !source.contains("managedFile")) return;
                            const auto object=std::find_if(candidate.objects.begin(),candidate.objects.end(),[&](const auto& value){return value.id==objectId;});
                            if (object==candidate.objects.end() || !object->basic.image ||
                                _wcsicmp(std::filesystem::path(object->basic.image->path).filename().c_str(),
                                    profile_detail::path(source.at("managedFile").get<std::string>()).c_str())) return;
                            const auto original=resource_layers::child(project/L"@AssetResources",source.at("assetResourceSource").get<std::string>());
                            originals[original.wstring()].insert(objectId);
                        };
                        for (const auto& instance:metadata.at("instances")) {
                            if (instance.at("assetId")!=assetId || !selections.contains("instances") ||
                                !selections.at("instances").contains(instance.at("id").get<std::string>())) continue;
                            const auto& choices=selections.at("instances").at(instance.at("id").get<std::string>()).at("objects");
                            for (const auto& mapping:instance.at("elements").items())
                                if (choices.contains(mapping.key()) && choices.at(mapping.key()).contains("image"))
                                    collectOriginal(stateUnsigned(mapping.value()),choices.at(mapping.key()).at("image"));
                        }
                        if (selections.contains("authoredObjects")) for (const auto& entry:selections.at("authoredObjects").items())
                            if (entry.value().at("assetId")==assetId)
                                collectOriginal(stateUnsigned(json(entry.key())),entry.value().at("image"));
                        bool changed=false;std::size_t refreshed=0;
                        for (const auto& [file,targets]:originals) {
                            const auto original=assetResourceImagePath(project,file);
                            auto provenance=resource_layers::captureImageOriginal(root_,original,jobStop);
                            resource_layers::recordProjectImageSource(provenance,project,original);
                            const auto image=imageCache.load(resource_layers::preparationImagePath(root_,provenance).wstring(),jobStop);
                            if (canceled()) throw HRESULT_FROM_WIN32(ERROR_CANCELLED);
                            const auto& managed=image->storagePath;
                            if (managed.empty() || !managedImageKey(root_/L"images",managed)) throw E_INVALIDARG;
                            provenance["managedFile"]=profile_detail::utf8(std::filesystem::path(managed).filename().wstring());
                            for (auto& object:candidate.objects) if (targets.contains(object.id) && object.basic.image && object.basic.image->path!=managed) {
                                const auto visual=imageVisualFor(candidate.imageVisuals,object.basic.image->path);
                                const auto key=imageVisualIdentity(managed);
                                const auto existing=candidate.imageVisuals.find(key);
                                if (existing!=candidate.imageVisuals.end() && existing->second!=visual) throw E_INVALIDARG;
                                if (!visual.isDefault()) candidate.imageVisuals.insert_or_assign(key,visual);
                                object.basic.image->path=managed;changed=true;
                            }
                            const json sourceCommand={{"value",profile_detail::utf8(managed)},{"sourceImage",std::move(provenance)}};
                            changed=resource_layers::recordImageSelection(metadata,targets,sourceCommand,true) || changed;
                            batchImages.insert_or_assign(managed,image);refreshed+=targets.size();
                        }
                        if (changed) {
                            candidate.libraryMetadata=metadata.dump();pruneImageVisuals(candidate);
                            output.result.scene=std::move(candidate);
                        }
                        if (refreshed) output.result.diagnostics.push_back({{"kind","asset-image-drafts-refreshed"},{"objects",refreshed},{"changed",changed}});
                    }
#endif
                    if (FAILED(output.result.code)) throw output.result.code;
                } else throw E_FAIL;
                if (canceled()) throw HRESULT_FROM_WIN32(ERROR_CANCELLED);
                if (output.result.scene) {
                    if (missingAssetDeleteScene) throw E_UNEXPECTED;
                    assetUpdateStage="scene-prepare";
                    auto& candidate=*output.result.scene;
                    if (library && (action=="app.recover" || action.starts_with("scene."))) {
                        library->normalizeAssetInstances(candidate,output.result);
                        if (FAILED(output.result.code)) throw output.result.code;
                    }
                    if (const auto code=finalizePointerPolicy(job.current,candidate);FAILED(code)) throw code;
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
                    if (action.rfind("scene.",0)==0 || action.rfind("asset.script.",0)==0) {
                        auto sourceScript=job.command.value("scriptId",std::string{});
                        if (sourceScript.empty() && job.command.contains("objectId"))
                            sourceScript=asset_script::objectOwner(asset_script::readWorkspace(job.current),stateUnsigned(job.command.at("objectId")));
                        asset_script::reconcileWorkspace(candidate,&job.current,sourceScript);
                    }
#endif
                    const auto disk=loadProbeState(sceneFilePath_);
                    if (FAILED(disk.code) && action!="app.recover") throw disk.code;
                    if ((applyingAssetUpdate || applyingAssetDelete) && (!disk.found || disk.state.sceneId!=job.current.sceneId ||
                        disk.state.generation!=job.current.generation)) {
                        if (applyingAssetDelete) output.result.errorCode="ASSET_PERMANENT_DELETE_PLAN_CHANGED";
                        throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
                    }
                    if (action=="preset.apply" && disk.found && disk.state.sceneId!=job.current.sceneId)
                        throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
                    if (SUCCEEDED(disk.code) && disk.found && disk.state.sceneId==job.current.sceneId && disk.state.generation>job.current.generation) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
                    if (job.current.generation==UINT64_MAX) throw HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);
                    const bool presetReplacement=action=="preset.apply" || action=="preset.openForEditing" || action=="studio.openBlankScene" ||
                        action=="app.applyBundledPreset";
                    if (presetReplacement || action=="asset.openForEditing") {
                        const auto opening=prepareSceneOpening(candidate);
                        if (opening.changed()) output.result.diagnostics.push_back({{"kind","scene-opening-cleanup"},
                            {"emptyObjectsRemoved",opening.removed},{"subsceneLabelsRenamed",opening.renamed}});
                    }
                    if (action=="preset.apply" && candidate.sceneId.empty()) throw E_INVALIDARG;
                    if (action=="studio.openBlankScene" &&
                        (candidate.sceneId.empty() || candidate.sceneId==job.current.sceneId))
                        throw E_INVALIDARG;
                    if (!presetReplacement || candidate.sceneId.empty())
                        candidate.sceneId=job.current.sceneId.empty()?profile_detail::token():job.current.sceneId;
                    candidate.generation=job.current.generation+1;
                    candidate.nextObjectId=std::max(candidate.nextObjectId,job.current.nextObjectId);
                    std::vector<std::wstring> candidateRoots;
                    try { candidateRoots=sceneResourcePaths(candidate); }
                    catch (const json::exception&) {
                        output.result.message=L"장면의 리소스 참조를 읽을 수 없어 기존 장면을 유지했습니다.";
                        throw E_INVALIDARG;
                    }
                    durableSceneResources.emplace(ResourceLifetimeSystem::instance().prepareDomain(
                        root_,"scene",std::move(candidateRoots),candidate.generation,true));
                    if (action=="app.recover" && std::filesystem::exists(profile_detail::ioPath(sceneFilePath_))) {
                        const auto archive=root_/L"library"/L"recovery-scenes"/(wide(profile_detail::token())+L".bin");
                        const auto preserved=profileWritePath(archive,true);
                        std::filesystem::create_directories(profile_detail::ioPath(preserved.parent_path()));
                        if (!CopyFileW(profile_detail::ioPath(sceneFilePath_).c_str(),profile_detail::ioPath(preserved).c_str(),TRUE)) throw HRESULT_FROM_WIN32(GetLastError());
                        auto originals=readRecoverySceneResources(root_,jobStop,preserved);
                        durableRecoverySceneResources.emplace(ResourceLifetimeSystem::instance().prepareDomain(
                            root_,recoverySceneResourceDomain,std::move(originals.paths),0,originals.readable));
                        output.result.diagnostics.push_back({{"code","original_scene_preserved"},{"path",profile_detail::utf8(archive.wstring())}});
                    }
                    transaction->generations(candidate.sceneId,job.current.generation,candidate.generation);
                    output.images=job.images;
                    for (auto& [path,image]:batchImages) output.images.insert_or_assign(path,std::move(image));
                    if (library) output.resourceRoots=library->resourceRoots(job.current);
                    bool exactAuthoring=false;
#if defined(WALLPAPER_HUD_STUDIO) && WALLPAPER_HUD_STUDIO
                    exactAuthoring=(window_ && studioPanelProjectionEnabled_.load()) || !asset_script::readWorkspace(candidate).is_null();
#endif
                    std::map<std::wstring,SceneImageUses> imageUses;
                    for (const auto& object:candidate.objects) if (object.basic.image && !object.basic.image->path.empty())
                        imageUses[object.basic.image->path].add(*object.basic.image,exactAuthoring);
                    for (const auto& definition:candidate.particleDefinitions) if (!definition.config.imagePath.empty())
                        imageUses[definition.config.imagePath].exact=true;
                    for (const auto& [path,uses]:imageUses) {
                        const auto intent=uses.intent();
                        const auto available=output.images.find(path);
                        if (available==output.images.end() || (available->second &&
                            !sceneImagePrepared(*available->second,intent))) {
                            const auto actual=profileReadPath(path);
                            if (std::filesystem::path(path).extension()==L".whasset") {
                                auto decoded=std::const_pointer_cast<DecodedImage>(readImageAsset(actual,jobStop,0,intent));
                                if (!profile_detail::same(profile_detail::normalized(actual),profile_detail::normalized(path))) {
                                    // A stage lease cannot forbid the coordinator's publication rename.
                                    // Candidate/result roots retain the bytes until the final file is leased.
                                    decoded->storageLease.reset(); decoded->storagePath=path;
                                    stagedImages.push_back(decoded);
                                }
                                output.images[path]=std::move(decoded);
                            } else output.images[path]=imageCache.load(actual.wstring(),jobStop,nullptr,intent);
                        }
                        if (canceled()) throw HRESULT_FROM_WIN32(ERROR_CANCELLED);
                    }
                    if (window_) for (const auto& object:candidate.objects) {
                        if (!object.basic.text || object.basic.text->font.path.empty()) continue;
                        const auto logical=profile_detail::normalized(object.basic.text->font.path);
                        if (profile_detail::same(profile_detail::normalized(profileReadPath(logical)),logical)) continue;
                        // The worker owns staged paths. The UI receives the
                        // prepared layout with verified font bytes in memory.
                        std::shared_ptr<const PreparedText> preparedText;
                        std::wstring error;
                        const auto code=prepareText(*object.basic.text,preparedText,error);
                        if (FAILED(code)) { output.result.message=std::move(error); throw code; }
                        output.preparedTexts.emplace(object.id,std::move(preparedText));
                        if (canceled()) throw HRESULT_FROM_WIN32(ERROR_CANCELLED);
                    }
                    for (const auto& definition:candidate.particleDefinitions) {
                        const auto& path=definition.config.imagePath;
                        if (!path.empty()) {
                            const auto image=output.images.at(path);
                            if (!image || image->animated() || !image->atlas.empty() || !image->width || !image->height ||
                                image->width>512 || image->height>512 || image->decodedBytes()>16ull*1024*1024) throw E_INVALIDARG;
                        }
                    }
                    for (const auto& object:candidate.objects) if (object.basic.image && object.basic.image->nineSlice.enabled &&
                        !object.basic.image->path.empty()) {
                        const auto found=output.images.find(object.basic.image->path);
                        if (found==output.images.end() || !found->second) throw E_INVALIDARG;
                        if (!found->second->atlas.empty()) {
                            // Preserve pre-existing v46 GIF settings without admitting a new
                            // enabled GIF object or an image replacement into that state.
                            const auto previous=std::find_if(job.current.objects.begin(),job.current.objects.end(),
                                [&](const SavedObject& value){return value.id==object.id;});
                            if (previous==job.current.objects.end() || !previous->basic.image ||
                                !previous->basic.image->nineSlice.enabled || previous->basic.image->path!=object.basic.image->path)
                                throw E_INVALIDARG;
                        } else if (!validImageNineSlice(object.basic.image->nineSlice,found->second->width,found->second->height))
                            throw E_INVALIDARG;
                    }
                    std::set<const DecodedImage*> uniqueImages; std::uint64_t decodedBytes{};
                    for (const auto& [_,image]:output.images) if (image && uniqueImages.insert(image.get()).second) {
                        const auto bytes=image->decodedBytes();
                        if (bytes>1024ull*1024*1024-decodedBytes) throw HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_MEMORY);
                        decodedBytes+=bytes;
                    }
                    if (objectLibraryPlacement && library) {
                        output.preparedSceneSnapshot=SceneSnapshot::fromState(candidate);
                        preparedPlacementPack=activePackFor(candidate);
                        try {
                            output.userEditBindings=library->compileUserEditBindings(candidate,&*preparedPlacementPack,
                                placementPackages?&*placementPackages:nullptr);
                        } catch (...) {} // The display consumer requires verified edit authority before acknowledging.
                        placementPackages.reset();
                    }
                    assetUpdateStage="scene-save";
                    const bool migratingSlotPrefab=action=="asset.refreshResources" &&
                        std::ranges::any_of(output.result.diagnostics,[](const json& row) {
                            return row.value("kind",std::string{})=="asset-slot-prefab-migrated";
                        });
                    const auto saved=action=="studio.applyEditOrigins" || applyingAssetUpdate || applyingAssetDelete || migratingSlotPrefab?saveVerifiedProbeState(sceneFilePath_,candidate):
                        saveProbeState(sceneFilePath_,candidate);
                    if (FAILED(saved)) throw saved;
                    if (applyingAssetUpdate) stageAssetUpdateReceipt(root_,*assetUpdateIdentity,candidate.generation);
                }
                const auto recoverySource=action=="app.recover"?job.command.value("source",std::string{}):std::string{};
                recoveredEnvironment=recoverySource=="environment";
                if (action=="settings.edit" || recoveredEnvironment)
                    if constexpr (developmentLoggingAvailable)
                        durableDebugLogging=settings.value("debugLogging",defaultDebugLogging());
                // Rebuild a recovered catalog from the journal's staged view.
                // Swap it into the worker only after the journal commits.
                if (action=="library.recoverCatalog" || recoverySource=="catalog")
                    recoveredCatalog=reopenLibrary();
                if (!environmentReceipt) {
                    const auto* durableLibrary=recoveredCatalog?recoveredCatalog.get():library.get();
                    std::vector<std::wstring> libraryRoots;
                    bool libraryRootsReadable=false;
                    if (durableLibrary) try {
                        libraryRoots=durableLibrary->pinnedImages();
                        libraryRootsReadable=durableLibrary->catalogWritable();
                    } catch (...) { libraryRoots.clear(); }
                    if (objectLibraryCatalogMutation && durableLibrary && durableLibrary->catalogWritable() && !recovery.readOnly) {
                        output.model={{"objectLibrary",durableLibrary->objectLibraryModel()},
                            {"resourcePinsAvailable",libraryRootsReadable}};
                        output.pins=libraryRoots;
                        output.objectLibraryCatalogOnly=true;
                    }
                    durableLibraryResources.emplace(ResourceLifetimeSystem::instance().prepareDomain(
                        root_,"library",std::move(libraryRoots),0,libraryRootsReadable));
                }
                if (!stagedImages.empty()) {
                    finalResourceLeaseWarning={{"code","final_resource_lease_unavailable"}};
                    auto& diagnostics=output.result.diagnostics.get_ref<json::array_t&>();
                    diagnostics.reserve(diagnostics.size()+1);
                }
                if (applyingAssetUpdate && !output.result.scene && !job.command.contains("expectedInstalledHash")) {
                    // Archive validation can stage an install even when the plan has no targets.
                    transaction->rollback(); transaction.reset();
                    library=reopenLibrary();
                    assetUpdateWithoutScene=true;
                    output.durable=true;
                    output.phase="durable";
                } else {
                    if (applyingAssetUpdate && !output.result.scene) {
                        // An explicit development source replacement also updates inactive assets.
                        stageAssetUpdateReceipt(root_,*assetUpdateIdentity,job.current.generation,
                            job.command.at("expectedInstalledHash").get_ref<const std::string&>(),library.get());
                        output.committedRevision=job.current.generation;
                    }
                    assetUpdateStage="journal-prepare";
                    transaction->prepare();
                    if (output.result.scene) {
                        assetUpdateStage="display";
                        auto prepared=output; prepared.phase="prepared"; prepared.terminal=false; prepared.durable=false;
                        { std::lock_guard lock(mutex_); waitingRequest_=output.requestId; operations_[output.requestId]["phase"]="prepared"; }
                        // Native display acknowledgements use the candidate and its
                        // prepared resources. Publish the full model after the commit.
                        if (window_ || objectLibraryPlacement) publish(std::move(prepared));
                        else send(std::move(prepared),&job.current);
                        HRESULT accepted=HRESULT_FROM_WIN32(ERROR_CANCELLED);
                        {
                            std::unique_lock lock(mutex_);
                            wake_.wait(lock,stop,[&]{return acknowledgements_.contains(output.requestId) || canceled_.contains(output.requestId);});
                            const auto found=acknowledgements_.find(output.requestId);
                            if (found!=acknowledgements_.end()) { accepted=found->second; acknowledgements_.erase(found); activated=SUCCEEDED(accepted); }
                            waitingRequest_.clear();
                        }
                        if (FAILED(accepted)) throw accepted;
                    }
                    // The accepted scene has requested retirement of deleted
                    // playback owners. Their decoder can still hold a read lease.
                    if (applyingAssetDelete) try {
                        retiredAssetPaths=transaction->retiringPaths();
                        waitForRetiringAssetMedia(root_,retiredAssetPaths);
                    }
                    catch (HRESULT code) {
                        if (code==HRESULT_FROM_WIN32(ERROR_SHARING_VIOLATION)) {
                            output.result.errorCode="ASSET_PERMANENT_DELETE_RESOURCE_IN_USE";
                            output.result.message=L"아직 액세스 중인 에셋 파일이 있어 삭제하지 못했습니다.";
                        }
                        throw;
                    }
                    {
                        std::lock_guard lock(mutex_);
                        if (stop.stop_requested() || canceled_.contains(output.requestId)) throw HRESULT_FROM_WIN32(ERROR_CANCELLED);
                        operations_[output.requestId]["phase"]="committing";
                    }
                    assetUpdateStage="commit";
                    transaction->commit();
                }
            }
        } catch (HRESULT hr) { output.result.code=hr; if (output.result.message.empty()) output.result.message=hr==HRESULT_FROM_WIN32(ERROR_CANCELLED)?L"작업을 취소했습니다.":L"작업을 저장하지 못했습니다. 기존 자료를 유지합니다."; }
          catch (const std::wstring& message) { output.result.code=E_FAIL; output.result.message=message; }
          catch (const std::exception& error) { output.result.code=E_FAIL; try { output.result.message=wide(error.what()); } catch (...) {} }
          catch (...) { output.result.code=E_FAIL; output.result.message=L"라이브러리 작업을 완료하지 못했습니다."; }
        if (transaction && transaction->committed()) {
            output.durable=true;
            output.phase.swap(durablePhase);
            if (action=="preset.changeThumbnail" || action=="preset.delete")
                presetThumbnails.erase(job.command.at("id").get_ref<const std::string&>());
            else if (action=="preset.importSource" || action=="preset.installPublished")
                std::erase_if(presetThumbnails,[](const auto& preview) { return preview.second.empty(); });
            if (deletedGalleryLayout) {
                std::lock_guard lock(mutex_);
                auto& layout=galleryLayouts_.at(job.command.at("assetId").get_ref<const std::string&>());
                layout={std::move(deletedGalleryLayout)};
            }
            if (output.result.scene) output.committedRevision=output.result.scene->generation;
            if (output.result.scene) previouslyMissingScene=false;
            if (!retiredAssetPaths.empty()) try {
                std::erase_if(previews,[&](const auto& entry) {
                    const auto path=profile_detail::normalized(profile_detail::path(entry.first));
                    return std::ranges::any_of(retiredAssetPaths,[&](const auto& retired) {
                        return profile_detail::within(retired,path);
                    });
                });
            } catch (...) {} // Preview cleanup is best-effort after durable commit.
            // The journal still owns the profile lock. Collectors can only
            // observe the new durable roots once all affected domains are published.
            if (durableSceneResources) std::move(*durableSceneResources).publish();
            if (durableLibraryResources) std::move(*durableLibraryResources).publish();
            if (durableRecoverySceneResources) std::move(*durableRecoverySceneResources).publish();
            if (recoveredCatalog) library.swap(recoveredCatalog);
            if (recoveredEnvironment) { settingsWritable=true; environmentError.clear(); }
            if constexpr (developmentLoggingAvailable) {
                if (durableDebugLogging) LoggingSystem::instance().setDebugLogging(*durableDebugLogging);
            }
            if (!resetCompletionMessage.empty()) output.result.message.swap(resetCompletionMessage);
            if (!reorderCompletionMessage.empty()) output.result.message.swap(reorderCompletionMessage);
            bool leaseUnavailable=false;
            for (const auto& image:stagedImages) {
                try { image->storageLease=leaseImageAsset(image->storagePath); }
                catch (...) { leaseUnavailable=true; }
            }
            if (leaseUnavailable) output.result.diagnostics.push_back(std::move(finalResourceLeaseWarning));
        } else if (FAILED(output.result.code)) {
            if (isPublishedPackageInstallAction(action) && output.result.diagnostics.is_array()) {
                auto& diagnostics=output.result.diagnostics.get_ref<json::array_t&>();
                std::erase_if(diagnostics,[](const json& row) {
                    if (!row.is_object()) return false;
                    const auto kind=row.value("kind",std::string{});
                    return kind=="published-asset-install" || kind=="published-preset-install";
                });
            }
            if (output.objectLibraryCatalogOnly) {
                output.objectLibraryCatalogOnly=false;
                output.model.clear();
                output.pins.clear();
            }
            output.preparedSceneSnapshot.reset();
            output.userEditBindings.reset();
            preparedPlacementPack.reset();
#if defined(WALLPAPER_HUD_STUDIO) && WALLPAPER_HUD_STUDIO
            if (job.command.at("action")=="studio.applyEditOrigins") {
                for (auto& diagnostic:output.result.diagnostics)
                    if (diagnostic.is_object() && diagnostic.value("kind",std::string{})=="edit-origin-migration")
                        diagnostic["applied"]=false;
            }
#endif
            if (transaction) {
                try { transaction->rollback(); }
                catch (...) { recovery.code=E_FAIL; recovery.readOnly=true; recovery.diagnostics.push_back("rollback_requires_recovery"); }
            }
            settings=oldSettings; navigation=oldNavigation; settingsWritable=oldSettingsWritable;
            debugLoggingExplicit=oldDebugLoggingExplicit; environmentError=oldEnvironmentError;
            transaction.reset();
            if (!planningAssetUpdate && !planningAssetDelete) try { library=reopenLibrary(); } catch (...) { library.reset(); }
            if (activated) { output.result.scene=std::move(job.current); output.images=std::move(job.images); output.rollback=true; output.phase="rolled_back"; }
            else { output.result.scene.reset(); output.images.clear(); output.phase="terminal"; }
            if (applyingAssetUpdate) {
                if (output.result.code==HRESULT_FROM_WIN32(ERROR_CANCELLED))
                    output.result.message=L"에셋 업데이트를 취소했습니다.";
                else if (output.result.code==HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH) &&
                    (assetUpdateStage=="validation" || assetUpdateStage=="scene-prepare"))
                    output.result.message=L"장면이 변경되었습니다. 새 에셋 업데이트 계획을 확인하세요.";
                else if (assetUpdateStage=="display")
                    output.result.message=L"새 에셋 장면을 표시할 수 없어 업데이트를 완료하지 못했습니다.";
                else if (assetUpdateStage=="scene-prepare")
                    output.result.message=L"새 에셋 장면과 리소스를 준비하지 못했습니다.";
                else if (assetUpdateStage=="scene-save" || assetUpdateStage=="journal-prepare" || assetUpdateStage=="commit")
                    output.result.message=L"에셋 업데이트를 저장하지 못했습니다.";
                if (recovery.readOnly)
                    output.result.message=L"에셋 업데이트를 완료하지 못했습니다. 이전 저장 자료의 복구가 필요합니다.";
                if (assetUpdateIdentity) output.result.diagnostics.push_back({{"kind","asset-update-all-failure"},
                    {"id",assetUpdateIdentity->at("id")},{"targetPin",assetUpdateIdentity->at("targetPin")},
                    {"sceneId",assetUpdateIdentity->at("sceneId")},{"expectedGeneration",assetUpdateIdentity->at("expectedGeneration")},
                    {"stage",assetUpdateStage},{"hresult",static_cast<std::int32_t>(output.result.code)},
                    {"message",profile_detail::utf8(output.result.message)}});
            }
            output.result.status=(output.result.errorCode=="PRESET_CONFIRM_REQUIRED" || output.result.errorCode=="WORKSPACE_DECISION_REQUIRED" ||
                output.result.errorCode=="PRESET_ASSET_CHANGES_CONFIRM_REQUIRED")?"confirmation_required":
                output.result.code==HRESULT_FROM_WIN32(ERROR_CANCELLED)?"canceled":
                output.result.code==HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH)?"stale":recovery.readOnly?"recovery_required":
                output.result.status=="completed"?"failed":output.result.status;
        }
        // A terminal result owns all candidate/rollback leases until consume().
        transaction.reset();
        // The download is only needed by installation. Delivery owns its durable receipt.
        job.publishedAsset.reset();
        profileProgressSink={};
#if defined(HUD_BUILTIN_ASSET_EMBEDDED) && HUD_BUILTIN_ASSET_EMBEDDED
        if (output.durable && library && (action=="library.recoverCatalog" ||
            (action=="app.recover" && job.command.value("source",std::string{})=="catalog"))) try {
            const auto mutex=profileMutex(root_);
            std::lock_guard lock(*mutex);
            initializeEmbeddedBuiltinAsset(*library);
            ResourceLifetimeSystem::instance().prepareDomain(root_,"library",library->pinnedImages(),0,
                library->catalogWritable()).publish();
        } catch (...) {
            HUD_LOG_EVENT(LogLevel::Warn,"asset-resource","builtin_catalog_recovery_failed",{});
        }
#endif
        job.stagedPreset.reset();
        output.preparedTexts.clear();
        output.terminal=true;
        { std::lock_guard lock(mutex_); working_=false; }
        if (environmentReceipt && output.durable && SUCCEEDED(output.result.code)) {
            // Navigation and preference changes own environment values only.
            output.environmentOnly=true;
            output.settings=settings; output.navigation=navigation;
            publish(std::move(output));
        } else if (planningAssetUpdate || planningAssetDelete || assetUpdateWithoutScene) {
            // A plan, replay or empty update must not recompile scene bindings outside a
            // transaction, since resolving bindings may materialize resources.
            if (recovery.readOnly)
                output.model={{"writable",false},{"recovery",{{"required",true},
                    {"hresult",static_cast<std::int32_t>(recovery.code)},{"diagnostics",recovery.diagnostics}}}};
            publish(std::move(output));
        } else if (output.objectLibraryCatalogOnly) publish(std::move(output));
        else send(std::move(output),objectLibraryCatalogMutation || job.current.sceneId.empty()?nullptr:&job.current,
            preparedPlacementPack?&*preparedPlacementPack:nullptr);
        { std::lock_guard lock(mutex_); activeResourcePaths_.clear(); activeResourcesReadable_=true; refreshInflightResourcesLocked(); }
        wake_.notify_all();
    }
    library.reset(); if (SUCCEEDED(com)) CoUninitialize();
    { std::lock_guard lock(mutex_); stopped_=true; working_=false; waitingRequest_.clear(); }
    wake_.notify_all(); if (window_) PostMessageW(window_,ready_,0,0);
}
}
