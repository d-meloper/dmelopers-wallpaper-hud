#pragma once
#include "native/domains/scene/text_component.hpp"
#include <windows.h>

namespace hud {
template<class Writer> void writeText(Writer& w,const TextComponent& t) {
    w.string(t.content);w.string(t.font.family);w.string(t.font.path);w.string(std::wstring(t.font.hash.begin(),t.font.hash.end()));w.pod(t.font.faceIndex);
    w.pod(t.fontSize);w.pod(t.weight);
    const auto flag=[&](bool v){w.template pod<std::uint32_t>(v?1:0);};
    flag(t.italic);flag(t.underline);flag(t.strikeout);flag(t.smooth);
    w.pod(t.characterSpacing);w.pod(t.lineSpacing);w.pod(static_cast<std::uint32_t>(t.sizeMode));w.pod(t.width);w.pod(t.height);flag(t.wrap);
    w.pod(static_cast<std::uint32_t>(t.horizontal));w.pod(static_cast<std::uint32_t>(t.vertical));w.pod(static_cast<std::uint32_t>(t.overflow));w.pod(t.color);w.pod(t.opacity);
    flag(t.outline.enabled);w.pod(t.outline.width);w.pod(t.outline.opacity);w.pod(t.outline.color);
    flag(t.shadow.enabled);w.pod(t.shadow.color);w.pod(t.shadow.opacity);w.pod(t.shadow.blur);w.pod(t.shadow.angle);w.pod(t.shadow.distance);w.pod(t.shadow.spread);
}
template<class Reader> TextComponent readText(Reader& r) {
    TextComponent t;t.content=r.string();t.font.family=r.string();t.font.path=r.string();
    const auto hash=r.string();for(auto c:hash) {if(c>127) throw E_INVALIDARG;t.font.hash.push_back(static_cast<char>(c));}
    const auto number=[&](){return r.template pod<double>();};
    const auto integer=[&](){return r.template pod<std::uint32_t>();};
    const auto flag=[&](){const auto v=integer();if(v>1) throw E_INVALIDARG;return v!=0;};
    t.font.faceIndex=integer();t.fontSize=number();t.weight=integer();
    t.italic=flag();t.underline=flag();t.strikeout=flag();t.smooth=flag();t.characterSpacing=number();t.lineSpacing=number();
    t.sizeMode=static_cast<TextSizeMode>(integer());t.width=number();t.height=number();t.wrap=flag();
    t.horizontal=static_cast<TextAlignment>(integer());t.vertical=static_cast<TextAlignment>(integer());t.overflow=static_cast<TextOverflow>(integer());t.color=integer();t.opacity=number();
    t.outline.enabled=flag();t.outline.width=number();t.outline.opacity=number();t.outline.color=integer();
    t.shadow.enabled=flag();t.shadow.color=integer();t.shadow.opacity=number();t.shadow.blur=number();t.shadow.angle=number();t.shadow.distance=number();t.shadow.spread=number();
    if(!t.valid()) throw E_INVALIDARG;return t;
}
}
