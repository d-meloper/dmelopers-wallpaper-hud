#pragma once
#include "native/domains/rendering/shadow_options.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <variant>

namespace hud {
enum class TextSizeMode : std::uint32_t { Automatic, Fixed };
enum class TextAlignment : std::uint32_t { Start, Centre, End };
enum class TextOverflow : std::uint32_t { Clip, Ellipsis };
struct TextFont {
    std::wstring family{L"Segoe UI"};
    std::wstring path; // Empty selects a system font; otherwise a managed font resource.
    std::string hash; // SHA-256 of the complete imported file.
    std::uint32_t faceIndex{};
    bool operator==(const TextFont&) const = default;
};
struct TextOutline {
    bool enabled{};
    double width{2},opacity{1};
    std::uint32_t color{};
    bool operator==(const TextOutline&) const = default;
};
using TextShadow=ShadowOptions;
inline bool validTextString(const std::wstring& value) {
    if (value.size()>32767 || value.find(L'\0')!=value.npos) return false;
    for (std::size_t i=0;i<value.size();++i) {
        const auto c=static_cast<unsigned>(value[i]);
        if (c>=0xd800 && c<=0xdbff) {
            if (++i>=value.size() || value[i]<0xdc00 || value[i]>0xdfff) return false;
        } else if (c>=0xdc00 && c<=0xdfff) return false;
    }
    return true;
}
struct TextComponent {
    std::wstring content{L"텍스트"};
    TextFont font;
    double fontSize{24};
    std::uint32_t weight{400};
    bool italic{},underline{},strikeout{},smooth{true};
    double characterSpacing{},lineSpacing{}; // DIP tracking; 0 uses natural line metrics, otherwise a font-size multiple.
    TextSizeMode sizeMode{TextSizeMode::Automatic};
    double width{320},height{96};
    bool wrap{true};
    TextAlignment horizontal{TextAlignment::Centre},vertical{TextAlignment::Centre};
    TextOverflow overflow{TextOverflow::Clip};
    std::uint32_t color{0xffffff};
    double opacity{1};
    TextOutline outline;
    TextShadow shadow;
    bool valid() const {
        const auto finite=[](double v){return std::isfinite(v);};
        const auto alpha=[&](double v){return finite(v) && v>=0 && v<=1;};
        const auto extent=[&](double v){return finite(v) && v>=0 && v<=4096;};
        const bool hash=font.path.empty()?font.hash.empty():font.hash.size()==64 &&
            std::all_of(font.hash.begin(),font.hash.end(),[](char c){return (c>='0'&&c<='9') || (c>='a'&&c<='f');});
        return validTextString(content) && validTextString(font.family) && !font.family.empty() &&
            validTextString(font.path) && hash && font.faceIndex<=65535 &&
            finite(fontSize) && fontSize>0 && fontSize<=4096 && weight>=100 && weight<=900 &&
            finite(characterSpacing) && characterSpacing>=-4096 && characterSpacing<=4096 &&
            finite(lineSpacing) && lineSpacing>=0 && lineSpacing<=16 &&
            static_cast<unsigned>(sizeMode)<=1 && finite(width) && finite(height) && width>0 && height>0 &&
            width<=1048576 && height<=1048576 && static_cast<unsigned>(horizontal)<=2 &&
            static_cast<unsigned>(vertical)<=2 && static_cast<unsigned>(overflow)<=1 && color<=0xffffff && alpha(opacity) &&
            extent(outline.width) && outline.color<=0xffffff && alpha(outline.opacity) &&
            shadow.valid();
    }
    bool operator==(const TextComponent&) const = default;
};
inline bool textHasVisiblePaint(const TextComponent& text) {
    return text.opacity>0 || (text.outline.enabled && text.outline.opacity>0) ||
        (text.shadow.enabled && text.shadow.opacity>0);
}
enum class TextProperty {
    Content,Font,FontSize,Weight,Italic,Underline,Strikeout,Smooth,CharacterSpacing,LineSpacing,
    SizeMode,Width,Height,Wrap,Horizontal,Vertical,Overflow,Color,Opacity,
    OutlineEnabled,OutlineWidth,OutlineColor,OutlineOpacity,
    ShadowEnabled,ShadowColor,ShadowOpacity,ShadowBlur,ShadowAngle,ShadowDistance,ShadowSpread
};
using TextValue=std::variant<std::wstring,TextFont,double,std::uint32_t,bool>;
struct TextPatch { TextProperty property; TextValue value; };

inline TextValue textPropertyValue(const TextComponent& value,TextProperty property) {
    switch(property) {
    case TextProperty::Content:return value.content;
    case TextProperty::Font:return value.font;
    case TextProperty::FontSize:return value.fontSize;
    case TextProperty::Weight:return value.weight;
    case TextProperty::Italic:return value.italic;
    case TextProperty::Underline:return value.underline;
    case TextProperty::Strikeout:return value.strikeout;
    case TextProperty::Smooth:return value.smooth;
    case TextProperty::CharacterSpacing:return value.characterSpacing;
    case TextProperty::LineSpacing:return value.lineSpacing;
    case TextProperty::SizeMode:return static_cast<std::uint32_t>(value.sizeMode);
    case TextProperty::Width:return value.width;
    case TextProperty::Height:return value.height;
    case TextProperty::Wrap:return value.wrap;
    case TextProperty::Horizontal:return static_cast<std::uint32_t>(value.horizontal);
    case TextProperty::Vertical:return static_cast<std::uint32_t>(value.vertical);
    case TextProperty::Overflow:return static_cast<std::uint32_t>(value.overflow);
    case TextProperty::Color:return value.color;
    case TextProperty::Opacity:return value.opacity;
    case TextProperty::OutlineEnabled:return value.outline.enabled;
    case TextProperty::OutlineWidth:return value.outline.width;
    case TextProperty::OutlineColor:return value.outline.color;
    case TextProperty::OutlineOpacity:return value.outline.opacity;
    case TextProperty::ShadowEnabled:return value.shadow.enabled;
    case TextProperty::ShadowColor:return value.shadow.color;
    case TextProperty::ShadowOpacity:return value.shadow.opacity;
    case TextProperty::ShadowBlur:return value.shadow.blur;
    case TextProperty::ShadowAngle:return value.shadow.angle;
    case TextProperty::ShadowDistance:return value.shadow.distance;
    case TextProperty::ShadowSpread:return value.shadow.spread;
    }
    return false;
}

inline bool applyTextPatch(TextComponent& target,const TextPatch& patch) {
    auto next=target;
    try {
        switch(patch.property) {
        case TextProperty::Content:next.content=std::get<std::wstring>(patch.value);break;
        case TextProperty::Font:next.font=std::get<TextFont>(patch.value);break;
        case TextProperty::FontSize:next.fontSize=std::get<double>(patch.value);break;
        case TextProperty::Weight:next.weight=std::get<std::uint32_t>(patch.value);break;
        case TextProperty::Italic:next.italic=std::get<bool>(patch.value);break;
        case TextProperty::Underline:next.underline=std::get<bool>(patch.value);break;
        case TextProperty::Strikeout:next.strikeout=std::get<bool>(patch.value);break;
        case TextProperty::Smooth:next.smooth=std::get<bool>(patch.value);break;
        case TextProperty::CharacterSpacing:next.characterSpacing=std::get<double>(patch.value);break;
        case TextProperty::LineSpacing:next.lineSpacing=std::get<double>(patch.value);break;
        case TextProperty::SizeMode:next.sizeMode=static_cast<TextSizeMode>(std::get<std::uint32_t>(patch.value));break;
        case TextProperty::Width:next.width=std::get<double>(patch.value);break;
        case TextProperty::Height:next.height=std::get<double>(patch.value);break;
        case TextProperty::Wrap:next.wrap=std::get<bool>(patch.value);break;
        case TextProperty::Horizontal:next.horizontal=static_cast<TextAlignment>(std::get<std::uint32_t>(patch.value));break;
        case TextProperty::Vertical:next.vertical=static_cast<TextAlignment>(std::get<std::uint32_t>(patch.value));break;
        case TextProperty::Overflow:next.overflow=static_cast<TextOverflow>(std::get<std::uint32_t>(patch.value));break;
        case TextProperty::Color:next.color=std::get<std::uint32_t>(patch.value);break;
        case TextProperty::Opacity:next.opacity=std::get<double>(patch.value);break;
        case TextProperty::OutlineEnabled:next.outline.enabled=std::get<bool>(patch.value);break;
        case TextProperty::OutlineWidth:next.outline.width=std::get<double>(patch.value);break;
        case TextProperty::OutlineColor:next.outline.color=std::get<std::uint32_t>(patch.value);break;
        case TextProperty::OutlineOpacity:next.outline.opacity=std::get<double>(patch.value);break;
        case TextProperty::ShadowEnabled:next.shadow.enabled=std::get<bool>(patch.value);break;
        case TextProperty::ShadowColor:next.shadow.color=std::get<std::uint32_t>(patch.value);break;
        case TextProperty::ShadowOpacity:next.shadow.opacity=std::get<double>(patch.value);break;
        case TextProperty::ShadowBlur:next.shadow.blur=std::get<double>(patch.value);break;
        case TextProperty::ShadowAngle:if (!next.shadow.setAngle(std::get<double>(patch.value))) return false;break;
        case TextProperty::ShadowDistance:next.shadow.distance=std::get<double>(patch.value);break;
        case TextProperty::ShadowSpread:next.shadow.spread=std::get<double>(patch.value);break;
        default:return false;
        }
    } catch (const std::bad_variant_access&) { return false; }
    if (!next.valid()) return false;
    target=std::move(next); return true;
}
}
