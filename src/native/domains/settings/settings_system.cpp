#include "settings_system.hpp"
#include "content/content_contract.hpp"
#include "native/logging_system.hpp"
#include "native/resource.h"
#include "native/runtime_requirements.hpp"
#if !WALLPAPER_HUD_STUDIO && HUD_DISTRIBUTION_BUILD
#include "native/user_profile_paths.hpp"
#endif
#include "native/json_wire_unsigned.hpp"
#include "native/domains/persistence/state_identity.hpp"
#include "settings_load_state.hpp"
#include "native/domains/editor/object_editor_image_style_patch.hpp"
#include "settings_screen_color.hpp"
#include "settings_window_geometry.hpp"
#include <dwmapi.h>
#include <objbase.h>
#include <WebView2.h>
#include <wrl.h>
#include <algorithm>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <cmath>
#include <roapi.h>
#include <winrt/Windows.UI.h>
#include <winrt/Windows.UI.ViewManagement.h>

namespace hud {
bool settingsAppearanceDark(std::string_view appearance,bool fallback) {
    if (appearance=="dark") return true;
    if (appearance=="light") return false;
    const auto initialized=RoInitialize(RO_INIT_SINGLETHREADED);
    if (FAILED(initialized)) return fallback;
    auto dark=fallback;
    try {
        const auto foreground=winrt::Windows::UI::ViewManagement::UISettings().GetColorValue(
            winrt::Windows::UI::ViewManagement::UIColorType::Foreground);
        dark=5*foreground.G+2*foreground.R+foreground.B>8*128;
    } catch (...) {}
    RoUninitialize();
    return dark;
}

namespace {
using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;
constexpr wchar_t settingsClass[] = L"WallpaperHUD.Settings";
constexpr wchar_t editorClass[] = L"WallpaperHUD.ObjectEditorWeb";
constexpr wchar_t messageClass[] = L"WallpaperHUD.MessageWeb";
using namespace settings_window_geometry;
constexpr wchar_t settingsOrigin[] = L"https://settings.wallpaper-hud.local/index.html";
constexpr wchar_t editorOrigin[] = L"https://settings.wallpaper-hud.local/editor.html";
constexpr wchar_t messageOrigin[] = L"https://settings.wallpaper-hud.local/message.html";
constexpr int settingsResource = 301;
constexpr auto presetExportSelectionsKey = "presetExportSelections";

bool validPresetExportSelection(const nlohmann::json& selection) {
    const auto validId=[](const nlohmann::json& id) {
        return id.is_string() && validRequestIdentity(id.get_ref<const std::string&>());
    };
    if (!selection.is_object() || selection.size()!=3 || !selection.contains("id") || !validId(selection.at("id")))
        return false;
    for (const auto* key:{"excludedObjectLibraryIds","excludedDetailSceneIds"}) {
        const auto found=selection.find(key);
        if (found==selection.end() || !found->is_array() || found->size()>stateLimits::objects ||
            !std::all_of(found->begin(),found->end(),validId)) return false;
    }
    return true;
}

nlohmann::json rememberPresetExportSelection(const nlohmann::json& previous,const nlohmann::json& selection) {
    auto recent=nlohmann::json::array();
    const auto budget=stateLimits::environmentBytes/2;
    std::size_t bytes=2;
    const auto append=[&](const nlohmann::json& row) {
        // The environment writer indents each preference row under navigation.
        const auto encoded=row.dump(2);
        const auto size=encoded.size()+6*(1+std::count(encoded.begin(),encoded.end(),'\n'))+2;
        if (size>budget-bytes) return;
        recent.push_back(row);
        bytes+=size;
    };
    if (!selection.at("excludedObjectLibraryIds").empty() || !selection.at("excludedDetailSceneIds").empty())
        append(selection);
    if (previous.is_array()) for (const auto& row:previous)
        if (validPresetExportSelection(row) && row.at("id")!=selection.at("id")) append(row);
    return recent;
}

bool customCaptionColorSupported() {
    // Explicit RGB caption colors remain Windows 11-only.
    OSVERSIONINFOEXW version{sizeof(version)};
    version.dwMajorVersion=10; version.dwMinorVersion=0; version.dwBuildNumber=22000;
    auto conditions=VerSetConditionMask(0,VER_MAJORVERSION,VER_GREATER_EQUAL);
    conditions=VerSetConditionMask(conditions,VER_MINORVERSION,VER_GREATER_EQUAL);
    conditions=VerSetConditionMask(conditions,VER_BUILDNUMBER,VER_GREATER_EQUAL);
    return VerifyVersionInfoW(&version,VER_MAJORVERSION|VER_MINORVERSION|VER_BUILDNUMBER,conditions)!=FALSE;
}
std::wstring wide(const std::string& value) {
    if (value.empty()) return {};
    const auto size=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,value.data(),static_cast<int>(value.size()),nullptr,0);
    if (!size) return {};
    std::wstring result(size,L'\0');
    MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,value.data(),static_cast<int>(value.size()),result.data(),size);
    return result;
}
std::string utf8(const wchar_t* value) {
    if (!value || !*value) return {};
    const auto size=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,value,-1,nullptr,0,nullptr,nullptr);
    if (size<=1) return {};
    std::string result(size,'\0');
    WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,value,-1,result.data(),size,nullptr,nullptr);
    result.pop_back(); return result;
}
void wireUnsigned(nlohmann::json& value) {
    if (value.is_object() || value.is_array()) {
        for (auto& child:value) wireUnsigned(child);
    } else if (value.is_number_unsigned() || (value.is_number_integer() && value.get<std::int64_t>()>=0)) {
        value=stateWireUnsigned(stateUnsigned(value));
    }
}
}

struct SettingsSystem::Impl : std::enable_shared_from_this<SettingsSystem::Impl> {
    enum class HideReason { Programmatic, UserClosed, PresentationFailed };
    enum class MessageClose { Ordinary, OwnerDestroyed, HostShutdown, DispatchFailed };

    HINSTANCE instance{};
    HWND owner{},window{};
    struct MessagePrompt {
        Message text;
        MessageCompletion completion;
        HWND inputGuard{},previousFocus{};
        bool ownerDisabled{},guardDisabled{};
        ULONGLONG startedAt{};
        std::optional<MessageResult> result;
    };
    std::optional<MessagePrompt> messagePrompt;
    std::shared_ptr<Impl> activeMessage;
    static constexpr UINT finishMessagePrompt=WM_APP+1;
    static constexpr ULONGLONG messageTimeoutMs=10'000;
    std::filesystem::path dataRoot;
    Handler handler;
    WindowChangedHandler windowChanged;
    ComPtr<ICoreWebView2Environment> environment;
    ComPtr<ICoreWebView2Controller> controller;
    ComPtr<ICoreWebView2> webview;
    SettingsScreenColor screenColor;
    nlohmann::json model=nlohmann::json::object(),nav=nlohmann::json::object();
    std::optional<nlohmann::json> publishedAppHeader;
    bool appModelPatches{},appUserEditPatched{},appSettingsShown{};
    bool starting{},ready{},disposed{},operationBusy{},documentBusy{},closing{};
    bool requestedOpen{},activateRequested{true};
    struct ObjectEditorCloseRequest {
        std::string token,session,targetVersion;
        std::uint64_t documentTicket{};
    };
    std::optional<ObjectEditorCloseRequest> objectEditorClose;
    std::uint64_t objectEditorCloseSerial{};
    bool editorPresentationRequired{},editorPresented{};
    unsigned long long editorPresentationRevision{};
    ULONGLONG editorPresentationStartedAt{};
    SettingsLoadState loadState;
#if WALLPAPER_HUD_STUDIO
    bool development{};
#else
    static constexpr bool development=false;
#endif
    std::optional<bool> captionDark;
    COLORREF captionBackground{};
    std::wstring entryUrl{settingsOrigin};
    SettingsSystem::View view{SettingsSystem::View::App};
    std::optional<POINT> placement;
    int preferredEditorHeight=editorMaxHeightDip;
    std::optional<int> resizingEditorHeight;
    unsigned generation{};
    ULONGLONG loadingShownAt{};
    std::string loadingAppearance{"system"};
    bool loadingTimerArmed{};
    static constexpr UINT_PTR loadingTimerId=1;
    static constexpr UINT_PTR loadDeadlineTimerId=2;

    Impl(HINSTANCE value,HWND parent,std::filesystem::path root,Handler action,SettingsSystem::View selectedView)
        : instance(value),owner(parent),dataRoot(std::move(root)),handler(std::move(action)),view(selectedView) {
#if !WALLPAPER_HUD_STUDIO && HUD_DISTRIBUTION_BUILD
        dataRoot=currentInstalledUserProfilePaths().webViewRoot;
#endif
        if (view==SettingsSystem::View::ObjectEditor) entryUrl=editorOrigin;
        if (view==SettingsSystem::View::Message) entryUrl=messageOrigin;
#if WALLPAPER_HUD_STUDIO
        wchar_t url[128]{};
        if (GetEnvironmentVariableW(L"DMH_SETTINGS_DEV_URL",url,128) && std::wstring(url)==L"http://127.0.0.1:5173/") {
            development=true; entryUrl=view==SettingsSystem::View::ObjectEditor?L"http://127.0.0.1:5173/editor.html":
                view==SettingsSystem::View::Message?L"http://127.0.0.1:5173/message.html":url;
        }
#endif
    }
    void send(nlohmann::json value) {
        if (disposed || !handler) return;
        try { handler(std::move(value)); } catch (...) {}
    }
    bool messageExpired(ULONGLONG now) const {
        return messagePrompt && !loadState.finished() && now-messagePrompt->startedAt>=messageTimeoutMs;
    }
    void disableMessageOwners() {
        if (!messagePrompt) return;
        auto& prompt=*messagePrompt;
        prompt.previousFocus=GetFocus();
        prompt.ownerDisabled=IsWindowEnabled(owner)!=FALSE;
        prompt.guardDisabled=prompt.inputGuard!=owner && IsWindowEnabled(prompt.inputGuard)!=FALSE;
        if (prompt.ownerDisabled) EnableWindow(owner,FALSE);
        if (prompt.guardDisabled) EnableWindow(prompt.inputGuard,FALSE);
    }
    void finishMessage(MessageResult result,MessageClose reason=MessageClose::Ordinary) {
        if (!messagePrompt) return;
        const auto keepAlive=shared_from_this();
        auto prompt=std::exchange(messagePrompt,std::nullopt);
        const bool ownerAlive=IsWindow(owner)!=FALSE;
        const bool destroyWindow=reason!=MessageClose::OwnerDestroyed;
        const bool restoreFocus=destroyWindow && GetForegroundWindow()==window && ownerAlive;
        if (!ownerAlive || !destroyWindow) result=MessageResult::Canceled;
        if (prompt->guardDisabled && IsWindow(prompt->inputGuard)) EnableWindow(prompt->inputGuard,TRUE);
        if (prompt->ownerDisabled && ownerAlive) EnableWindow(owner,TRUE);
        if (destroyWindow) shutdown();
        else releaseView();
        if (restoreFocus && IsWindowVisible(owner) && IsWindowEnabled(owner)) {
            SetForegroundWindow(owner);
            if (prompt->previousFocus && (prompt->previousFocus==owner || IsChild(owner,prompt->previousFocus)))
                SetFocus(prompt->previousFocus);
        }
        if (reason==MessageClose::Ordinary && result==MessageResult::Unavailable && prompt->text.confirmLabel.empty() && IsWindow(owner))
            MessageBoxW(owner,prompt->text.body.c_str(),prompt->text.title.c_str(),MB_OK|MB_ICONINFORMATION);
        if (reason!=MessageClose::HostShutdown && prompt->completion) try { prompt->completion(result); } catch (...) {}
    }
    void queueMessageResult(MessageResult result) {
        if (!messagePrompt || messagePrompt->result) return;
        messagePrompt->result=result;
        if (!window) finishMessage(MessageResult::Unavailable);
        else if (!PostMessageW(window,finishMessagePrompt,0,0))
            finishMessage(MessageResult::Unavailable,MessageClose::DispatchFailed);
    }
    void rememberBounds() {
        if (!window || IsIconic(window)) return;
        RECT bounds{};
        if (GetWindowRect(window,&bounds)) nav["geometry"]={
            {"x",bounds.left},{"y",bounds.top},{"width",bounds.right-bounds.left},{"height",bounds.bottom-bounds.top}};
    }
    void remember() {
        if (view!=SettingsSystem::View::App) return;
        rememberBounds(); send({{"action","ui.navigation"},{"value",nav}});
    }
    UINT editorDpi() const {
        const auto dpi=GetDpiForWindow(window);
        if (dpi) return dpi;
        const auto ownerDpi=GetDpiForWindow(owner);
        return ownerDpi ? ownerDpi : referenceDpi;
    }
    void fitEditorWindow(const RECT& target,UINT dpi) {
        if (IsIconic(window)) return;
        MONITORINFO monitor{sizeof(monitor)};
        const bool hasWorkArea=GetMonitorInfoW(MonitorFromRect(&target,MONITOR_DEFAULTTONEAREST),&monitor)!=FALSE;
        const auto workHeight=hasWorkArea ? monitor.rcWork.bottom-monitor.rcWork.top : LONG_MAX;
        const auto size=editorWindowSize(resizingEditorHeight.value_or(preferredEditorHeight),dpi,workHeight);
        POINT position{target.left,target.top};
        if (hasWorkArea) position=workAreaPosition(position,size,monitor.rcWork);
        RECT current{};
        if (GetWindowRect(window,&current) && current.left==position.x && current.top==position.y &&
            current.right-current.left==size.cx && current.bottom-current.top==size.cy) return;
        SetWindowPos(window,nullptr,position.x,position.y,size.cx,size.cy,SWP_NOZORDER|SWP_NOACTIVATE);
    }
    void fitEditorWindow() {
        RECT current{};
        if (GetWindowRect(window,&current)) fitEditorWindow(current,editorDpi());
    }
    void applyPlacement() {
        if (view!=SettingsSystem::View::ObjectEditor || !window || !placement || IsIconic(window)) return;
        MONITORINFO monitor{sizeof(monitor)}; RECT bounds{};
        if (!GetMonitorInfoW(MonitorFromPoint(*placement,MONITOR_DEFAULTTONEAREST),&monitor) ||
            !GetWindowRect(window,&bounds)) return;
        const auto coordinate=[](int origin,int gap,int start,int end,int extent,bool preferAfter) {
            const auto low=static_cast<long long>(start),high=static_cast<long long>(end);
            const auto last=std::max(low,high-extent);
            const auto after=static_cast<long long>(origin)+gap;
            const auto before=static_cast<long long>(origin)-gap-extent;
            const auto fits=[&](long long value) { return value>=low && value<=last; };
            const auto preferred=preferAfter?after:before;
            const auto alternate=preferAfter?before:after;
            if (fits(preferred)) return static_cast<int>(preferred);
            if (fits(alternate)) return static_cast<int>(alternate);
            const auto chosen=high-origin>=origin-low?after:before;
            return static_cast<int>(std::clamp(chosen,low,last));
        };
        const auto place=[&](SIZE size) {
            SetWindowPos(window,nullptr,
                coordinate(placement->x,80,monitor.rcWork.left,monitor.rcWork.right,size.cx,true),
                coordinate(placement->y,10,monitor.rcWork.top,monitor.rcWork.bottom,size.cy,false),
                0,0,SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE);
        };
        const auto previous=rectangleSize(bounds);
        place(previous);
        // The move can synchronously change DPI and resize the window before it is shown.
        fitEditorWindow();
        if (GetWindowRect(window,&bounds)) {
            const auto size=rectangleSize(bounds);
            if (size.cx!=previous.cx || size.cy!=previous.cy) place(size);
        }
    }
    void bounds() {
        if (controller && window) { RECT client{}; GetClientRect(window,&client); controller->put_Bounds(client); }
    }
    void notifyAppSettingsHidden() {
        appSettingsShown=false;
        if (view==SettingsSystem::View::App && ready && webview)
            webview->PostWebMessageAsJson(LR"({"kind":"appSettingsHidden"})");
    }
    void viewVisibility() {
        const bool windowVisible=window && IsWindowVisible(window) && !IsIconic(window);
        if (!requestedOpen || !windowVisible) screenColor.cancel();
        if (controller && window) {
            const bool visible=loadState.finished() && !editorPresentationRequired && windowVisible;
            controller->put_IsVisible(visible);
            if (view==SettingsSystem::View::App && requestedOpen && visible && ready && webview && !appSettingsShown)
                appSettingsShown=SUCCEEDED(webview->PostWebMessageAsJson(LR"({"kind":"appSettingsShown"})"));
        }
        publishObjectEditorVisibility();
        syncLoadingAnimation();
    }
    bool editorPresentationExpired(ULONGLONG now) const {
        return editorPresentationRequired && editorPresentationStartedAt &&
            now-editorPresentationStartedAt>=SettingsLoadState::timeoutMs;
    }
    nlohmann::json documentPresentationStatus() const {
        nlohmann::json status={{"view",view==SettingsSystem::View::ObjectEditor?"objectEditor":
            view==SettingsSystem::View::Message?"message":"app"},
            {"hostGeneration",generation},{"documentTicket",loadState.ticket()},
            {"bridgeReady",ready},{"documentReady",loadState.finished()}};
        if (view!=SettingsSystem::View::ObjectEditor) return status;
        status["editorPresentationRevision"]=editorPresentationRevision;
        status["editorPresentationRequired"]=editorPresentationRequired;
        status["editorPresented"]=editorPresented;
        if (const auto scene=model.find("scene");scene!=model.end() && scene->is_object()) {
            status["sceneId"]=scene->value("sceneId",std::string{});
            status["sceneEpoch"]=scene->value("epoch",nlohmann::json{});
            status["sceneGeneration"]=scene->value("generation",nlohmann::json{});
        }
        if (const auto editor=model.find("objectEditor");editor!=model.end() && editor->is_object()) {
            status["editorSession"]=editor->value("session",std::string{});
            status["targetVersion"]=editor->value("targetVersion",nlohmann::json{});
            status["waitingForBindings"]=editor->value("waitingForBindings",false);
            if (const auto pending=editor->find("pendingSelection");pending!=editor->end() && pending->is_object())
                status["pendingVersion"]=pending->value("version",nlohmann::json{});
        }
        return status;
    }
    void publishObjectEditorVisibility() {
        if (view!=SettingsSystem::View::ObjectEditor || !webview || !ready) return;
        const bool visible=window && requestedOpen && loadState.finished() && !editorPresentationRequired &&
            IsWindowVisible(window) && !IsIconic(window);
        const auto data=wide(nlohmann::json{{"kind","objectEditorVisibility"},{"visible",visible}}.dump());
        webview->PostWebMessageAsJson(data.c_str());
    }
    void screenColorReply(std::string request,std::optional<COLORREF> color,bool failed) {
        if (!webview || !ready) return;
        nlohmann::json reply={{"kind","objectEditorScreenColor"},{"requestId",std::move(request)},
            {"status",failed?"failed":color?"selected":"canceled"}};
        if (color) {
            constexpr char digits[]="0123456789ABCDEF";
            auto hex=std::string("#000000");
            const unsigned channels[]={GetRValue(*color),GetGValue(*color),GetBValue(*color)};
            for (unsigned i=0;i<3;++i) {
                hex[1+2*i]=digits[channels[i]>>4];
                hex[2+2*i]=digits[channels[i]&15];
            }
            reply["color"]=std::move(hex);
        }
        const auto data=wide(reply.dump());
        webview->PostWebMessageAsJson(data.c_str());
    }
    void screenColorCommand(const nlohmann::json& event,bool cancel) {
        if (view!=SettingsSystem::View::ObjectEditor) return;
        const auto request=event.value("requestId",std::string{});
        if (request.size()>128 || !validRequestIdentity(request)) return;
        if (cancel) {screenColor.cancel(request);return;}
        const auto weak=weak_from_this();
        if (!ready || !requestedOpen || !loadState.finished() || editorPresentationRequired ||
            !window || !IsWindowVisible(window) || IsIconic(window) ||
            !screenColor.start(instance,window,request,[weak](std::string id,std::optional<COLORREF> color,bool failed) {
                if (const auto self=weak.lock()) try {self->screenColorReply(std::move(id),color,failed);} catch (...) {}
            })) screenColorReply(request,std::nullopt,true);
    }
    bool showingLoading() const {
        return view!=SettingsSystem::View::App && requestedOpen &&
            (!loadState.finished() || editorPresentationRequired);
    }
    void stopLoadDeadline() { if (window) KillTimer(window,loadDeadlineTimerId); }
    bool watchLoadDeadline() {
        stopLoadDeadline();
        if (!window || (!loadState.pending() && !editorPresentationRequired)) return true;
        const auto now=GetTickCount64();
        auto remaining=loadState.pending()?loadState.remainingMs(now):SettingsLoadState::timeoutMs;
        if (editorPresentationRequired && editorPresentationStartedAt) {
            const auto editorRemaining=editorPresentationExpired(now)?0:
                SettingsLoadState::timeoutMs-(now-editorPresentationStartedAt);
            remaining=std::min(remaining,editorRemaining);
        }
        if (messagePrompt && !loadState.finished()) {
            const auto messageRemaining=messageExpired(now)?0:messageTimeoutMs-(now-messagePrompt->startedAt);
            remaining=std::min(remaining,messageRemaining);
        }
        if (!remaining) { fail(HRESULT_FROM_WIN32(ERROR_TIMEOUT)); return false; }
        if (SetTimer(window,loadDeadlineTimerId,static_cast<UINT>(remaining),nullptr)) return true;
        fail(HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_MEMORY)); return false;
    }
    void stopLoadingAnimation() {
        if (window && loadingTimerArmed) KillTimer(window,loadingTimerId);
        loadingTimerArmed=false;
    }
    void syncLoadingAnimation() {
        if (!window || !showingLoading() || !IsWindowVisible(window) || IsIconic(window)) {
            stopLoadingAnimation(); return;
        }
        if (!loadingTimerArmed) loadingTimerArmed=SetTimer(window,loadingTimerId,40,nullptr)!=0;
    }
    void resolveLoadingTheme() {
        const auto dark=settingsAppearanceDark(loadingAppearance,captionDark.value_or(false));
        captionDark=dark;
        captionBackground=dark?RGB(32,32,32):RGB(241,243,249);
        viewBackground(); applyCaption();
        if (window && showingLoading()) InvalidateRect(window,nullptr,FALSE);
    }
    void prepareLoadingTheme(const nlohmann::json& settings,bool refresh=false) {
        if (view==SettingsSystem::View::App || !settings.is_object()) return;
        const auto appearance=settings.value("appearance",std::string{"system"});
        if (refresh || !captionDark || appearance!=loadingAppearance) {
            loadingAppearance=appearance; resolveLoadingTheme();
        }
    }
    void paintLoading(HDC dc) const {
        RECT client{}; GetClientRect(window,&client);
        const auto background=captionDark?captionBackground:GetSysColor(COLOR_WINDOW);
        const auto dpi=GetDpiForWindow(window);
        const auto oldBrush=SelectObject(dc,GetStockObject(DC_BRUSH));
        const auto oldPen=SelectObject(dc,GetStockObject(NULL_PEN));
        const auto oldBrushColour=GetDCBrushColor(dc);
        SetDCBrushColor(dc,background);
        FillRect(dc,&client,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        const double scale=double(dpi)/96.0;
        const double phase=double(GetTickCount64()%1200)/1200.0*6.28318530718;
        for (int i=0;i<12;++i) {
            const double angle=phase+double(i)*6.28318530718/12.0;
            const double alpha=0.16+0.84*double(i+1)/12.0;
            const auto channel=[&](int bg,int fg){return BYTE(bg+(fg-bg)*alpha);};
            SetDCBrushColor(dc,RGB(channel(GetRValue(background),124),channel(GetGValue(background),58),channel(GetBValue(background),237)));
            const auto x=LONG(client.right/2+std::cos(angle)*14*scale);
            const auto y=LONG(client.bottom/2-18*scale+std::sin(angle)*14*scale);
            const auto r=std::max(2,MulDiv(3,dpi,96));
            Ellipse(dc,x-r,y-r,x+r,y+r);
        }
        SetDCBrushColor(dc,oldBrushColour); SelectObject(dc,oldPen); SelectObject(dc,oldBrush);
    }
    void showLoading(bool explicitOpen=false) {
        if (!window || !showingLoading()) return;
        viewVisibility();
        if (IsIconic(window) && !explicitOpen) return;
        if (!loadingShownAt) {
            loadingShownAt=GetTickCount64();
            try { HUD_LOG_EVENT(LogLevel::Info,"settings","loading_shown",documentPresentationStatus()); } catch (...) {}
        }
        const bool focus=activateRequested && (explicitOpen || !IsWindowVisible(window) || GetForegroundWindow()==window);
        ShowWindow(window,focus?(IsIconic(window)?SW_RESTORE:SW_SHOW):SW_SHOWNOACTIVATE);
        syncLoadingAnimation();
        if (focus) SetForegroundWindow(window);
        InvalidateRect(window,nullptr,FALSE); UpdateWindow(window);
    }
    void viewBackground() {
        if (!controller || !captionDark) return;
        ComPtr<ICoreWebView2Controller2> colours;
        if (SUCCEEDED(controller.As(&colours))) colours->put_DefaultBackgroundColor(
            COREWEBVIEW2_COLOR{255,GetRValue(captionBackground),GetGValue(captionBackground),GetBValue(captionBackground)});
    }
    void showWhenReady(bool explicitOpen=false) {
        if (!window || !loadState.finished()) return;
        const bool firstPresentation=starting;
        starting=false;
        if (!requestedOpen) { stopLoadDeadline(); return; }
        if (view==SettingsSystem::View::ObjectEditor && editorPresentationRequired &&
            (!editorPresented || (model.contains("objectEditor") && model["objectEditor"].is_object() &&
                model["objectEditor"].contains("pendingSelection")))) {
            watchLoadDeadline(); return;
        }
        stopLoadDeadline();
        if constexpr (developmentLoggingAvailable) {
            if (firstPresentation || loadingShownAt) try {
                auto presentation=documentPresentationStatus();
                presentation["loadingMs"]=loadingShownAt?GetTickCount64()-loadingShownAt:0;
                HUD_LOG_EVENT(LogLevel::Info,"settings","webview_ready",std::move(presentation));
            } catch (...) {}
        }
        loadingShownAt=0;
        editorPresentationRequired=false;
        editorPresentationStartedAt=0;
        // Completing in the background must not undo the user's minimization.
        if (IsIconic(window) && !explicitOpen) { viewVisibility(); return; }
        applyCaption();
        const bool focus=activateRequested && (explicitOpen || !IsWindowVisible(window) || GetForegroundWindow()==window);
        ShowWindow(window,focus?(IsIconic(window)?SW_RESTORE:SW_SHOW):SW_SHOWNOACTIVATE);
        viewVisibility();
        if (focus) {
            SetForegroundWindow(window);
            if (controller) controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
        }
    }
    void applyCaption() {
        static const bool customColourSupported=customCaptionColorSupported();
        if (!window || !captionDark) return;
        const BOOL dark=*captionDark;
        const COLORREF colour=dark?captionBackground:DWMWA_COLOR_DEFAULT;
        // Approved Windows 10 22H2+ exception: Tao's attribute-20 + BOOL path.
        // Windows retains ownership of the entire caption and resize frame.
        const auto themeResult=DwmSetWindowAttribute(window,DWMWA_USE_IMMERSIVE_DARK_MODE,&dark,sizeof(dark));
        const auto colourResult=customColourSupported?
            DwmSetWindowAttribute(window,DWMWA_CAPTION_COLOR,&colour,sizeof(colour)):S_OK;
        const BOOL active=GetActiveWindow()==window;
        DefWindowProcW(window,WM_NCACTIVATE,!active,0);
        DefWindowProcW(window,WM_NCACTIVATE,active,0);
        if (FAILED(themeResult) || FAILED(colourResult)) {
            const auto result=FAILED(themeResult)?themeResult:colourResult;
            try { HUD_LOG_EVENT(LogLevel::Error,"settings","caption_failed",
                {{"hresult",static_cast<std::int32_t>(result)},{"errorCode","SETTINGS_CAPTION_FAILED"}}); } catch (...) {}
            send({{"action","ui.error"},{"message","Settings title bar colors could not be applied."},
                {"code",static_cast<unsigned long>(result)}});
        }
    }
    nlohmann::json modelHeader() const {
        return {{"navigation",nav},{"presentationToken",presentationToken()}};
    }
    void publish() {
        // Hidden preload still needs its first model to finish the presentation handshake.
        if (!webview || !ready || (view==SettingsSystem::View::App && !requestedOpen && loadState.finished())) {
            publishedAppHeader.reset();
            return;
        }
        auto header=modelHeader();
        auto current=model;
        current.update(header);
        const auto data=wide(nlohmann::json{{"kind","model"},{"model",std::move(current)}}.dump());
        const auto posted=webview->PostWebMessageAsJson(data.c_str());
        if (view==SettingsSystem::View::App) {
            if (SUCCEEDED(posted)) {
                publishedAppHeader=std::move(header);
                appUserEditPatched=false;
            } else publishedAppHeader.reset();
        }
        publishObjectEditorVisibility();
    }
    void publishModelUpdate(const nlohmann::json& previous) {
        if (!appModelPatches || !publishedAppHeader || !webview || !ready || !requestedOpen) {
            publish();
            return;
        }
        auto fields=nlohmann::json::object();
        auto removed=nlohmann::json::array();
        for (const auto& [key,value]:model.items()) {
            const auto prior=previous.find(key);
            const bool userEditField=appUserEditPatched && (key=="scene" || key=="userEdit" || key=="studioWorkspace");
            if (prior==previous.end() || *prior!=value || userEditField) fields[key]=value;
        }
        for (auto item=previous.begin();item!=previous.end();++item)
            if (!model.contains(item.key())) removed.push_back(item.key());
        auto header=modelHeader();
        for (const auto& [key,value]:header.items())
            if (publishedAppHeader->at(key)!=value) fields[key]=value;
        if (fields.empty() && removed.empty()) return;
        const auto data=wide(nlohmann::json{{"kind","modelPatch"},
            {"fields",std::move(fields)},{"removed",std::move(removed)}}.dump());
        if (SUCCEEDED(webview->PostWebMessageAsJson(data.c_str()))) {
            publishedAppHeader=std::move(header);
            appUserEditPatched=false;
        } else publishedAppHeader.reset();
    }
    void releaseView() {
        screenColor.cancel();
        stopLoadingAnimation();
        stopLoadDeadline(); loadState.reset();
        ++generation; starting=ready=documentBusy=false; loadingShownAt=0;
        publishedAppHeader.reset(); appModelPatches=false; appUserEditPatched=false;
        appSettingsShown=false;
        editorPresentationRequired=editorPresented=false; editorPresentationRevision=0; editorPresentationStartedAt=0;
        if (controller) controller->Close();
        webview.Reset(); controller.Reset(); environment.Reset();
    }
    std::string presentationToken() const {
        auto token=std::to_string(loadState.ticket());
        if (view==SettingsSystem::View::ObjectEditor)
            token+=':'+std::to_string(editorPresentationRevision);
        return token;
    }
    void prepareEditorModel(const nlohmann::json& next) {
        if (view!=SettingsSystem::View::ObjectEditor || !next.contains("objectEditor")) return;
        // A preloaded document may already be ready with no selection. Require
        // Vue to present this selection before exposing the reused controller.
        if (!requestedOpen || !window || !IsWindowVisible(window) || IsIconic(window) || editorPresentationRequired) {
            if (!editorPresentationRequired) editorPresentationStartedAt=GetTickCount64();
            editorPresentationRequired=true; editorPresented=false;
            ++editorPresentationRevision;
            if (window) watchLoadDeadline();
        }
    }
    void shutdown() {
        if (closing) return;
        closing=true;
        if (activeMessage) {
            activeMessage->finishMessage(MessageResult::Canceled,MessageClose::HostShutdown);
            activeMessage.reset();
        }
        if (window) HUD_LOG_EVENT(LogLevel::Info,"settings","window_shutdown");
        if (requestedOpen) remember();
        objectEditorClose.reset();
        requestedOpen=false; releaseView();
        if (window) DestroyWindow(window);
        window=nullptr; closing=false;
    }
    void hide(HideReason reason=HideReason::Programmatic,bool clearGalleryCache=false) {
        objectEditorClose.reset();
        const bool wasOpen=requestedOpen;
        requestedOpen=false;
        if (wasOpen) {
            HUD_LOG_EVENT(LogLevel::Info,"settings","window_hidden");
            remember();
            notifyAppSettingsHidden();
        }
        screenColor.cancel();
        editorPresentationRequired=false; editorPresentationStartedAt=0;
        watchLoadDeadline();
        loadingShownAt=0;
        if (view!=SettingsSystem::View::App && webview) {
            const auto notice=wide(nlohmann::json{{"kind","hidden"},{"clearGalleryCache",clearGalleryCache}}.dump());
            webview->PostWebMessageAsJson(notice.c_str());
        }
        if (window) ShowWindow(window,SW_HIDE);
        viewVisibility();
        if (wasOpen && reason!=HideReason::Programmatic && view==SettingsSystem::View::ObjectEditor) {
            const auto notice=model.value("objectEditor",nlohmann::json::object());
            const auto* action=reason==HideReason::UserClosed?"objectEditor.closed":"objectEditor.presentationFailed";
            send({{"action",action},{"session",notice.value("session",std::string{})},
                {"targetVersion",notice.value("targetVersion",nlohmann::json{})}});
        }
    }
    bool objectEditorClosePending() const {
        return objectEditorClose && objectEditorClose->documentTicket==loadState.ticket();
    }
    bool requestObjectEditorClose() {
        if (objectEditorClosePending()) return true;
        objectEditorClose.reset();
        const auto editor=model.find("objectEditor");
        if (view!=SettingsSystem::View::ObjectEditor || !requestedOpen || !ready || !webview ||
            !loadState.finished() || editor==model.end() || !editor->is_object() ||
            editor->value("session",std::string{}).empty()) return false;
        try {
            ObjectEditorCloseRequest request{std::to_string(++objectEditorCloseSerial),
                editor->at("session").get<std::string>(),editor->at("targetVersion").get<std::string>(),loadState.ticket()};
            const auto data=wide(nlohmann::json{{"kind","objectEditorCloseRequested"},{"closeToken",request.token},
                {"session",request.session},{"targetVersion",request.targetVersion}}.dump());
            objectEditorClose=std::move(request);
            if (SUCCEEDED(webview->PostWebMessageAsJson(data.c_str()))) return true;
        } catch (...) {}
        objectEditorClose.reset();
        MessageBeep(MB_ICONINFORMATION);
        return true;
    }
    void requestUserClose() {
        if (view==SettingsSystem::View::Message) { queueMessageResult(MessageResult::Canceled); return; }
        if (!requestObjectEditorClose()) hide(HideReason::UserClosed);
    }
    bool finishObjectEditorClose(std::string_view token,std::string_view session,std::string_view targetVersion,bool accept) {
        if (!objectEditorClosePending() || objectEditorClose->token!=token || objectEditorClose->session!=session ||
            objectEditorClose->targetVersion!=targetVersion) return false;
        auto request=std::move(*objectEditorClose);
        objectEditorClose.reset();
        const auto editor=model.find("objectEditor");
        if (accept && requestedOpen && editor!=model.end() && editor->is_object() &&
            editor->value("session",std::string{})==session && editor->value("targetVersion",std::string{})==targetVersion) {
            hide(HideReason::UserClosed);
        } else if (ready && webview) {
            const auto data=wide(nlohmann::json{{"kind","objectEditorCloseCanceled"},{"closeToken",std::move(request.token)},
                {"session",std::move(request.session)},{"targetVersion",std::move(request.targetVersion)}}.dump());
            webview->PostWebMessageAsJson(data.c_str());
        }
        return true;
    }
    void fail(HRESULT result,bool runtimeRequired=false) {
        if (!window) return;
        if (view==SettingsSystem::View::Message) { queueMessageResult(MessageResult::Unavailable); return; }
        if constexpr (developmentLoggingAvailable) try {
            auto presentation=documentPresentationStatus();
            presentation["hresult"]=static_cast<std::int32_t>(result);
            presentation["errorCode"]=runtimeRequired?"SETTINGS_WEBVIEW_RUNTIME_REQUIRED":
                result==HRESULT_FROM_WIN32(ERROR_TIMEOUT)?"SETTINGS_WEBVIEW_TIMEOUT":"SETTINGS_WEBVIEW_FAILED";
            HUD_LOG_EVENT(LogLevel::Error,"settings","webview_failed",std::move(presentation));
        } catch (...) {}
        const bool notify=requestedOpen;
        // Hiding may re-arm the preload deadline. Retire the failed document
        // first so the expired deadline cannot reenter this failure callback.
        releaseView();
        if (notify && view==SettingsSystem::View::ObjectEditor) hide(HideReason::PresentationFailed);
        else {
            requestedOpen=false;
            if (window) ShowWindow(window,SW_HIDE);
        }
        const bool korean=GetUserDefaultUILanguage()==MAKELANGID(LANG_KOREAN,SUBLANG_DEFAULT);
        const auto message=result==HRESULT_FROM_WIN32(ERROR_TIMEOUT)?
            (korean?L"설정 화면이 제한 시간 안에 준비되지 않았습니다.\n창을 다시 열어 재시도해 주세요. HUD는 계속 실행됩니다.":
                L"The settings interface did not become ready in time.\nReopen the window to retry. The HUD will keep running."):runtimeRequired?
            (korean?L"환경 설정에는 Microsoft Edge WebView2 Runtime 111 이상이 필요합니다.\n최신 Evergreen Runtime을 설치하거나 업데이트해 주세요.\nHUD는 계속 실행됩니다.":
                L"Settings requires Microsoft Edge WebView2 Runtime 111 or later.\nInstall or update the latest Evergreen Runtime.\nThe HUD will keep running."):
            (korean?L"환경 설정을 열 수 없습니다. Microsoft Edge WebView2 Runtime 설치 여부를 확인해 주세요.\nHUD는 계속 실행됩니다.":
                L"Settings could not be opened. Check that Microsoft Edge WebView2 Runtime is installed.\nThe HUD will keep running.");
        if (notify) {
            MessageBoxW(owner,message,L"DMeloper's Wallpaper HUD",MB_OK|MB_ICONERROR);
            send({{"action","ui.error"},{"message","Settings WebView2 could not be initialized."},{"code",static_cast<unsigned long>(result)}});
        }
        shutdown();
    }
    HRESULT resource(ICoreWebView2WebResourceRequestedEventArgs* args) {
        ComPtr<ICoreWebView2WebResourceRequest> request;
        if (FAILED(args->get_Request(&request))) return S_OK;
        LPWSTR uri{}; request->get_Uri(&uri);
        std::unique_ptr<wchar_t,decltype(&CoTaskMemFree)> uriOwner(uri,&CoTaskMemFree);
        const bool index=uriOwner && std::wstring_view(uriOwner.get())==entryUrl;
        uriOwner.reset();
        const auto resource=FindResourceW(instance,MAKEINTRESOURCEW(settingsResource),RT_RCDATA);
        const auto loaded=resource?LoadResource(instance,resource):nullptr;
        const auto bytes=loaded?LockResource(loaded):nullptr;
        const auto size=resource?SizeofResource(instance,resource):0;
        ComPtr<IStream> stream;
        if (FAILED(CreateStreamOnHGlobal(nullptr,TRUE,&stream))) return S_OK;
        const char missing[]="Settings interface is unavailable.";
        const bool found=index && bytes && size;
        ULONG written{};
        stream->Write(found?bytes:missing,found?size:static_cast<ULONG>(sizeof(missing)-1),&written);
        LARGE_INTEGER zero{}; stream->Seek(zero,STREAM_SEEK_SET,nullptr);
        ComPtr<ICoreWebView2WebResourceResponse> response;
        const auto headers=L"Content-Type: text/html; charset=utf-8\r\nCache-Control: no-store\r\nContent-Security-Policy: default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; img-src data:; font-src data:; connect-src 'none'; base-uri 'none'; form-action 'none'";
        if (SUCCEEDED(environment->CreateWebResourceResponse(stream.Get(),found?200:404,found?L"OK":L"Not Found",headers,&response)))
            args->put_Response(response.Get());
        return S_OK;
    }
    void configure(unsigned token) {
        if (disposed || token!=generation || !window || !controller) return;
        if (FAILED(controller->get_CoreWebView2(&webview))) { fail(E_FAIL); return; }
        viewBackground();
        ComPtr<ICoreWebView2Settings> options;
        if (SUCCEEDED(webview->get_Settings(&options))) {
            options->put_AreDefaultContextMenusEnabled(development);
            options->put_AreDevToolsEnabled(development);
            options->put_IsStatusBarEnabled(FALSE);
            options->put_IsWebMessageEnabled(TRUE);
            options->put_IsZoomControlEnabled(FALSE);
        }
        const auto weak=weak_from_this();
        EventRegistrationToken registration{};
        webview->AddWebResourceRequestedFilter(L"https://settings.wallpaper-hud.local/*",COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL);
        webview->add_WebResourceRequested(Callback<ICoreWebView2WebResourceRequestedEventHandler>(
            [weak,token](ICoreWebView2*,ICoreWebView2WebResourceRequestedEventArgs* args)->HRESULT {
                if (const auto self=weak.lock();self && self->generation==token) return self->resource(args);
                return S_OK;
            }).Get(),&registration);
        const auto navigationStarting=webview->add_NavigationStarting(Callback<ICoreWebView2NavigationStartingEventHandler>(
            [weak,token](ICoreWebView2*,ICoreWebView2NavigationStartingEventArgs* args)->HRESULT {
                LPWSTR uri{}; args->get_Uri(&uri);
                const std::unique_ptr<wchar_t,decltype(&CoTaskMemFree)> uriOwner(uri,CoTaskMemFree);
                const auto self=weak.lock();
                if (!self || token!=self->generation || !uri || std::wstring(uri)!=self->entryUrl) args->put_Cancel(TRUE);
                else {
                    UINT64 navigationId{};
                    const auto code=args->get_NavigationId(&navigationId);
                    if (FAILED(code)) { self->fail(code); return S_OK; }
                    self->screenColor.cancel();
                    self->starting=true; self->ready=false;
                    self->publishedAppHeader.reset(); self->appModelPatches=false; self->appUserEditPatched=false;
                    self->appSettingsShown=false;
                    self->loadState.beginNavigation(navigationId,GetTickCount64());
                    if (!self->watchLoadDeadline()) return S_OK;
                    self->viewVisibility();
                    if (self->showingLoading()) self->showLoading();
                    else ShowWindow(self->window,SW_HIDE);
                }
                return S_OK;
            }).Get(),&registration);
        if (FAILED(navigationStarting)) { fail(navigationStarting); return; }
        const auto navigationCompleted=webview->add_NavigationCompleted(Callback<ICoreWebView2NavigationCompletedEventHandler>(
            [weak,token](ICoreWebView2*,ICoreWebView2NavigationCompletedEventArgs* args)->HRESULT {
                const auto self=weak.lock(); if (!self || self->generation!=token || self->disposed) return S_OK;
                UINT64 navigationId{};
                if (FAILED(args->get_NavigationId(&navigationId)) || !self->loadState.ownsNavigation(navigationId)) return S_OK;
                if (self->loadState.expired(GetTickCount64())) { self->fail(HRESULT_FROM_WIN32(ERROR_TIMEOUT)); return S_OK; }
                BOOL success{}; args->get_IsSuccess(&success);
                if (!success) { self->fail(E_FAIL); return S_OK; }
                if (self->loadState.navigationCompleted(navigationId)) self->showWhenReady();
                return S_OK;
            }).Get(),&registration);
        if (FAILED(navigationCompleted)) { fail(navigationCompleted); return; }
        webview->add_ProcessFailed(Callback<ICoreWebView2ProcessFailedEventHandler>(
            [weak,token](ICoreWebView2*,ICoreWebView2ProcessFailedEventArgs*)->HRESULT {
                if (const auto self=weak.lock();self && self->generation==token && !self->disposed) self->fail(E_FAIL);
                return S_OK;
            }).Get(),&registration);
        webview->add_NewWindowRequested(Callback<ICoreWebView2NewWindowRequestedEventHandler>(
            [](ICoreWebView2*,ICoreWebView2NewWindowRequestedEventArgs* args)->HRESULT {
                args->put_Handled(TRUE); return S_OK;
            }).Get(),&registration);
        const auto webMessages=webview->add_WebMessageReceived(Callback<ICoreWebView2WebMessageReceivedEventHandler>(
            [weak,token](ICoreWebView2*,ICoreWebView2WebMessageReceivedEventArgs* args)->HRESULT {
                const auto self=weak.lock(); if (!self || self->generation!=token || self->disposed) return S_OK;
                LPWSTR source{}; args->get_Source(&source);
                const std::unique_ptr<wchar_t,decltype(&CoTaskMemFree)> sourceOwner(source,CoTaskMemFree);
                const bool local=source && std::wstring(source)==self->entryUrl;
                if (!local) return S_OK;
                LPWSTR text{};
                if (FAILED(args->get_WebMessageAsJson(&text))) return S_OK;
                const std::unique_ptr<wchar_t,decltype(&CoTaskMemFree)> textOwner(text,CoTaskMemFree);
                const auto bytes=utf8(text);
                if (bytes.size()>1024*1024) return S_OK;
                try {
                    auto event=nlohmann::json::parse(bytes);
                    if (!event.is_object()) return S_OK;
                    const auto action=event.value("action",std::string{});
                    if (action=="ui.ready") {
                        self->ready=true;
                        if (self->view==SettingsSystem::View::App) {
                            self->publishedAppHeader.reset();
                            self->appModelPatches=event.value("modelPatchVersion",nlohmann::json{})==1;
                            if (!self->requestedOpen) self->notifyAppSettingsHidden();
                            self->send(std::move(event));
                            // The ready response normally already published the initial model.
                            if (!self->publishedAppHeader) self->publish();
                        } else self->publish();
                    }
                    else if (action=="ui.presented") {
                        if (event.value("presentationToken",std::string{})==self->presentationToken()) {
                            const auto now=GetTickCount64();
                            if ((self->loadState.pending() && self->loadState.expired(now)) || self->editorPresentationExpired(now) ||
                                self->messageExpired(now)) {
                                self->fail(HRESULT_FROM_WIN32(ERROR_TIMEOUT)); return S_OK;
                            }
                            self->editorPresented=true;
                            if (self->loadState.acknowledge(self->loadState.ticket()) || self->loadState.finished()) self->showWhenReady();
                        }
                    }
                    else if (action=="ui.caption") {
                        const auto colour=event.value("background",std::string{});
                        if (colour.size()==7 && colour[0]=='#' && colour.find_first_not_of("0123456789abcdefABCDEF",1)==std::string::npos) {
                            const auto rgb=std::stoul(colour.substr(1),nullptr,16);
                            self->captionDark=event.at("dark").get<bool>();
                            self->captionBackground=RGB((rgb>>16)&255,(rgb>>8)&255,rgb&255);
                            self->viewBackground();
                            self->applyCaption();
                            if (self->showingLoading()) InvalidateRect(self->window,nullptr,FALSE);
                        }
                    }
                    else if (self->view==SettingsSystem::View::Message) {
                        if (action=="ui.messageResult" && self->messagePrompt && self->requestedOpen && self->loadState.finished() &&
                            event.value("presentationToken",std::string{})==self->presentationToken() &&
                            event.contains("accepted") && event["accepted"].is_boolean()) {
                            const bool accepted=event["accepted"].get<bool>() && !self->messagePrompt->text.confirmLabel.empty();
                            self->queueMessageResult(accepted?MessageResult::Accepted:MessageResult::Canceled);
                        }
                    }
                    else if (action=="ui.navigation") {
                        if (event.contains("value") && event["value"].is_object()) {
                            auto next=event["value"];
                            if (self->nav.contains("geometry")) next["geometry"]=self->nav["geometry"];
                            const auto prior=self->nav.find(presetExportSelectionsKey);
                            const auto selection=event.find("presetExportSelection");
                            next.erase(presetExportSelectionsKey);
                            if (selection!=event.end() && validPresetExportSelection(*selection)) {
                                const auto empty=nlohmann::json::array();
                                auto remembered=rememberPresetExportSelection(prior==self->nav.end()?empty:*prior,*selection);
                                if (!remembered.empty()) next[presetExportSelectionsKey]=std::move(remembered);
                            } else if (prior!=self->nav.end()) next[presetExportSelectionsKey]=*prior;
                            self->nav=std::move(next); self->remember();
                        }
                    } else if (action=="ui.busy") self->documentBusy=event.value("value",false);
                    else if (action=="ui.screenColorPick" || action=="ui.screenColorCancel")
                        self->screenColorCommand(event,action=="ui.screenColorCancel");
                    else if (action=="ui.close") {
                        if (!self->documentBusy && !self->operationBusy) self->requestUserClose();
                    }
                    else if (action=="ui.diagnostic") {
#if WALLPAPER_HUD_STUDIO
                        const auto diagnosticSource=event.value("source",std::string{});
                        if (diagnosticSource!="vue" && diagnosticSource!="window" && diagnosticSource!="promise") return S_OK;
                        if (!event.contains("message") || !event["message"].is_string()) return S_OK;
                        const auto message=event["message"].get<std::string>();
                        if (message.empty() || message.size()>2048) return S_OK;
                        nlohmann::json fields={{"source",diagnosticSource},{"messageLength",message.size()},
                            {"errorCode","SETTINGS_UI_EXCEPTION"}};
                        if (event.contains("location")) {
                            if (!event["location"].is_string()) return S_OK;
                            const auto location=event["location"].get<std::string>();
                            if (location.size()>1024) return S_OK;
                            fields["location"]=location.substr(0,location.find_first_of("?#"));
                        }
                        for (const auto* key:{"line","column"}) if (event.contains(key)) {
                            if (!event[key].is_number_integer()) return S_OK;
                            const auto value=event[key].get<std::int64_t>();
                            if (value<0 || value>1000000) return S_OK;
                            fields[key]=value;
                        }
                        if (event.contains("requestId") && event["requestId"].is_string()) {
                            const auto id=event["requestId"].get<std::string>();
                            if (id.size()<=128) fields["requestId"]=id;
                        }
                        HUD_LOG_EVENT(LogLevel::Error,"settings","ui_exception",fields);
#endif
                    }
                    else if (!action.empty()) self->send(std::move(event));
                } catch (...) {
                    try { HUD_LOG_EVENT(LogLevel::Error,"settings","web_message_failed",
                        {{"errorCode","SETTINGS_MESSAGE_FAILED"}}); } catch (...) {}
                }
                return S_OK;
            }).Get(),&registration);
        if (FAILED(webMessages)) { fail(webMessages); return; }
        bounds(); viewVisibility();
        const auto navigate=[weak,token] {
            const auto self=weak.lock();
            if (!self || self->generation!=token || self->disposed || !self->webview) return;
            const auto result=self->webview->Navigate(self->entryUrl.c_str());
            if (FAILED(result)) self->fail(result);
        };
#if WALLPAPER_HUD_STUDIO
        // Register the Studio capability before either WebView entry script runs.
        const auto registrationResult=webview->AddScriptToExecuteOnDocumentCreated(
            L"Object.defineProperty(window, 'wallpaperHudDevelopmentLogging', {value: true});",
            Callback<ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler>(
                [navigate](HRESULT,PCWSTR)->HRESULT { navigate(); return S_OK; }).Get());
        if (SUCCEEDED(registrationResult)) return;
#endif
        navigate();
    }
    void createView() {
        const auto supportedVersion=[](PCWSTR version) {
            if (!version || std::wstring_view(version).find_first_not_of(L"0123456789.")!=std::wstring_view::npos)
                return false; // Edge preview channels carry a name that CompareBrowserVersions ignores.
            int comparison{};
            return SUCCEEDED(CompareBrowserVersions(version,runtime::minimumWebView2Version,&comparison)) && comparison>=0;
        };
        LPWSTR available{};
        const auto detected=GetAvailableCoreWebView2BrowserVersionString(nullptr,&available);
        const bool compatible=SUCCEEDED(detected) && supportedVersion(available);
        CoTaskMemFree(available);
        if (!compatible) { fail(FAILED(detected)?detected:HRESULT_FROM_WIN32(ERROR_OLD_WIN_VERSION),true); return; }
        starting=true; ready=false; loadState.start(GetTickCount64());
        if (!watchLoadDeadline()) return;
        const auto token=++generation;
        const auto weak=weak_from_this();
        // A message uses the existing settings WebView profile. No preload is
        // performed on the ordinary settings or object-editor path.
        const auto userData=dataRoot/(view==SettingsSystem::View::ObjectEditor?
#if WALLPAPER_HUD_STUDIO
            (development?L"object-editor-webview-dev":L"object-editor-webview"):
            (development?L"settings-webview-dev":L"settings-webview"));
#else
            L"object-editor-webview":L"settings-webview");
#endif
        const auto result=CreateCoreWebView2EnvironmentWithOptions(nullptr,userData.c_str(),nullptr,
            Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
                [weak,token,supportedVersion](HRESULT code,ICoreWebView2Environment* value)->HRESULT {
                    const auto self=weak.lock();
                    if (!self || self->disposed || !self->window || self->generation!=token) return S_OK;
                    if (FAILED(code) || !value) { self->fail(FAILED(code)?code:E_FAIL); return S_OK; }
                    LPWSTR actual{};
                    const auto detected=value->get_BrowserVersionString(&actual);
                    const bool compatible=SUCCEEDED(detected) && supportedVersion(actual);
                    CoTaskMemFree(actual);
                    if (!compatible) { self->fail(FAILED(detected)?detected:HRESULT_FROM_WIN32(ERROR_OLD_WIN_VERSION),true); return S_OK; }
                    self->environment=value;
                    const auto result=value->CreateCoreWebView2Controller(self->window,
                        Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
                            [weak,token](HRESULT status,ICoreWebView2Controller* value)->HRESULT {
                                const auto host=weak.lock();
                                if (!host || host->disposed || !host->window || host->generation!=token) {
                                    if (value) value->Close(); return S_OK;
                                }
                                if (FAILED(status) || !value) { host->fail(FAILED(status)?status:E_FAIL); return S_OK; }
                                host->controller=value; host->configure(token); return S_OK;
                            }).Get());
                    if (FAILED(result)) self->fail(result);
                    return S_OK;
                }).Get());
        if (FAILED(result)) fail(result);
    }
    void preload() {
        if (disposed || window || starting) return;
        WNDCLASSEXW cls{sizeof(cls)}; cls.hInstance=instance; cls.lpfnWndProc=procedure;
        if (view==SettingsSystem::View::App) {
            cls.hIcon=LoadIconW(instance,MAKEINTRESOURCEW(IDI_WALLPAPER_HUD));
            cls.hIconSm=static_cast<HICON>(LoadImageW(instance,MAKEINTRESOURCEW(IDI_WALLPAPER_HUD),IMAGE_ICON,
                GetSystemMetrics(SM_CXSMICON),GetSystemMetrics(SM_CYSMICON),LR_SHARED));
        }
        cls.lpszClassName=view==SettingsSystem::View::ObjectEditor?editorClass:
            view==SettingsSystem::View::Message?messageClass:settingsClass;
        cls.hCursor=LoadCursorW(nullptr,IDC_ARROW);
        cls.hbrBackground=reinterpret_cast<HBRUSH>(COLOR_WINDOW+1);
        if (!RegisterClassExW(&cls) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return;
        if (view==SettingsSystem::View::Message) {
            if (!messagePrompt || !IsWindow(owner)) return;
            RECT anchor{};
            if (!IsWindowVisible(owner) || !GetWindowRect(owner,&anchor) || IsRectEmpty(&anchor)) {
                POINT cursor{};
                if (!GetCursorPos(&cursor)) return;
                anchor={cursor.x,cursor.y,cursor.x+1,cursor.y+1};
            }
            MONITORINFO monitor{sizeof(monitor)};
            if (!GetMonitorInfoW(MonitorFromRect(&anchor,MONITOR_DEFAULTTONEAREST),&monitor)) return;
            constexpr DWORD style=WS_POPUP|WS_CAPTION|WS_SYSMENU;
            constexpr DWORD extendedStyle=WS_EX_DLGMODALFRAME;
            const auto work=monitor.rcWork;
            const auto messageBounds=[&](UINT dpi) -> std::optional<RECT> {
                RECT bounds{0,0,MulDiv(432,dpi,96),MulDiv(150,dpi,96)};
                if (!AdjustWindowRectExForDpi(&bounds,style,FALSE,extendedStyle,dpi)) return {};
                const auto width=std::min(bounds.right-bounds.left,work.right-work.left);
                const auto height=std::min(bounds.bottom-bounds.top,work.bottom-work.top);
                const auto x=std::clamp(anchor.left+(anchor.right-anchor.left-width)/2,work.left,work.right-width);
                const auto y=std::clamp(anchor.top+(anchor.bottom-anchor.top-height)/2,work.top,work.bottom-height);
                return RECT{x,y,x+width,y+height};
            };
            const auto initialDpi=editorDpi();
            const auto initial=messageBounds(initialDpi);
            if (!initial) return;
            window=CreateWindowExW(extendedStyle,messageClass,messagePrompt->text.title.c_str(),style,
                initial->left,initial->top,initial->right-initial->left,initial->bottom-initial->top,owner,nullptr,instance,this);
            if (!window) return;
            // A hidden owner may be on a different monitor from the cursor anchor.
            if (const auto actualDpi=GetDpiForWindow(window);actualDpi && actualDpi!=initialDpi) {
                if (const auto bounds=messageBounds(actualDpi))
                    SetWindowPos(window,nullptr,bounds->left,bounds->top,bounds->right-bounds->left,
                        bounds->bottom-bounds->top,SWP_NOZORDER|SWP_NOACTIVATE);
            }
            applyCaption();
            disableMessageOwners();
            showLoading(); createView();
            return;
        }
        if (view==SettingsSystem::View::ObjectEditor) {
            const auto initial=editorWindowSize(preferredEditorHeight,editorDpi());
            window=CreateWindowExW(WS_EX_APPWINDOW|WS_EX_DLGMODALFRAME,cls.lpszClassName,
                L"객체 편집",
                WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX|WS_THICKFRAME,CW_USEDEFAULT,CW_USEDEFAULT,
                initial.cx,initial.cy,
                nullptr,nullptr,instance,this);
            if (!window) return;
            applyCaption(); fitEditorWindow(); applyPlacement(); showLoading();
            createView();
            return;
        }
        // The same logical client sizes as the source preference shell. Saved
        // bounds remain physical pixels; only fallbacks/minima are DPI-scaled.
        const auto fallbackDpi=GetDpiForWindow(owner);
        const auto windowBounds=[&](int width,int height,UINT dpi) {
            RECT bounds{0,0,MulDiv(width,dpi,96),MulDiv(height,dpi,96)};
            AdjustWindowRectExForDpi(&bounds,WS_OVERLAPPEDWINDOW,FALSE,WS_EX_APPWINDOW,dpi); return bounds;
        };
        const auto defaults=windowBounds(911,692,fallbackDpi);
        int x=CW_USEDEFAULT,y=CW_USEDEFAULT,width=defaults.right-defaults.left,height=defaults.bottom-defaults.top;
        try {
            if (nav.contains("geometry")) {
                const auto geometry=nav["geometry"];
                x=geometry.value("x",x); y=geometry.value("y",y);
                const auto minimum=windowBounds(669,458,fallbackDpi);
                width=std::clamp(geometry.value("width",width),static_cast<int>(minimum.right-minimum.left),4096);
                height=std::clamp(geometry.value("height",height),static_cast<int>(minimum.bottom-minimum.top),2160);
                RECT candidate{x,y,x+width,y+height};
                const auto monitor=MonitorFromRect(&candidate,MONITOR_DEFAULTTONEAREST);
                MONITORINFO info{sizeof(info)};
                if (GetMonitorInfoW(monitor,&info)) {
                    width=std::min(width,static_cast<int>(info.rcWork.right-info.rcWork.left));
                    height=std::min(height,static_cast<int>(info.rcWork.bottom-info.rcWork.top));
                    x=std::clamp(x,static_cast<int>(info.rcWork.left),static_cast<int>(info.rcWork.right)-width);
                    y=std::clamp(y,static_cast<int>(info.rcWork.top),static_cast<int>(info.rcWork.bottom)-height);
                }
            }
        } catch (...) {}
        const auto title=L"DMeloper's Wallpaper HUD v"+wide(content::wallpaperHudRuntime().hudVersion);
        window=CreateWindowExW(WS_EX_APPWINDOW,settingsClass,title.c_str(),
            WS_OVERLAPPEDWINDOW,x,y,width,height,nullptr,nullptr,instance,this);
        if (!window) {
            try { HUD_LOG_EVENT(LogLevel::Error,"settings","window_create_failed",
                {{"hresult",static_cast<std::int32_t>(HRESULT_FROM_WIN32(GetLastError()))},
                 {"errorCode","SETTINGS_WINDOW_CREATE_FAILED"}}); } catch (...) {}
            return;
        }
        HUD_LOG_EVENT(LogLevel::Info,"settings","window_created");
        applyCaption();
        createView();
    }
    void open(bool activate,const nlohmann::json& loadingSettings) {
        if (disposed) return;
        prepareLoadingTheme(loadingSettings,!requestedOpen || (window && IsIconic(window)));
        activateRequested=activate;
        HUD_LOG_EVENT(LogLevel::Info,"settings","window_open_requested");
        requestedOpen=true;
        preload();
        if (!window) { requestedOpen=false; return; }
        // Only an explicit presentation request restores; async ready never does.
        if (IsIconic(window)) ShowWindow(window,activate?SW_RESTORE:SW_SHOWNOACTIVATE);
        applyPlacement();
        if (view==SettingsSystem::View::ObjectEditor && !placement) fitEditorWindow();
        showLoading(true);
        publish(); showWhenReady(true);
    }
    static LRESULT CALLBACK procedure(HWND window,UINT message,WPARAM wp,LPARAM lp) {
        auto self=reinterpret_cast<Impl*>(GetWindowLongPtrW(window,GWLP_USERDATA));
        if (message==WM_NCCREATE) {
            self=static_cast<Impl*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
            SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self)); self->window=window;
        }
        if (!self) return DefWindowProcW(window,message,wp,lp);
        switch (message) {
        case finishMessagePrompt:
            if (self->messagePrompt && self->messagePrompt->result)
                self->finishMessage(*self->messagePrompt->result);
            return 0;
        case WM_KEYDOWN:
            if (self->view==SettingsSystem::View::Message && wp==VK_ESCAPE) {
                self->queueMessageResult(MessageResult::Canceled); return 0;
            }
            break;
        case WM_WINDOWPOSCHANGED:
            if (self->view==SettingsSystem::View::ObjectEditor && self->controller &&
                !(reinterpret_cast<const WINDOWPOS*>(lp)->flags&SWP_NOMOVE))
                self->controller->NotifyParentWindowPositionChanged();
            if (self->windowChanged) self->windowChanged();
            break; // DefWindowProc still delivers WM_MOVE and WM_SIZE.

        case WM_TIMER:
            if (wp==loadDeadlineTimerId) {
                const auto now=GetTickCount64();
                if (self->loadState.expired(now) || self->editorPresentationExpired(now) || self->messageExpired(now))
                    self->fail(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
                else self->watchLoadDeadline();
                return 0;
            }
            if (wp==loadingTimerId) {
                self->syncLoadingAnimation();
                if (self->loadingTimerArmed) {
                    RECT client{}; GetClientRect(window,&client);
                    const auto extent=MulDiv(22,GetDpiForWindow(window),96);
                    const auto cy=client.bottom/2-MulDiv(18,GetDpiForWindow(window),96);
                    RECT spinner{client.right/2-extent,cy-extent,client.right/2+extent,cy+extent};
                    InvalidateRect(window,&spinner,FALSE);
                }
                return 0;
            }
            break;
        case WM_SIZE:
            self->bounds(); self->viewVisibility();
            if (self->showingLoading()) InvalidateRect(window,nullptr,FALSE);
            return 0;
        case WM_ERASEBKGND: if (self->showingLoading()) return 1; break;
        case WM_PAINT:
            if (self->showingLoading()) {
                PAINTSTRUCT paint{}; const auto dc=BeginPaint(window,&paint);
                self->paintLoading(dc); EndPaint(window,&paint); return 0;
            }
            break;
        case WM_SETCURSOR:
            if (self->showingLoading() && LOWORD(lp)==HTCLIENT) {
                SetCursor(LoadCursorW(nullptr,IDC_APPSTARTING)); return TRUE;
            }
            break;
        case WM_ENTERSIZEMOVE:
            self->resizingEditorHeight.reset(); break;
        case WM_SIZING:
            if (self->view==SettingsSystem::View::ObjectEditor && wp!=WMSZ_LEFT && wp!=WMSZ_RIGHT) {
                RECT current{};
                const auto& proposed=*reinterpret_cast<const RECT*>(lp);
                if (GetWindowRect(window,&current) && rectangleSize(proposed).cy!=rectangleSize(current).cy)
                    self->resizingEditorHeight=editorHeightDip(rectangleSize(proposed).cy,self->editorDpi());
            }
            break;
        case WM_EXITSIZEMOVE:
            if (const auto height=std::exchange(self->resizingEditorHeight,std::nullopt)) {
                RECT current{};
                if (GetWindowRect(window,&current)) {
                    const auto dpi=self->editorDpi();
                    MONITORINFO monitor{sizeof(monitor)};
                    const auto workHeight=GetMonitorInfoW(MonitorFromWindow(window,MONITOR_DEFAULTTONEAREST),&monitor)
                        ? monitor.rcWork.bottom-monitor.rcWork.top : LONG_MAX;
                    const auto actual=rectangleSize(current).cy;
                    const auto preferred=editorWindowSize(self->preferredEditorHeight,dpi,workHeight).cy;
                    const auto intended=editorWindowSize(*height,dpi,workHeight).cy;
                    if (actual!=preferred && std::abs(actual-intended)<=1) self->preferredEditorHeight=*height;
                }
            }
            self->remember(); return 0;
        case WM_ACTIVATE:
            if (LOWORD(wp)!=WA_INACTIVE && self->controller && self->loadState.finished()) {
                self->controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
                if (self->view==SettingsSystem::View::App && self->requestedOpen)
                    self->send({{"action","settings.refreshStartup"}});
            }
            break;
        case WM_SETTINGCHANGE:
            if (self->view==SettingsSystem::View::ObjectEditor && wp==SPI_SETWORKAREA) self->fitEditorWindow();
            if (self->showingLoading()) self->resolveLoadingTheme();
            self->applyCaption(); self->publish(); break;
        case WM_DISPLAYCHANGE:
            if (self->view==SettingsSystem::View::ObjectEditor) self->fitEditorWindow();
            break;
        case WM_GETMINMAXINFO: {
            if (self->view==SettingsSystem::View::Message) break;
            if (self->view==SettingsSystem::View::ObjectEditor) {
                auto* limits=reinterpret_cast<MINMAXINFO*>(lp);
                MONITORINFO monitor{sizeof(monitor)};
                const auto workHeight=GetMonitorInfoW(MonitorFromWindow(window,MONITOR_DEFAULTTONEAREST),&monitor)
                    ? monitor.rcWork.bottom-monitor.rcWork.top : LONG_MAX;
                const auto dpi=self->editorDpi();
                const auto minimum=editorWindowSize(editorMinHeightDip,dpi,workHeight);
                const auto maximum=editorWindowSize(editorMaxHeightDip,dpi,workHeight);
                limits->ptMinTrackSize={minimum.cx,minimum.cy};
                limits->ptMaxTrackSize={maximum.cx,maximum.cy}; return 0;
            }
            auto limits=reinterpret_cast<MINMAXINFO*>(lp); const auto dpi=GetDpiForWindow(window);
            RECT minimum{0,0,MulDiv(669,dpi,96),MulDiv(458,dpi,96)};
            AdjustWindowRectExForDpi(&minimum,WS_OVERLAPPEDWINDOW,FALSE,WS_EX_APPWINDOW,dpi);
            limits->ptMinTrackSize={minimum.right-minimum.left,minimum.bottom-minimum.top}; return 0;
        }
        case WM_DPICHANGED: {
            const auto rect=reinterpret_cast<RECT*>(lp);
            if (self->view==SettingsSystem::View::ObjectEditor) self->fitEditorWindow(*rect,HIWORD(wp));
            else SetWindowPos(window,nullptr,rect->left,rect->top,rect->right-rect->left,rect->bottom-rect->top,
                SWP_NOZORDER|SWP_NOACTIVATE);
            self->bounds(); return 0;
        }
        case WM_CLOSE:
            if (self->documentBusy || self->operationBusy) { MessageBeep(MB_ICONINFORMATION); return 0; }
            self->requestUserClose(); return 0;
        case WM_DESTROY:
            self->screenColor.cancel();
            self->stopLoadingAnimation(); self->stopLoadDeadline(); self->window=nullptr;
            if (self->windowChanged) self->windowChanged();
            return 0;
        case WM_NCDESTROY:
            SetWindowLongPtrW(window,GWLP_USERDATA,0);
            if (self->view==SettingsSystem::View::Message) self->finishMessage(MessageResult::Canceled,MessageClose::OwnerDestroyed);
            break;
        }
        return DefWindowProcW(window,message,wp,lp);
    }
};

SettingsSystem::SettingsSystem(HINSTANCE instance,HWND owner,std::filesystem::path dataRoot,Handler handler,View view)
    :impl_(std::make_shared<Impl>(instance,owner,std::move(dataRoot),std::move(handler),view)) {}
SettingsSystem::~SettingsSystem() {
    impl_->shutdown(); impl_->disposed=true; impl_->handler={}; impl_->windowChanged={};
}
void SettingsSystem::preload() { impl_->preload(); }
void SettingsSystem::setWindowChangedHandler(WindowChangedHandler handler) { impl_->windowChanged=std::move(handler); }
void SettingsSystem::open(bool activate,const nlohmann::json& loadingSettings) { impl_->open(activate,loadingSettings); }
bool SettingsSystem::showMessage(HWND owner,Message message,const nlohmann::json& settings,MessageCompletion completion) {
    if (impl_->view!=View::App || impl_->disposed || GetWindowThreadProcessId(owner,nullptr)!=GetCurrentThreadId() ||
        (impl_->activeMessage && impl_->activeMessage->messagePrompt)) return false;
    std::shared_ptr<Impl> prompt;
    nlohmann::json preferences;
    try {
        prompt=std::make_shared<Impl>(impl_->instance,owner,impl_->dataRoot,Handler{},View::Message);
        preferences=settings.is_object()?settings:nlohmann::json::object();
        const auto language=preferences.find("language");
        const auto systemLanguage=PRIMARYLANGID(GetUserDefaultUILanguage())==LANG_KOREAN?"ko-KR":"en-US";
        preferences["resolvedLanguage"]=language!=preferences.end() && (*language=="ko-KR" || *language=="en-US")
            ? language->get<std::string>():systemLanguage;
        prompt->model={{"settings",preferences},{"message",{
            {"title",utf8(message.title.c_str())},{"body",utf8(message.body.c_str())},
            {"confirmLabel",utf8(message.confirmLabel.c_str())},{"destructive",message.destructive}}}};
        prompt->messagePrompt=Impl::MessagePrompt{std::move(message),std::move(completion),impl_->owner,
            nullptr,false,false,GetTickCount64(),{}};
    } catch (...) { return false; }
    impl_->activeMessage=prompt;
    try { prompt->open(true,preferences); }
    catch (...) { prompt->queueMessageResult(MessageResult::Unavailable); }
    if (!prompt->window) prompt->finishMessage(MessageResult::Unavailable);
    return true;
}
void SettingsSystem::update(nlohmann::json model) {
    // Only the WebView copy uses decimal strings; native metadata and hashes stay numeric.
    impl_->prepareEditorModel(model);
    wireUnsigned(model);
    auto previous=std::exchange(impl_->model,std::move(model));
    impl_->operationBusy=impl_->model.value("busy",false);
    if (impl_->model.contains("settings")) impl_->prepareLoadingTheme(impl_->model["settings"]);
    impl_->publishModelUpdate(previous);
    if (impl_->window && impl_->showingLoading()) InvalidateRect(impl_->window,nullptr,FALSE);
}
void SettingsSystem::postPresetUploadAck(const nlohmann::json& operation) {
    if (impl_->view!=View::App) return;
    impl_->model["operation"]=operation;
    impl_->publishedAppHeader.reset();
    if (impl_->webview && impl_->ready) {
        const auto data=wide(nlohmann::json{{"type","presetUploadAck"},{"operation",operation}}.dump());
        impl_->webview->PostWebMessageAsJson(data.c_str());
    }
}
void SettingsSystem::postThumbnail(const nlohmann::json& event) {
    if (impl_->view!=View::App || !impl_->webview || !impl_->ready || !impl_->requestedOpen) return;
    const auto data=wide(event.dump());
    impl_->webview->PostWebMessageAsJson(data.c_str());
}
void SettingsSystem::updateUserEditPatch(nlohmann::json patch) {
    auto& model=impl_->model;
    if (!model.contains("scene") || model["scene"].value("sceneId",std::string{})!=patch.value("sceneId",std::string{})) return;
    if (impl_->view==View::App) impl_->appUserEditPatched=true;
    if (patch.contains("generation")) model["scene"]["generation"]=patch["generation"];
    if (patch.contains("dirty")) model["scene"]["dirty"]=patch["dirty"];
    if (impl_->view==View::ObjectEditor && patch.contains("objectEditorImageStyle"))
        mergeObjectEditorImageStyleField(model,patch["objectEditorImageStyle"]);
#if WALLPAPER_HUD_STUDIO
    if (patch.contains("studioWorkspace") && patch["studioWorkspace"].is_object() &&
        patch["studioWorkspace"].contains("dirty") && patch["studioWorkspace"]["dirty"].is_boolean() && model.contains("studioWorkspace"))
        model["studioWorkspace"]["dirty"]=patch["studioWorkspace"]["dirty"];
#endif
    auto& edit=model["userEdit"];
    if (patch.contains("userEdit")) for (const auto& [key,value]:patch["userEdit"].items()) edit[key]=value;
    if (patch.contains("values") && edit.contains("instances"))
        for (const auto& value:patch["values"]) for (auto& instance:edit["instances"])
            if (instance.value("instanceId",std::string{})==value.value("instanceId",std::string{}))
                for (auto& control:instance["controls"]) if (control.value("id",std::string{})==value.value("controlId",std::string{}))
                    control["value"]=value["value"];
    if (impl_->webview && impl_->ready && (impl_->view!=View::App || impl_->requestedOpen)) {
        const auto data=wide(nlohmann::json{{"kind","userEditPatch"},{"patch",std::move(patch)}}.dump());
        if (FAILED(impl_->webview->PostWebMessageAsJson(data.c_str()))) impl_->publishedAppHeader.reset();
    }
}
void SettingsSystem::postObjectEditorEvent(nlohmann::json event) {
    if (impl_->view!=View::ObjectEditor || !impl_->webview || !impl_->ready || !impl_->requestedOpen ||
        !impl_->loadState.finished() || !impl_->window || !IsWindowVisible(impl_->window) || IsIconic(impl_->window)) return;
    const auto data=wide(event.dump());
    impl_->webview->PostWebMessageAsJson(data.c_str());
}
bool SettingsSystem::requestObjectEditorClose() {
    if (impl_->view==View::ObjectEditor && impl_->requestedOpen && (impl_->documentBusy || impl_->operationBusy)) {
        MessageBeep(MB_ICONINFORMATION);
        return true;
    }
    return impl_->requestObjectEditorClose();
}
bool SettingsSystem::objectEditorClosePending() const { return impl_->objectEditorClosePending(); }
bool SettingsSystem::finishObjectEditorClose(std::string_view token,std::string_view session,std::string_view targetVersion,bool accept) {
    return impl_->finishObjectEditorClose(token,session,targetVersion,accept);
}
void SettingsSystem::close(bool clearGalleryCache) {
    if (const auto message=impl_->activeMessage) message->finishMessage(MessageResult::Canceled);
    impl_->hide(Impl::HideReason::Programmatic,clearGalleryCache);
}
bool SettingsSystem::isOpen() const { return impl_->requestedOpen; }
HWND SettingsSystem::handle() const { return impl_->window; }
void SettingsSystem::setPlacement(std::optional<POINT> clickPosition) {
    impl_->placement=clickPosition; impl_->applyPlacement();
}
bool SettingsSystem::busy() const { return (impl_->requestedOpen && impl_->starting) || impl_->documentBusy || impl_->operationBusy; }
nlohmann::json SettingsSystem::navigation() const { impl_->rememberBounds(); return impl_->nav; }
void SettingsSystem::restoreNavigation(const nlohmann::json& value) { if (value.is_object()) impl_->nav=value; }

std::optional<unsigned> SettingsEnvironmentQueue::pendingFps() const {
    for (const auto* candidate:{&latest_,&inFlight_})
        if (*candidate && (*candidate)->fields.contains("fps")) return (*candidate)->fields["fps"].get<unsigned>();
    return {};
}
std::optional<nlohmann::json> SettingsEnvironmentQueue::latestValue(const std::string& field) const {
    if (latest_ && latest_->fields.contains(field)) return latest_->fields[field];
    return {};
}
std::optional<nlohmann::json> SettingsEnvironmentQueue::inFlightValue(const std::string& field) const {
    if (inFlight_ && inFlight_->fields.contains(field)) return inFlight_->fields[field];
    return {};
}
void SettingsEnvironmentQueue::ensureLatest() {
    if (latest_) return;
    latest_.emplace();
    // The worker applies field deltas to its durable state. Carrying a field
    // forward would retry a failed write under an unrelated request.
    if (inFlight_) latest_->navigation=inFlight_->navigation;
}
void SettingsEnvironmentQueue::associateLatest(const std::string& request) { latest_->requests.push_back(request); }
void SettingsEnvironmentQueue::associateInFlight(const std::string& request) { inFlight_->requests.push_back(request); }
void SettingsEnvironmentQueue::queueField(const std::string& field,nlohmann::json value,std::string request) {
    ensureLatest(); latest_->fields[field]=std::move(value); latest_->requests.push_back(std::move(request));
}
void SettingsEnvironmentQueue::queueNavigation(nlohmann::json navigation) {
    ensureLatest(); latest_->navigation=std::move(navigation);
}
nlohmann::json SettingsEnvironmentQueue::prepareCommand(std::string request) {
    latest_->request=std::move(request);
    nlohmann::json command={{"action","settings.edit"},{"requestId",latest_->request},{"fields",latest_->fields}};
    if (latest_->navigation) command["navigation"]=*latest_->navigation;
    return command;
}
std::vector<std::string> SettingsEnvironmentQueue::latestRequests() const { return latest_->requests; }
SettingsEnvironmentQueue::Candidate SettingsEnvironmentQueue::discardLatest() {
    auto completed=std::move(*latest_); latest_.reset(); return completed;
}
void SettingsEnvironmentQueue::submitted() { inFlight_=std::move(latest_); latest_.reset(); }
bool SettingsEnvironmentQueue::matchesInFlight(const std::string& request) const {
    return inFlight_ && inFlight_->request==request;
}
SettingsEnvironmentQueue::Candidate SettingsEnvironmentQueue::finishInFlight() {
    auto completed=std::move(*inFlight_); inFlight_.reset(); return completed;
}
}
