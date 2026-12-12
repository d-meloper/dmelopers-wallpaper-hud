#pragma once

#include "native/profile_transaction.hpp"
#include <charconv>
#include <optional>
#include <string_view>

namespace hud::detail_scene_thumbnail {

using profile_detail::Path;

inline constexpr std::size_t byteLimit=128*1024;
inline constexpr unsigned sideLimit=160;

inline bool job(std::string_view action) {
    return action=="detailScene.thumbnail" || action=="detailScene.thumbnailIndex" ||
        action=="detailScene.thumbnailWrite" || action=="detailScene.thumbnailDelete";
}

inline std::optional<std::uint64_t> decimal(std::wstring_view text) {
    if (text.empty() || text.size()>20 || (text.size()>1 && text.front()==L'0')) return {};
    std::string ascii;
    for (const auto ch:text) {
        if (ch<L'0' || ch>L'9') return {};
        ascii+=static_cast<char>(ch);
    }
    std::uint64_t number{};
    const auto result=std::from_chars(ascii.data(),ascii.data()+ascii.size(),number);
    if (result.ec!=std::errc{} || result.ptr!=ascii.data()+ascii.size()) return {};
    return number;
}

inline Path directory(const Path& root,std::string_view sceneId) {
    if (sceneId.empty() || sceneId.size()>256) throw E_INVALIDARG;
    profile_detail::Digest digest;
    digest.add(sceneId.data(),sceneId.size());
    const auto path=root/L"cache"/L"detail-scenes"/profile_detail::path(digest.finish());
    profile_detail::ordinaryPath(root,path);
    return path;
}

inline std::optional<std::uint64_t> pngVersion(const Path& path) {
    if (path.extension()!=L".png") return {};
    return decimal(path.stem().wstring());
}

inline bool existingDirectory(const Path& path) {
    const auto status=std::filesystem::status(profile_detail::ioPath(path));
    if (!std::filesystem::exists(status)) return false;
    if (!std::filesystem::is_directory(status)) throw HRESULT_FROM_WIN32(ERROR_DIRECTORY);
    return true;
}

inline nlohmann::json index(const Path& root,const Path& scene) {
    auto versions=nlohmann::json::object();
    if (!existingDirectory(scene)) return versions;
    for (const auto& entry:std::filesystem::directory_iterator(profile_detail::ioPath(scene))) {
        const auto id=decimal(entry.path().filename().wstring());
        if (!id || !*id) continue;
        const auto dir=scene/std::to_wstring(*id);
        profile_detail::ordinaryPath(root,dir);
        if (!std::filesystem::is_directory(profile_detail::ioPath(dir))) continue;
        std::optional<std::uint64_t> version;
        for (const auto& file:std::filesystem::directory_iterator(profile_detail::ioPath(dir))) {
            const auto number=pngVersion(file.path());
            if (number && (!version || *number>*version) && file.is_regular_file()) version=number;
        }
        if (version) versions[std::to_string(*id)]=std::to_string(*version);
    }
    return versions;
}

inline bool validPng(std::string_view bytes) {
    if (bytes.size()<24 || bytes.size()>byteLimit || !bytes.starts_with("\x89PNG\r\n\x1a\n") ||
        bytes.substr(12,4)!="IHDR") return false;
    const auto size=[&](std::size_t offset) {
        unsigned value{};
        for (auto i=offset;i<offset+4;++i) value=(value<<8)|static_cast<unsigned char>(bytes[i]);
        return value;
    };
    const auto width=size(16),height=size(20);
    // Older builds wrote a transparent 1×1 PNG when capture produced no pixels.
    if (width==1 && height==1) return false;
    return width && height && width<=sideLimit && height<=sideLimit;
}

inline std::string read(const Path& root,const Path& file) {
    profile_detail::ordinaryPath(root,file);
    std::ifstream input(profile_detail::ioPath(file),std::ios::binary);
    if (!input) return {};
    std::string bytes(byteLimit+1,'\0');
    input.read(bytes.data(),static_cast<std::streamsize>(bytes.size()));
    bytes.resize(static_cast<std::size_t>(input.gcount()));
    return validPng(bytes)?std::move(bytes):std::string{};
}

inline void clean(const Path& root,const Path& directory,const Path& keep={}) {
    const auto diskDirectory=profile_detail::ioPath(directory);
    if (!existingDirectory(directory)) return;
    const auto remove=[](const Path& path) {
        std::error_code error;
        std::filesystem::remove(path,error);
        if (error) throw HRESULT_FROM_WIN32(error.value());
    };
    for (const auto& entry:std::filesystem::directory_iterator(diskDirectory)) {
        const auto file=directory/entry.path().filename();
        if (file==keep || (!pngVersion(file) && (file.extension()!=L".pending" || !pngVersion(file.stem())))) continue;
        profile_detail::ordinaryPath(root,file);
        remove(profile_detail::ioPath(file));
    }
    if (keep.empty() && std::filesystem::is_empty(diskDirectory)) remove(diskDirectory);
}

inline void write(const Path& root,const Path& file,const std::string& bytes) {
    if (!validPng(bytes)) throw E_INVALIDARG;
    auto temporary=file;
    temporary+=L".pending";
    profile_detail::ordinaryPath(root,file);
    profile_detail::ordinaryPath(root,temporary);
    try {
        profile_detail::write(temporary,bytes);
        profile_detail::move(temporary,file);
    } catch (...) {
        std::error_code error;
        std::filesystem::remove(profile_detail::ioPath(temporary),error);
        throw;
    }
}

} // namespace hud::detail_scene_thumbnail
