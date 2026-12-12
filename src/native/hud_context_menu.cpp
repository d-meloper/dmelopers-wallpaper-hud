#include "hud_context_menu.hpp"
#include "native_menu_retarget.hpp"

#include <d2d1.h>
#include <dwrite.h>
#include <windowsx.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <memory>
#include <optional>
#include <utility>

#pragma comment(lib,"d2d1.lib")
#pragma comment(lib,"dwrite.lib")

namespace hud::canvas_menu {
namespace {
constexpr float rowHeight=38,headerHeight=30,separatorHeight=9,sectionGap=8;
constexpr float padding=6,scrollHeight=18;

LONG pixels(float value,UINT dpi) {
    return static_cast<LONG>(std::ceil(value*static_cast<float>(dpi)/96.0f));
}

std::size_t firstRowEndingAt(std::span<const Item> rows,std::size_t end,LONG contentHeight,UINT dpi) noexcept {
    auto first=end;
    while (first) {
        const auto height=detail::rowPixels(rows[first-1].kind,dpi);
        if (height>contentHeight) break;
        contentHeight-=height;
        --first;
    }
    // A work area smaller than a row can still show one clipped row at a time.
    return first==end && first?first-1:first;
}
}

bool detail::rowEnabled(const Item& row) noexcept {
    if (!row.enabled) return false;
    if (row.kind==Kind::Command) return row.command!=0;
    return row.kind==Kind::Submenu && !row.children.empty();
}

LONG detail::rowPixels(Kind kind,UINT dpi) noexcept {
    switch (kind) {
    case Kind::Header: return pixels(headerHeight,dpi);
    case Kind::Separator: return pixels(separatorHeight,dpi);
    case Kind::SectionGap: return pixels(sectionGap,dpi);
    default: return pixels(rowHeight,dpi);
    }
}

detail::Viewport detail::viewport(std::span<const Item> rows,LONG workHeight,UINT dpi) noexcept {
    if (rows.empty() || workHeight<=0 || !dpi) return {};
    const auto regular=rowPixels(Kind::Command,dpi);
    const auto inset=std::min(pixels(padding,dpi),std::max(0L,workHeight-regular)/2);
    const auto inner=workHeight-2*inset;
    LONG content=0;
    for (const auto& row:rows) {
        const auto height=rowPixels(row.kind,dpi);
        if (height>inner-content) {
            const auto preferredArrow=pixels(scrollHeight,dpi);
            const auto availableArrow=std::max(0L,inner-regular)/2;
            const auto arrow=availableArrow>=pixels(6,dpi)?std::min(preferredArrow,availableArrow):0L;
            return {workHeight,inset,arrow,inner-2*arrow,true};
        }
        content+=height;
    }
    return {content+2*inset,inset,0,content,false};
}

detail::RowRange detail::visibleRows(std::span<const Item> rows,std::size_t first,LONG contentHeight,UINT dpi) noexcept {
    if (rows.empty() || contentHeight<=0 || !dpi) return {};
    first=std::min(first,firstRowEndingAt(rows,rows.size(),contentHeight,dpi));
    auto last=first;
    for (auto space=contentHeight;last<rows.size();++last) {
        const auto height=rowPixels(rows[last].kind,dpi);
        if (height>space) break;
        space-=height;
    }
    return {first,last==first?first+1:last};
}

RECT detail::placePopup(RECT work,SIZE size,POINT point,const RECT* parentRow) noexcept {
    const auto maxX=std::max(work.left,work.right-size.cx);
    const auto maxY=std::max(work.top,work.bottom-size.cy);
    auto x=point.x,y=point.y;
    if (parentRow) {
        x=parentRow->right;
        if (x>maxX) x=parentRow->left-size.cx;
        y=parentRow->top;
    } else if (y>maxY && y-size.cy>=work.top) y-=size.cy;
    x=std::clamp(x,work.left,maxX);
    y=std::clamp(y,work.top,maxY);
    return {x,y,x+size.cx,y+size.cy};
}

namespace {
using Microsoft::WRL::ComPtr;
using detail::noRow;
constexpr auto popupClass=L"WallpaperHUD.CanvasMenu";
constexpr UINT_PTR hoverTimer=1;
constexpr float iconExtent=18;
constexpr float corner=12,iconLabelInset=40,textInset=16;
constexpr float minimumPaneWidth=170;
constexpr float compactPaneWidth=320;

std::uint64_t qpc() noexcept {
    LARGE_INTEGER count{};
    QueryPerformanceCounter(&count);
    return static_cast<std::uint64_t>(count.QuadPart);
}
float dip(LONG value,UINT dpi) { return static_cast<float>(value)*96.0f/static_cast<float>(dpi); }

struct Palette {
    D2D1_COLOR_F panel,border,text,muted,highlight,keycap;
};
Palette palette(bool dark) {
    using D2D1::ColorF;
    if (dark) return {ColorF(0x202020),ColorF(0x424244),ColorF(0xf5f5fa),ColorF(0xa3a1ad),
        ColorF(0x3f2658),ColorF(0x323035)};
    return {ColorF(0xf9fafd),ColorF(0xe5e6e9),ColorF(0x181620),ColorF(0x636574),
        ColorF(0xebe0fc),ColorF(0xe9ebf1)};
}

struct IconPoint { float x,y; };
constexpr IconPoint endStroke{-1,0},closeStroke{-2,0};
#include "hud_context_menu_icons.inl"

constexpr std::array<std::span<const IconPoint>,static_cast<std::size_t>(Icon::Count)> iconPaths{
    std::span<const IconPoint>{},addIcon,copyIcon,pasteIcon,duplicateIcon,removeIcon,layersMinimalisticIcon,
    layerArrowUpIcon,layersArrowUpIcon,layerArrowDownIcon,layersArrowDownIcon,
    structureLinearIcon,structureBrokenIcon,lockIcon,unlockIcon,settingsIcon,editIcon,penOffIcon,menuDotsIcon,closeIcon,
    imageIcon,slotIcon,runIcon,objectGroupIcon,convertIcon,circleBottomDownIcon,objectLibraryIcon,tuning2Icon,login2Icon,cutIcon,
    inboxInIcon,assetIcon};

struct PaintResources {
    ComPtr<ID2D1Factory> draw;
    ComPtr<IDWriteFactory> write;
    ComPtr<IDWriteTextFormat> label,header,shortcut;
    ComPtr<IDWriteInlineObject> ellipsis;
    ComPtr<ID2D1StrokeStyle> roundStroke;
    std::array<ComPtr<ID2D1PathGeometry>,iconPaths.size()> icons;

    bool initialize() {
        if (label && header && shortcut && roundStroke) return true;
        if (!draw && FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,draw.GetAddressOf()))) return false;
        if (!write && FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,__uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown**>(write.GetAddressOf())))) return false;
        wchar_t locale[LOCALE_NAME_MAX_LENGTH]{};
        const auto language=GetUserDefaultLocaleName(locale,LOCALE_NAME_MAX_LENGTH)?locale:L"en-us";
        const auto makeFormat=[&](float size,DWRITE_FONT_WEIGHT weight,ComPtr<IDWriteTextFormat>& format) {
            if (format) return true;
            if (FAILED(write->CreateTextFormat(L"Segoe UI",nullptr,weight,DWRITE_FONT_STYLE_NORMAL,
                DWRITE_FONT_STRETCH_NORMAL,size,language,format.GetAddressOf()))) return false;
            format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            return true;
        };
        if (!makeFormat(14,DWRITE_FONT_WEIGHT_NORMAL,label) ||
            !makeFormat(13,DWRITE_FONT_WEIGHT_SEMI_BOLD,header) ||
            !makeFormat(12,DWRITE_FONT_WEIGHT_NORMAL,shortcut)) return false;
        write->CreateEllipsisTrimmingSign(label.Get(),ellipsis.ReleaseAndGetAddressOf());
        return SUCCEEDED(draw->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND,
            D2D1_CAP_STYLE_ROUND,D2D1_CAP_STYLE_ROUND,D2D1_LINE_JOIN_ROUND),nullptr,0,roundStroke.GetAddressOf()));
    }
    ID2D1PathGeometry* icon(Icon key) {
        const auto index=static_cast<std::size_t>(key);
        if (!index || index>=icons.size()) return nullptr;
        if (icons[index]) return icons[index].Get();
        ComPtr<ID2D1PathGeometry> geometry;
        ComPtr<ID2D1GeometrySink> sink;
        if (FAILED(draw->CreatePathGeometry(geometry.GetAddressOf())) || FAILED(geometry->Open(sink.GetAddressOf())))
            return nullptr;
        bool open=false;
        for (const auto point:iconPaths[index]) {
            if (point.x<0) {
                if (open) sink->EndFigure(point.x==closeStroke.x?D2D1_FIGURE_END_CLOSED:D2D1_FIGURE_END_OPEN);
                open=false;
            } else if (!open) {
                sink->BeginFigure({point.x,point.y},D2D1_FIGURE_BEGIN_HOLLOW);
                open=true;
            } else sink->AddLine({point.x,point.y});
        }
        if (open) sink->EndFigure(D2D1_FIGURE_END_OPEN);
        if (FAILED(sink->Close())) return nullptr;
        icons[index]=std::move(geometry);
        return icons[index].Get();
    }
};

struct Backing {
    HDC dc{};
    HBITMAP bitmap{};
    HGDIOBJ oldBitmap{};
    SIZE size{};
    Metrics* metrics{};
    std::size_t bytes{};
    explicit Backing(Metrics* counters):metrics(counters) {}
    ~Backing() { clear(); }
    Backing(const Backing&)=delete;
    Backing& operator=(const Backing&)=delete;
    void clear() noexcept {
        if (oldBitmap) SelectObject(dc,oldBitmap);
        if (bitmap) DeleteObject(std::exchange(bitmap,nullptr));
        if (dc) DeleteDC(std::exchange(dc,nullptr));
        oldBitmap=nullptr;
        size={};
        if (metrics) metrics->liveBackingBytes-=bytes;
        bytes=0;
    }
    bool allocate(SIZE next) {
        clear();
        BITMAPINFO info{};
        info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth=next.cx;
        info.bmiHeader.biHeight=-next.cy;
        info.bmiHeader.biPlanes=1;
        info.bmiHeader.biBitCount=32;
        info.bmiHeader.biCompression=BI_RGB;
        dc=CreateCompatibleDC(nullptr);
        if (!dc) return false;
        void* bits{};
        bitmap=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&bits,nullptr,0);
        if (!bitmap || !bits) return false;
        const auto previous=SelectObject(dc,bitmap);
        if (!previous || previous==HGDI_ERROR) return false;
        oldBitmap=previous;
        size=next;
        bytes=static_cast<std::size_t>(next.cx)*static_cast<std::size_t>(next.cy)*4;
        if (metrics) {
            metrics->liveBackingBytes+=bytes;
            metrics->peakBackingBytes=std::max(metrics->peakBackingBytes,metrics->liveBackingBytes);
        }
        return true;
    }
};

class Session;
struct Row {
    ComPtr<IDWriteTextLayout> label,key;
    DWRITE_TEXT_METRICS labelMetrics{},keyMetrics{};
    RECT rect{};
};
struct Pane {
    Session& owner;
    std::span<const Item> items;
    Backing backing;
    HWND window{};
    UINT dpi{96};
    POINT point{};
    std::optional<RECT> parentRow;
    RECT bounds{},scrollUp{},scrollDown{};
    // Retain layouts only for the visible rows. Reuse them as the range moves.
    std::vector<Row> rows,nextRows;
    std::size_t measuredFirst{};
    std::size_t active{noRow},first{},last{};
    detail::Viewport viewport;
    const float labelInset;
    float shortcutWidth{};
    bool hasIndicator{};
    Pane(Session& owner,std::span<const Item> items,Metrics* metrics):
        owner(owner),items(items),backing(metrics),labelInset(std::ranges::any_of(items,[](const Item& item) {
            return (item.kind==Kind::Command || item.kind==Kind::Submenu) && item.icon!=Icon::None;
        })?iconLabelInset:textInset) {}
    ~Pane() { if (window) DestroyWindow(window); }
    Pane(const Pane&)=delete;
    Pane& operator=(const Pane&)=delete;
    bool enabled(std::size_t row) const {
        return row<items.size() && detail::rowEnabled(items[row]);
    }
    bool shows(std::size_t index) const { return index>=first && index<last; }
    const Row& visibleRow(std::size_t index) const { return rows[index-first]; }
    std::size_t at(POINT pt) const {
        pt.x-=bounds.left;
        pt.y-=bounds.top;
        for (auto i=first;i<last;++i)
            if (PtInRect(&visibleRow(i).rect,pt) && enabled(i)) return i;
        return noRow;
    }
};

class Session {
public:
    Session(HWND owner,Options options,PaintResources& resources):owner_(owner),options_(options),resources_(resources),
        colors_(palette(options.dark)),previousForeground_(GetForegroundWindow()),previousFocus_(GetFocus()) {}
    ~Session() { close(); }
    bool run(POINT point,std::span<const Item> rows) {
        if (!registerClass() || !resources_.initialize() ||
            FAILED(resources_.draw->CreateDCRenderTarget(&properties(),target_.GetAddressOf())) ||
            FAILED(target_->CreateSolidColorBrush(colors_.text,brush_.GetAddressOf()))) return false;
        target_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        if (!openPane(rows,point,std::nullopt)) return shown_;
        const auto window=panes_.front()->window;
        if (GetForegroundWindow()!=window) SetForegroundWindow(window);
        if (GetForegroundWindow()==window) {
            SetFocus(window);
            SetCapture(window);
            if (GetFocus()!=window || GetCapture()!=window) finish();
        } else finish();
        while (!done_) {
            MSG message{};
            const auto state=GetMessageW(&message,nullptr,0,0);
            if (state<=0) {
                if (!state) PostQuitMessage(static_cast<int>(message.wParam));
                finish();
                break;
            }
            if (options_.shortcuts && owns(message.hwnd)) {
                const auto shortcut=options_.shortcuts(message);
                if (shortcut.action==ShortcutResult::Action::Close) finish(shortcut.command);
                if (shortcut.action!=ShortcutResult::Action::Pass) continue;
            }
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        return true;
    }
    UINT command() const { return command_; }
    bool shown() const { return shown_; }

private:
    HWND owner_;
    Options options_;
    PaintResources& resources_;
    Palette colors_;
    HWND previousForeground_,previousFocus_;
    ComPtr<ID2D1DCRenderTarget> target_;
    ComPtr<ID2D1SolidColorBrush> brush_;
    std::vector<std::unique_ptr<Pane>> panes_;
    struct Hover { std::size_t tier,row; ULONGLONG deadline; };
    struct Press { std::size_t tier,row; bool right; };
    std::optional<Hover> hover_;
    std::optional<Press> pressed_;
    std::optional<bool> outsideRightPress_;
    UINT command_{};
    int wheelRemainder_{};
    bool shown_{},done_{},closing_{},reflow_{},lostForeground_{};

    static const D2D1_RENDER_TARGET_PROPERTIES& properties() {
        // The small DIB-backed popup avoids initializing a GPU device on first open.
        static const auto props=D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED));
        return props;
    }
    static bool registerClass() {
        static const bool registered=[] {
            WNDCLASSW window{};
            window.lpfnWndProc=windowProc;
            window.hInstance=GetModuleHandleW(nullptr);
            window.hCursor=LoadCursorW(nullptr,IDC_ARROW);
            window.lpszClassName=popupClass;
            return RegisterClassW(&window)!=0 || GetLastError()==ERROR_CLASS_ALREADY_EXISTS;
        }();
        return registered;
    }
    bool owns(HWND window) const {
        return window && std::ranges::any_of(panes_,[window](const auto& pane){return pane->window==window;});
    }
    void finish(UINT command=0) noexcept {
        if (done_) return;
        if (command && options_.metrics) options_.metrics->selectedQpc=qpc();
        command_=command;
        done_=true;
        // Wake GetMessage when capture was lost during a synchronous window message.
        if (!panes_.empty() && panes_.front()->window) PostMessageW(panes_.front()->window,WM_NULL,0,0);
    }
    void stopHover() noexcept {
        if (hover_ && !panes_.empty() && panes_.front()->window) KillTimer(panes_.front()->window,hoverTimer);
        hover_.reset();
    }
    void close() noexcept {
        closing_=true;
        stopHover();
        const auto root=panes_.empty()?nullptr:panes_.front()->window;
        if (!root) {
            closeAfter(0);
            return;
        }
        const auto before=GetForegroundWindow();
        const bool canRestore=shown_ && !lostForeground_ && (owns(before) || before==owner_ || before==previousForeground_);
        for (auto it=panes_.rbegin();it!=panes_.rend();++it)
            if ((*it)->window) ShowWindow((*it)->window,SW_HIDE);
        if (owns(GetCapture())) ReleaseCapture();
        brush_.Reset();
        target_.Reset();
        closeAfter(0);
        const auto after=GetForegroundWindow();
        const auto focus=IsWindowVisible(options_.restoreFocus)?options_.restoreFocus:previousFocus_;
        if (canRestore && IsWindow(focus) && (!after || after==owner_ || after==previousForeground_ ||
            after==GetAncestor(focus,GA_ROOT))) {
            const auto window=GetAncestor(focus,GA_ROOT);
            if (GetForegroundWindow()!=window) SetForegroundWindow(window);
            if (GetForegroundWindow()==window) SetFocus(focus);
        }
    }
    void closeAfter(std::size_t count) noexcept {
        if (pressed_ && pressed_->tier>=count) pressed_.reset();
        while (panes_.size()>count) {
            auto pane=std::move(panes_.back());
            panes_.pop_back();
            if (options_.metrics) --options_.metrics->livePanes;
            pane.reset();
        }
    }

    bool openPane(std::span<const Item> items,POINT point,std::optional<RECT> parentRow) {
        if (items.empty()) return false;
        auto pane=std::make_unique<Pane>(*this,items,options_.metrics);
        pane->point=point;
        pane->parentRow=parentRow;
        const bool root=panes_.empty();
        const auto anchor=parentRow?POINT{parentRow->left,parentRow->top}:point;
        constexpr auto style=WS_EX_LAYERED|WS_EX_TOOLWINDOW|WS_EX_TOPMOST;
        pane->window=CreateWindowExW(style|(root?0:WS_EX_NOACTIVATE),popupClass,L"DMeloper's Wallpaper HUD Menu",
            WS_POPUP,anchor.x,anchor.y,1,1,owner_,nullptr,GetModuleHandleW(nullptr),pane.get());
        if (!pane->window) return false;
        const auto dpi=GetDpiForWindow(pane->window);
        const auto monitor=MonitorFromPoint(anchor,MONITOR_DEFAULTTONEAREST);
        if (!layout(*pane,monitor,dpi?dpi:96) || !paint(*pane)) return false;
        panes_.push_back(std::move(pane));
        auto& ready=*panes_.back();
        if (options_.metrics) {
            auto& metrics=*options_.metrics;
            ++metrics.livePanes;
            metrics.peakPanes=std::max(metrics.peakPanes,metrics.livePanes);
            if (root) {
                metrics.firstSubmitQpc=qpc();
                if (metrics.beforeShow) metrics.beforeShow(ready.window,metrics.context);
            }
        }
        ShowWindow(ready.window,root?SW_SHOW:SW_SHOWNOACTIVATE);
        if (!IsWindowVisible(ready.window)) {
            closeAfter(panes_.size()-1);
            return false;
        }
        if (root) {
            shown_=true;
            if (options_.metrics) options_.metrics->firstVisibleQpc=qpc();
        }
        return true;
    }
    bool makeText(std::wstring_view text,IDWriteTextFormat* format,ComPtr<IDWriteTextLayout>& layout,
        DWRITE_TEXT_METRICS& metrics) const {
        return SUCCEEDED(resources_.write->CreateTextLayout(text.data(),static_cast<UINT32>(text.size()),format,
            32768,rowHeight,layout.GetAddressOf())) && SUCCEEDED(layout->GetMetrics(&metrics));
    }
    bool measureRow(const Item& item,Row& row) const {
        if (item.kind==Kind::Separator || item.kind==Kind::SectionGap) return true;
        const bool header=item.kind==Kind::Header;
        auto* format=header?resources_.header.Get():resources_.label.Get();
        if (!makeText(item.label,format,row.label,row.labelMetrics)) return false;
        if (resources_.ellipsis) {
            const DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER,0,0};
            row.label->SetTrimming(&trimming,resources_.ellipsis.Get());
        }
        return header || item.shortcut.empty() ||
            makeText(item.shortcut,resources_.shortcut.Get(),row.key,row.keyMetrics);
    }
    static void includeRow(Pane& pane,const Item& item,const Row& row) {
        pane.hasIndicator|=item.kind==Kind::Submenu;
        if (row.key)
            pane.shortcutWidth=std::max(pane.shortcutWidth,row.keyMetrics.widthIncludingTrailingWhitespace+12);
    }
    static float paneTrailing(const Pane& pane) {
        return textInset+(pane.hasIndicator?16:0)+(pane.shortcutWidth?pane.shortcutWidth+12:0);
    }
    void trimLabels(Pane& pane,LONG width) const {
        const auto paneWidth=dip(width,pane.dpi);
        const auto labelWidth=std::max(1.0f,paneWidth-pane.labelInset-paneTrailing(pane));
        const auto headerWidth=std::max(1.0f,paneWidth-2*textInset);
        for (auto i=pane.first;i<pane.last;++i) {
            auto& row=pane.rows[i-pane.first];
            if (!row.label) continue;
            const auto maxWidth=pane.items[i].kind==Kind::Header?headerWidth:labelWidth;
            if (row.label->GetMaxWidth()!=maxWidth) row.label->SetMaxWidth(maxWidth);
        }
    }
    bool layout(Pane& pane,HMONITOR monitor,UINT dpi) {
        MONITORINFO info{sizeof(info)};
        if (!GetMonitorInfoW(monitor,&info)) return false;
        pane.dpi=dpi;
        const auto& work=info.rcWork;
        pane.viewport=detail::viewport(pane.items,work.bottom-work.top,dpi);
        pane.shortcutWidth=0;
        pane.hasIndicator=false;
        pane.rows.clear();
        const auto unusedIconWidth=iconLabelInset-pane.labelInset;
        auto width=pixels(compactPaneWidth-unusedIconWidth,dpi);
        if (!pane.viewport.scrollable) {
            pane.rows.resize(pane.items.size());
            float textWidth=0,headerWidth=0;
            for (std::size_t i=0;i<pane.items.size();++i) {
                const auto& item=pane.items[i];
                auto& row=pane.rows[i];
                if (!measureRow(item,row)) return false;
                includeRow(pane,item,row);
                auto& extent=item.kind==Kind::Header?headerWidth:textWidth;
                extent=std::max(extent,row.labelMetrics.widthIncludingTrailingWhitespace);
            }
            width=pixels(std::max({minimumPaneWidth-unusedIconWidth,pane.labelInset+textWidth+paneTrailing(pane),
                2*textInset+headerWidth}),dpi);
        }
        const SIZE size{std::min(width,work.right-work.left),pane.viewport.height};
        if (size.cx<2 || size.cy<1) return false;
        pane.bounds=detail::placePopup(work,size,pane.point,pane.parentRow?&*pane.parentRow:nullptr);
        if (!positions(pane,size)) return false;
        if (pane.active!=noRow && !pane.shows(pane.active)) {
            revealRow(pane,pane.active);
            if (!positions(pane,size)) return false;
        }
        // Drop the GDI backing only after Direct2D stops using it.
        if (pane.backing.size.cx==size.cx && pane.backing.size.cy==size.cy) return true;
        return pane.backing.allocate(size);
    }
    static void revealRow(Pane& pane,std::size_t row) {
        pane.first=row<pane.first?row:firstRowEndingAt(pane.items,row+1,pane.viewport.contentHeight,pane.dpi);
    }
    bool positions(Pane& pane,SIZE size) const {
        const auto [height,inset,arrow,content,scrollable]=pane.viewport;
        LONG y=inset+arrow;
        const auto end=y+content;
        pane.scrollUp=pane.scrollDown={};
        if (arrow) {
            pane.scrollUp={0,inset,size.cx,y};
            pane.scrollDown={0,end,size.cx,height-inset};
        }
        const auto visible=detail::visibleRows(pane.items,scrollable?pane.first:0,content,pane.dpi);
        pane.first=visible.first;
        pane.last=visible.last;
        if (scrollable) {
            pane.nextRows.reserve(pane.last-pane.first);
            pane.hasIndicator=false;
            pane.shortcutWidth=0;
        }
        for (auto i=pane.first;i<pane.last;++i) {
            const auto& item=pane.items[i];
            const auto bottom=std::min(end,y+detail::rowPixels(item.kind,pane.dpi));
            auto& row=scrollable?pane.nextRows.emplace_back():pane.rows[i-pane.first];
            if (scrollable) {
                if (i>=pane.measuredFirst && i-pane.measuredFirst<pane.rows.size())
                    row=std::move(pane.rows[i-pane.measuredFirst]);
                else if (!measureRow(item,row)) return false;
                includeRow(pane,item,row);
            }
            row.rect={0,y,size.cx,bottom};
            y=bottom;
        }
        if (scrollable) {
            pane.rows.swap(pane.nextRows);
            pane.nextRows.clear();
            pane.measuredFirst=pane.first;
        }
        trimLabels(pane,size.cx);
        return true;
    }
    void color(const D2D1_COLOR_F& value) { brush_->SetColor(value); }
    void arrow(float x,float y,int direction) {
        const auto a=static_cast<float>(direction);
        target_->DrawLine({x-2.0f*a,y-4},{x+2.0f*a,y},brush_.Get(),1.4f,resources_.roundStroke.Get());
        target_->DrawLine({x+2.0f*a,y},{x-2.0f*a,y+4},brush_.Get(),1.4f,resources_.roundStroke.Get());
    }
    void paintRow(const Pane& pane,std::size_t index,float width) {
        const auto& row=pane.visibleRow(index);
        const auto& item=pane.items[index];
        const auto top=dip(row.rect.top,pane.dpi),bottom=dip(row.rect.bottom,pane.dpi);
        const auto middle=(top+bottom)*0.5f;
        if (item.kind==Kind::SectionGap) return;
        if (item.kind==Kind::Separator) {
            if (width>2*textInset) {
                const auto line=(row.rect.top+row.rect.bottom)/2;
                color(colors_.border);
                target_->FillRectangle({textInset,dip(line,pane.dpi),width-textInset,dip(line+1,pane.dpi)},brush_.Get());
            }
            return;
        }
        if (item.kind==Kind::Header) {
            color(colors_.muted);
            if (row.label && width>textInset) target_->DrawTextLayout(
                {textInset,middle-row.labelMetrics.height*0.5f},row.label.Get(),brush_.Get(),D2D1_DRAW_TEXT_OPTIONS_CLIP);
            return;
        }
        if (index==pane.active && width>2*padding && bottom-top>2) {
            color(colors_.highlight);
            target_->FillRoundedRectangle({{padding,top+1,width-padding,bottom-1},7,7},brush_.Get());
        }
        const auto enabled=pane.enabled(index);
        color(enabled?colors_.text:colors_.muted);
        if (row.label && width>pane.labelInset) target_->DrawTextLayout(
            {pane.labelInset,middle-row.labelMetrics.height*0.5f},row.label.Get(),brush_.Get(),D2D1_DRAW_TEXT_OPTIONS_CLIP);
        if (const auto icon=resources_.icon(item.icon);icon && width>=13+iconExtent) {
            D2D1_MATRIX_3X2_F initial{};
            target_->GetTransform(&initial);
            const auto scale=iconExtent/24;
            target_->SetTransform(D2D1::Matrix3x2F::Scale(scale,scale)*
                D2D1::Matrix3x2F::Translation(13,middle-iconExtent*0.5f)*initial);
            target_->DrawGeometry(icon,brush_.Get(),1.5f,resources_.roundStroke.Get());
            target_->SetTransform(initial);
        }
        const auto right=width-textInset;
        const auto keyRight=right-(pane.hasIndicator?16:0);
        if (row.key && keyRight-row.keyMetrics.widthIncludingTrailingWhitespace>=pane.labelInset+7) {
            const auto x=keyRight-row.keyMetrics.widthIncludingTrailingWhitespace;
            color(colors_.keycap);
            target_->FillRoundedRectangle({{x-6,middle-10,keyRight+6,middle+10},5,5},brush_.Get());
            color(enabled?colors_.text:colors_.muted);
            target_->DrawTextLayout({x,middle-row.keyMetrics.height*0.5f},row.key.Get(),brush_.Get());
        }
        if (item.kind==Kind::Submenu && right>2) {
            color(enabled?colors_.text:colors_.muted);
            arrow(right,middle,1);
        }
    }
    void scrollArrow(const Pane& pane,RECT rect,bool enabled,int direction) {
        if (IsRectEmpty(&rect) || !enabled) return;
        const auto x=dip((rect.left+rect.right)/2,pane.dpi),y=dip((rect.top+rect.bottom)/2,pane.dpi);
        const auto d=static_cast<float>(direction);
        color(colors_.muted);
        target_->DrawLine({x-4,y-2*d},{x,y+2*d},brush_.Get(),1.4f,resources_.roundStroke.Get());
        target_->DrawLine({x,y+2*d},{x+4,y-2*d},brush_.Get(),1.4f,resources_.roundStroke.Get());
    }
    bool paint(Pane& pane,std::size_t dirtyRow=noRow) {
        auto& backing=pane.backing;
        const auto dirty=dirtyRow!=noRow;
        if (dirty && !pane.shows(dirtyRow)) return true;
        const auto area=dirty?pane.visibleRow(dirtyRow).rect:RECT{0,0,backing.size.cx,backing.size.cy};
        if (FAILED(target_->BindDC(backing.dc,&area))) return false;
        target_->SetDpi(static_cast<float>(pane.dpi),static_cast<float>(pane.dpi));
        target_->BeginDraw();
        target_->SetTransform(D2D1::Matrix3x2F::Translation(-dip(area.left,pane.dpi),-dip(area.top,pane.dpi)));
        target_->Clear(D2D1::ColorF(0.0f,0.0f,0.0f,0.0f));
        const auto width=dip(backing.size.cx,pane.dpi),height=dip(backing.size.cy,pane.dpi);
        const auto edge=dip(1,pane.dpi)*0.5f;
        const D2D1_ROUNDED_RECT panel{{edge,edge,width-edge,height-edge},corner,corner};
        color(colors_.panel);
        target_->FillRoundedRectangle(panel,brush_.Get());
        color(colors_.border);
        target_->DrawRoundedRectangle(panel,brush_.Get(),2*edge);
        if (dirty) paintRow(pane,dirtyRow,width);
        else {
            for (auto i=pane.first;i<pane.last;++i) paintRow(pane,i,width);
            scrollArrow(pane,pane.scrollUp,pane.first!=0,-1);
            scrollArrow(pane,pane.scrollDown,pane.last<pane.items.size(),1);
        }
        if (FAILED(target_->EndDraw())) return false;
        POINT source{},destination{pane.bounds.left,pane.bounds.top};
        const BLENDFUNCTION blend{AC_SRC_OVER,0,255,AC_SRC_ALPHA};
        UPDATELAYEREDWINDOWINFO info{};
        info.cbSize=sizeof(info);
        info.pptDst=dirty?nullptr:&destination;
        info.psize=&backing.size;
        info.hdcSrc=backing.dc;
        info.pptSrc=&source;
        info.pblend=&blend;
        info.dwFlags=ULW_ALPHA|(dirty?ULW_EX_NORESIZE:0);
        info.prcDirty=dirty?&area:nullptr;
        if (!UpdateLayeredWindowIndirect(pane.window,&info)) return false;
        if (options_.metrics) {
            if (dirty) ++options_.metrics->dirtyPaints;
            else ++options_.metrics->fullPaints;
        }
        return true;
    }

    std::size_t tier(const Pane& pane) const {
        const auto found=std::ranges::find_if(panes_,[&](const auto& pointer){return pointer.get()==&pane;});
        return found!=panes_.end()?static_cast<std::size_t>(found-panes_.begin()):noRow;
    }
    std::size_t tierAt(POINT point) const {
        for (auto i=panes_.size();i>0;--i)
            if (PtInRect(&panes_[i-1]->bounds,point)) return i-1;
        return noRow;
    }
    bool setRow(std::size_t level,std::size_t row,bool pointer=false) {
        auto& pane=*panes_[level];
        const auto change=detail::rowUpdate(pane.active,row);
        const auto arm=[&] {
            if (pointer && !hover_ && row!=noRow && pane.items[row].kind==Kind::Submenu && panes_.size()==level+1 &&
                SetTimer(panes_.front()->window,hoverTimer,detail::submenuHoverDelayMs,nullptr)!=0)
                hover_=Hover{level,row,GetTickCount64()+detail::submenuHoverDelayMs};
        };
        if (!change.changed) {
            if (pointer && options_.metrics) ++options_.metrics->sameRowMoves;
            arm();
            return true;
        }
        stopHover();
        closeAfter(level+1);
        pane.active=row;
        if (row!=noRow && !pane.shows(row)) {
            revealRow(pane,row);
            if (!positions(pane,pane.backing.size) || !paint(pane)) { finish(); return false; }
        } else {
            if ((change.previous!=noRow && !paint(pane,change.previous)) ||
                (row!=noRow && !paint(pane,row))) { finish(); return false; }
        }
        arm();
        return true;
    }
    void move(POINT point) {
        if (outsideRightPress_) return;
        const auto level=tierAt(point);
        if (level==noRow) { stopHover(); return; }
        const auto& pane=*panes_[level];
        const auto row=pane.at(point);
        if (row!=noRow || panes_.size()==level+1) setRow(level,row,true);
    }
    void scroll(std::size_t level,int direction,bool page=false) {
        auto& pane=*panes_[level];
        if (!pane.viewport.scrollable || (direction<0 && !pane.first) ||
            (direction>0 && pane.last>=pane.items.size())) return;
        stopHover();
        closeAfter(level+1);
        pressed_.reset();
        const auto step=page?std::max<std::size_t>(1,pane.last-pane.first):1;
        if (direction<0) pane.first-=std::min(pane.first,step);
        else pane.first+=step;
        pane.active=noRow;
        if (!positions(pane,pane.backing.size)) { finish(); return; }
        if (page) {
            for (auto row=pane.first;row<pane.last;++row) if (pane.enabled(row)) {
                pane.active=row;
                break;
            }
        }
        if (!paint(pane)) finish();
    }
    void down(POINT point,bool right,bool control) {
        pressed_.reset();
        outsideRightPress_.reset();
        const auto level=tierAt(point);
        if (level==noRow) {
            if (right && options_.retarget) {
                stopHover();
                outsideRightPress_=control;
            } else finish();
            return;
        }
        const auto& pane=*panes_[level];
        const POINT local{point.x-pane.bounds.left,point.y-pane.bounds.top};
        if (PtInRect(&pane.scrollUp,local)) { scroll(level,-1); return; }
        if (PtInRect(&pane.scrollDown,local)) { scroll(level,1); return; }
        const auto row=pane.at(point);
        if (row!=noRow && setRow(level,row)) pressed_=Press{level,row,right};
    }
    void up(POINT point,bool right) {
        if (outsideRightPress_) {
            if (right) {
                if (tierAt(point)==noRow) *options_.retarget={point,*outsideRightPress_,true};
                finish();
            }
            return;
        }
        if (pressed_ && pressed_->right!=right) return;
        const auto previous=std::exchange(pressed_,std::nullopt);
        if (!previous) return;
        const auto [level,row,ignored]=*previous;
        if (tierAt(point)==level && panes_[level]->at(point)==row) choose(level,row,false);
    }
    void wheel(POINT point,int delta) {
        const auto level=tierAt(point);
        if (level==noRow) return;
        wheelRemainder_+=delta;
        while (std::abs(wheelRemainder_)>=WHEEL_DELTA) {
            const auto direction=wheelRemainder_>0?-1:1;
            scroll(level,direction);
            wheelRemainder_+=direction*WHEEL_DELTA;
        }
    }
    void choose(std::size_t level,std::size_t row,bool keyboard) {
        auto& pane=*panes_[level];
        if (!pane.shows(row) || !pane.enabled(row)) return;
        const auto& item=pane.items[row];
        if (item.kind==Kind::Command) { finish(item.command); return; }
        stopHover();
        closeAfter(level+1);
        auto anchor=pane.visibleRow(row).rect;
        OffsetRect(&anchor,pane.bounds.left,pane.bounds.top);
        if (openPane(item.children,{anchor.right,anchor.top},anchor) && keyboard)
            navigate(level+1,1,true);
    }
    void navigate(std::size_t level,int direction,bool end=false) {
        const auto& pane=*panes_[level];
        const auto count=pane.items.size();
        if (!count) return;
        auto current=pane.active;
        if (end || current==noRow) {
            const auto first=end?0:pane.first,last=end?count:pane.last;
            current=direction>0?(first?first-1:count-1):(last<count?last:0);
        }
        for (std::size_t i=0;i<count;++i) {
            current=direction>0?(current+1)%count:(current+count-1)%count;
            if (pane.enabled(current)) { setRow(level,current); return; }
        }
    }
    bool key(WPARAM key) {
        if (panes_.empty()) return false;
        const auto level=panes_.size()-1;
        const auto active=panes_[level]->active;
        switch (key) {
        case VK_ESCAPE: case VK_MENU: case VK_F10: finish(); return true;
        case VK_UP: navigate(level,-1); return true;
        case VK_DOWN: navigate(level,1); return true;
        case VK_HOME: navigate(level,1,true); return true;
        case VK_END: navigate(level,-1,true); return true;
        case VK_PRIOR: scroll(level,-1,true); return true;
        case VK_NEXT: scroll(level,1,true); return true;
        case VK_LEFT:
            if (level) { stopHover(); closeAfter(level); }
            return true;
        case VK_RIGHT:
            if (active!=noRow && panes_[level]->items[active].kind==Kind::Submenu) choose(level,active,true);
            return true;
        case VK_RETURN: case VK_SPACE:
            if (active!=noRow) choose(level,active,true);
            else navigate(level,1);
            return true;
        default: return false;
        }
    }
    void dpiChanged(Pane& pane,UINT dpi,RECT suggested) {
        const auto level=tier(pane);
        if (!shown_ || level==noRow || reflow_ || closing_ || !dpi) return;
        reflow_=true;
        stopHover();
        closeAfter(level+1);
        const auto monitor=MonitorFromRect(&suggested,MONITOR_DEFAULTTONEAREST);
        if (!layout(pane,monitor,dpi) || !paint(pane)) finish();
        reflow_=false;
    }
    static LRESULT CALLBACK windowProc(HWND window,UINT message,WPARAM wp,LPARAM lp) noexcept {
        if (message==WM_NCCREATE) {
            auto pane=static_cast<Pane*>(reinterpret_cast<const CREATESTRUCTW*>(lp)->lpCreateParams);
            SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(pane));
            return TRUE;
        }
        auto pane=reinterpret_cast<Pane*>(GetWindowLongPtrW(window,GWLP_USERDATA));
        if (!pane) return DefWindowProcW(window,message,wp,lp);
        auto& self=pane->owner;
        const bool root=!self.panes_.empty() && self.panes_.front().get()==pane;
        const auto screenPoint=[&] {
            POINT point{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
            ClientToScreen(window,&point);
            return point;
        };
        try {
            switch (message) {
            case WM_NCDESTROY:
                pane->window=nullptr;
                SetWindowLongPtrW(window,GWLP_USERDATA,0);
                break;
            case WM_MOUSEACTIVATE: return root?MA_ACTIVATE:MA_NOACTIVATE;
            case WM_SETCURSOR:
                SetCursor(LoadCursorW(nullptr,IDC_ARROW));
                return TRUE;
            case WM_MOUSEMOVE: if (self.shown_ && !self.done_) self.move(screenPoint()); return 0;
            case WM_LBUTTONDOWN: case WM_RBUTTONDOWN:
                if (self.shown_ && !self.done_) self.down(screenPoint(),message==WM_RBUTTONDOWN,(wp&MK_CONTROL)!=0);
                return 0;
            case WM_LBUTTONUP: case WM_RBUTTONUP:
                if (self.shown_ && !self.done_) self.up(screenPoint(),message==WM_RBUTTONUP);
                return 0;
            case WM_MBUTTONDOWN: case WM_XBUTTONDOWN:
                self.pressed_.reset();
                self.outsideRightPress_.reset();
                if (self.shown_ && self.tierAt(screenPoint())==noRow) self.finish();
                return TRUE;
            case WM_MOUSEWHEEL:
                if (self.shown_ && !self.done_) self.wheel({GET_X_LPARAM(lp),GET_Y_LPARAM(lp)},GET_WHEEL_DELTA_WPARAM(wp));
                return 0;
            case WM_KEYDOWN: case WM_SYSKEYDOWN: if (!self.done_ && self.key(wp)) return 0; break;
            case WM_TIMER:
                if (root && wp==hoverTimer && self.hover_) {
                    const auto [level,row,deadline]=*self.hover_;
                    if (GetTickCount64()<deadline) return 0;
                    self.stopHover();
                    POINT cursor{};
                    if (!self.done_ && level<self.panes_.size() && self.panes_[level]->active==row &&
                        GetCursorPos(&cursor) && self.tierAt(cursor)==level && self.panes_[level]->at(cursor)==row)
                        self.choose(level,row,false);
                    return 0;
                }
                break;
            case WM_DPICHANGED:
                self.dpiChanged(*pane,HIWORD(wp),*reinterpret_cast<const RECT*>(lp));
                return 0;
            case WM_ACTIVATE:
                if (root && self.shown_ && !self.closing_ && LOWORD(wp)==WA_INACTIVE &&
                    !self.owns(reinterpret_cast<HWND>(lp))) {
                    self.lostForeground_=reinterpret_cast<HWND>(lp)!=self.owner_;
                    self.finish();
                }
                break;
            case WM_ACTIVATEAPP:
                if (root && self.shown_ && !self.closing_ && !wp) {
                    self.lostForeground_=true;
                    self.finish();
                }
                break;
            case WM_KILLFOCUS:
                if (root && self.shown_ && !self.closing_ && !self.owns(reinterpret_cast<HWND>(wp))) self.finish();
                break;
            case WM_CAPTURECHANGED:
                if (root && self.shown_ && !self.closing_ && !self.owns(reinterpret_cast<HWND>(lp))) self.finish();
                break;
            case WM_CLOSE: case WM_CANCELMODE:
                if (!self.closing_) self.finish();
                return 0;
            case WM_DESTROY:
                if (root && !self.closing_) self.finish();
                break;
            default: break;
            }
        } catch (...) { self.finish(); }
        return DefWindowProcW(window,message,wp,lp);
    }
};

struct LegacyMenu {
    HMENU handle{CreatePopupMenu()};
    ~LegacyMenu() { if (handle) DestroyMenu(handle); }
};

std::wstring legacyTitle(const Item& item) {
    std::wstring title;
    title.reserve(item.label.size()+item.shortcut.size()+1);
    for (const auto character:item.label) {
        if (character==L'&') title.push_back(L'&');
        title.push_back(character);
    }
    if (item.kind!=Kind::Header && !item.shortcut.empty()) title.append(L"\t").append(item.shortcut);
    return title;
}

bool populateLegacy(HMENU menu,std::span<const Item> rows) {
    for (const auto& item:rows) {
        if (item.kind==Kind::Separator) {
            if (!AppendMenuW(menu,MF_SEPARATOR,0,nullptr)) return false;
            continue;
        }
        if (item.kind==Kind::Header || item.kind==Kind::SectionGap) {
            const auto title=item.kind==Kind::Header?legacyTitle(item):std::wstring(L" ");
            if (!AppendMenuW(menu,MF_STRING|MF_GRAYED,0,title.c_str())) return false;
            continue;
        }
        const auto title=legacyTitle(item);
        const auto flags=MF_STRING|(item.enabled?MF_ENABLED:MF_GRAYED);
        if (item.kind==Kind::Submenu) {
            LegacyMenu child;
            if (!child.handle || !populateLegacy(child.handle,item.children) ||
                !AppendMenuW(menu,flags|MF_POPUP,reinterpret_cast<UINT_PTR>(child.handle),title.c_str())) return false;
            child.handle=nullptr;
        } else if (!AppendMenuW(menu,flags,item.command,title.c_str())) return false;
    }
    return true;
}

struct LegacyVisibility {
    explicit LegacyVisibility(Metrics* metrics):previous(active) {
        if (!metrics) return;
        active=metrics;
        hook=SetWinEventHook(EVENT_OBJECT_SHOW,EVENT_OBJECT_SHOW,nullptr,observe,GetCurrentProcessId(),
            GetCurrentThreadId(),WINEVENT_OUTOFCONTEXT);
    }
    ~LegacyVisibility() {
        if (hook) UnhookWinEvent(hook);
        active=previous;
    }
    HWINEVENTHOOK hook{};
    Metrics* previous;
    static inline thread_local Metrics* active{};

    static void CALLBACK observe(HWINEVENTHOOK,DWORD,HWND window,LONG object,LONG child,DWORD,DWORD) noexcept {
        if (!active || active->firstVisibleQpc || !window || object!=OBJID_WINDOW || child) return;
        wchar_t className[16]{};
        if (GetClassNameW(window,className,static_cast<int>(std::size(className))) &&
            lstrcmpW(className,L"#32768")==0) active->firstVisibleQpc=qpc();
    }
};

UINT legacy(HWND owner,POINT point,std::span<const Item> rows,Options options) noexcept {
    try {
        LegacyMenu menu;
        if (!menu.handle || !populateLegacy(menu.handle,rows)) return 0;
        if (options.metrics) options.metrics->usedLegacy=true;
        const auto focus=IsWindowVisible(options.restoreFocus)?options.restoreFocus:GetFocus();
        if (!focus || GetForegroundWindow()!=GetAncestor(focus,GA_ROOT)) SetForegroundWindow(owner);
        LegacyVisibility visibility(options.metrics);
        const auto result=trackNativePopup(menu.handle,TPM_RETURNCMD|TPM_NONOTIFY|TPM_RIGHTBUTTON,
            owner,point,options.retarget,options.shortcuts);
        if (result && options.metrics) options.metrics->selectedQpc=qpc();
        const auto foreground=GetForegroundWindow();
        if (IsWindow(focus) && (foreground==owner || foreground==GetAncestor(focus,GA_ROOT))) {
            const auto root=GetAncestor(focus,GA_ROOT);
            if (foreground!=root) SetForegroundWindow(root);
            if (GetForegroundWindow()==root) SetFocus(focus);
        }
        PostMessageW(owner,WM_NULL,0,0);
        return result;
    } catch (...) { return 0; }
}

bool preferLegacy() {
    HIGHCONTRASTW contrast{sizeof(contrast)};
    BOOL reader{};
    return (SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof(contrast),&contrast,0) &&
        (contrast.dwFlags&HCF_HIGHCONTRASTON)) ||
        (SystemParametersInfoW(SPI_GETSCREENREADER,0,&reader,0) && reader);
}
}

UINT track(HWND owner,POINT physicalPoint,std::span<const Item> rows,Options options) {
    if (options.retarget) *options.retarget={};
    auto* metrics=options.metrics;
    if (metrics) {
        const auto observe=metrics->beforeShow;
        const auto context=metrics->context;
        *metrics={};
        metrics->beforeShow=observe;
        metrics->context=context;
        metrics->enteredQpc=qpc();
    }
    struct CloseReceipt {
        Metrics* metrics;
        ~CloseReceipt() { if (metrics) metrics->closedQpc=qpc(); }
    } receipt{metrics};
    if (rows.empty() || !IsWindow(owner)) return 0;
    // The modal popup can acquire capture before the next WM_SETCURSOR.
    SetCursor(LoadCursorW(nullptr,IDC_ARROW));
    if (options.legacyOnly || preferLegacy()) return legacy(owner,physicalPoint,rows,options);
    struct DpiContext {
        DPI_AWARENESS_CONTEXT previous=SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        ~DpiContext() { if (previous) SetThreadDpiAwarenessContext(previous); }
    } dpi;
    if (!dpi.previous) return legacy(owner,physicalPoint,rows,options);
    thread_local PaintResources resources;
    {
        Session session(owner,options,resources);
        try { if (session.run(physicalPoint,rows)) return session.command(); }
        catch (...) { if (session.shown()) return 0; }
    }
    return legacy(owner,physicalPoint,rows,options);
}
}
