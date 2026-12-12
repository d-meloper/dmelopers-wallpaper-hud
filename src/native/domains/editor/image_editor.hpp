#pragma once
#include "native/domains/rendering/image_shadow.hpp"
#include "native/domains/rendering/image_filter.hpp"
#include "native/domains/rendering/image_nine_slice.hpp"
#include "native/field_edit.hpp"
#include "project_property.hpp"
#include "component_clipboard_actions.hpp"
#include <array>
#include <windows.h>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace hud {
struct DecodedImage;
inline constexpr std::array<ProjectProperty,13> imageEditorPropertyFields{
    ProjectProperty::ImagePath,ProjectProperty::ImageOffsetX,ProjectProperty::ImageOffsetY,ProjectProperty::ImageScale,
    ProjectProperty::ImageCropTop,ProjectProperty::ImageCropBottom,ProjectProperty::ImageCropLeft,ProjectProperty::ImageCropRight,
    ProjectProperty::ImagePixelGrid,ProjectProperty::Dynamic,ProjectProperty::Playback,
    ProjectProperty::ImageFlipX,ProjectProperty::ImageFlipY};
inline constexpr bool imageEditorToggleProperty(ProjectProperty property) {
    return property==ProjectProperty::Dynamic || property==ProjectProperty::ImageFlipX || property==ProjectProperty::ImageFlipY;
}
struct ImageEditorProperties {
    std::array<std::wstring,imageEditorPropertyFields.size()> values;
    bool enabled{true},sharedAvailable{};
};
struct ImageEditResult {
    HRESULT code{E_FAIL};
    std::optional<ImageShadow> value;
    std::wstring message;
};
struct ImageFilterEditResult {
    HRESULT code{E_FAIL};
    std::optional<ImageFilterMode> value;
    std::wstring message;
};
struct ImageNineSliceEditResult {
    HRESULT code{E_FAIL};
    std::optional<ImageNineSlice> value;
    std::wstring message;
};
// A modeless view pinned to one image object's native scene identity.
class ImageEditor {
public:
    using CommitHandler=std::function<ImageEditResult(const ImageShadowPatch&,FieldEditIntent)>;
    using FilterHandler=std::function<ImageFilterEditResult(ImageFilterMode)>;
    using NineSliceHandler=std::function<ImageNineSliceEditResult(const ImageNineSlicePatch&)>;
    using ChooseHandler=std::function<ImageEditResult()>;
    using SizeHandler=std::function<ImageEditResult()>;
    using PropertyHandler=std::function<FieldCommitResult(ProjectProperty,const std::wstring&)>;
    using EnabledHandler=std::function<FieldCommitResult(bool)>;
    using LocationHandler=std::function<FieldCommitResult()>;
    ImageEditor();
    ~ImageEditor();
    ImageEditor(const ImageEditor&)=delete;
    ImageEditor& operator=(const ImageEditor&)=delete;
    void open(HWND owner,const FieldTarget& target,const ImageShadow& value,ImageFilterMode filterMode,
        const ImageNineSlice& nineSlice,const ImageEditorProperties& properties,unsigned sourceWidth,unsigned sourceHeight,
        std::shared_ptr<const DecodedImage> sourceImage,
        std::wstring imageLabel,bool hasLoadedImage,CommitHandler commit,FilterHandler filterCommit,
        NineSliceHandler sliceCommit,ChooseHandler choose,SizeHandler resetSize,PropertyHandler propertyCommit,EnabledHandler enabledCommit,
        LocationHandler openLocation={});
    void refresh(std::optional<ImageShadow> value,std::optional<ImageFilterMode> filterMode,
        std::optional<ImageNineSlice> nineSlice,const ImageEditorProperties& properties,unsigned sourceWidth,unsigned sourceHeight,
        std::shared_ptr<const DecodedImage> sourceImage,
        const std::wstring& imageLabel,bool hasLoadedImage,const std::wstring& saveStatus={});
    void showSelectionPrompt(bool flushDraft);
    void setPreviewing(bool value);
    void setClipboardActions(ComponentClipboardActions actions);
    bool routeMessage(const MSG& message);
    void close();
    HWND window() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
