#pragma once
#include "native/domains/scene/text_component.hpp"
#include "native/domains/scene/scene_object.hpp"
#include "renderer.hpp"
#include "core/bounds.hpp"
#include <windows.h>
#include <dwrite.h>
#include <wrl/client.h>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace hud {
namespace text_runtime_detail { struct FontFileData; }
struct PreparedText {
    TextComponent value;
    // The layout must be released before its custom font loader/collection owner.
    std::shared_ptr<const text_runtime_detail::FontFileData> fontLease;
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    double width{},height{};
    double overhangLeft{},overhangTop{},overhangRight{},overhangBottom{};
    std::wstring warning;
    bool boundedAutomatic{};
};
struct TextFontFace { TextFont font; std::wstring name; };
struct AutomaticTextLimits {
    double width{},height{};
    bool operator==(const AutomaticTextLimits&) const = default;
};

class TextSystem {
public:
static HRESULT prepareObjectText(SceneObject& object,std::wstring& error,bool recoverMissing=false,bool resizePivot=false);
static std::optional<BoundsRect> textPaintBounds(const SceneObject& object,double rasterScale=1,bool includeShadow=true);
static std::optional<Geometry> textVisualGeometry(const SceneObject& object,const Object& displayWorld,
    const Screen& screen,double baseScale=0);
static std::optional<RenderItem> textRenderItem(const SceneObject& object,const Object& displayWorld,
    const Screen& screen,float opacity=1.0f,double baseScale=0);
// Preparation is performed at native edit/load boundaries, never in the frame loop.
static HRESULT prepareText(const TextComponent& value,std::shared_ptr<const PreparedText>& result,
    std::wstring& error,const PreparedText* previous=nullptr,std::optional<AutomaticTextLimits> limits={});
static std::vector<std::wstring> installedTextFonts();
static std::vector<TextFontFace> textFontFileFaces(const std::filesystem::path& path);
static TextFont importTextFont(const std::filesystem::path& root,const TextFont& candidate);
static bool verifyTextFont(const std::filesystem::path& path,const std::string& expectedHash,
    std::shared_ptr<const void>* retained=nullptr);
static std::shared_ptr<void> leaseTextFont(const std::filesystem::path& path);
static void collectTextFonts(const std::filesystem::path& root,std::span<const std::wstring> pinnedPaths);};
}
