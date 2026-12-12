#include <windows.h>
#include <objbase.h>
#include "native/domains/persistence/probe_state.hpp"
#include "native/dev_session.hpp"
#include "probe_ui_helpers.hpp"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <climits>

namespace {
int failures{}, checks{};
void check(bool value, const char* name) {
    ++checks;
    if (!value) { ++failures; std::cerr << "FAIL: " << name << '\n'; }
}
template<class Predicate> bool eventually(Predicate predicate) {
    const auto deadline = GetTickCount64() + 2000;
    do { if (predicate()) return true; Sleep(20); } while (GetTickCount64() < deadline);
    return false;
}
void fixture(const std::filesystem::path& path) {
    std::ofstream out(path, std::ios::binary);
    auto byte = [&](unsigned value) { out.put(static_cast<char>(value)); };
    out.write("GIF89a", 6);
    const unsigned char header[]{1,0,1,0,0x80,0,0, 255,0,0, 0,255,0,
        0x21,0xff,11,'N','E','T','S','C','A','P','E','2','.','0',3,1,0,0,0};
    out.write(reinterpret_cast<const char*>(header), sizeof(header));
    for (unsigned index = 0; index < 2; ++index) {
        const unsigned char frame[]{0x21,0xf9,4,4,static_cast<unsigned char>(index ? 15 : 5),0,0,0,
            0x2c,0,0,0,0,1,0,1,0,0,2,2,static_cast<unsigned char>(index ? 0x4c : 0x44),1,0};
        out.write(reinterpret_cast<const char*>(frame), sizeof(frame));
    }
    byte(0x3b);
}
std::wstring text(HWND window) {
    std::wstring value(4096, L'\0');
    value.resize(static_cast<std::size_t>(SendMessageW(window, WM_GETTEXT, value.size(), reinterpret_cast<LPARAM>(value.data()))));
    return value;
}
struct Child {
    HANDLE process{};
    DWORD pid{};
    HWND window{};
    ~Child() {
        if (process) {
            if (WaitForSingleObject(process, 0) == WAIT_TIMEOUT) {
                PostMessageW(window, WM_CLOSE, 0, 0);
                if (WaitForSingleObject(process, 5000) == WAIT_TIMEOUT) {
                    TerminateProcess(process, 1); WaitForSingleObject(process, 2000);
                }
            }
            CloseHandle(process);
        }
    }
    void start(const std::filesystem::path& executable, const std::filesystem::path& state,bool allowEmpty=false) {
        auto command = L"\"" + executable.wstring() + L"\" --image-probe --probe-state-file \"" + state.wstring() + L"\"";
        STARTUPINFOW startup{sizeof(startup)};
        startup.dwFlags = STARTF_USESHOWWINDOW; startup.wShowWindow = SW_HIDE;
        PROCESS_INFORMATION child{};
        if (!CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                            nullptr, executable.parent_path().c_str(), &startup, &child))
            throw std::runtime_error("launch animation UI test");
        process = child.hProcess; pid = child.dwProcessId; CloseHandle(child.hThread);
        const auto deadline = GetTickCount64() + 10000;
        while (GetTickCount64() < deadline) {
            EnumWindows([](HWND current, LPARAM data) -> BOOL {
                auto& self = *reinterpret_cast<Child*>(data);
                DWORD owner{}; GetWindowThreadProcessId(current, &owner);
                wchar_t name[128]{}; GetClassNameW(current, name, 128);
                if (owner == self.pid && std::wstring(name) == L"DMeloper.WallpaperHUD.ImageProbe.Controls") self.window = current;
                return TRUE;
            }, reinterpret_cast<LPARAM>(this));
            if (window && SendMessageW(window,hud::devReadyQuery,0,0)==1 &&
                GetDlgItem(window,hud::ProjectStatusPanel::treeId) &&
                (allowEmpty || !probe_test::objectIds(window).empty())) return;
            if (WaitForSingleObject(process, 20) == WAIT_OBJECT_0) break;
        }
        throw std::runtime_error("animation restore readiness");
    }
    void press(int id, int notification = BN_CLICKED) {
        if (id>=120 && id<=126) probe_test::settingsTab(window,1);
        SendMessageW(window, WM_COMMAND, MAKEWPARAM(id, notification), 0);
    }
    void set(int id, const wchar_t* value) {
        SendMessageW(GetDlgItem(window,id), WM_SETTEXT, 0, reinterpret_cast<LPARAM>(value));
    }
    void select(hud::ObjectId id) { probe_test::selectObject(window,id); }
    void enableMeasurement() {
        probe_test::settingsTab(window,1);
        const auto toggle=GetDlgItem(window,130);
        if (!toggle) throw std::runtime_error("measurement control unavailable");
        if (SendMessageW(toggle,BM_GETCHECK,0,0)!=BST_CHECKED) SendMessageW(toggle,BM_CLICK,0,0);
        if (SendMessageW(toggle,BM_GETCHECK,0,0)!=BST_CHECKED)
            throw std::runtime_error("measurement did not start");
    }
    void refreshRendering() {
        if (SendMessageW(GetDlgItem(window,124),BM_GETCHECK,0,0)==BST_CHECKED) press(124);
        press(124);
    }
    std::wstring detail(const wchar_t* marker) {
        std::pair<const wchar_t*, std::wstring> result{marker, {}};
        EnumChildWindows(window, [](HWND child, LPARAM data) -> BOOL {
            auto& result = *reinterpret_cast<std::pair<const wchar_t*, std::wstring>*>(data);
            auto value = text(child);
            if (value.find(result.first) != value.npos) result.second = std::move(value);
            return TRUE;
        }, reinterpret_cast<LPARAM>(&result));
        return result.second;
    }
    bool hasDetail(const wchar_t* expected) {
        if (eventually([&] { return detail(L"공유 이미지 ").find(expected) != std::wstring::npos; })) return true;
        const auto value = detail(L"공유 이미지 ");
        std::string encoded(value.size()*4, '\0');
        encoded.resize(WideCharToMultiByte(CP_UTF8,0,value.data(),static_cast<int>(value.size()),encoded.data(),static_cast<int>(encoded.size()),nullptr,nullptr));
        std::cerr << "Resource detail: " << encoded << '\n';
        return false;
    }
    unsigned long long counter(const wchar_t* marker) {
        const auto value = detail(marker);
        const auto position = value.find(marker);
        if (position == value.npos) return ULLONG_MAX;
        return std::wcstoull(value.c_str() + position + std::wcslen(marker), nullptr, 10);
    }
    bool close() {
        PostMessageW(window, WM_CLOSE, 0, 0);
        return WaitForSingleObject(process, 10000) == WAIT_OBJECT_0;
    }
};
}

int wmain(int argc, wchar_t** argv) {
    using namespace hud;
    if (argc != 2 && argc != 4) return 1;
    const bool real=argc==4;
    const auto com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(com)) return 1;
    try {
        const auto executable = std::filesystem::absolute(argv[1]);
        const auto root = executable.parent_path().parent_path() / L"animation-ui" /
            (std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64()));
        std::filesystem::create_directories(root);
        const auto source = root / L"원본 😶.gif", copy = root / L"동일 사본.gif", statePath = root / L"state.bin";
        const auto secondSource=root/L"다른 실제 GIF.gif";
        if (real) {
            std::filesystem::copy_file(argv[2],source);
            std::filesystem::copy_file(argv[3],secondSource);
        } else fixture(source);
        std::filesystem::copy_file(source, copy);
        ProbeState state;
        state.selectedId = 2;
        const auto addImage=[&](ObjectId id,double x,const std::filesystem::path& path) {
            auto object=SceneObject::createImage(id);
            object.object={x,100,1};
            object.basic.image->path=path.wstring();
            object.basic.image->width=object.basic.image->height=64;
            object.basic.image->animation.emplace();
            object.object.updateMs=0;
            state.objects.push_back(saveObject(object));
        };
        addImage(1,100,source);
        addImage(2,260,copy);
        if (real) addImage(3,420,secondSource);
        check(SUCCEEDED(saveProbeState(statePath,state)), "prepare isolated GIF scene");
        {
            Child ui; ui.start(executable,statePath);
            ui.select(2);
            const auto imageProperties=GetDlgItem(ui.window,ProjectStatusPanel::imagePropertiesId);
            check(imageProperties && (GetWindowLongPtrW(imageProperties,GWL_STYLE)&WS_VISIBLE) && IsWindowEnabled(imageProperties) &&
                  probe_test::fieldNumber(ui.window,L"배속: ") == 1 && text(GetDlgItem(ui.window,162)) == L"60",
                  "single image properties expose default playback speed beside project FPS");
            ui.enableMeasurement();
            ui.press(125);
            check(ui.hasDetail(real?L"공유 이미지 2 · 아틀라스 페이지 2":L"공유 이미지 1 · 아틀라스 페이지 1"),
                  "identical GIF files share one atlas in real app");
            ui.press(124);
            const auto draws = ui.counter(L"DrawBitmap: 호출 ");
            const auto commits = ui.counter(L"합성 Commit: 호출 ");
            Sleep(650);
            ui.refreshRendering();
            check(ui.counter(L"합성 Commit: 호출 ") > commits && ui.counter(L"DrawBitmap: 호출 ") == draws,
                  "real scheduler advances frames without bitmap uploads");
            ui.select(1); probe_test::editField(ui.window,L"배속: ",L"0");
            ui.select(2); probe_test::editField(ui.window,L"배속: ",L"0");
            if (real) { ui.select(3); probe_test::editField(ui.window,L"배속: ",L"0"); ui.select(2); }
            Sleep(600);
            ui.refreshRendering();
            const auto paused = ui.counter(L"합성 Commit: 호출 ");
            Sleep(600);
            ui.refreshRendering();
            check(ui.counter(L"합성 Commit: 호출 ") == paused, "all paused objects stop rendering submissions");
            probe_test::editField(ui.window,L"배속: ",L"2");
            probe_test::settingsTab(ui.window,1);
            ui.set(162,L"24"); ui.press(163);
            Sleep(650);
            ui.refreshRendering();
            check(ui.counter(L"합성 Commit: 호출 ") > paused && ui.counter(L"DrawBitmap: 호출 ") == draws,
                  "per-object resume and common FPS change reuse GPU atlas");
            check(ui.close(), "close animation app and flush playback settings");
        }
        const auto saved = loadProbeState(statePath);
        const auto expectedObjects=real?3u:2u;
        const auto image=[&](ObjectId id)->const SavedImage* {
            const auto found=std::find_if(saved.state.objects.begin(),saved.state.objects.end(),
                [=](const SavedObject& object){return object.id==id;});
            return found!=saved.state.objects.end() && found->basic.image?&*found->basic.image:nullptr;
        };
        const auto first=image(1),second=image(2);
        const auto managedPath=first?first->path:std::wstring{};
        check(SUCCEEDED(saved.code) && saved.found && saved.state.objects.size() == expectedObjects &&
              first && second && first->animationSpeed==0 && second->animationSpeed==2,
              "independent object speeds persist in the scene");
        check(first && second && first->path==second->path &&
              std::filesystem::path(first->path).extension()==L".whasset",
              "scene references one internally stored compressed GIF asset");
        std::filesystem::remove(source); std::filesystem::remove(copy);
        if (real) std::filesystem::remove(secondSource);
        {
            Child ui; ui.start(executable,statePath);
            ui.select(2);
            check(eventually([&] { return probe_test::fieldNumber(ui.window,L"배속: ") == 2 && text(GetDlgItem(ui.window,162)) == L"24"; }),
                  "restart restores common FPS and selected speed");
            ui.press(125);
            probe_test::removeSelected(ui.window);
            check(eventually([&] { return probe_test::objectIds(ui.window).size()==expectedObjects-1; }),
                "project tree removes the first selected animation object");
            check(ui.hasDetail(real?L"공유 이미지 2 · 아틀라스 페이지 2":L"공유 이미지 1 · 아틀라스 페이지 1"),
                  "deleting one shared object keeps the other atlas alive");
            if (real) { ui.select(3); probe_test::removeSelected(ui.window); }
            ui.select(1); probe_test::removeSelected(ui.window);
            check(eventually([&] { return probe_test::objectIds(ui.window).empty(); }),
                "project tree removes the last animation object");
            probe_test::settingsTab(ui.window,1);
            check(ui.hasDetail(L"공유 이미지 0 · 아틀라스 페이지 0 · CPU 이미지 0.00 MiB"),
                  "deleting final object clears actual app CPU/GPU atlas owners");
            check(ui.close(), "close after final animation removal");
        }
        check(loadProbeState(statePath).state.objects.empty() && !managedPath.empty() && std::filesystem::exists(managedPath),
              "last deletion persists an empty scene while its reversible edit retains the image file");
        {
            Child ui; ui.start(executable,statePath,true);
            check(eventually([&] { return !managedPath.empty() && !std::filesystem::exists(managedPath); }),
                  "fresh empty scene collects the owned image after reversible references expire");
            check(ui.close(),"fresh empty scene closes normally after resource collection");
        }
    } catch (const std::exception& error) { check(false,error.what()); }
      catch (...) { check(false,"unexpected animation UI failure"); }
    CoUninitialize();
    std::cout << (failures ? "FAILED: " : "PASS: ") << checks << " animation UI/lifecycle checks\n";
    return failures ? 1 : 0;
}
