#pragma once
#include "native/domains/scene/scene_object.hpp"
#include <cerrno>
#include <cwctype>
#include <limits>
#include <sstream>
#include <variant>

namespace hud {
// A field patch never carries the other controls' drafts or a stale component.
enum class ProjectProperty { Name,ItemName,Width,Height,Dynamic,LeftClickAllowed,DragAllowed,RightClickAllowed,Hover,Parents,Children,
    Active,DragEnabled,DragSnapAlways,UpdateMs,X,Y,Scale,Rotation,Position,BehindDesktopIcons,Sorting,Order,Outline,
    RectangleWidth,RectangleHeight,Color,Opacity,FillViewport,ClickType,ClickPath,ClickConfirm,ImagePath,Playback,
    ImageCropTop,ImageCropBottom,ImageCropLeft,ImageCropRight,ImagePixelGrid,
    CountX,CountY,SpaceX,SpaceY,HoverTargets,HoverReceiveKind,HoverDisplayMode,GroupTemplate,
    ClockUse24Hour,ClockShowAmPm,
    OutlineColor,OutlineWidth,
    BarSource,BarValueMode,BarDirection,BarDrive,BarManualPercent,
    AnimationShowEase,AnimationShowDelay,AnimationShowDuration,
    AnimationValueEase,AnimationValueDelay,AnimationValueDuration,
    AnimationReleaseEase,AnimationReleaseDelay,AnimationReleaseDuration,
    PivotX,PivotY,ChildSizeChildId,ChildSizeWidthEnabled,ChildSizeHeightEnabled,
    ChildSizeWidthOffset,ChildSizeHeightOffset,
    ImageOffsetX,ImageOffsetY,ImageScale,
    GroupHoverRadius,GroupHoverExtraSpacing,
    AnimationShowStartScale,AnimationReleaseEndScale,ImageFlipX,ImageFlipY,
    HoverFeedbackScaleEnabled,HoverFeedbackScale,HoverFeedbackEnterEase,HoverFeedbackEnterDelay,HoverFeedbackEnterDuration,
    HoverFeedbackExitEase,HoverFeedbackExitDelay,HoverFeedbackExitDuration,HoverFeedbackPivotX,HoverFeedbackPivotY,HoverFeedbackOutlineEnabled,
    ItemTooltipEnabled,ItemTooltipDisplayId,ItemTooltipTextId,ItemTooltipOffsetX,ItemTooltipOffsetY,ItemTooltipMargin,
    HoverFeedbackOutlineColor,HoverFeedbackOutlineWidth,
    HoverFeedbackPressEnabled,HoverFeedbackPressScale,HoverFeedbackPressEase,HoverFeedbackPressDelay,HoverFeedbackPressDuration,
    HoverFeedbackClickEnabled,HoverFeedbackClickScale,HoverFeedbackClickExpandEase,HoverFeedbackClickExpandDelay,HoverFeedbackClickExpandDuration,
    HoverFeedbackClickReturnEase,HoverFeedbackClickReturnDelay,HoverFeedbackClickReturnDuration,TransparentClickThrough,
    BlockEditInput };
using ProjectPropertyValue=std::variant<bool,double,std::int64_t,std::uint64_t,std::wstring,
    ObjectPosition,SortingLayer,hud::Ease,ResizePivotX,ResizePivotY,std::vector<ObjectId>,
    IndicatorBarSource,IndicatorBarValueMode,IndicatorBarDirection>;
struct ProjectPatchProperty { ProjectProperty property; ProjectPropertyValue value; };
inline bool continuousProjectProperty(ProjectProperty field) {
    switch (field) {
    case ProjectProperty::Width: case ProjectProperty::Height: case ProjectProperty::X: case ProjectProperty::Y:
    case ProjectProperty::Scale: case ProjectProperty::Rotation: case ProjectProperty::Order: case ProjectProperty::OutlineWidth:
    case ProjectProperty::AnimationShowDelay: case ProjectProperty::AnimationShowDuration:
    case ProjectProperty::AnimationValueDelay: case ProjectProperty::AnimationValueDuration:
    case ProjectProperty::AnimationReleaseDelay: case ProjectProperty::AnimationReleaseDuration:
    case ProjectProperty::AnimationShowStartScale: case ProjectProperty::AnimationReleaseEndScale:
    case ProjectProperty::RectangleWidth: case ProjectProperty::RectangleHeight: case ProjectProperty::Opacity:
    case ProjectProperty::Playback: case ProjectProperty::ImageCropTop: case ProjectProperty::ImageCropBottom:
    case ProjectProperty::ImageCropLeft: case ProjectProperty::ImageCropRight:
    case ProjectProperty::ImageOffsetX: case ProjectProperty::ImageOffsetY: case ProjectProperty::ImageScale:
    case ProjectProperty::CountX: case ProjectProperty::CountY: case ProjectProperty::SpaceX: case ProjectProperty::SpaceY:
    case ProjectProperty::GroupHoverRadius: case ProjectProperty::GroupHoverExtraSpacing:
    case ProjectProperty::HoverFeedbackScale: case ProjectProperty::HoverFeedbackOutlineWidth:
    case ProjectProperty::HoverFeedbackEnterDelay: case ProjectProperty::HoverFeedbackEnterDuration:
    case ProjectProperty::HoverFeedbackExitDelay: case ProjectProperty::HoverFeedbackExitDuration:
    case ProjectProperty::HoverFeedbackPressScale: case ProjectProperty::HoverFeedbackClickScale:
    case ProjectProperty::HoverFeedbackPressDelay: case ProjectProperty::HoverFeedbackPressDuration:
    case ProjectProperty::HoverFeedbackClickExpandDelay: case ProjectProperty::HoverFeedbackClickExpandDuration:
    case ProjectProperty::HoverFeedbackClickReturnDelay: case ProjectProperty::HoverFeedbackClickReturnDuration:
    case ProjectProperty::ItemTooltipOffsetX: case ProjectProperty::ItemTooltipOffsetY: case ProjectProperty::ItemTooltipMargin:
    case ProjectProperty::ChildSizeWidthOffset: case ProjectProperty::ChildSizeHeightOffset: return true;
    default: return false;
    }
}
inline std::wstring propertyTrim(std::wstring value) {
    const auto first=value.find_first_not_of(L" \t\r\n");
    return first==value.npos?std::wstring{}:value.substr(first,value.find_last_not_of(L" \t\r\n")-first+1);
}
// Input conversion only; the project edit owner still validates domain values.
inline std::optional<ProjectPatchProperty> parseProjectProperty(ProjectProperty field,std::wstring input,std::wstring& error) {
    const auto patch=[&](auto value)->std::optional<ProjectPatchProperty> { return ProjectPatchProperty{field,std::move(value)}; };
    switch (field) {
    case ProjectProperty::Name: case ProjectProperty::ItemName: case ProjectProperty::ClickPath: case ProjectProperty::ImagePath:
        return patch(std::move(input));
    default: break;
    }
    auto raw=propertyTrim(std::move(input)),key=raw;
    std::transform(key.begin(),key.end(),key.begin(),[](wchar_t c){return std::towlower(c);});
    switch (field) {
    case ProjectProperty::OutlineWidth: case ProjectProperty::HoverFeedbackOutlineWidth: {
        error=L"Outline 굵기는 짧은 변 대비 0.1~32% 사이의 숫자로 입력하세요. 소수점도 사용할 수 있습니다.";
        if (raw.find(L'.')==raw.npos) std::replace(raw.begin(),raw.end(),L',',L'.');
        wchar_t* end{};errno=0;
        const auto width=std::wcstod(raw.c_str(),&end);
        if (errno || end==raw.c_str() || *end || !validOutlineWidthInput(width)) return {};
        return patch(width);
    }
    case ProjectProperty::UpdateMs: {
        error=L"-1 또는 0~86400000 사이의 정수 밀리초를 입력하세요.";
        if (raw.empty()) return {};
        if (raw==L"-1") return patch(std::int64_t{-1});
        std::uint64_t interval{};
        for (const auto c:raw) {
            if (c<L'0' || c>L'9' || interval>(std::uint64_t(maxObjectUpdateMs)-std::uint64_t(c-L'0'))/10) return {};
            interval=interval*10+std::uint64_t(c-L'0');
        }
        return patch(static_cast<std::int64_t>(interval));
    }
    case ProjectProperty::ImagePixelGrid:
        error=L"0, 16, 64 중 픽셀 격자를 입력하세요.";
        if (key==L"0" || key==L"16" || key==L"64") return patch(static_cast<std::uint64_t>(std::wcstoull(key.c_str(),nullptr,10)));
        return {};
    case ProjectProperty::ClickType:
        error=L"text/file/folder/application/object 중 하나를 입력하세요.";
        if (key==L"0" || key==L"text") return patch(std::uint64_t{0});
        if (key==L"1" || key==L"file") return patch(std::uint64_t{1});
        if (key==L"2" || key==L"folder") return patch(std::uint64_t{2});
        if (key==L"3" || key==L"application") return patch(std::uint64_t{3});
        if (key==L"4" || key==L"object") return patch(std::uint64_t{4});
        return {};
    case ProjectProperty::HoverDisplayMode:
        error=L"호버 객체 따라가기, 호버 객체 X 따라가기 또는 제자리 표시를 입력하세요.";
        if (key==L"0" || key==L"follow-hovered" || key==L"호버 객체 따라가기") return patch(std::uint64_t{0});
        if (key==L"1" || key==L"fixed" || key==L"제자리 표시") return patch(std::uint64_t{1});
        if (key==L"2" || key==L"follow-hovered-x" || key==L"호버 객체 x 따라가기") return patch(std::uint64_t{2});
        return {};
    case ProjectProperty::HoverReceiveKind:
        error=L"수신만, 호버 표시 또는 슬롯 실행 객체 텍스트 표시를 입력하세요.";
        if (key==L"0" || key==L"receive-only" || key==L"수신만") return patch(std::uint64_t{0});
        if (key==L"1" || key==L"hover-display" || key==L"호버 표시") return patch(std::uint64_t{1});
        if (key==L"2" || key==L"slot-item-text" || key==L"슬롯 실행 객체 텍스트 표시" ||
            key==L"슬롯 아이템 텍스트 표시") return patch(std::uint64_t{2});
        return {};
    case ProjectProperty::BarSource:
        error=L"수동 / CPU / GPU / RAM / 디스크 / 배터리를 입력하세요.";
        if (key==L"manual" || key==L"수동" || key==L"0") return patch(IndicatorBarSource::Manual);
        if (key==L"cpu" || key==L"1") return patch(IndicatorBarSource::Cpu);
        if (key==L"gpu" || key==L"2") return patch(IndicatorBarSource::Gpu);
        if (key==L"ram" || key==L"메모리" || key==L"3") return patch(IndicatorBarSource::Ram);
        if (key==L"disk" || key==L"디스크" || key==L"4") return patch(IndicatorBarSource::Disk);
        if (key==L"battery" || key==L"배터리" || key==L"5") return patch(IndicatorBarSource::Battery);
        return {};
    case ProjectProperty::BarValueMode:
        error=L"사용량 / 잔량을 입력하세요.";
        if (key==L"usage" || key==L"사용량" || key==L"0") return patch(IndicatorBarValueMode::Usage);
        if (key==L"remaining" || key==L"잔량" || key==L"1") return patch(IndicatorBarValueMode::Remaining);
        return {};
    case ProjectProperty::BarDirection:
        error=L"왼쪽에서 오른쪽 / 오른쪽에서 왼쪽을 입력하세요.";
        if (key==L"left-to-right" || key==L"왼쪽에서 오른쪽" || key==L"0") return patch(IndicatorBarDirection::LeftToRight);
        if (key==L"right-to-left" || key==L"오른쪽에서 왼쪽" || key==L"1") return patch(IndicatorBarDirection::RightToLeft);
        return {};
    case ProjectProperty::BarDrive:
        error=L"시스템 볼륨은 비우고, 다른 드라이브는 C: 형식으로 입력하세요.";
        if (key.empty() || key==L"system" || key==L"시스템 볼륨") return patch(std::wstring{});
        if (raw.size()==2 && ((raw[0]>=L'A' && raw[0]<=L'Z') || (raw[0]>=L'a' && raw[0]<=L'z')) && raw[1]==L':') return patch(raw);
        return {};
    case ProjectProperty::BarManualPercent: {
        error=L"0~100 사이의 유한한 백분율을 입력하세요.";
        if (raw.find(L'.')==raw.npos) std::replace(raw.begin(),raw.end(),L',',L'.');
        wchar_t* end{}; errno=0; const auto number=std::wcstod(raw.c_str(),&end);
        if (errno || end==raw.c_str() || *end || !std::isfinite(number) || number<0 || number>100) return {};
        return patch(number);
    }
    case ProjectProperty::Active: case ProjectProperty::DragEnabled: case ProjectProperty::DragSnapAlways:
    case ProjectProperty::BehindDesktopIcons: case ProjectProperty::Outline: case ProjectProperty::LeftClickAllowed: case ProjectProperty::DragAllowed: case ProjectProperty::RightClickAllowed:
    case ProjectProperty::ImageFlipX: case ProjectProperty::ImageFlipY:
    case ProjectProperty::TransparentClickThrough:
    case ProjectProperty::Hover: case ProjectProperty::Dynamic: case ProjectProperty::ClickConfirm: case ProjectProperty::FillViewport:
    case ProjectProperty::ClockUse24Hour: case ProjectProperty::ClockShowAmPm:
    case ProjectProperty::BlockEditInput:
    case ProjectProperty::ChildSizeWidthEnabled: case ProjectProperty::ChildSizeHeightEnabled:
    case ProjectProperty::HoverFeedbackScaleEnabled: case ProjectProperty::HoverFeedbackOutlineEnabled:
    case ProjectProperty::HoverFeedbackPressEnabled: case ProjectProperty::HoverFeedbackClickEnabled:
    case ProjectProperty::ItemTooltipEnabled:
        error=L"0 또는 1을 입력하세요.";
        if (key==L"1" || key==L"true" || key==L"on" || key==L"켜짐" || key==L"허용") return patch(true);
        if (key==L"0" || key==L"false" || key==L"off" || key==L"꺼짐" || key==L"잠금" || key==L"비활성") return patch(false);
        return {};
    case ProjectProperty::Position:
        error=L"바탕화면 / 기본 / 최상단을 입력하세요.";
        if (key==L"0" || key==L"desktop" || key==L"바탕화면" || key==L"바탕화면 고정") return patch(ObjectPosition::Desktop);
        if (key==L"1" || key==L"normal" || key==L"기본" || key==L"일반") return patch(ObjectPosition::Normal);
        if (key==L"2" || key==L"topmost" || key==L"최상단") return patch(ObjectPosition::Topmost);
        return {};
    case ProjectProperty::PivotX: case ProjectProperty::HoverFeedbackPivotX:
        error=L"왼쪽 / 가운데 / 오른쪽을 입력하세요.";
        if (key==L"0" || key==L"left" || key==L"왼쪽") return patch(ResizePivotX::Left);
        if (key==L"1" || key==L"center" || key==L"centre" || key==L"가운데" || key==L"중앙") return patch(ResizePivotX::Center);
        if (key==L"2" || key==L"right" || key==L"오른쪽") return patch(ResizePivotX::Right);
        return {};
    case ProjectProperty::PivotY: case ProjectProperty::HoverFeedbackPivotY:
        error=L"위 / 가운데 / 아래를 입력하세요.";
        if (key==L"0" || key==L"top" || key==L"위") return patch(ResizePivotY::Top);
        if (key==L"1" || key==L"center" || key==L"centre" || key==L"가운데" || key==L"중앙") return patch(ResizePivotY::Center);
        if (key==L"2" || key==L"bottom" || key==L"아래") return patch(ResizePivotY::Bottom);
        return {};
    case ProjectProperty::Sorting:
        error=L"유효한 Sorting Layer를 입력하세요.";
        if (key==L"0" || key==L"desktop" || key==L"바탕화면") return patch(SortingLayer::Desktop);
        if (key==L"1" || key==L"inventory" || key==L"인벤토리") return patch(SortingLayer::Inventory);
        if (key==L"2" || key==L"desktop-highlight" || key==L"바탕화면 하이라이트") return patch(SortingLayer::DesktopHighlight);
        if (key==L"3" || key==L"inventory-highlight" || key==L"인벤토리 하이라이트") return patch(SortingLayer::InventoryHighlight);
        return {};
    case ProjectProperty::Order:
        error=L"ORDER_MANAGED: 표시 순서는 자동 관리합니다. 앞으로·뒤로 이동 명령을 사용하세요.";
        return {};
    case ProjectProperty::Parents: case ProjectProperty::Children: case ProjectProperty::HoverTargets: {
        std::replace(raw.begin(),raw.end(),L',',L' '); std::wistringstream stream(raw); std::wstring word;
        std::vector<ObjectId> ids; error=L"연결할 객체 ID를 입력하세요.";
        while (stream>>word) {
            std::uint64_t id{};
            for (const auto c:word) { if (c<L'0' || c>L'9' || id>(UINT64_MAX-std::uint64_t(c-L'0'))/10) return {}; id=id*10+std::uint64_t(c-L'0'); }
            if (std::find(ids.begin(),ids.end(),id)==ids.end()) ids.push_back(id);
        }
        if (field==ProjectProperty::Parents && ids.size()>1) return {};
        return patch(std::move(ids));
    }
    case ProjectProperty::Color: case ProjectProperty::OutlineColor: case ProjectProperty::HoverFeedbackOutlineColor: {
        if (raw.starts_with(L'#')) raw.erase(0,1);
        error=L"#RRGGBB 형식의 색상을 입력하세요."; if (raw.size()!=6) return {};
        std::uint64_t colour{};
        for (auto c:raw) { c=static_cast<wchar_t>(std::towlower(c));
            if (!((c>=L'0' && c<=L'9') || (c>=L'a' && c<=L'f'))) return {};
            colour=colour*16+(c<=L'9'?c-L'0':c-L'a'+10); }
        return patch(colour);
    }
    case ProjectProperty::GroupTemplate: case ProjectProperty::CountX: case ProjectProperty::CountY:
    case ProjectProperty::GroupHoverRadius:
    case ProjectProperty::ChildSizeChildId:
    case ProjectProperty::ItemTooltipDisplayId: case ProjectProperty::ItemTooltipTextId: {
        error=L"유효한 정수를 입력하세요.";
        if ((field==ProjectProperty::ChildSizeChildId || field==ProjectProperty::ItemTooltipDisplayId || field==ProjectProperty::ItemTooltipTextId) &&
            (key.empty() || key==L"none" || key==L"연결 없음")) return patch(UINT64_MAX);
        if (raw.empty()) return {};
        std::uint64_t value{};
        for (const auto c:raw) { if (c<L'0' || c>L'9' || value>(UINT64_MAX-std::uint64_t(c-L'0'))/10) return {}; value=value*10+std::uint64_t(c-L'0'); }
        return patch(value);
    }
    default: {
        error=L"유효한 숫자를 입력하세요.";
        if (raw.find(L'.')==raw.npos) std::replace(raw.begin(),raw.end(),L',',L'.');
        wchar_t* end{}; errno=0; const auto value=std::wcstod(raw.c_str(),&end);
        if (errno || end==raw.c_str() || *end || !std::isfinite(value)) return {};
        if (field==ProjectProperty::ImageScale && !validImageVisualScale(value)) {
            error=L"0 이상의 유한한 이미지 배율을 입력하세요.";
            return {};
        }
        if (field==ProjectProperty::AnimationShowStartScale && !(value>0 && value<=1)) {
            error=L"등장 시작 배율은 0보다 크고 1 이하여야 합니다.";return {};
        }
        if (field==ProjectProperty::AnimationReleaseEndScale && !(value>=0 && value<=1)) {
            error=L"표시 종료 배율은 0 이상 1 이하여야 합니다.";return {};
        }
        if (field==ProjectProperty::HoverFeedbackPressScale && !(value>0 && value<=1)) {
            error=L"눌림 배율은 0보다 크고 1 이하여야 합니다.";return {};
        }
        if (field==ProjectProperty::HoverFeedbackClickScale && value<1) {
            error=L"클릭 반동 배율은 1 이상이어야 합니다.";return {};
        }
        if (field==ProjectProperty::HoverFeedbackEnterEase || field==ProjectProperty::HoverFeedbackExitEase ||
            field==ProjectProperty::HoverFeedbackPressEase || field==ProjectProperty::HoverFeedbackClickExpandEase ||
            field==ProjectProperty::HoverFeedbackClickReturnEase ||
            field==ProjectProperty::AnimationShowEase || field==ProjectProperty::AnimationValueEase ||
            field==ProjectProperty::AnimationReleaseEase) {
            if (value<0 || value>static_cast<unsigned>(hud::Ease::OutBack) || std::floor(value)!=value) return {};
            return patch(static_cast<hud::Ease>(static_cast<unsigned>(value)));
        }
        return patch(value);
    }
    }
}
// Shared patch adapters keep native single-field edits and batch commands on
// the same component-owned values; Item never duplicates feedback settings.
inline bool patchHoverFeedback(HoverFeedbackComponent& value,const ProjectPatchProperty& patch) {
    auto next=value;
    const auto set=[&]<class T>(T& field) { const auto* supplied=std::get_if<T>(&patch.value);if (!supplied) return false;field=*supplied;return true; };
    bool assigned=false;
    switch (patch.property) {
    case ProjectProperty::HoverFeedbackScaleEnabled:assigned=set(next.scaleEnabled);break;
    case ProjectProperty::HoverFeedbackScale:assigned=set(next.scale);break;
    case ProjectProperty::HoverFeedbackPressEnabled:assigned=set(next.pressEnabled);break;
    case ProjectProperty::HoverFeedbackPressScale:assigned=set(next.pressScale);break;
    case ProjectProperty::HoverFeedbackPressEase:assigned=set(next.press.ease);break;
    case ProjectProperty::HoverFeedbackPressDelay:assigned=set(next.press.delayMs);break;
    case ProjectProperty::HoverFeedbackPressDuration:assigned=set(next.press.durationMs);break;
    case ProjectProperty::HoverFeedbackClickEnabled:assigned=set(next.clickEnabled);break;
    case ProjectProperty::HoverFeedbackClickScale:assigned=set(next.clickScale);break;
    case ProjectProperty::HoverFeedbackClickExpandEase:assigned=set(next.clickExpand.ease);break;
    case ProjectProperty::HoverFeedbackClickExpandDelay:assigned=set(next.clickExpand.delayMs);break;
    case ProjectProperty::HoverFeedbackClickExpandDuration:assigned=set(next.clickExpand.durationMs);break;
    case ProjectProperty::HoverFeedbackClickReturnEase:assigned=set(next.clickReturn.ease);break;
    case ProjectProperty::HoverFeedbackClickReturnDelay:assigned=set(next.clickReturn.delayMs);break;
    case ProjectProperty::HoverFeedbackClickReturnDuration:assigned=set(next.clickReturn.durationMs);break;
    case ProjectProperty::HoverFeedbackOutlineEnabled:assigned=set(next.outlineEnabled);break;
    case ProjectProperty::HoverFeedbackOutlineColor:
        if (const auto* color=std::get_if<std::uint64_t>(&patch.value);color && *color<=0xffffff) {
            next.outlineStyle.color=static_cast<std::uint32_t>(*color);assigned=true;
        }break;
    case ProjectProperty::HoverFeedbackOutlineWidth:
        if (const auto* width=std::get_if<double>(&patch.value);width && validOutlineWidthInput(*width)) {
            next.outlineStyle.width=*width;assigned=true;
        }break;
    case ProjectProperty::HoverFeedbackEnterEase:assigned=set(next.enter.ease);break;
    case ProjectProperty::HoverFeedbackEnterDelay:assigned=set(next.enter.delayMs);break;
    case ProjectProperty::HoverFeedbackEnterDuration:assigned=set(next.enter.durationMs);break;
    case ProjectProperty::HoverFeedbackExitEase:assigned=set(next.exit.ease);break;
    case ProjectProperty::HoverFeedbackExitDelay:assigned=set(next.exit.delayMs);break;
    case ProjectProperty::HoverFeedbackExitDuration:assigned=set(next.exit.durationMs);break;
    case ProjectProperty::HoverFeedbackPivotX:
        if (const auto* pivot=std::get_if<ResizePivotX>(&patch.value)) {next.pivotX=static_cast<unsigned>(*pivot);assigned=true;}break;
    case ProjectProperty::HoverFeedbackPivotY:
        if (const auto* pivot=std::get_if<ResizePivotY>(&patch.value)) {next.pivotY=static_cast<unsigned>(*pivot);assigned=true;}break;
    default:return false;
    }
    if (!assigned || !next.valid()) return false;
    value=next;return true;
}
inline bool patchItemTooltip(ItemTooltipOptions& value,const ProjectPatchProperty& patch) {
    auto next=value;
    const auto set=[&]<class T>(T& field) { const auto* supplied=std::get_if<T>(&patch.value);if (!supplied) return false;field=*supplied;return true; };
    bool assigned=false;
    switch (patch.property) {
    case ProjectProperty::ItemTooltipEnabled:assigned=set(next.enabled);break;
    case ProjectProperty::ItemTooltipOffsetX:assigned=set(next.offsetX);break;
    case ProjectProperty::ItemTooltipOffsetY:assigned=set(next.offsetY);break;
    case ProjectProperty::ItemTooltipMargin:assigned=set(next.margin);break;
    case ProjectProperty::ItemTooltipDisplayId: case ProjectProperty::ItemTooltipTextId:
        if (const auto* id=std::get_if<std::uint64_t>(&patch.value)) {
            (patch.property==ProjectProperty::ItemTooltipDisplayId?next.displayObjectId:next.textObjectId)=*id==UINT64_MAX?0:*id;
            assigned=true;
        }break;
    default:return false;
    }
    if (!assigned || !next.valid()) return false;
    value=next;return true;
}
}
