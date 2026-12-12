#pragma once
#include "native/domains/persistence/probe_state.hpp"
#include <array>
#include <string_view>
#include <variant>

namespace hud {
enum class ComponentCategory { Basic, Custom };
enum class ComponentOperation { Add, Update, Remove, SetEnabled };
struct ComponentDescriptor {
    ComponentType type;
    ComponentCategory category;
    const wchar_t* name;
    const char* commandKey;
    const char* jsonKey;
    const char* capability;
    bool addable{true},editable{true},removable{true};
    std::optional<ComponentType> requiredBasic;
};
inline constexpr std::array<ComponentDescriptor,21> componentDescriptors{{
    {ComponentType::Image,ComponentCategory::Basic,L"이미지","image","image","static-images"},
    {ComponentType::Text,ComponentCategory::Basic,L"텍스트","text","text","text-components"},
    {ComponentType::Rectangle,ComponentCategory::Basic,L"사각형","rectangle","rectangle","solid-rectangles"},
    {ComponentType::Outline,ComponentCategory::Basic,L"Outline","outline","outline",nullptr},
    {ComponentType::ClickAction,ComponentCategory::Basic,L"클릭 동작","click-action","clickAction","object-click-actions"},
    {ComponentType::ChildSize,ComponentCategory::Basic,L"자식 크기 연결","child-size","childSize","child-size-binding"},
    {ComponentType::EditExposure,ComponentCategory::Basic,L"노출 객체","edit-exposure","editExposure","edit-exposure-component"},
    {ComponentType::HoverSend,ComponentCategory::Basic,L"호버 호출 보내기","hover-send","hoverSend","hover-calls"},
    {ComponentType::HoverReceive,ComponentCategory::Basic,L"호버 호출 받기","hover-receive","hoverReceive","hover-calls"},
    {ComponentType::Animation,ComponentCategory::Basic,L"애니메이션","animation","animation","animation-component"},
    {ComponentType::InputGroup,ComponentCategory::Basic,L"입력 묶음","input-group","inputGroup","input-group",true,false,true},
    {ComponentType::HoverFeedback,ComponentCategory::Basic,L"마우스 강조","hover-feedback","hoverFeedback","hover-feedback"},
    {ComponentType::AudioPlayback,ComponentCategory::Basic,L"오디오 재생","audio-playback","audioPlayback","audio-playback"},
    {ComponentType::ParticlePlayback,ComponentCategory::Basic,L"파티클 재생","particle-playback","particlePlayback","asset-particles"},
    {ComponentType::Slot,ComponentCategory::Custom,L"슬롯","slot","slot","slot-components"},
    {ComponentType::Item,ComponentCategory::Custom,L"실행 객체","item","item","launch-items"},
    {ComponentType::ObjectGroup,ComponentCategory::Custom,L"객체 묶음","object-group","objectGroup","slot-groups"},
    {ComponentType::SlotPresentation,ComponentCategory::Custom,L"슬롯 표시","slot-presentation","slotPresentation","slot-presentation"},
    {ComponentType::IndicatorBar,ComponentCategory::Custom,L"표시 막대","indicator-bar","indicatorBar","indicator-bars"},
    {ComponentType::Clock,ComponentCategory::Custom,L"시계","clock","clock","wall-clock-face",true,true,true,ComponentType::Image},
    {ComponentType::ClockText,ComponentCategory::Custom,L"시계 텍스트","clock-text","clockText","wall-clock-text",true,true,true,ComponentType::Text}
}};
// Saved component IDs remain stable when a component is retired.
constexpr bool completeComponentDescriptors() {
    constexpr std::array<unsigned,2> retiredBasicIds{7,11};
    if (componentDescriptors.size()!=
        static_cast<unsigned>(ComponentType::BasicEnd)-static_cast<unsigned>(ComponentType::Image)-retiredBasicIds.size()+
        static_cast<unsigned>(ComponentType::CustomEnd)-static_cast<unsigned>(ComponentType::Slot)) return false;
    for (const auto& descriptor:componentDescriptors) {
        const auto value=static_cast<unsigned>(descriptor.type);
        const bool basic=value>=static_cast<unsigned>(ComponentType::Image) &&
            value<static_cast<unsigned>(ComponentType::BasicEnd) &&
            std::find(retiredBasicIds.begin(),retiredBasicIds.end(),value)==retiredBasicIds.end();
        const bool custom=value>=static_cast<unsigned>(ComponentType::Slot) && value<static_cast<unsigned>(ComponentType::CustomEnd);
        if ((!basic && !custom) || (descriptor.category==ComponentCategory::Basic)!=basic ||
            !descriptor.commandKey || !*descriptor.commandKey || !descriptor.jsonKey || !*descriptor.jsonKey ||
            (!descriptor.capability && descriptor.type!=ComponentType::Outline)) return false;
        for (const auto& other:componentDescriptors) if (&other!=&descriptor &&
            (other.type==descriptor.type || std::string_view(other.commandKey)==descriptor.commandKey ||
                std::string_view(other.jsonKey)==descriptor.jsonKey)) return false;
    }
    return true;
}
static_assert(completeComponentDescriptors());
inline const ComponentDescriptor* componentDescriptor(ComponentType type) {
    const auto found=std::find_if(componentDescriptors.begin(),componentDescriptors.end(),
        [type](const auto& descriptor){return descriptor.type==type;});
    return found==componentDescriptors.end()?nullptr:&*found;
}
inline const char* componentTypeKey(ComponentType type) {
    const auto* descriptor=componentDescriptor(type);
    return descriptor?descriptor->commandKey:"unknown";
}
inline const char* componentJsonKey(ComponentType type) {
    const auto* descriptor=componentDescriptor(type);
    return descriptor?descriptor->jsonKey:"unknown";
}
namespace component_contract_detail {
template<class ObjectType>
inline bool hasAttachedComponent(const ObjectType& object,ComponentType type) {
    switch(type) {
    case ComponentType::Image:return object.basic.image.has_value();
    case ComponentType::Text:return object.basic.text.has_value();
    case ComponentType::Rectangle:return object.basic.rectangle.has_value();
    case ComponentType::Outline:return object.basic.outline.has_value();
    case ComponentType::ClickAction:return object.basic.clickAction.has_value();
    case ComponentType::ChildSize:return object.basic.childSize.has_value();
    case ComponentType::EditExposure:return object.basic.editExposure.has_value();
    case ComponentType::HoverSend:return object.basic.hoverSend.has_value();
    case ComponentType::HoverReceive:return object.basic.hoverReceive.has_value();
    case ComponentType::Animation:return object.basic.animation.has_value();
    case ComponentType::InputGroup:return object.basic.inputGroup.has_value();
    case ComponentType::HoverFeedback:return object.basic.hoverFeedback.has_value();
    case ComponentType::AudioPlayback:return object.basic.audioPlayback.has_value();
    case ComponentType::ParticlePlayback:return object.basic.particlePlayback.has_value();
    case ComponentType::Slot:return object.custom.slot.has_value();
    case ComponentType::Item:return object.custom.item.has_value();
    case ComponentType::ObjectGroup:return object.custom.objectGroup.has_value();
    case ComponentType::SlotPresentation:return object.custom.slotPresentation.has_value();
    case ComponentType::IndicatorBar:return object.custom.indicatorBar.has_value();
    case ComponentType::Clock:return object.custom.clock.has_value();
    case ComponentType::ClockText:return object.custom.clockText.has_value();
    }
    return false;
}
}

inline bool hasComponent(const SavedObject& object,ComponentType type) {
    return component_contract_detail::hasAttachedComponent(object,type);
}
inline bool hasComponent(const SceneObject& object,ComponentType type) {
    return component_contract_detail::hasAttachedComponent(object,type);
}
using ComponentValue=std::variant<std::monostate,SavedImage,TextComponent,RectangleComponent,OutlineComponent,
    LaunchAction,ChildSizeComponent,EditExposureComponent,HoverSendComponent,HoverReceiveComponent,AnimationComponent,HoverFeedbackComponent,InputGroupComponent,AudioPlaybackComponent,ParticlePlaybackComponent,
    SlotComponent,ItemComponent,ObjectGroupComponent,SlotPresentationComponent,IndicatorBarComponent,ClockComponent,ClockTextComponent,bool>;

template<class ObjectType> inline bool validDisabledComponents(const ObjectType& object) {
    return std::all_of(object.disabledComponents.begin(),object.disabledComponents.end(),
        [&](ComponentType type) { return componentDescriptor(type) && hasComponent(object,type); });
}
inline std::optional<std::wstring> componentSetupReason(const ProbeState& state,const SavedObject& object,ComponentType type) {
    const auto exists=[&](ObjectId id){return std::any_of(state.objects.begin(),state.objects.end(),[id](const auto& value){return value.id==id;});};
    switch(type) {
    case ComponentType::AudioPlayback:
        if (!object.basic.audioPlayback || (object.basic.audioPlayback->path.empty() && object.basic.audioPlayback->playlistId.empty())) return L"오디오 파일이 필요합니다.";
        return {};
    case ComponentType::ParticlePlayback:return {}; // Missing targets are diagnosed only when play is requested.
    case ComponentType::Item:
        if ((!object.basic.image || object.basic.image->path.empty()) && !object.basic.text && !object.basic.rectangle)
            return L"이미지·텍스트·사각형 중 시각 요소가 필요합니다.";
        if (object.custom.item && object.custom.item->tooltip && object.custom.item->tooltip->enabled) {
            const auto& tooltip=*object.custom.item->tooltip;
            if (!tooltip.displayObjectId || !tooltip.textObjectId || !exists(tooltip.displayObjectId) || !exists(tooltip.textObjectId))
                return L"실행 객체 이름을 표시할 객체와 Text 객체 연결이 필요합니다.";
            const auto text=std::find_if(state.objects.begin(),state.objects.end(),[&](const auto& value){return value.id==tooltip.textObjectId;});
            if (text==state.objects.end() || !text->basic.text || !text->componentEnabled(ComponentType::Text))
                return L"이름 표시 대상에 활성화된 Text 컴포넌트가 필요합니다.";
            const auto descendant=[&](ObjectId child,ObjectId parent) {
                std::set<ObjectId> visited;
                while (child && visited.insert(child).second) {
                    if (child==parent) return true;
                    const auto edge=std::find_if(state.links.begin(),state.links.end(),[&](const auto& value){return value.child==child;});
                    if (edge==state.links.end()) break;
                    child=edge->parent;
                }
                return false;
            };
            if (!descendant(tooltip.textObjectId,tooltip.displayObjectId)) return L"Text 객체는 표시 객체 자신 또는 그 하위 객체여야 합니다.";
            if (descendant(object.id,tooltip.displayObjectId)) return L"툴팁 표시 객체가 실행 객체의 조상이면 따라가기 순환이 생깁니다.";
        }
        return {};
    case ComponentType::HoverFeedback:
        return {};
    case ComponentType::ObjectGroup:
        if (!object.custom.objectGroup || !object.custom.objectGroup->templateId ||
            !exists(object.custom.objectGroup->templateId)) return L"원본 객체 연결이 필요합니다.";
        if (object.custom.objectGroup->templateId==object.id) return L"자기 자신을 복제 원본으로 지정할 수 없습니다.";
        for (auto parent=object.id;parent;) {
            const auto link=std::find_if(state.links.begin(),state.links.end(),[parent](const auto& edge){return edge.child==parent;});
            if (link==state.links.end()) break;
            parent=link->parent;
            if (parent==object.custom.objectGroup->templateId) return L"조상을 복제 원본으로 지정할 수 없습니다.";
        }
        if (!object.custom.objectGroup->countX || !object.custom.objectGroup->countY ||
            object.custom.objectGroup->cells.size()!=std::size_t(object.custom.objectGroup->countX)*object.custom.objectGroup->countY ||
            !object.custom.objectGroup->cells.contains({0,0}) ||
            (!object.custom.objectGroup->hasAuthoredCells() &&
                object.custom.objectGroup->cells.at({0,0})!=object.custom.objectGroup->templateId))
            return L"묶음 칸 구성이 필요합니다.";
        for (const auto& [cell,id]:object.custom.objectGroup->cells) if (!exists(id) ||
            cell.x>=object.custom.objectGroup->countX || cell.y>=object.custom.objectGroup->countY)
            return L"묶음 칸 참조를 다시 설정해야 합니다.";
        return {};
    case ComponentType::SlotPresentation:
        if (!object.custom.slotPresentation || !object.custom.objectGroup)
            return L"슬롯 표시에는 객체 묶음이 필요합니다.";
        if (!object.custom.slotPresentation->valid()) return L"슬롯 표시 설정을 확인하세요.";
        if (object.custom.slotPresentation->sourceEnabled) {
            const auto source=object.custom.slotPresentation->sourceGroupId;
            if (!source || *source==object.id || !exists(*source))
                return L"표시 원본 묶음을 연결하세요.";
        }
        return {};
    case ComponentType::HoverSend: {
        if (!object.basic.hoverSend || object.basic.hoverSend->targetIds.empty())
            return L"호버 호출 대상 ID가 필요합니다.";
        for (const auto id:object.basic.hoverSend->targetIds) {
            const auto target=std::find_if(state.objects.begin(),state.objects.end(),[id](const auto& candidate){return candidate.id==id;});
            if (target==state.objects.end()) return L"호버 호출 대상이 없습니다.";
            if (!target->basic.hoverReceive) return L"대상에 호버 호출 받기가 필요합니다.";
        }
        return {};
    }
    case ComponentType::HoverReceive: {
        if (!object.basic.hoverReceive || object.basic.hoverReceive->kind==HoverReceiveKind::ReceiveOnly) return {};
        const bool itemText=object.basic.hoverReceive->kind==HoverReceiveKind::SlotItemTextDisplay;
        if (itemText && !object.basic.text) return L"슬롯 실행 객체 이름을 표시할 텍스트 컴포넌트가 필요합니다.";
        if (!itemText && (!object.basic.image || object.basic.image->path.empty()) && !object.basic.text && !object.basic.rectangle)
            return L"이미지·텍스트·사각형 중 시각 요소가 필요합니다.";
        bool cyclic=false;
        for (const auto& candidate:state.objects) if (candidate.basic.hoverSend &&
            std::find(candidate.basic.hoverSend->targetIds.begin(),candidate.basic.hoverSend->targetIds.end(),object.id)!=candidate.basic.hoverSend->targetIds.end()) {
            if (itemText && !candidate.custom.slot) continue;
            if (object.basic.hoverReceive->mode==HoverDisplayMode::Fixed) return {};
            ObjectId ancestor=candidate.id;
            std::set<ObjectId> visited;
            while (ancestor && visited.insert(ancestor).second) {
                if (ancestor==object.id) break;
                const auto link=std::find_if(state.links.begin(),state.links.end(),[ancestor](const auto& value) { return value.child==ancestor; });
                ancestor=link==state.links.end()?0:link->parent;
            }
            if (!ancestor || ancestor!=object.id) return {};
            cyclic=true;
        }
        if (cyclic) return L"호버 객체 따라가기가 순환 관계를 만듭니다.";
        return itemText?L"호버 호출을 보낼 슬롯 객체 연결이 필요합니다.":
            L"호버 호출을 보낼 객체 연결이 필요합니다.";
    }
    case ComponentType::IndicatorBar:
        if (!object.custom.indicatorBar || object.custom.indicatorBar->cells.empty()) return L"표시 막대 셀 연결이 필요합니다.";
        for (const auto& cell:object.custom.indicatorBar->cells)
            if (!cell.cellId || !cell.filledImageId || !exists(cell.cellId) ||
                (cell.emptyImageId && !exists(cell.emptyImageId)) || !exists(cell.filledImageId))
                return L"표시 막대 셀 참조를 다시 설정해야 합니다.";
        return {};
    case ComponentType::Clock:
        if (!object.basic.image || object.basic.image->path.empty() ||
            (object.basic.image->pixelGrid!=16 && object.basic.image->pixelGrid!=64))
            return L"16×16 또는 64×64 이미지 설정이 필요합니다.";
        return {};
    case ComponentType::ClockText:
        if (!object.basic.text) return L"텍스트 컴포넌트가 필요합니다.";
        return {};
    default:return {};
    }
}
}
