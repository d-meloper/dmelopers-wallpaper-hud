#pragma once

#include "native/profile_transaction.hpp"
#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

namespace hud::asset_resource_localization {
using Json=nlohmann::json;
inline constexpr std::array<std::string_view,2> locales{"ko-KR","en-US"};

inline Json load(const std::filesystem::path& assetDefault,std::string_view locale) {
    if (std::find(locales.begin(),locales.end(),locale)==locales.end()) return Json::object();
    try {
        const auto file=assetDefault/L"locales"/profile_detail::path(std::string(locale)+".json");
        profile_detail::ordinaryPath(assetDefault,file);
        std::ifstream stream(profile_detail::ioPath(file),std::ios::binary | std::ios::ate);
        constexpr std::streamoff byteLimit=1024*1024;
        const std::streamoff bytes=stream.tellg();
        if (bytes<=0 || bytes>byteLimit) return Json::object();
        std::string text(static_cast<std::size_t>(bytes),'\0');
        stream.seekg(0);
        if (!stream.read(text.data(),bytes) || stream.peek()!=std::char_traits<char>::eof()) return Json::object();
        auto names=Json::parse(text,nullptr,false);
        if (names.is_object()) return names;
    } catch (...) {
        // Display names are optional. An unreadable locale cannot hide resources.
    }
    return Json::object();
}

inline std::string nameFor(const Json& names,const std::string& relativePath) {
    const auto entry=names.find(relativePath);
    if (entry==names.end() || !entry->is_string()) return {};
    const auto& label=entry->get_ref<const std::string&>();
    if (label.empty() || label.size()>256 || label.find_first_not_of(' ')==std::string::npos ||
        std::any_of(label.begin(),label.end(),[](unsigned char c){return c<32 || c==127;})) return {};
    return label;
}
}
