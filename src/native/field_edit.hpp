#pragma once
#include <windows.h>
#include <commctrl.h>
#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace hud {
enum class FieldEditIntent { Commit, Preview, CancelPreview };
// generation is the revision at draft creation. epoch changes when a scene is
// replaced/restored, not when an independent property is committed.
struct FieldTarget {
    std::string sceneId;
    std::uint64_t generation{},epoch{},objectId{};
    std::uint64_t operation{}; // Transient async receipt identity, never persisted.
    bool preview{}; // A temporary effect is never a durable save receipt.
    bool sameOwner(const FieldTarget& other) const {
        return sceneId==other.sceneId && epoch==other.epoch && objectId==other.objectId;
    }
};
struct FieldCommitResult {
    HRESULT code{S_OK};
    std::wstring message;
    std::optional<std::wstring> confirmed;
};
// Draft and optional continuous-effect adapter. Preview never changes the
// confirmed input or submits storage; completion remains a separate callback.
class NativeFieldEditor {
public:
    using Commit=std::function<FieldCommitResult(const FieldTarget&,const std::wstring&)>;
    using Feedback=std::function<void(HWND,const std::wstring&)>;
    using CancelPreview=std::function<void(const FieldTarget&)>;
    ~NativeFieldEditor() { clear(); }
    void bind(HWND window,Commit commit,Feedback feedback={},Commit preview={},CancelPreview cancelPreview={}) {
        if (fields_.contains(window)) cancelEffect(window);
        auto& field=fields_[window]; field.commit=std::move(commit); field.feedback=std::move(feedback);
        field.preview=std::move(preview); field.cancelPreview=std::move(cancelPreview);
        field.previewOwner=++nextPreviewOwner_;
        SetWindowSubclass(window,procedure,subclassId,reinterpret_cast<DWORD_PTR>(this));
    }
    void refresh(HWND window,FieldTarget target,const std::wstring& value) {
        const auto found=fields_.find(window); if (found==fields_.end()) { SetWindowTextW(window,value.c_str()); return; }
        auto& field=found->second;
        const bool changed=!field.initialized || !field.target.sameOwner(target);
        if (changed && field.previewed) cancelEffect(window);
        const bool confirmedChanged=field.confirmed!=value;
        if (!field.previewed || changed) {
            if (confirmedChanged && !field.committing) field.hasSubmitted=false;
            field.confirmed=value;
        }
        if (changed) {
            const bool finishingComposition=field.composing;
            KillTimer(window,wheelTimer); field.target=std::move(target); field.initialized=true;
            field.wheelPending=false;
            field.composing=finishingComposition; field.resetAfterComposition=finishingComposition;
            field.blurAfterComposition=field.suppressEnter=field.gesture=false;
            field.error.clear(); field.submitted.clear(); field.hasSubmitted=false;
            field.failedSubmission=false;
            if (!finishingComposition) write(window,value);
        } else if (!field.committing && !field.composing && GetFocus()!=window && !SendMessageW(window,EM_GETMODIFY,0,0) && field.error.empty()) {
            field.target=std::move(target);
            // Status-only patches refresh many fields; avoid a text read and modify reset when the confirmed value is unchanged.
            if (confirmedChanged) write(window,value);
        }
    }
    bool contains(HWND window) const { return fields_.contains(window); }
    bool invalid(HWND window) const {
        const auto found=fields_.find(window); return found!=fields_.end() && !found->second.error.empty();
    }
    void cancel(HWND window) {
        const auto found=fields_.find(window); if (found==fields_.end()) return;
        auto& field=found->second; KillTimer(window,wheelTimer);
        cancelEffect(window);
        field.wheelPending=false;
        field.blurAfterComposition=field.gesture=false; field.error.clear(); field.hasSubmitted=false;
        field.failedSubmission=false;
        write(window,field.confirmed); if (field.feedback) field.feedback(window,L"");
        InvalidateRect(window,nullptr,TRUE);
    }
    bool commit(HWND window) { return commitImpl(window,true); }
    void preview(HWND window) {
        const auto found=fields_.find(window); if (found==fields_.end() || syncing_) return;
        auto& field=found->second;
        if (!field.preview || !field.initialized || field.composing || field.resetAfterComposition || field.committing || !IsWindowEnabled(window)) return;
        const auto candidate=read(window);
        if ((candidate==field.confirmed && !field.previewed) || (field.previewInput && *field.previewInput==candidate)) return;
        field.previewInput=candidate;
        auto target=field.target; target.operation=field.previewOwner;
        const auto handler=field.preview;
        field.committing=true;
        FieldCommitResult result;
        try { result=handler(target,candidate); } catch (...) { result.code=E_FAIL; }
        const auto live=fields_.find(window); if (live==fields_.end()) return;
        live->second.committing=false;
        if (result.code==E_ABORT) live->second.previewInput.reset();
        if (live->second.target.sameOwner(target) && result.code==S_OK) live->second.previewed=true;
        // Incomplete/invalid intermediate numbers retain the last valid effect;
        // the normal completion callback owns the visible validation error.
    }
private:
    void cancelEffect(HWND window) {
        const auto found=fields_.find(window); if (found==fields_.end()) return;
        auto& field=found->second; field.previewInput.reset();
        if (!field.previewed) return;
        field.previewed=false;
        const auto callback=field.cancelPreview; auto target=field.target;
        target.operation=field.previewOwner;
        if (callback) try { callback(target); } catch (...) {}
    }
    bool commitImpl(HWND window,bool explicitInput) {
        const auto found=fields_.find(window); if (found==fields_.end()) return false;
        auto& field=found->second;
        if (!field.initialized || field.composing || field.resetAfterComposition || field.gesture || field.committing || !IsWindowEnabled(window)) return true;
        const auto candidate=read(window);
        if (field.hasSubmitted && candidate==field.submitted && field.failedSubmission && !explicitInput) return true;
        if (!field.previewed && (candidate==field.confirmed || (field.hasSubmitted && candidate==field.submitted && !field.failedSubmission))) {
            field.error.clear(); SendMessageW(window,EM_SETMODIFY,FALSE,0);
            if (field.feedback) field.feedback(window,L""); return true;
        }
        const auto target=field.target;
        field.committing=true;
        const auto confirmedBefore=field.confirmed;
        const auto handler=field.commit;
        FieldCommitResult result;
        try { result=handler?handler(target,candidate):FieldCommitResult{E_NOTIMPL,L"편집 경로가 없습니다."}; }
        catch (...) { result={E_FAIL,L"입력값을 적용하지 못했습니다."}; }
        const auto live=fields_.find(window); if (live==fields_.end()) return true;
        auto& completed=live->second; completed.committing=false;
        // A synchronous callback can replace the scene or destroy the editor.
        if (!completed.target.sameOwner(target)) return true;
        completed.submitted=candidate; completed.hasSubmitted=true; completed.failedSubmission=FAILED(result.code);
        completed.error=FAILED(result.code)?result.message:std::wstring{};
        if (SUCCEEDED(result.code)) {
            completed.previewed=false; completed.previewInput.reset();
            if (result.confirmed) completed.confirmed=*result.confirmed;
            else if (completed.confirmed==confirmedBefore) completed.confirmed=candidate;
            write(window,completed.confirmed); // callback refreshes the canonical value
        }
        if (completed.feedback) completed.feedback(window,completed.error);
        InvalidateRect(window,nullptr,TRUE); return true;
    }
public:
    // Slider/spinner hosts feed continuous input into their control only and
    // call these at pointer/key boundaries. Wheel completion is 150 ms quiet.
    void beginGesture(HWND window) {
        if (const auto it=fields_.find(window);it!=fields_.end()) {
            KillTimer(window,wheelTimer); it->second.wheelPending=false; it->second.gesture=true;
        }
    }
    void finishGesture(HWND window) {
        if (const auto it=fields_.find(window);it!=fields_.end()) {
            KillTimer(window,wheelTimer); it->second.wheelPending=false; it->second.gesture=false; commitImpl(window,false);
        }
    }
    void wheel(HWND window) {
        if (const auto it=fields_.find(window);it!=fields_.end()) {
            beginGesture(window); it->second.wheelPending=true; it->second.wheelDeadline=GetTickCount64()+150;
            SetTimer(window,wheelTimer,150,nullptr);
        }
    }
    bool routeMessage(const MSG& message) {
        const auto it=fields_.find(message.hwnd);
        if (it==fields_.end() || message.message!=WM_KEYDOWN) return false;
        auto& field=it->second;
        if (message.wParam==VK_ESCAPE && !field.composing) { cancel(message.hwnd); return true; }
        if (message.wParam!=VK_RETURN) return false;
        if (field.composing || field.suppressEnter) {
            TranslateMessage(&message); DispatchMessageW(&message); return true;
        }
        if ((GetWindowLongPtrW(message.hwnd,GWL_STYLE)&ES_MULTILINE) && GetKeyState(VK_SHIFT)<0) return false;
        if (message.lParam&(LPARAM(1)<<30)) return true;
        commit(message.hwnd); return true;
    }
    void clear() {
        std::vector<std::pair<CancelPreview,FieldTarget>> cancellations;
        for (auto& [window,field]:fields_) if (field.previewed && field.cancelPreview) {
            auto target=field.target; target.operation=field.previewOwner;
            field.previewed=false; cancellations.emplace_back(field.cancelPreview,std::move(target));
        }
        for (const auto& [window,_]:fields_) if (IsWindow(window)) {
            KillTimer(window,wheelTimer); RemoveWindowSubclass(window,procedure,subclassId);
        }
        fields_.clear();
        for (const auto& [callback,target]:cancellations) try { callback(target); } catch (...) {}
    }
private:
    static constexpr UINT_PTR subclassId=0x484644, wheelTimer=0x484657;
    static constexpr UINT compositionBlur=WM_APP+117;
    struct Field {
        FieldTarget target;
        std::wstring confirmed,submitted,error;
        Commit commit; Feedback feedback;
        Commit preview; CancelPreview cancelPreview;
        bool previewed{};
        std::optional<std::wstring> previewInput;
        bool initialized{},composing{},blurAfterComposition{},suppressEnter{},committing{},gesture{},hasSubmitted{},resetAfterComposition{};
        bool wheelPending{};
        bool failedSubmission{};
        std::uint64_t wheelDeadline{};
        std::uint64_t previewOwner{};
    };
    std::map<HWND,Field> fields_;
    unsigned syncing_{};
    inline static std::atomic<std::uint64_t> nextPreviewOwner_{};
    static std::wstring read(HWND window) {
        const auto length=GetWindowTextLengthW(window); std::wstring result(static_cast<std::size_t>(length)+1,L'\0');
        result.resize(GetWindowTextW(window,result.data(),length+1)); return result;
    }
    void write(HWND window,const std::wstring& value) {
        struct Sync { unsigned& depth; Sync(unsigned& value):depth(value){++depth;} ~Sync(){--depth;} } sync{syncing_};
        if (read(window)!=value) SetWindowTextW(window,value.c_str());
        SendMessageW(window,EM_SETMODIFY,FALSE,0);
    }
    static LRESULT CALLBACK procedure(HWND window,UINT message,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR data) {
        auto& editor=*reinterpret_cast<NativeFieldEditor*>(data);
        const auto it=editor.fields_.find(window); if (it==editor.fields_.end()) return DefSubclassProc(window,message,wp,lp);
        auto& field=it->second;
        if (message==WM_IME_STARTCOMPOSITION) field.composing=true;
        else if (message==WM_IME_ENDCOMPOSITION) {
            field.composing=false; field.suppressEnter=GetKeyState(VK_RETURN)<0;
            if (field.blurAfterComposition || field.resetAfterComposition) PostMessageW(window,compositionBlur,0,0);
        } else if (message==WM_KEYUP && wp==VK_RETURN) field.suppressEnter=false;
        else if (message==WM_KILLFOCUS) {
            if (field.composing) field.blurAfterComposition=true;
            else editor.commitImpl(window,false);
        } else if (message==compositionBlur) {
            if (!field.composing && field.resetAfterComposition) {
                field.resetAfterComposition=field.blurAfterComposition=false; editor.cancel(window);
            } else if (!field.composing && field.blurAfterComposition) { field.blurAfterComposition=false; editor.commitImpl(window,false); }
            return 0;
        } else if (message==WM_KEYDOWN && (wp==VK_RETURN || wp==VK_ESCAPE)) {
            if (!field.composing && !field.suppressEnter) {
                if (wp==VK_ESCAPE) { editor.cancel(window); return 0; }
                if (!(GetWindowLongPtrW(window,GWL_STYLE)&ES_MULTILINE) || GetKeyState(VK_SHIFT)>=0) {
                    if (!(lp&(LPARAM(1)<<30))) editor.commit(window); return 0;
                }
            }
        } else if (message==WM_GETDLGCODE && lp) {
            const auto* key=reinterpret_cast<const MSG*>(lp);
            if (key->message==WM_KEYDOWN && (key->wParam==VK_RETURN || key->wParam==VK_ESCAPE)) return DLGC_WANTALLKEYS;
        } else if (message==WM_TIMER && wp==wheelTimer) {
            if (!field.wheelPending) return 0;
            const auto now=GetTickCount64();
            if (now<field.wheelDeadline) SetTimer(window,wheelTimer,static_cast<UINT>(field.wheelDeadline-now),nullptr);
            else editor.finishGesture(window);
            return 0;
        } else if (message==WM_NCDESTROY) {
            const auto callback=field.cancelPreview; auto target=field.target; const bool active=field.previewed;
            target.operation=field.previewOwner;
            KillTimer(window,wheelTimer); RemoveWindowSubclass(window,procedure,id); editor.fields_.erase(it);
            if (active && callback) try { callback(target); } catch (...) {}
        }
        const auto result=DefSubclassProc(window,message,wp,lp);
        if (message==WM_CHAR || message==WM_PASTE || message==WM_CUT || message==WM_CLEAR || message==WM_UNDO ||
            message==WM_SETTEXT || message==EM_REPLACESEL || message==WM_IME_ENDCOMPOSITION) editor.preview(window);
        return result;
    }
};
}
