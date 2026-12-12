#pragma once
#include <functional>
#include <string>

namespace hud {
// Views expose actions only; the project editor owns the typed snapshot.
struct ComponentClipboardActions {
    std::function<std::wstring()> copy,paste;
    std::function<bool()> canPaste;
    std::wstring copyLabel{L"속성 복사"},pasteLabel{L"속성 붙여넣기"};
};
}
