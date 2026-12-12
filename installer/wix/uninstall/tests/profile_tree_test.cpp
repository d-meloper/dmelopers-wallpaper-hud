#include "../hud_uninstall.cpp"

#include <cstdio>
#include <fstream>

bool writeShortcut(const std::filesystem::path& linkFile,
    const std::filesystem::path& target, const wchar_t* arguments) {
    const auto initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(initialized)) return false;
    bool ok = false;
    {
        Microsoft::WRL::ComPtr<IShellLinkW> link;
        Microsoft::WRL::ComPtr<IPersistFile> persistence;
        ok = SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) &&
            SUCCEEDED(link->SetPath(target.c_str())) &&
            SUCCEEDED(link->SetWorkingDirectory(target.parent_path().c_str())) &&
            SUCCEEDED(link->SetShowCmd(SW_SHOWNORMAL)) &&
            SUCCEEDED(link->SetArguments(arguments)) &&
            SUCCEEDED(link.As(&persistence)) && SUCCEEDED(persistence->Save(linkFile.c_str(), TRUE));
    }
    CoUninitialize();
    return ok;
}

int main() {
    using namespace hud::setup;
    const Path base = std::filesystem::current_path() /
        (L"hud-purge-fixture-" + std::to_wstring(GetCurrentProcessId()));
    const Path tree = base / L"프로필 \U0001F9EA";
    const Path subfolder = tree / L"갤러리";
    const Path content = subfolder / L"파일 \U0001F600.bin";
    const Path external = base / L"outside.bin";
    const Path link = tree / L"unowned-link";
    if (!std::filesystem::create_directory(base) || !std::filesystem::create_directory(tree) ||
        !std::filesystem::create_directory(subfolder)) return 1;
    std::ofstream(content) << "fixture";
    std::ofstream(external) << "preserved";
    auto guarded = GuardDirectories(base);
    if (!guarded) return 2;

    const auto preflight = [&] {
        const auto handle = OpenExact(tree, DELETE | FILE_READ_ATTRIBUTES, FILE_SHARE_READ, true);
        size_t visits = 0;
        return handle && ProfileTree(tree, handle.get(), false, 0, visits);
    };
    auto locked = OpenExact(content, GENERIC_READ, FILE_SHARE_READ, false);
    if (!locked || preflight() || !std::filesystem::is_regular_file(content)) return 3;
    const DWORD flags = SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE;
    if (CreateSymbolicLinkW(link.c_str(), external.c_str(), flags)) {
        if (preflight() || !std::filesystem::is_regular_file(external) || !DeleteFileW(link.c_str())) return 4;
    } else {
        std::printf("Symbolic link fixture skipped (Windows error %lu)\n", GetLastError());
    }
    // A scoped handle releases the locked input before running the purge walk.
    locked.reset();
    if (!preflight()) return 5;
    {
        const auto handle = OpenExact(tree, DELETE | FILE_READ_ATTRIBUTES, FILE_SHARE_READ, true);
        size_t visits = 0;
        if (!handle || !ProfileTree(tree, handle.get(), true, 0, visits)) return 6;
    }
    if (std::filesystem::exists(tree) || !std::filesystem::is_regular_file(external)) return 7;
    const auto ownedShortcut = base / L"owned.lnk";
    const auto alteredShortcut = base / L"altered.lnk";
    if (!writeShortcut(ownedShortcut, external, L"") ||
        !writeShortcut(alteredShortcut, external, L"--foreign")) return 8;
    if (!std::filesystem::remove(external)) return 8;
    {
        const auto ours = OpenExact(ownedShortcut, GENERIC_READ | DELETE, FILE_SHARE_READ, false);
        const auto altered = OpenExact(alteredShortcut, GENERIC_READ | DELETE, FILE_SHARE_READ, false);
        if (!ours || !altered || !OwnedStartupTarget(ours.get(), external) ||
            OwnedStartupTarget(altered.get(), external) || !Disposition(ours.get())) return 9;
    }
    if (std::filesystem::exists(ownedShortcut) || !std::filesystem::remove(alteredShortcut)) return 10;
    guarded.reset();
    return std::filesystem::remove(base) ? 0 : 11;
}
