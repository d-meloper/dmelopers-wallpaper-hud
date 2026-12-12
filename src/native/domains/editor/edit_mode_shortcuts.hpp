#pragma once

#include "core/object_sorting.hpp"
#include "edit_mode_prefab.hpp"
#include "native/hud_context_menu.hpp"
#include <array>

namespace hud::edit_mode {
enum class ShortcutModifiers { None, Control, ControlAlt };

struct Shortcut {
    WPARAM key;
    ShortcutModifiers modifiers;
    MenuAction action;
    const wchar_t* label;
    std::optional<ObjectReorderOperation> order{};
};

inline constexpr std::array shortcuts{
    Shortcut{'C',ShortcutModifiers::Control,MenuAction::Copy,L"Ctrl+C"},
    Shortcut{'X',ShortcutModifiers::Control,MenuAction::Cut,L"Ctrl+X"},
    Shortcut{'V',ShortcutModifiers::Control,MenuAction::Paste,L"Ctrl+V"},
    Shortcut{'D',ShortcutModifiers::Control,MenuAction::Duplicate,L"Ctrl+D"},
    Shortcut{VK_DELETE,ShortcutModifiers::None,MenuAction::Remove,L"Delete"},
    Shortcut{VK_OEM_6,ShortcutModifiers::ControlAlt,MenuAction::Order,L"Ctrl+Alt+]",ObjectReorderOperation::Front},
    Shortcut{VK_OEM_6,ShortcutModifiers::Control,MenuAction::Order,L"Ctrl+]",ObjectReorderOperation::Forward},
    Shortcut{VK_OEM_4,ShortcutModifiers::Control,MenuAction::Order,L"Ctrl+[",ObjectReorderOperation::Backward},
    Shortcut{VK_OEM_4,ShortcutModifiers::ControlAlt,MenuAction::Order,L"Ctrl+Alt+[",ObjectReorderOperation::Back},
    Shortcut{'E',ShortcutModifiers::Control,MenuAction::DragEnabled,L"Ctrl+E"},
    Shortcut{'G',ShortcutModifiers::Control,MenuAction::GroupEdit,L"Ctrl+G"}
};

struct ShortcutKeys { bool control{},alt{},shift{}; };
enum class HistoryDirection { Undo, Redo };

constexpr bool shortcutKeyDown(const MSG& message) noexcept {
    return message.message==WM_KEYDOWN || message.message==WM_SYSKEYDOWN;
}

constexpr bool repeatedShortcutKey(const MSG& message) noexcept {
    return (message.lParam&(LPARAM(1)<<30))!=0;
}

constexpr std::optional<HistoryDirection> historyShortcut(const MSG& message,ShortcutKeys keys) noexcept {
    if (message.message!=WM_KEYDOWN || message.wParam!='Z' || !keys.control || keys.alt) return {};
    return keys.shift?HistoryDirection::Redo:HistoryDirection::Undo;
}

constexpr const Shortcut* findShortcut(const MSG& message,ShortcutKeys keys) noexcept {
    if (!shortcutKeyDown(message) || keys.shift || (keys.alt && !keys.control)) return nullptr;
    const auto modifiers=!keys.control?ShortcutModifiers::None:
        keys.alt?ShortcutModifiers::ControlAlt:ShortcutModifiers::Control;
    for (const auto& shortcut:shortcuts)
        if (shortcut.key==message.wParam && shortcut.modifiers==modifiers) return &shortcut;
    return nullptr;
}

// Menu rows have IDs below this range. These commands use the menu's invocation
// context, including when an unavailable shortcut closes the menu without an edit.
inline constexpr UINT popupShortcutBase=UINT16_MAX;

constexpr const Shortcut* popupShortcutBinding(UINT command) noexcept {
    if (command<popupShortcutBase || command-popupShortcutBase>=shortcuts.size()) return nullptr;
    return &shortcuts[command-popupShortcutBase];
}

constexpr canvas_menu::ShortcutResult popupShortcut(const MSG& message,ShortcutKeys keys) noexcept {
    using Action=canvas_menu::ShortcutResult::Action;
    if (message.wParam==VK_MENU) {
        // An Alt tap still dismisses the menu. Hold it open while Alt is
        // pressed so Ctrl+Alt ordering shortcuts can use either modifier order.
        if (shortcutKeyDown(message)) return {Action::Consume};
        if (message.message==WM_KEYUP || message.message==WM_SYSKEYUP)
            return {keys.control?Action::Consume:Action::Close};
    }
    const auto* shortcut=findShortcut(message,keys);
    if (!shortcut) return {};
    if (repeatedShortcutKey(message)) return {Action::Consume};
    return {Action::Close,popupShortcutBase+static_cast<UINT>(shortcut-shortcuts.data())};
}
}
