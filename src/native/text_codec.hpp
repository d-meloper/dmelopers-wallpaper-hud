#pragma once
#include "native/domains/scene/text_component.hpp"
#include "third_party/nlohmann/json.hpp"
#include <windows.h>

namespace hud {
inline std::string textUtf8(const std::wstring& value) {
    if (value.empty()) return {};
    const auto size=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,value.data(),static_cast<int>(value.size()),nullptr,0,nullptr,nullptr);
    if (!size) throw E_INVALIDARG;
    std::string result(size,'\0');
    if (!WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,value.data(),static_cast<int>(value.size()),result.data(),size,nullptr,nullptr)) throw E_INVALIDARG;
    return result;
}
inline std::wstring textWide(const std::string& value) {
    if (value.empty()) return {};
    if (value.size()>131068) throw E_INVALIDARG;
    const auto size=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,value.data(),static_cast<int>(value.size()),nullptr,0);
    if (!size) throw E_INVALIDARG;
    std::wstring result(size,L'\0');
    if (!MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,value.data(),static_cast<int>(value.size()),result.data(),size)) throw E_INVALIDARG;
    return result;
}
inline nlohmann::json textJson(const TextComponent& t) {
    return {{"content",textUtf8(t.content)},
        {"font",{{"family",textUtf8(t.font.family)},{"path",textUtf8(t.font.path)},{"hash",t.font.hash},{"faceIndex",t.font.faceIndex}}},
        {"fontSize",t.fontSize},{"weight",t.weight},{"italic",t.italic},{"underline",t.underline},{"strikeout",t.strikeout},
        {"smooth",t.smooth},{"characterSpacing",t.characterSpacing},{"lineSpacing",t.lineSpacing},
        {"sizeMode",static_cast<unsigned>(t.sizeMode)},{"width",t.width},{"height",t.height},{"wrap",t.wrap},
        {"horizontal",static_cast<unsigned>(t.horizontal)},{"vertical",static_cast<unsigned>(t.vertical)},
        {"overflow",static_cast<unsigned>(t.overflow)},{"color",t.color},{"opacity",t.opacity},
        {"outline",{{"enabled",t.outline.enabled},{"width",t.outline.width},{"color",t.outline.color},{"opacity",t.outline.opacity}}},
        {"shadow",{{"enabled",t.shadow.enabled},{"color",t.shadow.color},{"opacity",t.shadow.opacity},
        {"blur",t.shadow.blur},{"angle",t.shadow.angle},{"distance",t.shadow.distance},{"spread",t.shadow.spread}}}};
}
inline std::uint32_t textJsonUnsigned(const nlohmann::json& j) {
    if (!j.is_number_integer() || j.get<std::int64_t>()<0 || j.get<std::uint64_t>()>UINT32_MAX) throw E_INVALIDARG;
    return j.get<std::uint32_t>();
}
inline TextComponent jsonText(const nlohmann::json& j) {
    TextComponent t;
    t.content=textWide(j.at("content").get<std::string>());
    const auto& f=j.at("font"); t.font.family=textWide(f.at("family").get<std::string>());
    t.font.path=textWide(f.at("path").get<std::string>());t.font.hash=f.at("hash").get<std::string>();t.font.faceIndex=textJsonUnsigned(f.at("faceIndex"));
    t.fontSize=j.at("fontSize").get<double>();t.weight=textJsonUnsigned(j.at("weight"));
    t.italic=j.at("italic").get<bool>();t.underline=j.at("underline").get<bool>();t.strikeout=j.at("strikeout").get<bool>();t.smooth=j.at("smooth").get<bool>();
    t.characterSpacing=j.at("characterSpacing").get<double>();t.lineSpacing=j.at("lineSpacing").get<double>();
    t.sizeMode=static_cast<TextSizeMode>(textJsonUnsigned(j.at("sizeMode")));t.width=j.at("width").get<double>();t.height=j.at("height").get<double>();
    t.wrap=j.at("wrap").get<bool>();t.horizontal=static_cast<TextAlignment>(textJsonUnsigned(j.at("horizontal")));t.vertical=static_cast<TextAlignment>(textJsonUnsigned(j.at("vertical")));
    t.overflow=static_cast<TextOverflow>(textJsonUnsigned(j.at("overflow")));t.color=textJsonUnsigned(j.at("color"));t.opacity=j.at("opacity").get<double>();
    const auto& o=j.at("outline");t.outline={o.at("enabled").get<bool>(),o.at("width").get<double>(),o.at("opacity").get<double>(),textJsonUnsigned(o.at("color"))};
    const auto& s=j.at("shadow");t.shadow={s.at("enabled").get<bool>(),textJsonUnsigned(s.at("color")),s.at("opacity").get<double>(),
        s.at("blur").get<double>(),s.at("angle").get<double>(),s.at("distance").get<double>(),s.at("spread").get<double>()};
    if (!t.valid()) throw E_INVALIDARG;
    return t;
}
// Preserve independently edited leaves when an upstream asset changes another text option.
inline void mergeTextOverrides(nlohmann::json& replacement,const nlohmann::json& before,const nlohmann::json& current) {
    if (!before.is_object() || !current.is_object() || !replacement.is_object()) { replacement=current;return; }
    for (const auto& [key,value]:current.items()) {
        if (!before.contains(key) || before.at(key)!=value) {
            if (before.contains(key) && replacement.contains(key) && value.is_object()) mergeTextOverrides(replacement[key],before.at(key),value);
            else replacement[key]=value;
        }
    }
}
}
