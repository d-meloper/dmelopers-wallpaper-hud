#pragma once

// Wizard frame, geometry, and page flow adapted from 3D Block Pet
// src-tauri/windows/wix-local/Bootstrapper.cpp at f2cab5da27313168f5d0834d14b28d3f9d78e920.
// MIT license: licenses/upstream/block-pet/PublicGitHub/LICENSE.

#include <windows.h>
#include <commctrl.h>

#include <array>
#include <string>
#include <string_view>

#include "setup_artwork.hpp"

namespace hud::setup {

enum class WizardPage { welcome, location, shortcuts, data, confirmRemoval, progress, finish };

class SetupWizard {
public:
    static constexpr int widthDip = 560;
    static constexpr int heightDip = 400;
    static constexpr int nextId = IDOK;
    static constexpr int cancelId = IDCANCEL;
    static constexpr int backId = 102;
    static constexpr int pathId = 104;
    static constexpr int browseId = 105;
    static constexpr int desktopId = 106;
    static constexpr int menuId = 107;
    static constexpr int runId = 108;
    static constexpr int purgeId = 109;
    static constexpr int webViewId = 110;
    static constexpr int recommendedAssetsId = 111;

    SetupWizard() = default;
    SetupWizard(const SetupWizard&) = delete;
    SetupWizard& operator=(const SetupWizard&) = delete;

    ~SetupWizard() {
        releaseFonts(fonts_);
    }

    bool create(HWND window, bool removing, bool korean) {
        window_ = window;
        removing_ = removing;
        korean_ = korean;
        if (const UINT dpi = GetDpiForWindow(window_)) dpi_ = dpi;
        instance_ = reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(window_, GWLP_HINSTANCE));
        INITCOMMONCONTROLSEX commonControls{sizeof(commonControls), ICC_PROGRESS_CLASS};
        if (!InitCommonControlsEx(&commonControls)) return false;

        heading_ = label();
        subtitle_ = label();
        body_ = label();
        group_ = control(L"BUTTON", L"", BS_GROUPBOX);
        details_ = label();
        space_ = label();
        removalPath_ = control(L"STATIC", L"", SS_LEFTNOWORDWRAP | SS_PATHELLIPSIS | SS_NOPREFIX);
        progressPath_ = control(L"EDIT", L"", ES_READONLY | ES_AUTOHSCROLL | WS_TABSTOP, 0, WS_EX_CLIENTEDGE);
        failureDetails_ = control(L"EDIT", L"", ES_READONLY | ES_MULTILINE | ES_AUTOVSCROLL | WS_VSCROLL | WS_TABSTOP,
                                  0, WS_EX_CLIENTEDGE);
        pathLabel_ = control(L"STATIC", local(L"설치 폴더(&F)", L"Installation &folder"), SS_LEFT);
        path_ = control(L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP, pathId, WS_EX_CLIENTEDGE);
        browse_ = control(L"BUTTON", local(L"찾아보기(&R)…", L"B&rowse…"), BS_PUSHBUTTON | WS_TABSTOP, browseId);
        recommendedAssets_ = check(local(L"추천 에셋 설치하기(&A)", L"Install recommended &assets"), recommendedAssetsId);
        recommendedAssetName_ = control(L"STATIC", L"Sponge Pack", SS_LEFT | SS_NOPREFIX);
        desktop_ = check(local(L"바탕 화면 바로가기 만들기(&D)", L"Create a &desktop shortcut"), desktopId);
        menu_ = check(local(L"시작 메뉴 바로가기 만들기(&S)", L"Create a &Start menu shortcut"), menuId);
        run_ = check(local(L"DMeloper's Wallpaper HUD 실행(&R)", L"&Run DMeloper's Wallpaper HUD"), runId);
        purge_ = check(local(L"내 DMeloper's Wallpaper HUD 데이터를 영구 삭제(&D)", L"Permanently &delete my DMeloper's Wallpaper HUD data"),
                       purgeId);
        webView_ = control(L"BUTTON", local(L"WebView2 다운로드(&W)…", L"&Download WebView2…"),
                           BS_PUSHBUTTON | WS_TABSTOP, webViewId);
        progress_ = control(PROGRESS_CLASSW, L"", PBS_SMOOTH);
        back_ = control(L"BUTTON", local(L"< 뒤로(&B)", L"< &Back"), BS_PUSHBUTTON | WS_TABSTOP, backId);
        next_ = control(L"BUTTON", L"", BS_DEFPUSHBUTTON | WS_TABSTOP, nextId);
        cancel_ = control(L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, cancelId);

        for (HWND child : controls()) {
            if (!child) return false;
        }
        if (!replaceFonts()) return false;

        artwork_.resize(instance_, dpi_);
        SendMessageW(path_, EM_SETLIMITTEXT, 32767, 0);
        SendMessageW(progress_, PBM_SETRANGE32, 0, 100);
        setShortcutOptions(false, true);
        setRunSelected(true);
        setPurgeSelected(false);
        ready_ = true;
        show(removing_ ? WizardPage::data : WizardPage::welcome);
        return true;
    }

    void show(WizardPage page) {
        page_ = page;
        if (!ready_) return;
        renderPage();

        HWND focus = next_;
        switch (page_) {
        case WizardPage::location:
            focus = locationEditable_ ? path_ : next_;
            break;
        case WizardPage::shortcuts:
            if (shortcutOptionsEditable_) focus = desktop_;
            break;
        case WizardPage::data:
            focus = purge_;
            break;
        case WizardPage::progress:
            focus = progressPath_;
            break;
        default:
            break;
        }
        if (IsWindowEnabled(focus)) focusControl(focus);
    }

    std::wstring installPath() const {
        const int length = GetWindowTextLengthW(path_);
        std::wstring text(static_cast<std::size_t>(length) + 1, L'\0');
        const int copied = GetWindowTextW(path_, text.data(), length + 1);
        text.resize(static_cast<std::size_t>(copied));
        return text;
    }

    void setInstallPath(std::wstring_view path) {
        putText(path_, path);
        putText(removalPath_, path);
        putText(progressPath_, path);
    }

    bool recommendedAssetsSelected() const { return selected(recommendedAssets_); }
    bool desktopSelected() const { return selected(desktop_); }
    bool menuSelected() const { return selected(menu_); }
    bool runSelected() const { return selected(run_); }
    bool purgeSelected() const { return selected(purge_); }

    void setShortcutOptions(bool desktop, bool menu) {
        setChecked(desktop_, desktop);
        setChecked(menu_, menu);
    }

    void setRecommendedAssetsOption(bool visible, bool checked) {
        showRecommendedAssets_ = visible;
        setChecked(recommendedAssets_, visible && checked);
    }

    void setShortcutOptionsEditable(bool editable) {
        shortcutOptionsEditable_ = editable;
        EnableWindow(desktop_, editable ? TRUE : FALSE);
        EnableWindow(menu_, editable ? TRUE : FALSE);
        if (page_ == WizardPage::shortcuts && ready_) renderPage();
    }

    void setRunSelected(bool run) { setChecked(run_, run); }

    void setRunAvailable(bool available) {
        runAvailable_ = available;
        if (page_ == WizardPage::finish && ready_) renderPage();
    }

    void setWebViewDownloadAvailable(bool available) {
        webViewAvailable_ = available;
        if (page_ == WizardPage::finish && ready_) renderPage();
    }

    void setPurgeSelected(bool purge) {
        setChecked(purge_, purge);
        if (page_ == WizardPage::confirmRemoval && ready_) renderPage();
    }

    void setLocationEditable(bool editable) {
        locationEditable_ = editable;
        SendMessageW(path_, EM_SETREADONLY, editable ? FALSE : TRUE, 0);
        EnableWindow(browse_, editable ? TRUE : FALSE);
        if (page_ == WizardPage::location && ready_) renderPage();
    }

    void setDiskSpace(std::wstring_view text) { putText(space_, text); }

    void setProgress(unsigned percent, std::wstring_view detail) {
        percent_ = percent <= 100 ? percent : 100;
        SendMessageW(progress_, PBM_SETPOS, percent_, 0);
        progressDetail_ = detail;
        if (page_ == WizardPage::progress) renderProgressText();
    }

    void setBusy(bool busy) {
        busy_ = busy;
        updateNavigation();
        if (busy_ && GetFocus() == next_) SetFocus(window_);
    }

    void setCancelEnabled(bool enabled) {
        cancelEnabled_ = enabled;
        updateNavigation();
    }

    void setFinish(bool success, std::wstring_view message = {}, bool retry = false) {
        succeeded_ = success;
        retry_ = !success && retry;
        finishDetail_ = message;
        if (page_ == WizardPage::finish && ready_) renderPage();
    }

    bool dialogMessage(MSG& message) const {
        return ready_ && IsWindow(window_) && IsDialogMessageW(window_, &message) != FALSE;
    }

    bool handleMessage(UINT message, WPARAM wParam, LPARAM lParam, LRESULT& result) {
        if (!ready_) return false;
        switch (message) {
        case WM_COMMAND:
            if (page_ != WizardPage::finish || !showRecommendedAssets_ || LOWORD(wParam) != recommendedAssetsId ||
                HIWORD(wParam) != BN_CLICKED || reinterpret_cast<HWND>(lParam) != recommendedAssets_) return false;
            renderFinish();
            RedrawWindow(window_, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
            result = 0;
            return true;
        case WM_PAINT: {
            PAINTSTRUCT paint{};
            HDC dc = BeginPaint(window_, &paint);
            if (dc) paintChrome(dc);
            EndPaint(window_, &paint);
            result = 0;
            return true;
        }
        case WM_ERASEBKGND:
            result = 1;
            return true;
        case WM_CTLCOLORSTATIC: {
            const HWND child = reinterpret_cast<HWND>(lParam);
            const bool onPaper = sidebarPage() || child == heading_ || child == subtitle_;
            const int background = onPaper ? COLOR_WINDOW : COLOR_BTNFACE;
            HDC dc = reinterpret_cast<HDC>(wParam);
            SetTextColor(dc, GetSysColor(onPaper ? COLOR_WINDOWTEXT : COLOR_BTNTEXT));
            SetBkColor(dc, GetSysColor(background));
            if (child != failureDetails_ && child != progressPath_ && child != path_) SetBkMode(dc, TRANSPARENT);
            result = reinterpret_cast<LRESULT>(GetSysColorBrush(background));
            return true;
        }
        case WM_DPICHANGED: {
            const HWND focus = GetFocus();
            dpi_ = HIWORD(wParam);
            artwork_.resize(instance_, dpi_);
            const auto& bounds = *reinterpret_cast<const RECT*>(lParam);
            SetWindowPos(window_, nullptr, bounds.left, bounds.top, bounds.right - bounds.left,
                         bounds.bottom - bounds.top, SWP_NOZORDER | SWP_NOACTIVATE);
            replaceFonts();
            renderPage();
            if (IsChild(window_, focus) && IsWindowVisible(focus) && IsWindowEnabled(focus)) SetFocus(focus);
            result = 0;
            return true;
        }
        case WM_SYSCOLORCHANGE:
        case WM_SETTINGCHANGE:
            RedrawWindow(window_, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
            return false;
        case DM_GETDEFID:
            result = defaultButton_ ? MAKELRESULT(GetDlgCtrlID(defaultButton_), DC_HASDEFID) : 0;
            return true;
        case DM_SETDEFID:
            updateDefaultButton(GetDlgItem(window_, static_cast<int>(wParam)));
            result = TRUE;
            return true;
        case WM_NEXTDLGCTL: {
            const HWND current = GetFocus();
            HWND target = LOWORD(lParam) != 0
                ? reinterpret_cast<HWND>(wParam)
                : GetNextDlgTabItem(window_, IsChild(window_, current) ? current : nullptr, wParam != 0);
            if (target && IsChild(window_, target) && IsWindowEnabled(target)) focusControl(target);
            result = 0;
            return true;
        }
        default:
            return false;
        }
    }

private:
    static constexpr int footerTop = 354;
    static constexpr int headerBottom = 74;
    static constexpr int sidebarWidth = 164;

    struct Fonts {
        HFONT body = nullptr;
        HFONT heading = nullptr;
        HFONT welcome = nullptr;
    };

    HWND window_ = nullptr;
    HINSTANCE instance_ = nullptr;
    SetupArtwork artwork_;
    Fonts fonts_;
    UINT dpi_ = 96;
    WizardPage page_ = WizardPage::welcome;
    bool ready_ = false;
    bool removing_ = false;
    bool korean_ = false;
    bool busy_ = false;
    bool cancelEnabled_ = true;
    bool locationEditable_ = true;
    bool shortcutOptionsEditable_ = true;
    bool showRecommendedAssets_{};
    bool succeeded_ = true;
    bool retry_ = false;
    bool runAvailable_ = true;
    bool webViewAvailable_ = false;
    unsigned percent_ = 0;
    std::wstring progressDetail_;
    std::wstring finishDetail_;

    HWND heading_ = nullptr;
    HWND subtitle_ = nullptr;
    HWND body_ = nullptr;
    HWND group_ = nullptr;
    HWND details_ = nullptr;
    HWND space_ = nullptr;
    HWND removalPath_ = nullptr;
    HWND progressPath_ = nullptr;
    HWND failureDetails_ = nullptr;
    HWND pathLabel_ = nullptr;
    HWND path_ = nullptr;
    HWND browse_ = nullptr;
    HWND recommendedAssets_ = nullptr;
    HWND recommendedAssetName_ = nullptr;
    HWND desktop_ = nullptr;
    HWND menu_ = nullptr;
    HWND run_ = nullptr;
    HWND purge_ = nullptr;
    HWND webView_ = nullptr;
    HWND progress_ = nullptr;
    HWND back_ = nullptr;
    HWND next_ = nullptr;
    HWND cancel_ = nullptr;
    HWND defaultButton_ = nullptr;

    const wchar_t* local(const wchar_t* ko, const wchar_t* en) const { return korean_ ? ko : en; }

    std::array<HWND, 23> controls() const {
        return {heading_, subtitle_, body_, group_, details_, space_, removalPath_, progressPath_, failureDetails_,
                pathLabel_, path_, browse_, recommendedAssets_, recommendedAssetName_, desktop_, menu_, run_, purge_, webView_,
                progress_, back_, next_, cancel_};
    }

    int scale(int dip) const { return MulDiv(dip, static_cast<int>(dpi_), 96); }

    HWND control(const wchar_t* cls, const wchar_t* text, DWORD style, int id = 0, DWORD exStyle = 0) const {
        return CreateWindowExW(exStyle, cls, text, WS_CHILD | style, 0, 0, 0, 0, window_,
                               reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance_, nullptr);
    }

    HWND label() const { return control(L"STATIC", L"", SS_LEFT | SS_NOPREFIX); }

    HWND check(const wchar_t* text, int id) const {
        return control(L"BUTTON", text, BS_AUTOCHECKBOX | BS_MULTILINE | WS_TABSTOP, id);
    }

    static bool selected(HWND box) { return SendMessageW(box, BM_GETCHECK, 0, 0) == BST_CHECKED; }

    static void setChecked(HWND box, bool value) {
        SendMessageW(box, BM_SETCHECK, value ? BST_CHECKED : BST_UNCHECKED, 0);
    }

    static void releaseFonts(Fonts fonts) {
        if (fonts.body) DeleteObject(fonts.body);
        if (fonts.heading) DeleteObject(fonts.heading);
        if (fonts.welcome) DeleteObject(fonts.welcome);
    }

    bool replaceFonts() {
        const wchar_t* family = local(L"Malgun Gothic", L"Segoe UI");
        const auto createFont = [this, family](int size, int weight) {
            return CreateFontW(-scale(size), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                               OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, family);
        };
        const Fonts replacement{createFont(13, FW_NORMAL), createFont(13, FW_BOLD), createFont(18, FW_BOLD)};
        if (!replacement.body || !replacement.heading || !replacement.welcome) {
            releaseFonts(replacement);
            return false;
        }

        const Fonts previous = fonts_;
        fonts_ = replacement;
        for (HWND child : controls()) {
            sendFont(child, fonts_.body);
        }
        sendFont(heading_, sidebarPage() ? fonts_.welcome : fonts_.heading);
        releaseFonts(previous);
        return true;
    }

    static void sendFont(HWND child, HFONT font) {
        SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    }

    static void putText(HWND child, std::wstring_view text) {
        const std::wstring copy(text);
        SetWindowTextW(child, copy.c_str());
    }

    void place(HWND child, int x, int y, int width, int height) const {
        SetWindowPos(child, nullptr, scale(x), scale(y), scale(width), scale(height),
                     SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }

    bool sidebarPage() const { return page_ == WizardPage::welcome || page_ == WizardPage::finish; }

    void focusControl(HWND child) {
        SetFocus(child);
        if (child == path_ || child == progressPath_) SendMessageW(child, EM_SETSEL, 0, -1);
        updateDefaultButton(child);
    }

    void updateDefaultButton(HWND requested) {
        const bool pushButton = requested == back_ || requested == next_ || requested == cancel_ ||
            requested == browse_ || requested == webView_;
        HWND button = pushButton && IsWindowVisible(requested) && IsWindowEnabled(requested) ? requested : next_;
        if (!IsWindowEnabled(button)) button = nullptr;
        if (button == defaultButton_) return;
        if (defaultButton_) SendMessageW(defaultButton_, BM_SETSTYLE, BS_PUSHBUTTON, TRUE);
        defaultButton_ = button;
        if (defaultButton_) SendMessageW(defaultButton_, BM_SETSTYLE, BS_DEFPUSHBUTTON, TRUE);
    }

    void updateNavigation() {
        if (!ready_) return;
        const bool canGoBack = page_ == WizardPage::location || page_ == WizardPage::shortcuts ||
            page_ == WizardPage::confirmRemoval;
        EnableWindow(back_, canGoBack && !busy_);
        EnableWindow(next_, page_ == WizardPage::finish || (!busy_ && page_ != WizardPage::progress));
        EnableWindow(cancel_, page_ == WizardPage::finish ? retry_ : cancelEnabled_);
        updateDefaultButton(GetFocus());
    }

    void setRemovalSummary() const {
        SetWindowTextW(details_, purgeSelected()
            ? local(L"사용자 데이터: 영구 삭제", L"User data: permanently delete")
            : local(L"사용자 데이터: 보존", L"User data: keep"));
    }

    void renderPage() {
        for (HWND child : {subtitle_, group_, details_, space_, removalPath_, progressPath_, failureDetails_,
                           pathLabel_, path_, browse_, recommendedAssets_, recommendedAssetName_, desktop_, menu_, run_, purge_,
                           webView_, progress_}) {
            ShowWindow(child, SW_HIDE);
        }
        const bool sidebar = sidebarPage();
        sendFont(heading_, sidebar ? fonts_.welcome : fonts_.heading);
        place(heading_, sidebar ? 188 : 24, sidebar ? 28 : 14, sidebar ? 348 : 466, sidebar ? 76 : 25);
        place(body_, sidebar ? 188 : 24, sidebar ? 118 : 96, sidebar ? 348 : 512, sidebar ? 114 : 94);
        if (!sidebar) place(subtitle_, 24, 40, 466, 30);
        place(back_, 274, 366, 86, 24);
        place(next_, 360, 366, 86, 24);
        place(cancel_, 460, 366, 86, 24);
        SetWindowTextW(next_, local(L"다음(&N) >", L"&Next >"));
        SetWindowTextW(cancel_, local(L"취소", L"Cancel"));

        switch (page_) {
        case WizardPage::welcome:
            SetWindowTextW(heading_, local(L"DMeloper's Wallpaper HUD 설치", L"Welcome to DMeloper's Wallpaper HUD"));
            SetWindowTextW(body_, local(
                L"이 마법사는 현재 Windows 계정에 DMeloper's Wallpaper HUD를 설치합니다.\r\n\r\n계속하려면 다음을 누르세요.",
                L"This wizard installs DMeloper's Wallpaper HUD for your Windows account.\r\n\r\nSelect Next to continue."));
            break;
        case WizardPage::location:
            renderLocation();
            break;
        case WizardPage::shortcuts:
            renderShortcuts();
            break;
        case WizardPage::data:
            renderData();
            break;
        case WizardPage::confirmRemoval:
            renderRemoval();
            break;
        case WizardPage::progress:
            renderProgress();
            break;
        case WizardPage::finish:
            renderFinish();
            break;
        }
        updateNavigation();
        RedrawWindow(window_, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
    }

    void renderLocation() const {
        SetWindowTextW(heading_, local(L"설치 위치", L"Choose install location"));
        SetWindowTextW(subtitle_, locationEditable_
            ? local(L"DMeloper's Wallpaper HUD를 설치할 폴더를 선택하세요.", L"Choose a folder for DMeloper's Wallpaper HUD.")
            : local(L"DMeloper's Wallpaper HUD가 설치된 폴더입니다.", L"DMeloper's Wallpaper HUD is installed in this folder."));
        SetWindowTextW(body_, locationEditable_ ? local(
            L"설치하기 전에 DMeloper's Wallpaper HUD를 종료하세요.\r\n설치 폴더를 변경해도 사용자 프로필은 유지됩니다.",
            L"Close DMeloper's Wallpaper HUD before installing.\r\nChanging the installation folder keeps your user profile.")
            : local(L"설치를 진행하기 전에 DMeloper's Wallpaper HUD를 종료하세요.", L"Close DMeloper's Wallpaper HUD before installing."));
        SetWindowTextW(group_, local(L"설치할 폴더", L"Destination folder"));
        place(group_, 24, 208, 512, 88);
        place(pathLabel_, 40, 229, 476, 17);
        place(path_, 40, 250, 374, 24);
        place(browse_, 424, 249, 96, 26);
        place(space_, 24, 309, 512, 37);
    }

    void renderShortcuts() const {
        SetWindowTextW(heading_, local(L"바로가기 선택", L"Choose shortcuts"));
        SetWindowTextW(subtitle_, shortcutOptionsEditable_
            ? local(L"설치할 바로가기를 선택하세요.", L"Choose which shortcuts to install.")
            : local(L"기존 바로가기 설정을 유지합니다.", L"Your current shortcut choices are kept."));
        SetWindowTextW(body_, local(L"선택을 마쳤으면 설치를 누르세요.", L"When you are ready, select Install."));
        place(body_, 24, 96, 512, 42);
        SetWindowTextW(group_, local(L"바로가기", L"Shortcuts"));
        place(group_, 24, 152, 512, 122);
        place(desktop_, 40, 180, 476, 30);
        place(menu_, 40, 222, 476, 30);
        SetWindowTextW(next_, local(L"설치(&I)", L"&Install"));
    }

    void renderData() const {
        SetWindowTextW(heading_, local(L"사용자 데이터", L"User data"));
        SetWindowTextW(subtitle_, local(L"앱을 제거할 때 사용자 데이터를 보존할지 선택하세요.",
                                        L"Choose what happens to your user data when the app is removed."));
        SetWindowTextW(body_, local(L"기본 제거에서는 사용자 데이터를 보존합니다.", L"User data is kept by default."));
        place(body_, 24, 96, 512, 52);
        SetWindowTextW(group_, local(L"사용자 데이터", L"User data"));
        place(group_, 24, 160, 512, 162);
        place(purge_, 40, 188, 476, 30);
        SetWindowTextW(details_, local(
            L"선택하면 이 설치의 장면, 설정, 설치한 에셋과 프리셋이 영구 삭제됩니다. 삭제한 데이터는 복구할 수 없습니다.",
            L"Selecting this option permanently deletes this installation’s scenes, settings, installed assets and presets. This cannot be undone."));
        place(details_, 40, 230, 476, 72);
    }

    void renderRemoval() const {
        SetWindowTextW(heading_, local(L"제거 확인", L"Confirm uninstall"));
        SetWindowTextW(subtitle_, local(L"제거를 누르면 앱 파일을 제거합니다.", L"Select Uninstall to remove the app files."));
        SetWindowTextW(body_, purgeSelected() ? local(
            L"앱 파일을 제거하고 사용자 데이터를 영구 삭제합니다. 데이터를 보존하려면 뒤로 돌아가 삭제 선택을 해제하세요.",
            L"The app files will be removed and user data permanently deleted. To keep your data, go back and clear the deletion option.") : local(
            L"앱 파일을 제거합니다. 사용자 데이터는 보존합니다.",
            L"The app files will be removed. Your user data will be kept."));
        SetWindowTextW(group_, local(L"제거할 항목", L"Uninstall summary"));
        place(group_, 24, 208, 512, 114);
        putText(removalPath_, installPath());
        place(removalPath_, 40, 236, 476, 24);
        setRemovalSummary();
        place(details_, 40, 278, 476, 28);
        SetWindowTextW(next_, local(L"제거(&U)", L"&Uninstall"));
    }

    void renderProgress() const {
        SetWindowTextW(heading_, removing_ ? local(L"제거 중", L"Uninstalling") : local(L"설치 중", L"Installing"));
        SetWindowTextW(subtitle_, local(L"작업이 완료될 때까지 기다려 주세요.", L"Please wait while setup completes."));
        renderProgressText();
        place(body_, 24, 96, 512, 42);
        place(progress_, 24, 158, 512, 22);
        SetWindowTextW(group_, local(L"진행 내용", L"Setup details"));
        place(group_, 24, 204, 512, 126);
        place(details_, 40, 230, 476, 46);
        putText(progressPath_, installPath());
        place(progressPath_, 40, 286, 476, 24);
    }

    void renderProgressText() const {
        putText(body_, std::to_wstring(percent_) + local(L"% 완료", L"% complete"));
        putText(details_, progressDetail_);
    }

    void renderFinish() const {
        SetWindowTextW(next_, retry_ ? local(L"다시 시도(&R)", L"&Retry") : local(L"마침(&F)", L"&Finish"));
        if (retry_) SetWindowTextW(cancel_, local(L"닫기", L"Close"));
        if (!succeeded_) {
            SetWindowTextW(heading_, local(L"작업을 완료하지 못했습니다", L"Setup could not complete"));
            SetWindowTextW(body_, local(L"오류 정보와 다음에 할 일을 확인하세요.", L"Review the error and next steps below."));
            putText(failureDetails_, finishDetail_);
            place(body_, 188, 118, 348, 40);
            place(failureDetails_, 188, 164, 348, 166);
            return;
        }

        SetWindowTextW(heading_, removing_ ? local(L"제거 완료", L"Uninstall complete")
                                           : local(L"설치 완료", L"Installation complete"));
        const std::wstring_view defaultBody = removing_
            ? local(L"앱 파일을 제거했습니다.\r\n\r\n마침을 눌러 제거 프로그램을 닫으세요.",
                    L"The app files have been removed.\r\n\r\nSelect Finish to close this wizard.")
            : local(L"설치를 마쳤습니다. 앱 실행 여부를 선택한 뒤 마침을 누르세요.",
                    L"Installation is complete. Choose whether to run the app, then select Finish.");
        putText(body_, finishDetail_.empty() ? defaultBody : std::wstring_view(finishDetail_));
        const bool offerAssets = !removing_ && showRecommendedAssets_;
        if (offerAssets) {
            place(recommendedAssets_, 188, 236, 348, 30);
            if (recommendedAssetsSelected()) place(recommendedAssetName_, 210, 264, 326, 20);
            else ShowWindow(recommendedAssetName_, SW_HIDE);
        }
        else {
            ShowWindow(recommendedAssets_, SW_HIDE);
            ShowWindow(recommendedAssetName_, SW_HIDE);
        }
        if (!removing_ && runAvailable_) place(run_, 188, offerAssets ? 292 : 250, 348, offerAssets ? 30 : 48);
        if (webViewAvailable_) place(webView_, 188, 326, 200, 28);
    }

    void paintChrome(HDC dc) const {
        RECT bounds{};
        GetClientRect(window_, &bounds);
        FillRect(dc, &bounds, GetSysColorBrush(COLOR_BTNFACE));
        const bool sidebar = sidebarPage();
        RECT header{0, 0, bounds.right, scale(sidebar ? footerTop : headerBottom)};
        FillRect(dc, &header, GetSysColorBrush(COLOR_WINDOW));

        if (sidebar) paintSidebar(dc);
        else {
            artwork_.draw(dc, SetupArtwork::Placement::header, scale(504), scale(18));
            RECT edge{0, scale(headerBottom), bounds.right, scale(headerBottom) + 2};
            DrawEdge(dc, &edge, EDGE_ETCHED, BF_TOP);
        }
        RECT edge{0, scale(footerTop), bounds.right, scale(footerTop) + 2};
        DrawEdge(dc, &edge, EDGE_ETCHED, BF_TOP);
    }

    void paintSidebar(HDC dc) const {
        const int width = scale(sidebarWidth);
        const int height = scale(footerTop);
        HIGHCONTRASTW contrast{};
        contrast.cbSize = sizeof(contrast);
        const bool highContrast = SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) &&
            (contrast.dwFlags & HCF_HIGHCONTRASTON) != 0;
        if (highContrast) {
            RECT panel{0, 0, width, height};
            FillRect(dc, &panel, GetSysColorBrush(COLOR_HIGHLIGHT));
        } else {
            constexpr int bands = 28;
            HBRUSH brush = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
            for (int shade = 0; shade < bands; ++shade) {
                SetDCBrushColor(dc, RGB(25 + shade / 2, 66 + shade, 120 + shade));
                RECT stripe{0, shade * height / bands, width, (shade + 1) * height / bands};
                FillRect(dc, &stripe, brush);
            }
        }

        artwork_.draw(dc, SetupArtwork::Placement::sidebar, (width - artwork_.sidebarSize()) / 2, scale(68));
        const HGDIOBJ previous = SelectObject(dc, fonts_.heading);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, highContrast ? GetSysColor(COLOR_HIGHLIGHTTEXT) : RGB(255, 255, 255));
        RECT labelBounds{scale(16), scale(176), width - scale(16), scale(250)};
        DrawTextW(dc, L"DMeloper's\nWallpaper HUD", -1, &labelBounds, DT_CENTER | DT_WORDBREAK | DT_NOPREFIX);
        SelectObject(dc, previous);
    }
};

} // namespace hud::setup
