#include "launch.hpp"
#include "native/domains/scene/object_action.hpp"
#include "logging_system.hpp"
#include <shellapi.h>
#include <objbase.h>
#include <shlobj.h>
#include <algorithm>
#include <cwctype>
#include <limits>
#include <string_view>

namespace hud {
namespace {
std::wstring trim(std::wstring_view value) {
    const auto first = value.find_first_not_of(L" \t\r\n");
    if (first == value.npos) return {};
    return std::wstring(value.substr(first, value.find_last_not_of(L" \t\r\n")-first+1));
}
std::wstring lower(std::wstring value) {
    std::transform(value.begin(), value.end(), value.begin(),
                   [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return value;
}
bool uri(const std::wstring& value) {
    const auto colon = value.find(L':');
    if (colon == value.npos || colon == 0 || (colon == 1 && value.size() > 2 &&
        (value[2] == L'\\' || value[2] == L'/'))) return false;
    if (!std::iswalpha(value[0])) return false;
    return std::all_of(value.begin()+1, value.begin()+colon, [](wchar_t c) {
        return std::iswalnum(c) || c == L'+' || c == L'-' || c == L'.';
    });
}
void parse(std::wstring value, LaunchPlan& plan, unsigned depth) {
    if (depth > 32) { plan.error = L"실행문 중첩이 너무 깊습니다."; return; }
    value = trim(value);
    if (value.empty()) { plan.error = L"실행 경로가 비어 있습니다."; return; }
    // !Execute is only a grouping wrapper; its external commands need no Rainmeter.
    const auto normalized = lower(value);
    for (const auto prefix : {L"!execute ", L"!rainmeterexecute "}) {
        if (normalized.starts_with(prefix)) { parse(value.substr(wcslen(prefix)), plan, depth+1); return; }
    }
    if (value.front() == L'[') {
        std::size_t cursor{};
        while (cursor < value.size()) {
            while (cursor < value.size() && std::iswspace(value[cursor])) ++cursor;
            if (cursor == value.size()) break;
            if (value[cursor] != L'[') { plan.error = L"대괄호 실행문 사이에 잘못된 내용이 있습니다."; return; }
            const auto start = ++cursor;
            unsigned nesting = 1;
            bool quoted{};
            for (; cursor < value.size(); ++cursor) {
                if (value[cursor] == L'"') {
                    std::size_t slashCount{}, back = cursor;
                    while (back > start && value[--back] == L'\\') ++slashCount;
                    if (slashCount % 2 == 0) quoted = !quoted;
                }
                if (!quoted && value[cursor] == L'[') ++nesting;
                if (!quoted && value[cursor] == L']' && --nesting == 0) break;
            }
            if (cursor == value.size()) { plan.error = L"실행문의 대괄호 또는 따옴표가 닫히지 않았습니다."; return; }
            parse(value.substr(start, cursor-start), plan, depth+1);
            if (!plan.error.empty()) return;
            ++cursor;
        }
        return;
    }
    if (value.front() == L'!' || normalized == L"playstop" ||
        normalized.starts_with(L"play ") || normalized.starts_with(L"playloop ")) {
        plan.commands.push_back({std::move(value), {}, true}); return;
    }
    LaunchCommand command;
    if (value.front() == L'"') {
        const auto end = value.find(L'"', 1);
        if (end == value.npos || end == 1 ||
            (end+1 < value.size() && !std::iswspace(value[end+1]))) {
            plan.error = L"실행 경로의 따옴표를 확인하세요."; return;
        }
        command.target = value.substr(1, end-1);
        command.arguments = trim(value.substr(end+1));
    } else if (uri(value)) {
        command.target = std::move(value);
    } else {
        // Preserve Block HUD's executable-suffix split, including scripts/shortcuts.
        auto end = std::wstring::npos;
        for (const auto marker : {L".exe ", L".bat ", L".cmd ", L".com ", L".ps1 ",
                                  L".vbs ", L".lnk ", L".msc ", L".msi "}) {
            const auto found = normalized.find(marker);
            if (found != normalized.npos) { end = found+wcslen(marker)-1; break; }
        }
        const bool rooted = (value.size() > 2 && value[1] == L':') || value.starts_with(L"\\\\");
        if ((end != value.npos || !rooted) && GetFileAttributesW(value.c_str()) != INVALID_FILE_ATTRIBUTES)
            end = value.npos;
        else if (end == value.npos && !rooted) end = value.find_first_of(L" \t");
        command.target = value.substr(0, end);
        if (end != value.npos) command.arguments = trim(value.substr(end));
    }
    if (command.target.empty()) plan.error = L"실행할 대상이 없습니다.";
    else plan.commands.push_back(std::move(command));
}
}
LaunchPlan parseLaunchPath(const std::wstring& path) {
    LaunchPlan plan;
    if (path.find(L'\0') != path.npos) plan.error = L"실행 경로에 잘못된 문자가 있습니다.";
    else parse(path, plan, 0);
    if (!plan.error.empty()) plan.commands.clear(); // malformed lists have no partial effects
    return plan;
}

HRESULT sendRainmeterBang(const std::wstring& bang, HWND receiver) {
    if (!receiver) receiver = FindWindowW(L"DummyRainWClass", nullptr);
    if (!receiver) return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    if (bang.size() >= std::numeric_limits<DWORD>::max()/sizeof(wchar_t))
        return E_INVALIDARG;
    COPYDATASTRUCT data{1, static_cast<DWORD>((bang.size()+1)*sizeof(wchar_t)),
                        const_cast<wchar_t*>(bang.c_str())};
    DWORD_PTR response{};
    SetLastError(ERROR_SUCCESS);
    if (!SendMessageTimeoutW(receiver, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&data),
                            SMTO_ABORTIFHUNG | SMTO_BLOCK, 4000, &response)) {
        const auto error = GetLastError();
        return HRESULT_FROM_WIN32(error ? error : ERROR_TIMEOUT);
    }
    return S_OK; // transport acknowledgement, not evidence that the bang completed
}

LaunchResult executeLaunch(std::uint64_t id, const std::wstring& path) {
    LaunchResult result{id};
    const auto plan = parseLaunchPath(path);
    result.total = static_cast<unsigned>(plan.commands.size());
    if (!plan.error.empty()) { result.code = E_INVALIDARG; result.error = plan.error; return result; }
    if (std::any_of(plan.commands.begin(),plan.commands.end(),[](const auto& command) { return isObjectActionPath(command.target); })) {
        result.code=E_INVALIDARG; result.error=L"객체 동작은 개발 장면에서 단일 실행 대상으로 지정하세요."; return result;
    }
    // Check required Rainmeter availability before any external command is issued.
    HWND rainmeter{};
    if (std::any_of(plan.commands.begin(), plan.commands.end(),
                    [](const auto& c) { return c.rainmeterBang; })) {
        rainmeter = FindWindowW(L"DummyRainWClass", nullptr);
        if (!rainmeter) {
            result.code = HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
            result.error = L"Rainmeter 전용 Bang을 처리할 실행 중인 Rainmeter가 없습니다.";
            return result;
        }
    }
    for (const auto& command : plan.commands) {
        if (command.rainmeterBang) result.code = sendRainmeterBang(command.target, rainmeter);
        else {
            SHELLEXECUTEINFOW info{sizeof(info)};
            info.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI | SEE_MASK_DOENVSUBST;
            info.lpFile = command.target.c_str();
            info.lpParameters = command.arguments.empty() ? nullptr : command.arguments.c_str();
            info.nShow = SW_SHOWNORMAL;
            if (!ShellExecuteExW(&info)) result.code = HRESULT_FROM_WIN32(GetLastError());
        }
        if (FAILED(result.code)) {
            result.error = result.code == HRESULT_FROM_WIN32(ERROR_TIMEOUT) ?
                L"응답 대기가 끝났습니다. 실행 결과는 불명확하며 자동 재실행하지 않습니다." :
                L"실행 요청을 전달하지 못했습니다. 대상·인수·Windows 연결 프로그램을 확인하세요.";
            break;
        }
        ++result.accepted;
    }
    return result;
}

LaunchResult executeLaunch(std::uint64_t id, const LaunchAction& action) {
    if (isObjectAction(action) || action.type==LaunchType::DetailScene) {
        LaunchResult result{id}; result.code=E_INVALIDARG;
        result.error=action.type==LaunchType::DetailScene?L"하위 장면은 HUD에서만 열 수 있습니다.":
            L"객체 동작은 HUD 장면에서만 처리할 수 있습니다.";
        return result;
    }
    if (action.type == LaunchType::Text) return executeLaunch(id, action.path);
    LaunchResult result{id};
    result.total = 1;
    SHELLEXECUTEINFOW info{sizeof(info)};
    info.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    info.nShow = SW_SHOWNORMAL;
    if (action.type == LaunchType::Application) {
        if (action.shellId.size() < sizeof(USHORT)) {
            result.code = E_INVALIDARG; result.error = L"앱을 다시 선택하세요."; return result;
        }
        info.fMask |= SEE_MASK_INVOKEIDLIST;
        info.lpIDList = const_cast<unsigned char*>(action.shellId.data());
    } else {
        info.lpFile = action.path.c_str(); // selected filesystem path, never a command string
    }
    if (ShellExecuteExW(&info)) result.accepted = 1;
    else {
        result.code = HRESULT_FROM_WIN32(GetLastError());
        result.error = L"선택한 대상을 열지 못했습니다. 앱 설치 상태와 파일/폴더 위치를 확인하세요.";
    }
    return result;
}

LaunchService::LaunchService(HWND window, UINT ready, UINT stopped)
    : window_(window), ready_(ready), stopped_(stopped),
      worker_([this](std::stop_token token) { run(token); }) {}
LaunchService::~LaunchService() { stop(); }
bool LaunchService::submit(std::uint64_t id, LaunchAction action) {
    if (action.type==LaunchType::DetailScene) return false;
    std::lock_guard lock(mutex_);
    if (busy_ || stopping_) {
        try { HUD_LOG_EVENT(LogLevel::Warn,"action","launch_rejected",{{"objectId",id},{"reason",stopping_?"stopping":"busy"}}); } catch (...) {}
        return false;
    }
    try { HUD_LOG_EVENT(LogLevel::Info,"action","launch_accepted",{{"objectId",id},{"type",static_cast<unsigned>(action.type)}}); } catch (...) {}
    busy_ = true; pending_ = std::make_pair(id, std::move(action)); wake_.notify_all(); return true;
}
std::optional<LaunchResult> LaunchService::take() {
    std::lock_guard lock(mutex_);
    auto result = std::move(result_); result_.reset();
    if (result) busy_ = false;
    return result;
}
void LaunchService::stop() {
    { std::lock_guard lock(mutex_); stopping_ = true; }
    worker_.request_stop(); wake_.notify_all();
}
void LaunchService::run(std::stop_token token) {
    const auto com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    for (;;) {
        std::optional<std::pair<std::uint64_t, LaunchAction>> request;
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, token, [this] { return pending_.has_value(); });
            if (token.stop_requested()) break;
            request = std::move(pending_); pending_.reset();
        }
        LaunchResult result{request->first};
        try {
            if (FAILED(com)) { result.code = com; result.error = L"Windows 실행 서비스를 초기화하지 못했습니다."; }
            else result = executeLaunch(request->first, request->second);
        } catch (...) { result.code = E_FAIL; result.error = L"실행 요청을 처리하지 못했습니다. 자동 재실행하지 않습니다."; }
        try { HUD_LOG_EVENT(FAILED(result.code)?LogLevel::Error:LogLevel::Info,"action","launch_terminal",
            {{"objectId",result.objectId},{"accepted",result.accepted},{"total",result.total},
             {"hresult",static_cast<std::int32_t>(result.code)},
             {"errorCode",FAILED(result.code)?"ACTION_LAUNCH_FAILED":""}}); } catch (...) {}
        { std::lock_guard lock(mutex_); result_ = std::move(result); }
        PostMessageW(window_, ready_, 0, 0);
    }
    if (SUCCEEDED(com)) CoUninitialize();
    PostMessageW(window_, stopped_, 0, 0);
}
}
