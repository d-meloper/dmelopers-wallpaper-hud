#include <windows.h>
#include <shobjidl.h>
#include <wrl/client.h>
#include "core/activation.hpp"
#include "native/launch.hpp"
#include "native/launch_picker.hpp"
#include "native/domains/scene/object_action.hpp"
#include "native/favorites.hpp"
#include <atomic>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <string>

namespace {
int failures{}, checks{};
void check(bool value, const char* name) {
    ++checks;
    if (!value) { ++failures; std::cerr << "FAIL: " << name << '\n'; }
}
std::wstring quote(const std::filesystem::path& path) { return L"\"" + path.wstring() + L"\""; }
bool waitFile(const std::filesystem::path& path, const std::wstring& expected) {
    const auto until = GetTickCount64()+5000;
    while (GetTickCount64() < until) {
        std::ifstream file(path, std::ios::binary);
        std::wstring value(expected.size(), L'\0');
        file.read(reinterpret_cast<char*>(value.data()), value.size()*sizeof(wchar_t));
        if (file.gcount() == static_cast<std::streamsize>(value.size()*sizeof(wchar_t)) &&
            value == expected) return true;
        Sleep(20);
    }
    return false;
}
std::wstring receivedBang;
LRESULT CALLBACK receiver(HWND window, UINT message, WPARAM wp, LPARAM lp) {
    if (message == WM_COPYDATA) {
        const auto data = reinterpret_cast<COPYDATASTRUCT*>(lp);
        if (data->dwData == 1 && data->cbData >= sizeof(wchar_t)) {
            receivedBang.assign(static_cast<wchar_t*>(data->lpData), data->cbData/sizeof(wchar_t)-1);
            return TRUE;
        }
    }
    return DefWindowProcW(window, message, wp, lp);
}
}
int wmain(int count, wchar_t** args) {
    using namespace hud;
    if (count != 2) return 1;
    const auto com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (FAILED(com)) return 1;
    const auto catalog = enumerateApplications();
    check(SUCCEEDED(catalog.code) && !catalog.apps.empty(), "current installed apps enumerate through Windows AppsFolder");
    bool catalogValid = !catalog.apps.empty();
    for (const auto& app : catalog.apps) {
        Microsoft::WRL::ComPtr<IShellItem> item;
        catalogValid = catalogValid && !app.name.empty() && !app.shellId.empty() &&
            SUCCEEDED(SHCreateItemFromIDList(reinterpret_cast<PCIDLIST_ABSOLUTE>(app.shellId.data()),
                                           IID_PPV_ARGS(&item)));
    }
    check(catalogValid, "installed app Shell identities round-trip without command conversion");
    std::stop_source canceled;
    canceled.request_stop();
    check(enumerateApplications(canceled.get_token()).apps.empty(), "canceled app enumeration does no work");
    std::cout << "Installed apps: " << catalog.apps.size() << '\n';
    ClickGesture click;
    click.begin(7);
    check(click.matches(7) && click.release(7) == 7, "release on the pressed object activates");
    check(!click.release(7), "orphan mouse-up does not activate");
    click.begin(7);
    check(!click.release(8), "different release object suppresses click");
    click.begin(7);
    check(!click.release(), "release without an object suppresses click");
    click.begin(7); click.begin(8);
    check(!click.release(7), "new press replaces the previous object");
    click.begin(7); click.cancel();
    check(!click.release(7), "cancel or capture loss suppresses click");
    ActivationGate gate;
    check(gate.begin(7,1000,500), "first click accepted");
    check(!gate.begin(8,2000,500), "confirmation/launch blocks duplicate admission");
    gate.finish();
    check(!gate.begin(7,1100,500), "double click suppressed");
    check(gate.begin(8,1100,500), "different object can launch after acknowledgement");
    gate.finish();
    check(gate.begin(7,1500,500), "same object after double-click interval");
    const auto objectAction=makeObjectAction({7,ObjectActionMode::Toggle});
    const auto localResult=executeLaunch(7,objectAction);
    check(validObjectClickAction(objectAction) && localResult.code==E_INVALIDARG && localResult.accepted==0,
        "typed object action remains on the HUD scene thread");
    auto plan = parseLaunchPath(LR"("C:\Program Files\app.exe" --name "한글 😶")");
    check(plan.error.empty() && plan.commands.size()==1 &&
        plan.commands[0].target==LR"(C:\Program Files\app.exe)" &&
        plan.commands[0].arguments==LR"(--name "한글 😶")", "quoted executable and arguments");
    plan = parseLaunchPath(LR"(C:\Program Files\app.exe --name "value")");
    check(plan.commands.size()==1 && plan.commands[0].target==LR"(C:\Program Files\app.exe)" &&
          plan.commands[0].arguments==LR"(--name "value")", "original unquoted executable suffix");
    for (auto input : {L"https://example.test/a?q=x&v=1", L"steam://run/123",
                       LR"(shell:AppsFolder\Package!App)", LR"(\\server\share\folder name)"}) {
        plan = parseLaunchPath(input);
        check(plan.commands.size()==1 && plan.commands[0].target==input, "URL/URI/UNC/shell target preserved");
    }
    plan = parseLaunchPath(LR"(explorer.exe shell:AppsFolder\Package!App)");
    check(plan.commands.size()==1 && plan.commands[0].target==L"explorer.exe" &&
        plan.commands[0].arguments==LR"(shell:AppsFolder\Package!App)", "original Store app command");
    plan = parseLaunchPath(LR"([notepad.exe "a]b.txt"][cmd.exe /c echo ok])");
    check(plan.commands.size()==2 && plan.commands[0].arguments==LR"("a]b.txt")" &&
          plan.commands[1].arguments==L"/c echo ok", "multiple commands and quoted bracket");
    plan = parseLaunchPath(LR"(!Execute ["one.exe"]["two.exe"])");
    check(plan.commands.size()==2 && !plan.commands[0].rainmeterBang, "Execute wrapper works natively");
    plan = parseLaunchPath(LR"action([!Refresh "Some\Config"][!CommandMeasure M "Go()" "Some\Config"])action");
    check(plan.commands.size()==2 && plan.commands[0].rainmeterBang &&
          plan.commands[1].rainmeterBang, "Rainmeter bang payloads preserved");
    for (auto input : {L"", L"  ", L"[one.exe][two.exe", L"[one.exe]garbage",
                       L"\"unclosed.exe", L"[\"unclosed.exe]"}) {
        plan = parseLaunchPath(input);
        check(!plan.error.empty() && plan.commands.empty(), "invalid list has no partial effects");
    }
    const auto root = std::filesystem::absolute(args[1]).parent_path().parent_path() /
        L"launch-tests" / std::to_wstring(GetCurrentProcessId());
    std::filesystem::create_directories(root);
    const auto favoriteFile=root/L"favorites"/L"favorites.bin";
    auto favorites=builtInFavorites();
    const Favorite customFavorite{L"문서 😶",LaunchAction{LR"("C:\한글 폴더\app.exe" "a&b")"},false};
    favorites.push_back(customFavorite);
    std::optional<LaunchAction> appFavorite;
    if (!catalog.apps.empty()) {
        appFavorite.emplace();
        appFavorite->path=catalog.apps.front().name; appFavorite->type=LaunchType::Application;
        appFavorite->shellId=catalog.apps.front().shellId;
        favorites.push_back({L"내 앱",*appFavorite,false});
    }
    auto saved=saveFavorites(favoriteFile,favorites);
    auto restored=loadFavorites(favoriteFile);
    check(SUCCEEDED(saved) && SUCCEEDED(restored.code) && restored.entries.size()==1+static_cast<std::size_t>(appFavorite.has_value()) &&
        !restored.entries.empty() && restored.entries[0].name==customFavorite.name &&
        restored.entries[0].action.path==customFavorite.action.path,
        "custom favorites persist Unicode/quoted commands and exclude built-ins");
    if (appFavorite)
        check(restored.entries.size()==2 && restored.entries[1].action.type==LaunchType::Application &&
            restored.entries[1].action.shellId==appFavorite->shellId, "app favorite keeps native Shell identity across reload");
    if (!restored.entries.empty()) restored.entries.erase(restored.entries.begin());
    saved=saveFavorites(favoriteFile,restored.entries);
    check(SUCCEEDED(saved) && loadFavorites(favoriteFile).entries.size()==static_cast<std::size_t>(appFavorite.has_value()),
        "favorite deletion persists");
    auto invalid=restored.entries;
    LaunchAction invalidApp; invalidApp.path=L"깨진 앱"; invalidApp.type=LaunchType::Application; invalidApp.shellId={1,0};
    invalid.push_back({L"잘못된 앱",std::move(invalidApp),false});
    check(FAILED(saveFavorites(favoriteFile,invalid)) &&
        loadFavorites(favoriteFile).entries.size()==static_cast<std::size_t>(appFavorite.has_value()),
        "invalid Shell identity cannot overwrite saved favorites");
    const auto malformed=root/L"malformed-favorites.bin";
    { std::ofstream damaged(malformed,std::ios::binary); damaged<<"bad"; }
    check(FAILED(loadFavorites(malformed).code) && std::filesystem::file_size(malformed)==3,
        "malformed favorites are rejected and preserved");
    const auto fixture = std::filesystem::absolute(args[1]);
    const auto output = root/L"한글 결과.bin";
    auto result = executeLaunch(7, quote(fixture)+L" --capture "+quote(output)+
        LR"( "한글 😶" "a&b" "quote\"inside")");
    check(SUCCEEDED(result.code) && result.accepted==1 &&
        waitFile(output, L"한글 😶\na&b\nquote\"inside\n"), "real ShellExecute Unicode/space/quote arguments");
    const auto link = root/L"실행 바로가기.lnk";
    Microsoft::WRL::ComPtr<IShellLinkW> shortcut;
    auto hr = CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&shortcut));
    if (SUCCEEDED(hr)) hr = shortcut->SetPath(fixture.c_str());
    const auto linkedOutput = root/L"shortcut.bin";
    if (SUCCEEDED(hr)) hr = shortcut->SetArguments(
        (L"--capture "+quote(linkedOutput)+L" shortcut").c_str());
    Microsoft::WRL::ComPtr<IPersistFile> persistence;
    if (SUCCEEDED(hr)) hr = shortcut.As(&persistence);
    if (SUCCEEDED(hr)) hr = persistence->Save(link.c_str(), TRUE);
    result = executeLaunch(7, link.wstring());
    check(SUCCEEDED(hr) && SUCCEEDED(result.code) &&
          waitFile(linkedOutput,L"shortcut\n"), "real shortcut keeps its stored arguments");
    const auto typedOutput = root/L"typed.bin", typedLink = root/L"[app] 한글 바로가기.lnk";
    if (SUCCEEDED(hr)) hr = shortcut->SetArguments((L"--capture "+quote(typedOutput)+L" typed").c_str());
    if (SUCCEEDED(hr)) hr = persistence->Save(typedLink.c_str(),TRUE);
    LaunchAction typed;
    typed.path=typedLink.wstring(); typed.type=LaunchType::File;
    result=executeLaunch(7,typed);
    check(SUCCEEDED(hr) && SUCCEEDED(result.code) && waitFile(typedOutput,L"typed\n"),
          "selected file opens literal bracket/space path without command parsing");
    const auto one=root/L"one.bin", two=root/L"two.bin";
    result = executeLaunch(7,L"["+quote(fixture)+L" --capture "+quote(one)+L" one]["+
        quote(fixture)+L" --capture "+quote(two)+L" two]");
    check(SUCCEEDED(result.code) && result.accepted==2 &&
        waitFile(one,L"one\n") && waitFile(two,L"two\n"), "real bracket list launches both commands");
    result = executeLaunch(7,quote(root/L"missing.exe"));
    check(FAILED(result.code) && result.accepted==0, "missing target reports failure");
    WNDCLASSW klass{};
    klass.hInstance=GetModuleHandleW(nullptr); klass.lpfnWndProc=receiver;
    klass.lpszClassName=L"WallpaperHUD.LaunchTest.Receiver";
    RegisterClassW(&klass);
    const auto window=CreateWindowW(klass.lpszClassName,L"",0,0,0,0,0,HWND_MESSAGE,nullptr,klass.hInstance,nullptr);
    std::atomic<bool> finished{};
    HRESULT sent=E_FAIL;
    const std::wstring bang=LR"action(!CommandMeasure "Measure" "Go()" "Example\Config")action";
    std::jthread sender([&] { sent=sendRainmeterBang(bang,window); finished=true; });
    const auto deadline=GetTickCount64()+5000;
    while (!finished && GetTickCount64()<deadline) {
        MSG message{};
        while (PeekMessageW(&message,nullptr,0,0,PM_REMOVE)) DispatchMessageW(&message);
        Sleep(5);
    }
    sender.join();
    check(SUCCEEDED(sent) && receivedBang==bang, "Rainmeter IPC transmits exact UTF-16 payload to owned receiver");
    DestroyWindow(window);
    CoUninitialize();
    std::cout << (failures ? "FAILED" : "PASS") << ": " << checks << " activation/launch checks\n";
    return failures ? 1 : 0;
}
