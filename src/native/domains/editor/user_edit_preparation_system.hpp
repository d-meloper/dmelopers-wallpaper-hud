#pragma once

#include "native/image.hpp"
#include "native/object_editor_gallery_upload.hpp"
#include "native/domains/persistence/probe_state.hpp"
#include "native/profile_transaction.hpp"
#include "native/resource_layer_storage.hpp"
#include "native/domains/rendering/text_scene.hpp"
#include "third_party/nlohmann/json.hpp"
#include <objbase.h>
#include <algorithm>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <thread>
#include <tuple>
#include <utility>

namespace hud {
// Preparation never owns accepted state. It returns resources tagged with the
// original input stream so SceneEditSystem can reject an obsolete completion.
class UserEditPreparationSystem {
public:
    using Json=nlohmann::json;
    using Images=std::map<std::wstring,std::shared_ptr<const DecodedImage>>;
    using GalleryCurrentEntry=std::function<std::optional<std::string>(const object_editor_gallery::Catalog&,
        const std::filesystem::path&,std::stop_token)>;
    struct ProjectImageSource {
        std::string assetId;
        std::filesystem::path original;
        std::optional<object_editor_gallery::Entry> galleryEntry;
        std::shared_ptr<const asset_gallery::Defaults> galleryDefaults;
        bool slotOnly{};
        std::map<ObjectId,std::optional<ImageNineSlice>> previousGallerySlices;

        const ImageNineSlice* imageDefault() const {
            return galleryEntry && galleryEntry->nineSlice?&*galleryEntry->nineSlice:nullptr;
        }

        void applyImageDefault(SavedObject& object,const SavedImage* previous) const {
            const auto found=previousGallerySlices.find(object.id);
            const auto* prior=found!=previousGallerySlices.end()?(found->second?&*found->second:nullptr):
                previous && galleryDefaults?galleryDefaults->nineSliceForImage(previous->path):nullptr;
            asset_gallery::applyNineSliceDefault(object,imageDefault(),prior,previous);
        }
    };
    struct Result {
        Json command;
        HRESULT code{S_OK};
        Images images;
        std::vector<SceneObject> textObjects;
        std::wstring message;
        std::optional<ProjectImageSource> projectImageSource;
        std::optional<object_editor_gallery::Catalog> galleryCatalog;
        std::optional<std::string> galleryCurrentEntry;
        object_editor_gallery::Thumbnail galleryThumbnail;
        std::wstring failedManagedImage;
        bool galleryFileImport{};
        Json galleryImportResults;
    };
    UserEditPreparationSystem(std::filesystem::path root,std::function<void()> notify)
        : root_(std::move(root)),notify_(std::move(notify)),worker_([this](std::stop_token stop){run(stop);}) {}
    ~UserEditPreparationSystem() { stop(); }
    bool submit(Json command,bool image,std::vector<SavedObject> textObjects={},
        std::optional<ProjectImageSource> source={},ImageDecodeIntent intent=ImageDecodeIntent::Exact) {
        auto job=Job{std::move(command),image,std::move(textObjects),{},std::move(source)};
        job.imageIntent=intent;
        return submit(std::move(job));
    }
    bool submitManagedImages(Json command,std::vector<std::wstring> paths,
        std::map<std::wstring,ImageDecodeIntent> intents={},bool verifyRetainedImages=false) {
        if (paths.empty() || paths.size()>stateLimits::objects) return false;
        auto job=Job{std::move(command),false,{},std::move(paths),{}};
        job.managedIntents=std::move(intents);
        job.verifyRetainedImages=verifyRetainedImages;
        return submit(std::move(job));
    }
    bool submitGalleryFiles(Json command,std::vector<std::filesystem::path> files) {
        if (files.empty() || files.size()>gallery_profile::limit) return false;
        std::vector<object_editor_gallery::ImportFile> inputs;
        inputs.reserve(files.size());
        for (std::size_t index=0;index<files.size();++index) inputs.push_back({std::move(files[index]),index});
        return submit(Job{std::move(command),false,{},{},{},std::move(inputs)});
    }
    bool receiveGalleryUpload(Json command) {
        std::optional<std::vector<object_editor_gallery::ImportFile>> completed;
        {
            std::lock_guard lock(mutex_);
            if (stopping_) throw HRESULT_FROM_WIN32(ERROR_CANCELLED);
            completed=galleryUpload_.receive(command);
        }
        if (!completed) return false;
        command["instanceId"]="@object-editor";
        command["controlId"]="@gallery-file-import:"+command.at("batchId").get<std::string>();
        if (!submit(Job{std::move(command),false,{},{},{},std::move(*completed)})) throw HRESULT_FROM_WIN32(ERROR_BUSY);
        return true;
    }
    bool submitGallery(Json command,std::shared_ptr<const asset_gallery::Defaults> defaults,
        std::optional<object_editor_gallery::Entry> entry={},GalleryCurrentEntry currentEntry={},Json legacyFavorites={},
        bool slotOnly=false) {
        std::lock_guard lock(mutex_);
        if (stopping_ || galleryJob_ || galleryResult_ ||
            (runningGallery_!=GalleryWork::None && (!galleryStop_.stop_requested() || retryGalleryThumbnail_))) return false;
        galleryJob_.emplace(GalleryJob{std::move(command),std::move(defaults),std::move(entry),std::move(currentEntry),
            std::move(legacyFavorites),slotOnly});
        wake_.notify_one();
        return true;
    }
    void cancelGallery() {
        std::lock_guard lock(mutex_);
        cancelGalleryLocked();
    }
private:
    enum class GalleryWork { None, Catalog, Thumbnail };
    struct Job {
        Json command;
        bool image{};
        std::vector<SavedObject> textObjects;
        std::vector<std::wstring> managedPaths;
        std::optional<ProjectImageSource> projectImageSource;
        std::vector<object_editor_gallery::ImportFile> galleryFiles;
        ImageDecodeIntent imageIntent{ImageDecodeIntent::Exact};
        std::map<std::wstring,ImageDecodeIntent> managedIntents;
        bool verifyRetainedImages{};
    };
    struct GalleryJob {
        Json command;
        std::shared_ptr<const asset_gallery::Defaults> defaults;
        std::optional<object_editor_gallery::Entry> entry;
        GalleryCurrentEntry currentEntry;
        Json legacyFavorites;
        bool slotOnly{};
    };
    bool submit(Job job) {
        try {
            const auto key=commandKey(job.command);
            std::lock_guard lock(mutex_);
            if (stopping_) return false;
            const bool alreadyOwned=pending_.contains(key) || results_.contains(key) || (running_ && *running_==key);
            if (!alreadyOwned && pending_.size()+results_.size()+(running_?1:0)>=capacity) return false;
            if (running_ && *running_==key) runningStop_.request_stop();
            if (!pending_.contains(key)) pendingOrder_.push_back(key);
            pending_.insert_or_assign(key,std::move(job));
            // A newer input makes any already prepared result for this field
            // obsolete; retaining every completed keystroke is unnecessary.
            if (results_.erase(key)) std::erase(resultOrder_,key);
            if (runningGallery_==GalleryWork::Thumbnail && !galleryStop_.stop_requested()) {
                retryGalleryThumbnail_=true;
                galleryStop_.request_stop();
            }
            wake_.notify_one();
            return true;
        } catch (...) { return false; }
    }
public:
    std::optional<Result> take() {
        std::lock_guard lock(mutex_);
        if (resultOrder_.empty()) return std::exchange(galleryResult_,std::nullopt);
        const auto key=std::move(resultOrder_.front()); resultOrder_.pop_front();
        auto found=results_.find(key);
        auto result=std::move(found->second); results_.erase(found);
        return result;
    }
    bool idle() const {
        std::lock_guard lock(mutex_);
        return !running_ && pending_.empty() && results_.empty() &&
            !galleryJob_ && runningGallery_==GalleryWork::None && !galleryResult_;
    }
    void cancelAll(bool preserveGallery=false) {
        std::lock_guard lock(mutex_);
        runningStop_.request_stop();
        pending_.clear();pendingOrder_.clear();results_.clear();resultOrder_.clear();
        if (!preserveGallery) cancelGalleryLocked();
    }
    void stop() {
        {
            std::lock_guard lock(mutex_);
            if (stopping_) return;
            stopping_=true; runningStop_.request_stop();
            pending_.clear(); pendingOrder_.clear(); results_.clear(); resultOrder_.clear();
            cancelGalleryLocked();
        }
        worker_.request_stop(); wake_.notify_all();
        if (worker_.joinable()) worker_.join();
    }
private:
    void cancelGalleryLocked() {
        galleryUpload_.reset();
        retryGalleryThumbnail_=false;
        galleryStop_.request_stop();
        galleryJob_.reset();
        galleryResult_.reset();
    }
    Result prepareGallery(GalleryJob job,std::stop_token stop,HRESULT com,
        Microsoft::WRL::ComPtr<IWICImagingFactory>& factory) {
        Result result;
        result.command=std::move(job.command);
        try {
            if (FAILED(com)) throw com;
            if (job.entry) {
                result.galleryThumbnail=object_editor_gallery::thumbnail(*job.entry,stop,factory);
                if (result.galleryThumbnail.source.empty()) result.code=E_FAIL;
            } else {
                result.galleryCatalog=object_editor_gallery::scan(std::move(job.defaults),root_,job.legacyFavorites,stop,job.slotOnly);
                if (job.currentEntry && !stop.stop_requested()) {
                    try { result.galleryCurrentEntry=job.currentEntry(*result.galleryCatalog,root_,stop); }
                    catch (...) { /* The catalog remains usable if the source link cannot be resolved. */ }
                }
            }
        } catch (HRESULT code) { result.code=code; }
          catch (...) { result.code=E_FAIL; }
        return result;
    }
    using Key=std::tuple<std::string,std::string,std::string>;
    static constexpr std::size_t capacity=64;
    static Key commandKey(const Json& command) {
        Key key{command.at("clientId").get<std::string>(),command.at("instanceId").get<std::string>(),
            command.at("controlId").get<std::string>()};
        for (const auto* value:{&std::get<0>(key),&std::get<1>(key),&std::get<2>(key)})
            if (value->empty() || value->size()>256) throw E_INVALIDARG;
        return key;
    }
    void importGalleryFiles(const std::vector<object_editor_gallery::ImportFile>& files,Json& results,
        ImageCache& cache,std::stop_token stop) {
        struct Prepared {
            custom_resources::Input input;
            std::shared_ptr<void> lease;
            std::vector<std::size_t> resultIndices;
        };
        std::vector<Prepared> prepared;
        std::map<std::string,std::size_t> preparedKeys;
        results=Json::array();
        for (const auto& file:files) {
            object_editor_gallery::checkStop(stop);
            const auto name=profile_detail::utf8(file.path.filename().wstring());
            const auto reportIndex=results.size();
            results.push_back({{"index",file.index},{"name",name},{"status","failed"},{"reason","unreadable"}});
            auto& receipt=results.back();
            try {
                if (!file.path.is_absolute() || file.path.native().find(L'\0')!=std::wstring::npos ||
                    !custom_resources::validName(name)) {
                    receipt["reason"]="invalid-name";
                    continue;
                }
                if (!object_editor_gallery::imageExtension(file.path)) {
                    receipt["reason"]="unsupported-format";
                    continue;
                }
                std::error_code fileError;
                const auto bytes=std::filesystem::file_size(profile_detail::ioPath(file.path),fileError);
                if (fileError || !bytes) continue;
                if (bytes>maximumImageSourceBytes) {
                    receipt["reason"]="too-large";
                    continue;
                }
                const auto image=cache.load(file.path.wstring(),stop,nullptr,ImageDecodeIntent::SceneDisplay);
                if (!image || !image->storageLease) continue;
                const auto key=managedImageKey(root_/L"images",image->storagePath);
                if (!key) continue;
                if (const auto previous=preparedKeys.find(*key);previous!=preparedKeys.end())
                    prepared[previous->second].resultIndices.push_back(reportIndex);
                else {
                    auto input=custom_resources::importInput("image",image->storagePath,name,stop);
                    prepared.push_back({std::move(input),image->storageLease,{reportIndex}});
                    preparedKeys.emplace(*key,prepared.size()-1);
                }
                receipt["reason"]="save-failed";
            } catch (...) {
                object_editor_gallery::checkStop(stop);
            }
        }
        if (prepared.empty()) return;
        // Decoding fills the managed cache. Publish all accepted archive entries and layout changes together.
        ProfileTransaction transaction(root_,"gallery-image-import");
        transaction.cancellation([stop] { return stop.stop_requested(); });
        const auto existing=custom_resources::list(root_);
        std::set<std::string> registered;
        for (const auto& item:existing)
            if (item.type=="image") registered.insert(item.runtimeFile);
        auto remaining=custom_resources::limit-existing.size();
        std::vector<custom_resources::Input> inputs;
        for (const auto& file:prepared) {
            if (!registered.contains(file.input.runtimeFile)) {
                if (!remaining) {
                    for (const auto index:file.resultIndices) results[index]["reason"]="library-full";
                    continue;
                }
                --remaining;
            }
            inputs.push_back(file.input);
        }
        if (inputs.empty()) return;
        const auto bindings=custom_resources::merge(root_,inputs,stop);
        auto committed=results;
        for (const auto& file:prepared) {
            const auto binding=bindings.find(file.input.packagePath);
            if (binding==bindings.end()) continue;
            const auto& item=binding->second;
            const auto key=custom_resources::runtimeKey(item.type,item.runtimeFile,item.sha256);
            bool added=registered.insert(item.runtimeFile).second;
            for (const auto index:file.resultIndices) {
                auto& receipt=committed[index];
                receipt["status"]=added?"added":"duplicate";
                receipt["thumbnailKey"]=key;
                receipt.erase("reason");
                added=false;
            }
        }
        transaction.prepare();
        object_editor_gallery::checkStop(stop);
        transaction.commit();
        results.swap(committed);
    }
    void run(std::stop_token stop) {
        const auto com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
        try {
            ImageCache cache(root_/L"images");
            Microsoft::WRL::ComPtr<IWICImagingFactory> galleryFactory;
            while (!stop.stop_requested()) {
                Key key; Job job; std::stop_token jobStop;
                std::optional<GalleryJob> gallery;
                {
                    std::unique_lock lock(mutex_);
                    if (!wake_.wait(lock,stop,[&]{return stopping_ || !pendingOrder_.empty() || galleryJob_;}) || stopping_) break;
                    if (!pendingOrder_.empty()) {
                        key=std::move(pendingOrder_.front()); pendingOrder_.pop_front();
                        auto found=pending_.find(key); job=std::move(found->second); pending_.erase(found);
                        running_=key; runningStop_=std::stop_source{}; jobStop=runningStop_.get_token();
                    } else {
                        gallery=std::exchange(galleryJob_,std::nullopt);
                        runningGallery_=gallery->entry?GalleryWork::Thumbnail:GalleryWork::Catalog;
                        galleryStop_=std::stop_source{}; jobStop=galleryStop_.get_token();
                    }
                }
                if (gallery) {
                    {
                        // Keep idle() from observing a drained worker before local result ownership ends.
                        std::unique_lock lock(mutex_,std::defer_lock);
                        auto result=prepareGallery(std::move(*gallery),jobStop,com,galleryFactory);
                        gallery.reset();
                        lock.lock();
                        runningGallery_=GalleryWork::None;
                        const bool retry=std::exchange(retryGalleryThumbnail_,false);
                        if (stopping_) break;
                        if (!jobStop.stop_requested()) galleryResult_.emplace(std::move(result));
                        else if (retry) {
                            // A foreground edit paused this thumbnail, while the
                            // requesting gallery is still waiting for a reply.
                            if (FAILED(result.code)) result.code=HRESULT_FROM_WIN32(ERROR_RETRY);
                            galleryResult_.emplace(std::move(result));
                        }
                    }
                    // A canceled gallery request has no result, but close can be waiting for its worker to drain.
                    if (notify_) try { notify_(); } catch (...) {}
                    continue;
                }
                Result result; result.command=std::move(job.command);
                result.projectImageSource=std::move(job.projectImageSource);
                result.galleryFileImport=!job.galleryFiles.empty();
                try {
                    if (FAILED(com)) throw com;
                    if (jobStop.stop_requested()) throw HRESULT_FROM_WIN32(ERROR_CANCELLED);
                    if (result.galleryFileImport) importGalleryFiles(job.galleryFiles,result.galleryImportResults,cache,jobStop);
                    else if (job.image) {
                        const auto& projectSource=result.projectImageSource;
                        const auto source=projectSource?projectSource->original:profile_detail::path(result.command.at("value").get<std::string>());
                        if (source.empty()) result.command.erase("sourceImage");
                        else {
                            if (!source.is_absolute() || source.native().find(L'\0')!=std::wstring::npos) throw E_INVALIDARG;
                            const auto* entry=projectSource && projectSource->galleryEntry?&*projectSource->galleryEntry:nullptr;
                            const bool fileImport=result.command.value("action",std::string{})=="objectEditor.pickFile" &&
                                result.command.contains("galleryId");
                            if (fileImport && !object_editor_gallery::imageExtension(source)) throw E_INVALIDARG;
                            Json provenance;
                            std::filesystem::path input;
                            std::shared_ptr<void> inputLease;
                            if (entry) {
                                object_editor_gallery::verifySource(*entry);
                                if (entry->source==object_editor_gallery::Source::Repository) {
                                    input=entry->path;
                                } else {
                                    const auto exact=entry->source==object_editor_gallery::Source::ExactPackage;
                                    input=exact?asset_resource_paths::retainedImagePath(root_,entry->runtimeFile,entry->sha256):
                                        root_/L"images"/entry->path.filename();
                                    // The collector uses the same profile lock. Keep the published file
                                    // alive until the decoded result takes its own storage lease.
                                    const auto profile=profileMutex(root_);
                                    std::lock_guard lock(*profile);
                                    if (!std::filesystem::is_regular_file(profile_detail::ioPath(input)))
                                        resource_layers::copy(entry->path,input,exact?entry->sha256:audioFileHash(entry->path,jobStop),jobStop);
                                    inputLease=leaseImageAsset(input);
                                }
                                object_editor_gallery::verifySource(*entry);
                                provenance=resource_layers::deferredImageSource(input,profile_detail::path(entry->name).wstring());
                                provenance["galleryKey"]=entry->key;
                                provenance["galleryAssetId"]=projectSource->assetId;
                            } else {
                                provenance=resource_layers::captureImageOriginal(root_,source,jobStop);
                                input=resource_layers::preparationImagePath(root_,provenance);
                            }
                            const auto image=cache.load(input.wstring(),jobStop,nullptr,job.imageIntent);
                            if (jobStop.stop_requested()) throw HRESULT_FROM_WIN32(ERROR_CANCELLED);
                            if (!image) throw E_FAIL;
                            const auto path=image->storagePath.empty()?source.wstring():image->storagePath;
                            if (projectSource)
                                if (const auto* slice=projectSource->imageDefault();
                                    slice && (!image->atlas.empty() || !validImageNineSlice(*slice,image->width,image->height)))
                                    throw E_INVALIDARG;
                            if (fileImport) {
                                if (!projectSource) throw E_ACCESSDENIED;
                                provenance["galleryKey"]=gallery_profile::retain(root_,projectSource->assetId,path,provenance,jobStop);
                                provenance["galleryAssetId"]=projectSource->assetId;
                            }
                            provenance["managedFile"]=profile_detail::utf8(std::filesystem::path(path).filename().wstring());
                            result.command["sourceImage"]=std::move(provenance);
                            result.command["value"]=profile_detail::utf8(path);
                            result.images.emplace(path,image);
                        }
                    }
                    for (const auto& path:job.managedPaths) {
                        if (jobStop.stop_requested()) throw HRESULT_FROM_WIN32(ERROR_CANCELLED);
                        result.failedManagedImage=path;
                        const auto managed=profile_detail::normalized(path);
                        const auto images=profile_detail::normalized(root_/L"images");
                        const auto retained=asset_resource_paths::retainedImageCacheKey(root_,managed);
                        if ((!profile_detail::same(managed.parent_path(),images) && !retained) || imageVisualIdentity(path).empty())
                            throw E_ACCESSDENIED;
                        profile_detail::ordinaryPath(root_,managed);
                        struct RetainedReadLease {
                            HANDLE file{INVALID_HANDLE_VALUE};
                            ~RetainedReadLease() { if (file!=INVALID_HANDLE_VALUE) CloseHandle(file); }
                        } lease;
                        if (job.verifyRetainedImages) {
                            if (!retained) throw E_ACCESSDENIED;
                            lease.file=CreateFileW(profile_detail::ioPath(managed).c_str(),GENERIC_READ,FILE_SHARE_READ,
                                nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
                            if (lease.file==INVALID_HANDLE_VALUE) throw HRESULT_FROM_WIN32(GetLastError());
                            struct RestoreCancellation {
                                decltype(profileCancellationProbe) previous;
                                ~RestoreCancellation() { profileCancellationProbe=std::move(previous); }
                            } cancellation{profileCancellationProbe};
                            profileCancellationProbe=[&] { return jobStop.stop_requested(); };
                            if (profile_detail::hash(managed)!=profile_detail::utf8(managed.parent_path().filename().wstring()))
                                throw HRESULT_FROM_WIN32(ERROR_CRC);
                        }
                        const auto intent=job.managedIntents.find(path);
                        auto image=cache.load(managed.wstring(),jobStop,nullptr,
                            intent==job.managedIntents.end()?ImageDecodeIntent::Exact:intent->second);
                        if (!image) throw E_FAIL;
                        result.images.emplace(path,std::move(image));
                        result.failedManagedImage.clear();
                    }
                    for (const auto& saved:job.textObjects) {
                        if (jobStop.stop_requested()) throw HRESULT_FROM_WIN32(ERROR_CANCELLED);
                        auto object=restoreObject(saved);
                        const auto code=prepareObjectText(object,result.message,false,true);
                        if (FAILED(code)) throw code;
                        result.textObjects.push_back(std::move(object));
                    }
                    if (jobStop.stop_requested()) throw HRESULT_FROM_WIN32(ERROR_CANCELLED);
                } catch (HRESULT code) { result.code=code; }
                  catch (const std::wstring& message) { result.code=E_FAIL; result.message=message; }
                  catch (...) { result.code=E_FAIL; }
                job={};
                bool notify=false;
                {
                    std::lock_guard lock(mutex_);
                    running_.reset();
                    if (stopping_) break;
                    if (!jobStop.stop_requested() && !pending_.contains(key)) {
                        if (!results_.contains(key)) {
                            resultOrder_.push_back(key);
                        }
                        results_.insert_or_assign(key,std::move(result)); notify=true;
                    } else {
                        // Superseded work has no receipt. Wake a waiting close when the last work drains.
                        result={};
                        notify=pending_.empty() && results_.empty() && !galleryJob_ && !galleryResult_;
                    }
                }
                if (notify && notify_) try { notify_(); } catch (...) {}
            }
        } catch (...) {
            // Construction failures do not terminate the app. Queued requests
            // remain owned by the caller, which can retry or report failure.
        }
        if (SUCCEEDED(com)) CoUninitialize();
    }
    std::filesystem::path root_;
    std::function<void()> notify_;
    mutable std::mutex mutex_;
    std::condition_variable_any wake_;
    std::map<Key,Job> pending_;
    std::deque<Key> pendingOrder_;
    std::map<Key,Result> results_;
    std::deque<Key> resultOrder_;
    std::optional<Key> running_;
    std::stop_source runningStop_;
    std::optional<GalleryJob> galleryJob_;
    object_editor_gallery::UploadSession galleryUpload_;
    std::optional<Result> galleryResult_;
    std::stop_source galleryStop_;
    GalleryWork runningGallery_{GalleryWork::None};
    bool retryGalleryThumbnail_{};
    bool stopping_{};
    std::jthread worker_;
};
} // namespace hud
