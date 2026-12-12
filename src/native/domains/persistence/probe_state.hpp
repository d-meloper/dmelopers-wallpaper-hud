#pragma once
#include "native/domains/scene/scene_object.hpp"
#include "core/outline.hpp"
#include "core/responsive_layout.hpp"
#include "state_identity.hpp"
#include "native/asset_particle_state.hpp"
#include "native/domains/audio/audio_playlist.hpp"
#include <windows.h>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
namespace hud {
inline constexpr std::uint32_t sceneFormatVersion=62;
using ImageVisualMap=std::map<std::wstring,ImageVisualTransform>;

struct SavedImage {
    std::wstring path;
    double width{},height{};
    std::optional<double> animationSpeed;
    double cropTop{},cropBottom{},cropLeft{},cropRight{};
    unsigned pixelGrid{};
    ImageShadow shadow;
    ImageFilterMode filterMode{ImageFilterMode::Smooth};
    ImageNineSlice nineSlice;
    double offsetX{},offsetY{},scale{1}; // Transient projection of shared image visuals.
    bool flipX{},flipY{};
    ImageColorFill colorFill;
};
struct SavedBasicComponents {
    std::optional<SavedImage> image;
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
struct SavedObject {
    std::uint64_t id{};
    Object transform;
    std::uint32_t inputPolicyVersion{1};
    std::wstring name;
    SavedBasicComponents basic;
    CustomComponents custom;
    std::set<ComponentType> disabledComponents;
    bool componentEnabled(ComponentType type) const { return !disabledComponents.contains(type); }
    SavedObject()=default;
    SavedObject(ObjectId id,Object transform,std::wstring path,LaunchAction action,double speed=1.0)
        : id(id),transform(transform) {
        basic.image=SavedImage{std::move(path),0,0,speed};
        basic.clickAction=std::move(action);
        custom.item.emplace();
    }
    const ItemComponent* item() const { return custom.item?&*custom.item:nullptr; }
    ItemComponent* item() { return custom.item?&*custom.item:nullptr; }
};
inline bool validUpdateMsCombination(const SavedObject& object) {
    return validUpdateMsCombination(object.transform.updateMs,
        object.basic.image && object.basic.image->animationSpeed.has_value(),
        object.custom.clock.has_value(),object.custom.clockText.has_value(),
        object.custom.indicatorBar?object.custom.indicatorBar->source:IndicatorBarSource::Manual);
}
inline std::pair<double,double> savedObjectSize(const SavedObject& object) {
    if (object.transform.sizeExplicit) return {object.transform.width,object.transform.height};
    if (object.basic.image) return {object.basic.image->width>0?object.basic.image->width:64,object.basic.image->height>0?object.basic.image->height:64};
    if (object.basic.rectangle) return {object.basic.rectangle->width,object.basic.rectangle->height};
    if (object.basic.text && object.basic.text->sizeMode==TextSizeMode::Fixed) return {object.basic.text->width,object.basic.text->height};
    return {object.transform.width,object.transform.height};
}
inline SavedObject saveObject(const SceneObject& object) {
    SavedObject result; result.id=object.id; result.transform=object.object; result.name=object.name;
    result.custom=object.custom; result.disabledComponents=object.disabledComponents; result.inputPolicyVersion=object.inputPolicyVersion;
    result.basic.text=object.basic.text;
    result.basic.rectangle=object.basic.rectangle;
    result.basic.outline=object.basic.outline;
    result.basic.clickAction=object.basic.clickAction;
    result.basic.childSize=object.basic.childSize;
    result.basic.editExposure=object.basic.editExposure;
    result.basic.hoverSend=object.basic.hoverSend;
    result.basic.hoverReceive=object.basic.hoverReceive;
    result.basic.animation=object.basic.animation;
    result.basic.hoverFeedback=object.basic.hoverFeedback;
    result.basic.inputGroup=object.basic.inputGroup;
    result.basic.audioPlayback=object.basic.audioPlayback;
    result.basic.particlePlayback=object.basic.particlePlayback;
    if (object.basic.image) {
        const auto& visual=*object.basic.image;
        result.basic.image=SavedImage{visual.path,visual.width,visual.height,
            visual.animation?std::optional(visual.animation->playback.speed):std::nullopt,
            visual.cropTop,visual.cropBottom,visual.cropLeft,visual.cropRight,visual.pixelGrid,visual.shadow,visual.filterMode,visual.nineSlice,
            visual.offsetX,visual.offsetY,visual.scale,visual.flipX,visual.flipY,visual.colorFill};
    }
    const auto size=savedObjectSize(result);result.transform.width=size.first;result.transform.height=size.second;
    if (result.basic.image) { result.basic.image->width=size.first;result.basic.image->height=size.second; }
    if (result.basic.rectangle) { result.basic.rectangle->width=size.first;result.basic.rectangle->height=size.second; }
    if (result.basic.text && result.basic.text->sizeMode==TextSizeMode::Fixed) { result.basic.text->width=size.first;result.basic.text->height=size.second; }
    return result;
}
inline SceneObject restoreObject(const SavedObject& object) {
    auto result=SceneObject::create(object.id); result.object=object.transform; result.custom=object.custom; result.name=object.name;
    result.disabledComponents=object.disabledComponents; result.inputPolicyVersion=object.inputPolicyVersion;
    result.basic.text=object.basic.text;
    result.basic.rectangle=object.basic.rectangle;
    result.basic.outline=object.basic.outline;
    result.basic.clickAction=object.basic.clickAction;
    result.basic.childSize=object.basic.childSize;
    result.basic.editExposure=object.basic.editExposure;
    result.basic.hoverSend=object.basic.hoverSend;
    result.basic.hoverReceive=object.basic.hoverReceive;
    result.basic.animation=object.basic.animation;
    result.basic.hoverFeedback=object.basic.hoverFeedback;
    result.basic.inputGroup=object.basic.inputGroup;
    result.basic.audioPlayback=object.basic.audioPlayback;
    result.basic.particlePlayback=object.basic.particlePlayback;
    if (object.basic.text) {
        result.textWidth=object.basic.text->sizeMode==TextSizeMode::Fixed?object.basic.text->width:object.basic.text->fontSize;
        result.textHeight=object.basic.text->sizeMode==TextSizeMode::Fixed?object.basic.text->height:object.basic.text->fontSize;
    }
    if (object.basic.image) {
        result.basic.image.emplace();
        auto& image=*result.basic.image;
        image.path=object.basic.image->path; image.width=object.basic.image->width; image.height=object.basic.image->height;
        image.cropTop=object.basic.image->cropTop; image.cropBottom=object.basic.image->cropBottom;
        image.cropLeft=object.basic.image->cropLeft; image.cropRight=object.basic.image->cropRight;
        image.pixelGrid=object.basic.image->pixelGrid;
        image.shadow=object.basic.image->shadow;
        image.filterMode=object.basic.image->filterMode;
        image.nineSlice=object.basic.image->nineSlice;
        image.flipX=object.basic.image->flipX;image.flipY=object.basic.image->flipY;
        image.colorFill=object.basic.image->colorFill;
        image.offsetX=object.basic.image->offsetX;image.offsetY=object.basic.image->offsetY;image.scale=object.basic.image->scale;
        if (object.basic.image->animationSpeed) { image.animation.emplace(); image.animation->playback.speed=*object.basic.image->animationSpeed; }
    }
    const auto size=savedObjectSize(object);result.object.width=size.first;result.object.height=size.second;
    synchronizeObjectSize(result);
    return result;
}
struct ProbeState {
    std::vector<SavedObject> objects;
    // Image visual adjustment is owned once per image identity. SavedImage's
    // matching scalars are compatibility/projection values, never the owner.
    ImageVisualMap imageVisuals;
    std::vector<AssetParticleDefinition> particleDefinitions;
    std::vector<ParticleEventBinding> eventBindings;
    AudioSceneState audio;
    std::uint64_t selectedId{};
    bool topmost{};
    unsigned framesPerSecond{60};
    std::vector<ObjectLink> links;
    unsigned settingsTab{};
    std::optional<ObjectId> selectedHighlight;
    // Asset instance provenance belongs to the materialized workspace, not the UI.
    std::string libraryMetadata;
    std::optional<ResponsiveLayout> responsiveLayout;
    // Workspace identity/allocator are independent of package stable IDs.
    std::string sceneId;
    std::uint64_t generation{};
    ObjectId nextObjectId{1};
};
inline ImageVisualTransform imageVisualFor(const ImageVisualMap& visuals,std::wstring_view path) {
    const auto found=visuals.find(imageVisualIdentity(path));
    return found==visuals.end()?ImageVisualTransform{}:found->second;
}
inline void projectImageVisuals(ProbeState& state) {
    for (auto& object:state.objects) if (object.basic.image) {
        const auto value=imageVisualFor(state.imageVisuals,object.basic.image->path);
        object.basic.image->offsetX=value.offsetX;
        object.basic.image->offsetY=value.offsetY;
        object.basic.image->scale=value.scale;
    }
}
void pruneImageVisuals(ProbeState& state);
// Resolve object-local scalar styles only at state-edit/load boundaries.
// Renderers consume this cached projection and own no shared option registry.
inline HRESULT resolveObjectOutlines(ProbeState& state) {
    for (auto& object:state.objects) if (object.basic.outline) {
        auto& outline=*object.basic.outline;
        if (!outline.options.value.valid()) return E_INVALIDARG;
        outline.resolved=outline.options.value;
    }
    return S_OK;
}
enum class StateDomainStatus { Missing, Available, Corrupt, Incompatible, RecoveryRequired };
struct ProbeStateLoad {
    HRESULT code{S_OK};
    bool found{};
    ProbeState state;
    StateDomainStatus status{StateDomainStatus::Missing};
    bool writable{true};
    std::vector<std::string> diagnostics;
};
struct ProbeStateSave {
    std::uint64_t sequence{};
    HRESULT code{S_OK};
    std::uint64_t generation{};
    std::string sceneId;
    bool superseded{}; // Admitted, replaced before I/O; never a durable success.
};
ProbeStateLoad loadProbeState(const std::filesystem::path& path);
HRESULT saveProbeState(const std::filesystem::path& path,const ProbeState& state);
HRESULT saveVerifiedProbeState(const std::filesystem::path& path,const ProbeState& state);
HRESULT encodeProbeState(const ProbeState& state,std::vector<unsigned char>& bytes);
void validateSavedObjects(const ProbeState& state);
bool sameSavedObject(const SavedObject& left,const SavedObject& right);
class PersistenceSystem;
using ProbeStateStore=PersistenceSystem;
}
