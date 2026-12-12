#pragma once
#include "text_system.hpp"
namespace hud {
HRESULT prepareText(const TextComponent& value,std::shared_ptr<const PreparedText>& result,
    std::wstring& error,const PreparedText* previous=nullptr);
std::vector<std::wstring> installedTextFonts();
std::vector<TextFontFace> textFontFileFaces(const std::filesystem::path& path);
TextFont importTextFont(const std::filesystem::path& root,const TextFont& candidate);
bool verifyTextFont(const std::filesystem::path& path,const std::string& expectedHash,
    std::shared_ptr<const void>* retained=nullptr);
std::shared_ptr<void> leaseTextFont(const std::filesystem::path& path);
void collectTextFonts(const std::filesystem::path& root,std::span<const std::wstring> pinnedPaths);
}