#pragma once

#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <vector>

namespace hud::canvas_menu {
enum class Kind { Command, Separator, Submenu, Header, SectionGap };
enum class Icon {
    None, Add, Copy, Paste, Duplicate, Remove, Order, Forward, Front, Backward, Back,
    Group, Ungroup, Lock, Unlock, Settings, Edit, ExitEdit, Expand, Collapse,
    Image, Slot, Run, ObjectGroup, Convert, EjectItem, ObjectLibrary, ObjectEditor, OpenDetailScene, Cut, InboxIn,
    Asset, Count
};

struct Item {
    Kind kind{Kind::Command};
    std::wstring label,shortcut;
    Icon icon{Icon::None};
    UINT command{};
    bool enabled{true};
    std::vector<Item> children;
};

struct Metrics {
    std::uint64_t enteredQpc{},firstSubmitQpc{},firstVisibleQpc{},selectedQpc{},closedQpc{};
    std::size_t fullPaints{},dirtyPaints{},sameRowMoves{},liveBackingBytes{},peakBackingBytes{},livePanes{},peakPanes{};
    bool usedLegacy{};
    void (*beforeShow)(HWND window,void* context) noexcept{};
    void* context{};
};

struct Retarget {
    POINT point{};
    bool control{},requested{};
};

struct ShortcutResult {
    enum class Action { Pass, Consume, Close };
    Action action{};
    UINT command{};
};
using ShortcutHandler=ShortcutResult (*)(const MSG&) noexcept;

struct Options {
    bool dark{},legacyOnly{};
    HWND restoreFocus{};
    Metrics* metrics{};
    Retarget* retarget{};
    ShortcutHandler shortcuts{};
};

UINT track(HWND owner,POINT physicalPoint,std::span<const Item> rows,Options options={});

namespace detail {
inline constexpr auto noRow=std::numeric_limits<std::size_t>::max();
inline constexpr UINT submenuHoverDelayMs=150;
struct RowUpdate { std::size_t previous{},next{}; bool changed{}; };
constexpr RowUpdate rowUpdate(std::size_t previous,std::size_t next) noexcept {
    return {previous,next,previous!=next};
}
struct Viewport {
    LONG height{},inset{},arrowHeight{},contentHeight{};
    bool scrollable{};
};
struct RowRange { std::size_t first{},last{}; };
bool rowEnabled(const Item& row) noexcept;
LONG rowPixels(Kind kind,UINT dpi) noexcept;
Viewport viewport(std::span<const Item> rows,LONG workHeight,UINT dpi) noexcept;
RowRange visibleRows(std::span<const Item> rows,std::size_t first,LONG contentHeight,UINT dpi) noexcept;
RECT placePopup(RECT work,SIZE size,POINT point,const RECT* parentRow=nullptr) noexcept;
}
}
