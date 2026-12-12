#pragma once

#include <windows.h>
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <chrono>
#include <filesystem>
#include <span>
#include <cstdint>
#include <memory>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "diagnostics.hpp"
#include "domains/rendering/decoded_image.hpp"
#include "image_assets.hpp"
#include "particle_clip.hpp"

namespace hud {

// Objects/results own decoded assets; this cache has only weak references.
// An optional managed store persists compressed data under scene-owned pins.
// Identical file contents also share across different paths.
class ImageCache {
public:
    explicit ImageCache(std::filesystem::path assetRoot = {}) : assetRoot_(std::move(assetRoot)) {}
    std::shared_ptr<const DecodedImage> load(const std::wstring& path, std::stop_token stop = {},
        DiagnosticsStore* diagnostics = nullptr, ImageDecodeIntent intent = ImageDecodeIntent::Exact);
    std::size_t liveBytes();
    void collect(std::span<const std::wstring> pinnedPaths);
private:
    struct CachedImage { std::weak_ptr<const DecodedImage> exact,display,mixed; };
    std::map<std::string,CachedImage> images_;
    std::filesystem::path assetRoot_;
};

std::shared_ptr<DecodedImage> decodeImage(const std::wstring& path, std::stop_token stop = {});
std::shared_ptr<DecodedImage> decodeStaticImageBytes(std::span<const std::uint8_t> bytes,std::stop_token stop,
    ImageDecodeIntent intent,std::string_view sourceKey);
std::shared_ptr<const DecodedImage> decodeImageDisplayVariant(const DecodedImage& source,unsigned maximumSide,
    bool nearest,std::stop_token stop = {});

struct ImageResult {
    std::uint64_t generation{};
    std::wstring path;
    std::shared_ptr<const DecodedImage> image;
    std::wstring error;
    std::wstring originalName;
    std::shared_ptr<const ParticleClipSet> particleClips;
    std::optional<ParticleClipRequest> particleRequest;
    ImageDecodeIntent decodeIntent{ImageDecodeIntent::Exact};
};

struct ImageDisplayResult {
    std::uint64_t request{};
    std::shared_ptr<const DecodedImage> image;
    bool interrupted{};
};

class ImageLoader {
public:
    ImageLoader(HWND notifyWindow, UINT readyMessage, UINT stoppedMessage,
                DiagnosticsStore* diagnostics = nullptr, std::filesystem::path assetRoot = {});
    ~ImageLoader();
    ImageLoader(const ImageLoader&) = delete;
    ImageLoader& operator=(const ImageLoader&) = delete;
    void request(std::uint64_t generation,std::wstring path,ImageDecodeIntent intent=ImageDecodeIntent::Exact);
    bool requestDisplayVariant(std::uint64_t request,std::shared_ptr<const DecodedImage> source,
        unsigned maximumSide,bool nearest);
    void setDiagnostics(DiagnosticsStore* diagnostics) { diagnostics_.store(diagnostics,std::memory_order_relaxed); }
    void requestParticleClips(std::uint64_t generation,ParticleClipRequest request);
    void cancel();
    void collectAssets(std::vector<std::wstring> pinnedPaths);
    void collectParticleClips(std::vector<std::string> retainedKeys,std::vector<std::string> protectedKeys={});
    std::optional<ImageResult> take();
    std::optional<ImageDisplayResult> takeDisplayVariant();
    void stop();
private:
    void run(std::stop_token stop);
    HWND window_;
    UINT ready_, stopped_;
    std::atomic<DiagnosticsStore*> diagnostics_{};
    std::mutex mutex_;
    std::condition_variable_any wake_;
    std::optional<ImageResult> pending_, result_;
    std::stop_source requestStop_;
    struct DisplayRequest {
        std::uint64_t request;
        std::shared_ptr<const DecodedImage> source;
        unsigned maximumSide;
        bool nearest;
    };
    std::optional<DisplayRequest> displayPending_;
    std::optional<ImageDisplayResult> displayResult_;
    std::stop_source displayStop_;
    bool displayRunning_{};
    std::optional<std::vector<std::wstring>> pendingPins_;
    struct ParticlePins { std::vector<std::string> retained,protectedKeys; };
    std::optional<ParticlePins> pendingParticlePins_;
    std::filesystem::path assetRoot_;
    bool cleanupRequested_{};
    std::jthread worker_;
};

std::wstring hresultText(HRESULT result);

} // namespace hud
