#pragma once
#include <windows.h>
#include <filesystem>
#include <string>
#include <vector>

namespace hud {
inline std::filesystem::path findLocalProjectRoot(std::filesystem::path directory,
    std::filesystem::path (*ioPath)(const std::filesystem::path&)) {
    while (!directory.empty()) {
        if (std::filesystem::is_directory(ioPath(directory/L"content"/L"assets")) &&
            std::filesystem::is_regular_file(ioPath(directory/L"contracts"/L"content"/L"source.json")) &&
            std::filesystem::is_regular_file(ioPath(directory/L"CMakeLists.txt")))
            return directory;
        const auto parent=directory.parent_path();
        if (parent==directory) break;
        directory=parent;
    }
    return {};
}

inline std::filesystem::path localProjectRoot(std::filesystem::path (*ioPath)(const std::filesystem::path&)) {
    std::vector<wchar_t> executable(32768);
    const auto length=GetModuleFileNameW(nullptr,executable.data(),static_cast<DWORD>(executable.size()));
    if (!length || length>=executable.size()) {
        const auto error=GetLastError();
        throw HRESULT_FROM_WIN32(error?error:ERROR_FILENAME_EXCED_RANGE);
    }
    const auto start=std::filesystem::path(std::wstring(executable.data(),length)).parent_path();
    if (auto project=findLocalProjectRoot(start,ioPath);!project.empty()) return project;
    throw std::wstring(L"현재 HUD 프로젝트의 로컬 콘텐츠 원본을 찾을 수 없습니다.");
}
}
