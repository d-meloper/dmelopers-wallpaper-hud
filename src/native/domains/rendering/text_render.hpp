#pragma once
#include <windows.h>
#include <d2d1_1.h>
#include <dcomp.h>
#include <wrl/client.h>
#include <cstddef>
#include <cstdint>
#include <memory>

namespace hud {
struct PreparedText;

// Coordinates are logical DIPs relative to the top left of PreparedText's
// layout box. The surface contains physical pixels at the actual raster scale.
// Effects and glyph overhang change this rectangle, never the layout origin.
struct TextRaster {
    Microsoft::WRL::ComPtr<IDCompositionSurface> surface;
    double left{},top{},width{},height{};
    std::size_t bytes{};
    double scale{1};
};

class TextRenderCache {
public:
    TextRenderCache();
    ~TextRenderCache();
    TextRenderCache(const TextRenderCache&)=delete;
    TextRenderCache& operator=(const TextRenderCache&)=delete;
    TextRenderCache(TextRenderCache&&) noexcept;
    TextRenderCache& operator=(TextRenderCache&&) noexcept;

    // One begin/end pair covers all placement layers in a submitted scene.
    void beginFrame();
    HRESULT frame(ID2D1DeviceContext* context,IDCompositionDevice* composition,
        const std::shared_ptr<const PreparedText>& text,double rasterScale,TextRaster& output,
        std::uint64_t detailScope);
    void endFrame(std::uint64_t activeDetailScope,bool discardInactive=false);
    void clear();
    std::size_t retainedBytes() const;
    std::size_t frameCount() const;
    std::uint64_t rasterizations() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
