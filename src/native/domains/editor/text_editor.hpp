#pragma once
#include "native/domains/scene/text_component.hpp"
#include "native/field_edit.hpp"
#include <windows.h>
#include <cstdint>
#include <functional>
#include <memory>

namespace hud {
struct TextEditResult {
    HRESULT code{E_FAIL};
    std::optional<TextComponent> value;
    std::wstring message;
};
// A modeless view of one pinned native object. The handler owns validation,
// resource import and persistence; each invocation identifies one field and its
// preview, completion or cancellation intent.
class TextEditor {
public:
    using CommitHandler=std::function<TextEditResult(const TextPatch&,FieldEditIntent)>;
    TextEditor();
    ~TextEditor();
    TextEditor(const TextEditor&)=delete;
    TextEditor& operator=(const TextEditor&)=delete;
    void open(HWND owner,const FieldTarget& target,const TextComponent& value,CommitHandler commit);
    // UI thread only. Absence invalidates the target without flushing old drafts.
    void refresh(std::optional<TextComponent> value,const std::wstring& saveStatus={});
    void setBoundAxes(bool width,bool height);
    void setPreviewing(bool value);
    bool routeMessage(const MSG& message);
    void close();
    HWND window() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
