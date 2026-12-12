#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <vector>
#include <cstdint>

namespace hud {
struct DecodedImage;
enum class ImageDecodeIntent { Exact, SceneDisplay, ExactWithDisplay };
inline constexpr std::uint64_t maximumImageSourceBytes=256ull*1024*1024;
std::filesystem::path imageAssetPath(const std::filesystem::path& root, const std::string& key);
std::optional<std::string> managedImageKey(const std::filesystem::path& root, const std::filesystem::path& path);
std::wstring imageAssetOriginalName(const std::filesystem::path& path);
struct ImageAssetSource {
    std::wstring originalName;
    std::vector<std::uint8_t> bytes;
    std::string sourceKey;
};
// Static containers retain exact original bytes. GIF atlas
// containers may lack them; callers retain the managed payload in that case.
std::optional<ImageAssetSource> readImageAssetSource(const std::filesystem::path& path,std::stop_token stop={});
// Import-time capture only; publishing a default/custom layer remains a native save operation.
std::filesystem::path retainImageAssetSource(const std::filesystem::path& profileRoot,
    const std::filesystem::path& source,const std::string& sourceKey,std::stop_token stop={});
std::shared_ptr<void> leaseImageAsset(const std::filesystem::path& path);
std::shared_ptr<const DecodedImage> readImageAsset(const std::filesystem::path& path,std::stop_token stop,
    std::uint64_t maxStaticPixels=0,ImageDecodeIntent intent=ImageDecodeIntent::Exact);
std::shared_ptr<const DecodedImage> writeImageAsset(const std::filesystem::path& path,
    const std::filesystem::path& source, const std::string& key,
    std::shared_ptr<DecodedImage> image,std::stop_token stop,ImageDecodeIntent intent=ImageDecodeIntent::Exact);
void collectImageAssets(const std::filesystem::path& root, std::span<const std::wstring> pinnedPaths);
} // namespace hud
