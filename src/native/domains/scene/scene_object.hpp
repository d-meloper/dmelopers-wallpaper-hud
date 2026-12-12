#pragma once
#include "core/object.hpp"
#include "core/pointer_input.hpp"
#include "core/object_graph.hpp"
#include "core/transforms.hpp"
#include "core/playback.hpp"
#include "native/domains/rendering/decoded_image.hpp"
#include "native/launch.hpp"
#include "text_component.hpp"
#include "child_size_component.hpp"
#include "native/domains/rendering/image_color_fill.hpp"
#include "native/domains/rendering/image_shadow.hpp"
#include "native/domains/rendering/image_filter.hpp"
#include "native/domains/rendering/image_nine_slice.hpp"
#include "native/particle_emitter_component.hpp"
#include "native/domains/audio/audio_playback_component.hpp"
#include "native/asset_particle.hpp"
#include "native/domains/rendering/outline_options.hpp"
#include <vector>
#include <array>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <set>
#include <filesystem>
#include <cwctype>
#include <string_view>
#include <map>
#include <optional>

namespace hud {
enum class ComponentType : std::uint16_t {
    Image=1, Text=2, Rectangle=3, Outline=4, ClickAction=5, ChildSize=6,
    HoverSend=8, HoverReceive=9, Animation=10, AudioPlayback=12, ParticlePlayback=13, HoverFeedback=14, InputGroup=15,
    EditExposure=16, BasicEnd=17,
    Slot=101, Item=102, ObjectGroup=103, SlotPresentation=104, IndicatorBar=105, Clock=106, ClockText=107,
    CustomEnd=108
};
struct PreparedText;
inline bool validImageVisualScale(double scale) {
    return std::isfinite(scale) && scale>=0;
}
inline bool validImageVisualTransform(double x,double y,double scale) {
    return std::isfinite(x) && std::isfinite(y) && validImageVisualScale(scale);
}
struct ImageVisualTransform {
    double offsetX{},offsetY{},scale{1};
    bool valid() const { return validImageVisualTransform(offsetX,offsetY,scale); }
    bool isDefault() const { return offsetX==0 && offsetY==0 && scale==1; }
    bool operator==(const ImageVisualTransform&) const = default;
};
// Managed image names contain the digest of the original image bytes. The
// identity survives profile/package path changes and is shared by every use.
inline std::wstring imageVisualIdentity(std::wstring_view path) {
    const std::filesystem::path file(path);
    auto stem=file.stem().wstring();
    auto extension=file.extension().wstring();
    std::transform(extension.begin(),extension.end(),extension.begin(),[](wchar_t c){return static_cast<wchar_t>(std::towlower(c));});
    if (extension==L".whasset" && stem.size()==64 && std::all_of(stem.begin(),stem.end(),[](wchar_t c){
        return (c>=L'0' && c<=L'9') || (c>=L'a' && c<=L'f') || (c>=L'A' && c<=L'F');
    })) {
        std::transform(stem.begin(),stem.end(),stem.begin(),[](wchar_t c){return static_cast<wchar_t>(std::towlower(c));});
        return stem;
    }
    // Legacy unmanaged paths have no content digest. Preserve their lexical
    // identity without requiring the source file to still be available.
    const auto normalized=file.lexically_normal().wstring();
    if (normalized.empty()) return L"path:";
    const auto foldedCount=FoldStringW(MAP_PRECOMPOSED,normalized.data(),static_cast<int>(normalized.size()),nullptr,0);
    if (!foldedCount) throw E_INVALIDARG;
    std::wstring folded(static_cast<std::size_t>(foldedCount),L'\0');
    if (!FoldStringW(MAP_PRECOMPOSED,normalized.data(),static_cast<int>(normalized.size()),folded.data(),foldedCount)) throw E_INVALIDARG;
    const auto upperCount=LCMapStringEx(LOCALE_NAME_INVARIANT,LCMAP_UPPERCASE,folded.data(),foldedCount,nullptr,0,nullptr,nullptr,0);
    if (!upperCount) throw E_INVALIDARG;
    std::wstring upper(static_cast<std::size_t>(upperCount),L'\0');
    if (!LCMapStringEx(LOCALE_NAME_INVARIANT,LCMAP_UPPERCASE,folded.data(),foldedCount,upper.data(),upperCount,nullptr,nullptr,0)) throw E_INVALIDARG;
    return L"path:"+upper;
}
struct AnimationState {
    Playback playback;
    std::chrono::steady_clock::time_point updated{std::chrono::steady_clock::now()};
    bool clockActive{}; // Effective activity, independent of local Active/speed.
    bool displayPaused{};
    bool advanceTo(std::chrono::steady_clock::time_point now,const DecodedImage& image) {
        const auto before=playback.frame(image.frameEndsMs);
        if (clockActive && !displayPaused)
            playback.advance(std::chrono::duration<double,std::milli>(now-updated).count(),image.durationMs,image.loopCount);
        updated=now;
        return before!=playback.frame(image.frameEndsMs);
    }
};
struct ImageComponent {
    double width{},height{}; // zero resolves to the original dimension at import
    double cropTop{},cropBottom{},cropLeft{},cropRight{}; // Fractions of the source image edges.
    unsigned pixelGrid{}; // 0: original image; 16 or 64: fixed square presentation raster.
    ImageShadow shadow;
    ImageFilterMode filterMode{ImageFilterMode::Smooth};
    ImageNineSlice nineSlice;
    std::wstring path,label;
    std::shared_ptr<const DecodedImage> image;
    std::optional<AnimationState> animation;
    double offsetX{},offsetY{},scale{1}; // Projection of the scene's image-identity visual value.
    bool flipX{},flipY{}; // Object-local image orientation; leaves layout and shared image values unchanged.
    ImageColorFill colorFill;
    double displayWidth() const { return width>0?width:image?double(image->originalWidth()):64.0; }
    double displayHeight() const { return height>0?height:image?double(image->originalHeight()):64.0; }
    std::size_t frame() const { return animation && image?animation->playback.frame(image->frameEndsMs):0; }
    bool playing() const { return animation && image && image->animated() && animation->playback.speed>0 && !animation->playback.finished; }
};
inline bool validImageCrop(double top,double bottom,double left,double right) {
    const auto valid=[](double value) { return std::isfinite(value) && value>=0 && value<=1; };
    return valid(top) && valid(bottom) && valid(left) && valid(right);
}
struct RectangleComponent {
    double width{64},height{64};
    std::uint32_t color{}; // 0xRRGGBB, independent of opacity.
    double opacity{1};
    bool fillViewport{}; // Fill this object's monitor, independent of its transform.
    bool valid() const {
        return std::isfinite(width) && std::isfinite(height) && width>0 && height>0 && color<=0xffffff &&
            std::isfinite(opacity) && opacity>=0 && opacity<=1;
    }
    bool operator==(const RectangleComponent&) const = default;
};
inline std::optional<Geometry> rectangleGeometry(const RectangleComponent& rectangle,const Object& world,const Screen& screen) {
    if (!rectangle.valid() || !validTransform(world)) return {};
    if (!rectangle.fillViewport) return geometry(world,rectangle.width,rectangle.height,screen);
    const auto viewport=screen.forMonitor(world.monitorId);
    const auto bounds=viewport.pixels;
    return pixelGeometry(bounds.left,bounds.top,bounds.right,bounds.bottom,viewport);
}
struct ItemTooltipOptions {
    bool enabled{};
    ObjectId displayObjectId{},textObjectId{};
    double offsetX{},offsetY{18},margin{8};
    bool valid() const {
        return displayObjectId<UINT64_MAX-1 && textObjectId<UINT64_MAX-1 &&
            std::isfinite(offsetX) && std::isfinite(offsetY) && std::isfinite(margin) && margin>=0;
    }
    bool operator==(const ItemTooltipOptions&) const = default;
};
inline void remapItemTooltipReferences(ItemTooltipOptions& tooltip,const std::map<ObjectId,ObjectId>& ids,bool clearMissing=false) {
    for (auto* id:{&tooltip.displayObjectId,&tooltip.textObjectId}) {
        if (const auto found=ids.find(*id);found!=ids.end()) *id=found->second;
        else if (clearMissing) *id=0;
    }
}
struct ItemComponent {
    std::wstring name;
    std::optional<ItemTooltipOptions> tooltip;
    bool stretchImage{}; // Use the authored Item box after an axis-specific canvas resize.
    bool valid() const { return name.size()<=256 && validTextString(name) && (!tooltip || tooltip->valid()); }
    bool operator==(const ItemComponent&) const = default;
};
struct SlotGridCell {
    unsigned x{},y{};
    auto operator<=>(const SlotGridCell&) const = default;
};
inline constexpr auto slotItemSizeLinkedField="slot.itemSizeLinked";
struct SlotItemPositionRatios {
    double x{},y{};
    bool operator==(const SlotItemPositionRatios&) const = default;
};
struct SlotItemSizeLink {
    ObjectId itemId{};
    double widthRatio{1},heightRatio{1};
    std::optional<SlotItemPositionRatios> positionRatios{};
    bool sizeEnabled{true};
    bool valid() const {
        return itemId<UINT64_MAX-1 && std::isfinite(widthRatio) && widthRatio>0 &&
            std::isfinite(heightRatio) && heightRatio>0 &&
            (sizeEnabled || positionRatios.has_value()) &&
            (!positionRatios || (std::isfinite(positionRatios->x) && std::isfinite(positionRatios->y)));
    }
    bool operator==(const SlotItemSizeLink&) const = default;
};
struct SlotComponent {
    std::optional<SlotGridCell> cell;
    std::optional<SlotItemSizeLink> itemSizeLink;
    bool operator==(const SlotComponent&) const = default;
};
inline void remapSlotItemSizeReference(SlotComponent& slot,const std::map<ObjectId,ObjectId>& ids) {
    if (!slot.itemSizeLink) return;
    const auto item=ids.find(slot.itemSizeLink->itemId);
    if (item==ids.end()) slot.itemSizeLink.reset();
    else slot.itemSizeLink->itemId=item->second;
}
struct HoverSendComponent {
    std::vector<ObjectId> targetIds;
    bool operator==(const HoverSendComponent&) const = default;
};
enum class HoverReceiveKind : std::uint32_t { ReceiveOnly, HoverDisplay, SlotItemTextDisplay };
inline bool hoverReceiveDisplays(HoverReceiveKind kind) {
    return kind==HoverReceiveKind::HoverDisplay || kind==HoverReceiveKind::SlotItemTextDisplay;
}
enum class HoverDisplayMode : std::uint32_t { FollowHoveredObject, Fixed, FollowHoveredX };
struct HoverReceiveComponent {
    HoverReceiveKind kind{HoverReceiveKind::ReceiveOnly};
    HoverDisplayMode mode{HoverDisplayMode::FollowHoveredObject};
    bool operator==(const HoverReceiveComponent&) const = default;
};
struct EditExposureComponent {
    // Select the painted Item directly while it is attached to a Slot.
    bool selectInSlot{};
    bool operator==(const EditExposureComponent&) const = default;
};

template<class Object> bool selectsDirectSlotItem(const Object& object) {
    return object.basic.editExposure && object.basic.editExposure->selectInSlot &&
        object.componentEnabled(ComponentType::EditExposure) && object.custom.item &&
        object.componentEnabled(ComponentType::Item);
}
struct TransitionProfile {
    Ease ease{Ease::Off};
    double delayMs{},durationMs{}; // Milliseconds; runtime clocks are never persisted.
    bool valid() const {
        return static_cast<unsigned>(ease)<=static_cast<unsigned>(Ease::OutBack) &&
            std::isfinite(delayMs) && delayMs>=0 && std::isfinite(durationMs) && durationMs>=0;
    }
    bool animated() const { return ease!=Ease::Off && (delayMs>0 || durationMs>0); }
    bool operator==(const TransitionProfile&) const = default;
};
struct HoverFeedbackComponent {
    bool scaleEnabled{true};
    double scale{1.1};
    TransitionProfile enter{Ease::Out,0,200},exit{Ease::Out,0,160};
    unsigned pivotX{1},pivotY{1};
    bool outlineEnabled{true};
    OutlineStyle outlineStyle; // Scalar target of asset-local common options; uses the common width/unit.
    bool pressEnabled{true};
    double pressScale{0.85};
    TransitionProfile press{Ease::Out,100,80};
    bool clickEnabled{true};
    double clickScale{1.1};
    TransitionProfile clickExpand{Ease::Out,0,60},clickReturn{Ease::In,0,200};
    bool valid() const {
        return std::isfinite(scale) && scale>0 && enter.valid() && exit.valid() &&
            std::isfinite(enter.delayMs+enter.durationMs) && std::isfinite(exit.delayMs+exit.durationMs) &&
            pivotX<=2 && pivotY<=2 && outlineStyle.valid() &&
            std::isfinite(pressScale) && pressScale>0 && pressScale<=1 && press.valid() &&
            std::isfinite(press.delayMs+press.durationMs) &&
            std::isfinite(clickScale) && clickScale>=1 && clickExpand.valid() && clickReturn.valid() &&
            std::isfinite(clickExpand.delayMs+clickExpand.durationMs) &&
            std::isfinite(clickReturn.delayMs+clickReturn.durationMs) &&
            std::isfinite(clickExpand.delayMs+clickExpand.durationMs+clickReturn.delayMs+clickReturn.durationMs);
    }
    bool operator==(const HoverFeedbackComponent&) const = default;
};
inline constexpr double defaultShowStartScale=0.85;
inline constexpr double defaultReleaseEndScale=1;
enum class AnimationTrigger : std::uint32_t {
    Show,HoverEnter,HoverLeave,PointerDown,PointerUp,Idle,Release,Count
};
enum class AnimationEffectKind : std::uint32_t { Scale,Move,Rotate,Opacity };
enum class AnimationRepeat : std::uint32_t { Restart,Alternate };
inline constexpr std::string_view animationTriggerKey(AnimationTrigger trigger) {
    switch (trigger) {
    case AnimationTrigger::Show:return "show";
    case AnimationTrigger::HoverEnter:return "hoverEnter";
    case AnimationTrigger::HoverLeave:return "hoverLeave";
    case AnimationTrigger::PointerDown:return "down";
    case AnimationTrigger::PointerUp:return "up";
    case AnimationTrigger::Idle:return "idle";
    case AnimationTrigger::Release:return "release";
    default:return {};
    }
}
inline std::optional<AnimationTrigger> parseAnimationTrigger(std::string_view key) {
    for (unsigned value=0;value<static_cast<unsigned>(AnimationTrigger::Count);++value) {
        const auto trigger=static_cast<AnimationTrigger>(value);
        if (animationTriggerKey(trigger)==key) return trigger;
    }
    return {};
}
inline constexpr std::string_view animationEffectKey(AnimationEffectKind kind) {
    switch (kind) {
    case AnimationEffectKind::Scale:return "scale";
    case AnimationEffectKind::Move:return "move";
    case AnimationEffectKind::Rotate:return "rotate";
    case AnimationEffectKind::Opacity:return "opacity";
    default:return {};
    }
}
inline std::optional<AnimationEffectKind> parseAnimationEffect(std::string_view key) {
    for (unsigned value=0;value<=static_cast<unsigned>(AnimationEffectKind::Opacity);++value) {
        const auto kind=static_cast<AnimationEffectKind>(value);
        if (animationEffectKey(kind)==key) return kind;
    }
    return {};
}
// An event is a small collection of independent channels, not a timeline or
// executable script. Move shares one profile for its X and Y coordinates.
struct AnimationEffect {
    AnimationEffectKind kind{AnimationEffectKind::Scale};
    bool enabled{true};
    double from{1},to{1},fromY{},toY{};
    TransitionProfile transition;
    bool valid() const {
        if (static_cast<unsigned>(kind)>static_cast<unsigned>(AnimationEffectKind::Opacity) ||
            !std::isfinite(from) || !std::isfinite(to) || !std::isfinite(fromY) || !std::isfinite(toY) ||
            !transition.valid() || !std::isfinite(transition.delayMs+transition.durationMs)) return false;
        if (kind==AnimationEffectKind::Scale && (from<0 || to<0)) return false;
        if (kind==AnimationEffectKind::Opacity && (from<0 || from>1 || to<0 || to>1)) return false;
        return kind==AnimationEffectKind::Move || (fromY==0 && toY==0);
    }
    bool operator==(const AnimationEffect&) const = default;
};
struct AnimationClip {
    bool enabled{true};
    unsigned pivotX{1},pivotY{1};
    AnimationRepeat repeat{AnimationRepeat::Alternate};
    std::vector<AnimationEffect> effects;
    bool valid() const {
        if (pivotX>2 || pivotY>2 || static_cast<unsigned>(repeat)>static_cast<unsigned>(AnimationRepeat::Alternate) ||
            effects.size()>4) return false;
        unsigned kinds=0;
        for (const auto& effect:effects) {
            if (!effect.valid()) return false;
            const auto bit=1u<<static_cast<unsigned>(effect.kind);
            if (kinds&bit) return false;
            kinds|=bit;
        }
        return true;
    }
    bool operator==(const AnimationClip&) const = default;
};
struct AnimationComponent {
    TransitionProfile show{Ease::Off,0,200.0};
    TransitionProfile value{Ease::Off,0,1000.0};
    TransitionProfile release{Ease::Off,0,700.0};
    double showStartScale{defaultShowStartScale};
    double releaseEndScale{defaultReleaseEndScale};
    // Missing means legacy behavior; an explicitly empty/disabled clip means
    // the event was deliberately turned off and must not revive that fallback.
    std::map<AnimationTrigger,AnimationClip> clips;
    const AnimationClip* clip(AnimationTrigger trigger) const {
        const auto found=clips.find(trigger);
        return found==clips.end()?nullptr:&found->second;
    }
    bool valid() const { return show.valid() && value.valid() && release.valid() &&
        std::isfinite(showStartScale) && showStartScale>0 && showStartScale<=1 &&
        std::isfinite(releaseEndScale) && releaseEndScale>=0 && releaseEndScale<=1 &&
        clips.size()<=static_cast<unsigned>(AnimationTrigger::Count) &&
        std::all_of(clips.begin(),clips.end(),[](const auto& entry) {
            return static_cast<unsigned>(entry.first)<static_cast<unsigned>(AnimationTrigger::Count) && entry.second.valid();
        }); }
    bool operator==(const AnimationComponent&) const = default;
};
struct SlotHoverLayoutSettings {
    unsigned radius{2};
    double extraSpacing{};
    bool grid{};
    bool valid() const { return std::isfinite(extraSpacing) && extraSpacing>=0; }
    bool operator==(const SlotHoverLayoutSettings&) const = default;
};
struct PublicObjectGroupBaseline {
    std::string member;
    std::string item;
    ObjectId itemId{};
    bool operator==(const PublicObjectGroupBaseline&) const = default;
};
inline constexpr ObjectId missingPublicGroupItem=UINT64_MAX;

struct PublicObjectGroupSettings {
    std::string prefabId;
    bool hoverEnabled{true};
    std::map<SlotGridCell,PublicObjectGroupBaseline> appliedDefaults;
    bool operator==(const PublicObjectGroupSettings&) const = default;
    bool valid() const {
        return !prefabId.empty() && prefabId.size()<=128 && std::ranges::all_of(prefabId,[](char ch) {
            return (ch>='a' && ch<='z') || (ch>='0' && ch<='9') || ch=='-' || ch=='_';
        });
    }
};
struct ObjectGroupComponent {
    static constexpr SlotHoverLayoutSettings publicHoverLayout{};
    unsigned countX{1},countY{1};
    double spaceX{},spaceY{};
    ObjectId templateId{};
    std::map<SlotGridCell,ObjectId> cells;
    double cellWidth{60},cellHeight{60};
    // Preserve the logical bytes of immutable pre-object-group packages.
    std::optional<SlotHoverLayoutSettings> hoverLayout;
    std::optional<PublicObjectGroupSettings> publicPrefab;
    bool fixedCells{};
    bool operator==(const ObjectGroupComponent&) const = default;
    bool hasAuthoredCells() const { return fixedCells || publicPrefab.has_value(); }
    bool usesGridHoverLayout() const { return hoverLayout && (hoverLayout->grid || publicPrefab.has_value()); }
    const SlotHoverLayoutSettings* effectiveHoverLayout() const {
        if (!hoverLayout) return nullptr;
        return publicPrefab && !hoverLayout->grid?&publicHoverLayout:&*hoverLayout;
    }
    bool normalizePublicHighlight() {
        if (!publicPrefab || !hoverLayout || !hoverLayout->valid()) return false;
        if (publicPrefab->hoverEnabled && *hoverLayout==publicHoverLayout) return false;
        publicPrefab->hoverEnabled=true;
        hoverLayout=publicHoverLayout;
        return true;
    }
    bool valid() const {
        const auto validAxis=[](unsigned count,double size,double space) {
            const auto last=count>1?double(count-1)*(size+space):0.0;
            const auto firstEdge=std::min(0.0,last)-size/2;
            const auto lastEdge=std::max(0.0,last)+size/2;
            return std::isfinite(last) && std::isfinite(firstEdge) && std::isfinite(lastEdge) &&
                std::isfinite(lastEdge-firstEdge);
        };
        const auto validHoverLayoutAxis=[&](unsigned count,double size,double space,double extraSpace) {
            if (count<=1) return true;
            const auto last=count>1?double(count-1)*(size+space):0.0;
            return std::isfinite(std::abs(last)+size+double(count-1)*extraSpace);
        };
        const auto* hover=effectiveHoverLayout();
        return
            (!fixedCells || !publicPrefab) &&
            (!publicPrefab || (hoverLayout && publicPrefab->valid())) &&
            (!hoverLayout || hoverLayout->valid()) && countX>=1 && countY>=1 && std::isfinite(spaceX) && std::isfinite(spaceY) &&
            std::isfinite(cellWidth) && std::isfinite(cellHeight) && cellWidth>0 && cellHeight>0 &&
            validAxis(countX,cellWidth,spaceX) && validAxis(countY,cellHeight,spaceY) &&
            (!fixedCells || (templateId && cells.size()==std::uint64_t(countX)*countY)) &&
            (!hover || (validHoverLayoutAxis(countX,cellWidth,spaceX,hover->extraSpacing) &&
                (!usesGridHoverLayout() || validHoverLayoutAxis(countY,cellHeight,spaceY,hover->extraSpacing))));
    }
};
using SlotGroupComponent=ObjectGroupComponent;
// A group can display its cells at a different scale and, optionally, show
// matching cells from another group without transferring their Item children.
struct SlotPresentationComponent {
    std::optional<ObjectId> sourceGroupId;
    bool sourceEnabled{};
    double itemScale{1.0};
    bool valid() const { return std::isfinite(itemScale) && itemScale>=0.1 && itemScale<=10.0 &&
        (!sourceGroupId || *sourceGroupId) && (!sourceEnabled || sourceGroupId.has_value()); }
    bool operator==(const SlotPresentationComponent&) const = default;
};
enum class IndicatorBarSource : std::uint32_t { Manual, Cpu, Gpu, Ram, Disk, Battery };
enum class IndicatorBarValueMode : std::uint32_t { Usage, Remaining };
enum class IndicatorBarDirection : std::uint32_t { LeftToRight, RightToLeft };
enum class IndicatorBarKind : std::uint32_t { Standard, Air, Experience };
struct IndicatorBarCell {
    ObjectId cellId{},emptyImageId{},filledImageId{};
    bool operator==(const IndicatorBarCell&) const = default;
};
struct IndicatorBarComponent {
    IndicatorBarKind kind{IndicatorBarKind::Standard};
    std::wstring emptyImagePath; // Air swaps this raster; old Experience scenes retain it until migration.
    IndicatorBarSource source{IndicatorBarSource::Manual};
    IndicatorBarValueMode valueMode{IndicatorBarValueMode::Usage};
    IndicatorBarDirection direction{IndicatorBarDirection::LeftToRight};
    std::wstring drive; // Empty selects the Windows system volume.
    double manualPercent{};
    std::vector<IndicatorBarCell> cells;
    bool operator==(const IndicatorBarComponent&) const = default;
    bool valid() const {
        if (kind>IndicatorBarKind::Experience || emptyImagePath.size()>32767 ||
            source>IndicatorBarSource::Battery || valueMode>IndicatorBarValueMode::Remaining ||
            direction>IndicatorBarDirection::RightToLeft || !std::isfinite(manualPercent) ||
            manualPercent<0 || manualPercent>100 || drive.size()>2) return false;
        return drive.empty() || (drive.size()==2 &&
            ((drive[0]>=L'A' && drive[0]<=L'Z') || (drive[0]>=L'a' && drive[0]<=L'z')) && drive[1]==L':');
    }
};
struct ClockComponent { bool operator==(const ClockComponent&) const = default; }; // Local wall time rotates only the presentation raster.
struct ClockTextComponent {
    bool use24Hour{};
    bool showAmPm{true};
    bool operator==(const ClockTextComponent&) const = default;
};
struct OutlineComponent {
    bool enabled{};
    OutlineOptions options;
    OutlineStyle resolved;
    bool operator==(const OutlineComponent&) const = default;
};
struct InputGroupComponent { bool operator==(const InputGroupComponent&) const = default; };
struct BasicComponents {
    std::optional<ImageComponent> image;
    std::optional<TextComponent> text;
    std::optional<RectangleComponent> rectangle;
    std::optional<OutlineComponent> outline;
    std::optional<LaunchAction> clickAction;
    std::optional<ChildSizeComponent> childSize;
    std::optional<EditExposureComponent> editExposure;
    std::optional<HoverSendComponent> hoverSend;
    std::optional<HoverReceiveComponent> hoverReceive;
    std::optional<AnimationComponent> animation;
    std::optional<HoverFeedbackComponent> hoverFeedback;
    std::optional<InputGroupComponent> inputGroup;
    std::optional<AudioPlaybackComponent> audioPlayback;
    std::optional<ParticlePlaybackComponent> particlePlayback;
};
struct CustomComponents {
    std::optional<SlotComponent> slot;
    std::optional<ItemComponent> item;
    std::optional<ObjectGroupComponent> objectGroup;
    std::optional<SlotPresentationComponent> slotPresentation;
    std::optional<IndicatorBarComponent> indicatorBar;
    std::optional<ClockComponent> clock;
    std::optional<ClockTextComponent> clockText;
};
inline bool validUpdateMsCombination(std::int32_t updateMs,bool gif,bool clock,bool clockText,
                                    IndicatorBarSource barSource) {
    const bool automaticBar=barSource!=IndicatorBarSource::Manual;
    if (!validObjectUpdateMs(updateMs)) return false;
    if (clock || clockText || automaticBar) {
        if (updateMs<=0) return false;
    }
    if (updateMs==-1) return true;
    if (updateMs==0) return gif && !clock && !clockText && !automaticBar;
    return !((barSource==IndicatorBarSource::Cpu || barSource==IndicatorBarSource::Gpu) && updateMs<1000);
}
inline void remapIndicatorBarReferences(IndicatorBarComponent& bar,const std::map<ObjectId,ObjectId>& ids) {
    const auto remap=[&](ObjectId& id) { if (const auto found=ids.find(id);found!=ids.end()) id=found->second; };
    for (auto& cell:bar.cells) {
        remap(cell.cellId); remap(cell.emptyImageId); remap(cell.filledImageId);
    }
}

struct SceneObject {
    ObjectId id{};
    std::wstring name;
    Object object;
    std::uint32_t inputPolicyVersion{1};
    BasicComponents basic;
    CustomComponents custom;
    std::set<ComponentType> disabledComponents;
    bool componentEnabled(ComponentType type) const { return !disabledComponents.contains(type); }
    std::shared_ptr<const PreparedText> preparedText;
    double textWidth{1},textHeight{24}; // Prepared logical DIP box; effects never move its centre.
    ItemComponent* item() { return custom.item?&*custom.item:nullptr; }
    const ItemComponent* item() const { return custom.item?&*custom.item:nullptr; }
    SlotComponent* slot() { return custom.slot?&*custom.slot:nullptr; }
    const SlotComponent* slot() const { return custom.slot?&*custom.slot:nullptr; }
    ObjectGroupComponent* slotGroup() { return custom.objectGroup?&*custom.objectGroup:nullptr; }
    const ObjectGroupComponent* slotGroup() const { return custom.objectGroup?&*custom.objectGroup:nullptr; }
    HoverSendComponent* hoverSend() { return basic.hoverSend?&*basic.hoverSend:nullptr; }
    const HoverSendComponent* hoverSend() const { return basic.hoverSend?&*basic.hoverSend:nullptr; }
    HoverReceiveComponent* hoverReceive() { return basic.hoverReceive?&*basic.hoverReceive:nullptr; }
    const HoverReceiveComponent* hoverReceive() const { return basic.hoverReceive?&*basic.hoverReceive:nullptr; }
    bool hoverDisplay() const { return basic.hoverReceive && hoverReceiveDisplays(basic.hoverReceive->kind); }
    std::shared_ptr<const DecodedImage> image() const { return basic.image?basic.image->image:nullptr; }
    static SceneObject create(ObjectId id=0) {
        SceneObject result; result.id=id;
        if (id) result.name=L"일반 객체 #"+std::to_wstring(id);
        return result;
    }
    static SceneObject createImage(ObjectId id=0) {
        auto result=create(id); result.basic.image.emplace();
        if (id) result.name=L"이미지 #"+std::to_wstring(id);
        return result;
    }
    static SceneObject createSlot(ObjectId id=0) {
        auto result=createImage(id); result.custom.slot.emplace(); result.basic.inputGroup.emplace(); result.object.loadOrder=1;
        result.object.width=result.object.height=60;
        result.basic.image->width=result.basic.image->height=60;
        if (id) result.name=L"슬롯 #"+std::to_wstring(id);
        return result;
    }
    static SceneObject createItem(ObjectId id=0) {
        auto result=createImage(id); result.custom.item.emplace(); result.object.loadOrder=2;
        if (id) result.name=L"실행 객체 #"+std::to_wstring(id);
        return result;
    }
    static SceneObject createGroup(ObjectId id=0) {
        auto result=create(id); result.custom.objectGroup.emplace();
        initializeObjectGroupInput(result.object);
        if (id) result.name=L"객체 묶음 #"+std::to_wstring(id);
        return result;
    }
};
// Preserve enabled component intent even while its resource or payload is empty.
inline bool structuralInputFallback(const SceneObject& object) {
    return object.custom.objectGroup && object.componentEnabled(ComponentType::ObjectGroup) &&
        !(object.basic.image && object.componentEnabled(ComponentType::Image)) &&
        !(object.basic.rectangle && object.componentEnabled(ComponentType::Rectangle)) &&
        !(object.basic.text && object.componentEnabled(ComponentType::Text)) &&
        !(object.basic.outline && object.componentEnabled(ComponentType::Outline) && object.basic.outline->enabled) &&
        !(object.basic.clickAction && object.componentEnabled(ComponentType::ClickAction)) &&
        !(object.basic.particlePlayback && object.componentEnabled(ComponentType::ParticlePlayback)) &&
        !(object.basic.hoverSend && object.componentEnabled(ComponentType::HoverSend)) &&
        !(object.custom.slot && object.componentEnabled(ComponentType::Slot)) &&
        !(object.custom.item && object.componentEnabled(ComponentType::Item)) &&
        !(object.custom.indicatorBar && object.componentEnabled(ComponentType::IndicatorBar)) &&
        !(object.basic.hoverReceive && object.componentEnabled(ComponentType::HoverReceive) &&
            hoverReceiveDisplays(object.basic.hoverReceive->kind));
}
inline bool validUpdateMsCombination(const SceneObject& object) {
    return validUpdateMsCombination(object.object.updateMs,
        object.basic.image && object.basic.image->animation.has_value(),
        object.custom.clock.has_value(),object.custom.clockText.has_value(),
        object.custom.indicatorBar?object.custom.indicatorBar->source:IndicatorBarSource::Manual);
}
template<class Objects> inline bool ownsSlot(const Objects& objects,ObjectId id) {
    for (const auto& object:objects) if (object.id==id) return object.custom.slot.has_value();
    return false;
}
template<class Objects> inline bool activeSlot(const Objects& objects,ObjectId id) {
    for (const auto& object:objects) if (object.id==id)
        return object.custom.slot.has_value() && object.componentEnabled(ComponentType::Slot);
    return false;
}
template<class Objects> inline bool activeItem(const Objects& objects,ObjectId id) {
    for (const auto& object:objects) if (object.id==id)
        return object.custom.item.has_value() && object.componentEnabled(ComponentType::Item);
    return false;
}
template<class Objects> inline bool ownsItem(const Objects& objects,ObjectId id) {
    for (const auto& object:objects) if (object.id==id) return object.custom.item.has_value();
    return false;
}
template<class Objects> inline bool ownsObjectGroup(const Objects& objects,ObjectId id) {
    for (const auto& object:objects) if (object.id==id) return object.custom.objectGroup.has_value();
    return false;
}
template<class Objects> inline bool ownsSlot(const Objects& objects,const std::map<ObjectId,std::size_t>& indices,ObjectId id) {
    const auto found=indices.find(id);
    return found!=indices.end() && objects[found->second].custom.slot.has_value();
}
template<class Objects> inline bool activeSlot(const Objects& objects,const std::map<ObjectId,std::size_t>& indices,ObjectId id) {
    const auto found=indices.find(id);
    return found!=indices.end() && objects[found->second].custom.slot &&
        objects[found->second].componentEnabled(ComponentType::Slot);
}
template<class Objects> inline bool ownsObjectGroup(const Objects& objects,const std::map<ObjectId,std::size_t>& indices,ObjectId id) {
    const auto found=indices.find(id);
    return found!=indices.end() && objects[found->second].custom.objectGroup.has_value();
}
template<class Objects> inline std::optional<ObjectId> slotItem(const Objects& objects,const ObjectGraph& graph,ObjectId slot) {
    if (!ownsSlot(objects,slot)) return {};
    for (const auto child:graph.children(slot)) if (ownsItem(objects,child)) return child;
    return {};
}
template<class Objects> inline std::optional<ObjectId> slotItem(const Objects& objects,const ObjectGraph& graph,
    const std::map<ObjectId,std::size_t>& indices,ObjectId slot) {
    const auto owner=indices.find(slot);
    if (owner==indices.end() || !objects[owner->second].custom.slot) return {};
    for (const auto child:graph.children(slot)) {
        const auto found=indices.find(child);
        if (found!=indices.end() && objects[found->second].custom.item) return child;
    }
    return {};
}
template<class Objects> inline std::optional<ObjectId> itemSlot(const Objects& objects,const ObjectGraph& graph,ObjectId item) {
    if (!ownsItem(objects,item)) return {};
    const auto parent=graph.parent(item);
    return parent && ownsSlot(objects,*parent)?parent:std::nullopt;
}
template<class Objects> inline std::optional<ObjectId> itemSlot(const Objects& objects,const ObjectGraph& graph,
    const std::map<ObjectId,std::size_t>& indices,ObjectId item) {
    const auto found=indices.find(item);
    if (found==indices.end() || !objects[found->second].custom.item) return {};
    const auto parent=graph.parent(item);
    if (!parent) return {};
    const auto owner=indices.find(*parent);
    return owner!=indices.end() && objects[owner->second].custom.slot?parent:std::nullopt;
}
template<class Objects> inline ObjectId interactionOwner(const Objects& objects,const ObjectGraph& graph,ObjectId id) {
    for (std::optional<ObjectId> current=id;current;current=graph.parent(*current)) {
        const auto object=std::find_if(objects.begin(),objects.end(),[&](const auto& value){return value.id==*current;});
        if (object==objects.end()) break;
        if (object->basic.inputGroup && object->componentEnabled(ComponentType::InputGroup)) return *current;
    }
    return id;
}
template<class Objects> inline ObjectId interactionOwner(const Objects& objects,const ObjectGraph& graph,
    const std::map<ObjectId,std::size_t>& indices,ObjectId id) {
    for (std::optional<ObjectId> current=id;current;current=graph.parent(*current)) {
        const auto found=indices.find(*current);if (found==indices.end()) break;
        const auto& object=objects[found->second];
        if (object.basic.inputGroup && object.componentEnabled(ComponentType::InputGroup)) return *current;
    }
    return id;
}
template<class Objects> inline bool graphInputAllowed(const Objects& objects,const ObjectGraph& graph,ObjectId id,PointerTarget purpose) {
    if (!graph.contains(id)) return false;
    const auto owner=interactionOwner(objects,graph,id);
    const auto object=std::find_if(objects.begin(),objects.end(),[&](const auto& value){return value.id==owner;});
    if (object==objects.end() || !objectAcceptsPointer(object->object,purpose)) return false;
    return true;
}

template<class Objects> inline bool graphInputAllowed(const Objects& objects,const ObjectGraph& graph,
    const std::map<ObjectId,std::size_t>& indices,ObjectId id,PointerTarget purpose) {
    if (!graph.contains(id)) return false;
    const auto object=indices.find(interactionOwner(objects,graph,indices,id));
    if (object==indices.end() || !objectAcceptsPointer(objects[object->second].object,purpose)) return false;
    return true;
}

// Old component size fields are wire-format mirrors, not independent runtime
// options. Only this object's values are synchronized; children keep their size.
template<class Components>
inline void setObjectSizeFields(Object& transform,Components& basic,double width,double height,bool explicitSize,bool fixedText) {
    transform.width=width;transform.height=height;
    transform.sizeExplicit=transform.sizeExplicit || explicitSize;
    if (basic.image) { basic.image->width=width;basic.image->height=height; }
    if (basic.rectangle) { basic.rectangle->width=width;basic.rectangle->height=height; }
    if (basic.text) {
        if (fixedText) basic.text->sizeMode=TextSizeMode::Fixed;
        if (basic.text->sizeMode==TextSizeMode::Fixed) {
            basic.text->width=width;basic.text->height=height;
        }
    }
}
inline void setObjectSize(SceneObject& value,double width,double height,bool explicitSize=true,bool fixedText=false) {
    setObjectSizeFields(value.object,value.basic,width,height,explicitSize,fixedText);
    if (value.basic.text && value.basic.text->sizeMode==TextSizeMode::Fixed) {
        value.textWidth=width;value.textHeight=height;
    }
}
inline void synchronizeObjectSize(SceneObject& value) {
    auto width=value.object.width,height=value.object.height;
    if (!value.object.sizeExplicit) {
        if (value.basic.image) {
            // A pending original-size import must retain zero until decode.
            if ((!value.basic.image->width || !value.basic.image->height) && !value.image()) return;
            width=value.basic.image->displayWidth();height=value.basic.image->displayHeight();
        } else if (value.basic.rectangle) { width=value.basic.rectangle->width;height=value.basic.rectangle->height; }
        else if (value.basic.text && value.basic.text->sizeMode==TextSizeMode::Fixed) { width=value.basic.text->width;height=value.basic.text->height; }
    }
    setObjectSize(value,width,height,false);
}
inline void normalizeSceneObjectTransform(SceneObject& value) {
    const auto width=value.object.width,height=value.object.height;
    normalizeObjectTransform(value.object);
    if (width==value.object.width && height==value.object.height) return;
    // A pending image still needs its original-size sentinel until decoded.
    if (!value.object.sizeExplicit && value.basic.image && !value.image() &&
        (!value.basic.image->width || !value.basic.image->height)) return;
    setObjectSize(value,value.object.width,value.object.height,false);
}
inline Object sceneLocalTransform(const SceneObject& object) {
    return object.object;
}
inline std::optional<Geometry> objectGeometry(const SceneObject& value,const Object& world,const Screen& screen) {
    if (value.custom.indicatorBar && !value.basic.image && !value.basic.rectangle && !value.basic.text) return {};
    if (value.basic.rectangle && value.basic.rectangle->fillViewport) return rectangleGeometry(*value.basic.rectangle,world,screen);
    return geometry(world,value.object.width,value.object.height,screen);
}
inline std::wstring defaultObjectName(const SceneObject& object) {
    if (object.custom.item) return L"실행 객체 #"+std::to_wstring(object.id);
    if (object.custom.slot) return L"슬롯 #"+std::to_wstring(object.id);
    if (object.custom.objectGroup) return L"객체 묶음 #"+std::to_wstring(object.id);
    if (object.hoverDisplay()) return L"호버 표시 #"+std::to_wstring(object.id);
    if (object.basic.text) return L"텍스트 #"+std::to_wstring(object.id);
    if (object.basic.image) return L"이미지 #"+std::to_wstring(object.id);
    return L"일반 객체 #"+std::to_wstring(object.id);
}
inline std::wstring objectDisplayName(const SceneObject& object) {
    return object.name.empty()?defaultObjectName(object):object.name;
}
}
