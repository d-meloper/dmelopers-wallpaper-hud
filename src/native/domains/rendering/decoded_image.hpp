#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace hud {

struct AtlasPage {
    unsigned width{}, height{}, stride{};
    std::vector<std::uint8_t> pixels;
};

struct AtlasFrame {
    unsigned page{}, x{}, y{};
    unsigned delayMs{};
};

struct DecodedImage {
    unsigned width{}, height{}, stride{};
    std::vector<std::uint8_t> pixels; // WIC 32bpp premultiplied BGRA
    std::vector<AtlasPage> atlas;
    std::vector<AtlasFrame> frames;
    std::vector<double> frameEndsMs;
    double durationMs{};
    unsigned loopCount{1}; // zero means infinite
    std::wstring storagePath, originalName;
    std::shared_ptr<void> storageLease;
    std::wstring displaySourcePath; // Only used for originals outside the managed store.
    std::string sourceKey; // Binary SHA-256 of the encoded original.
    unsigned sourceWidth{}, sourceHeight{};
    std::shared_ptr<const DecodedImage> displayFallback; // Prepared only when a scene also needs exact pixels.
    unsigned originalWidth() const { return sourceWidth?sourceWidth:width; }
    unsigned originalHeight() const { return sourceHeight?sourceHeight:height; }
    bool animated() const { return frames.size() > 1 && durationMs > 0; }
    std::size_t decodedBytes() const {
        auto bytes = pixels.size();
        for (const auto& page : atlas) bytes += page.pixels.size();
        return bytes+(displayFallback?displayFallback->pixels.size():0);
    }
};

inline constexpr unsigned initialSceneImageSide=128, maximumSceneImageSide=2000;
struct ImageDisplayExtent { unsigned width{},height{}; };
inline ImageDisplayExtent imageDisplayExtent(unsigned width,unsigned height,unsigned maximumSide) {
    const auto longest=(std::max)(width,height);
    if (!width || !height || !maximumSide) return {};
    if (longest<=maximumSide) return {width,height};
    const auto fit=[&](unsigned side) {
        return (std::max)(1u,static_cast<unsigned>((std::uint64_t(side)*maximumSide+longest/2)/longest));
    };
    return {fit(width),fit(height)};
}

} // namespace hud
