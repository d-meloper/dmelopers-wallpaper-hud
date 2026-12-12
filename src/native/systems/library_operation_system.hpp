#pragma once

#include "native/domains/assets/library_service.hpp"
#include <atomic>
#include <stop_token>

namespace hud {
struct ImageDetailsPreviewPixels;

class StagedPresetUpload;
class SceneSnapshot;

// Owns the existing single library worker, its admission queue, prepared
// display acknowledgements and retained terminal responses.
class LibraryOperationSystem {
public:
    LibraryOperationSystem(HWND window,UINT ready,std::filesystem::path root,std::filesystem::path sceneFilePath={},
        bool studioPanelProjection=true);
    ~LibraryOperationSystem();
    bool submit(nlohmann::json command,ProbeState current={},std::vector<ObjectId> selection={},
        std::map<std::wstring,std::shared_ptr<const DecodedImage>> images={},
        std::shared_ptr<const StagedPresetUpload> stagedPreset={},
        std::shared_ptr<const SceneSnapshot> snapshot={},
        std::shared_ptr<ImageDetailsPreviewPixels> preview={},
        std::shared_ptr<const content::StagedPublicPackage> publishedAsset={},bool scenePreviouslyPersisted=false);
    // The existing admission limit is 64 unconsumed response owners.
    std::optional<LibraryWorkResult> take();
    bool ack(const std::string& requestId,HRESULT consumerResult);
    bool consume(const std::string& requestId,bool internal=false);
    bool cancel(const std::string& requestId);
    nlohmann::json operation(const std::string& requestId) const;
    bool waitForResult(std::chrono::milliseconds timeout);
    bool idle() const;
    bool workerIdle() const;
    bool stopped() const;
    std::shared_ptr<const nlohmann::json> galleryLayout(const std::string& asset) const;
    HRESULT replaceGalleryLayout(const std::string& asset,const std::shared_ptr<const nlohmann::json>& expected,
        std::shared_ptr<const nlohmann::json> replacement);
    bool flushGalleryLayouts();
    HRESULT gallerySaveStatus() const;
    void setStudioPanelProjection(bool enabled) { studioPanelProjectionEnabled_=enabled; }
private:
    struct Job { nlohmann::json command; ProbeState current; std::vector<ObjectId> selection;
        std::map<std::wstring,std::shared_ptr<const DecodedImage>> images;
        std::shared_ptr<const StagedPresetUpload> stagedPreset;
        std::shared_ptr<const SceneSnapshot> snapshot;
        std::shared_ptr<ImageDetailsPreviewPixels> preview;
        std::shared_ptr<const content::StagedPublicPackage> publishedAsset;
        bool scenePreviouslyPersisted{}; };
    void run(std::stop_token stop);
    void publish(LibraryWorkResult result);
    void refreshInflightResourcesLocked();
    HRESULT saveGalleryLayout(const std::string& asset,const nlohmann::json& layout);
    using Clock=std::chrono::steady_clock;
    struct GalleryLayout {
        std::shared_ptr<const nlohmann::json> state;
        Clock::time_point due=Clock::time_point::max();
        HRESULT error=S_OK;
    };
    std::map<std::string,GalleryLayout> galleryLayouts_;
    bool galleryFlushRequested_{},workingGalleryLayout_{};
    std::string initializationRequestId_;
    std::atomic_bool studioPanelProjectionEnabled_{true};
    HWND window_; UINT ready_; std::filesystem::path root_,sceneFilePath_;
    mutable std::mutex mutex_;
    std::condition_variable_any wake_;
    std::deque<Job> jobs_;
    std::deque<std::string> results_;
    std::set<std::string> queuedResults_,admittedRequests_;
    std::map<std::string,LibraryWorkResult> retained_;
    std::map<std::string,nlohmann::json> operations_;
    std::map<std::string,HRESULT> acknowledgements_;
    std::set<std::string> canceled_;
    std::map<std::string,std::stop_source> cancellationSources_;
    std::string waitingRequest_;
    nlohmann::json publishedModel_,publishedSettings_,publishedNavigation_;
    std::vector<std::wstring> publishedPins_;
    std::vector<std::wstring> activeResourcePaths_;
    bool activeResourcesReadable_{true};
    bool working_{true},stopped_{};
    std::jthread worker_;
};

} // namespace hud
