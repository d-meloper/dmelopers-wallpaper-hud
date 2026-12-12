#pragma once
#include "animation_presets.hpp"
#include "native/editor_window_utils.hpp"
#include "native/domains/editor/component_clipboard_actions.hpp"
#include <commctrl.h>
#include <cerrno>
#include <cstdlib>
#include <cwctype>
#include <functional>
#include <iomanip>
#include <limits>
#include <sstream>

namespace hud {
// This modeless view owns drafts only. Scene identity, transactions and saving
// stay with the caller; animation runtime never reads this window's state.
class AnimationEditorDialog {
public:
    using Apply=std::function<std::wstring(AnimationTrigger,const AnimationClip&)>;
    using Advanced=std::function<void()>;
    AnimationEditorDialog()=default;
    ~AnimationEditorDialog() { close(); }
    AnimationEditorDialog(const AnimationEditorDialog&)=delete;
    AnimationEditorDialog& operator=(const AnimationEditorDialog&)=delete;
    bool isOpen() const { return window_ && IsWindow(window_); }
    void setClipboardActions(ComponentClipboardActions actions) {clipboard_=std::move(actions);refreshClipboard();layout();}
    void close() { if (isOpen()) DestroyWindow(window_); }
    bool routeMessage(const MSG& message) {
        if (!isOpen() || (message.hwnd!=window_ && !IsChild(window_,message.hwnd))) return false;
        if (message.message==WM_IME_STARTCOMPOSITION) composing_=true;
        if (message.message==WM_IME_ENDCOMPOSITION) {composing_=false;scheduleApply();}
        if (composing_ && message.message==WM_KEYDOWN) return false;
        if (message.message==WM_KEYDOWN && message.wParam==VK_ESCAPE) {close();return true;}
        if (message.message==WM_KEYDOWN && message.wParam==VK_RETURN &&
            (message.hwnd==from_ || message.hwnd==to_ || message.hwnd==fromY_ || message.hwnd==toY_ ||
             message.hwnd==delay_ || message.hwnd==duration_)) {apply();return true;}
        return IsDialogMessageW(window_,const_cast<MSG*>(&message))!=FALSE;
    }
    void show(HWND owner,const std::wstring& title,const AnimationComponent& animation,Apply apply,Advanced advanced) {
        if (!owner || !IsWindow(owner)) return;
        if (isOpen()) close();
        animation_=animation;apply_=std::move(apply);advanced_=std::move(advanced);
        owner_=owner;trigger_=AnimationTrigger::Show;selected_=0;drafts_.clear();
        WNDCLASSEXW kind{sizeof(kind)};kind.lpfnWndProc=procedure;kind.hInstance=GetModuleHandleW(nullptr);
        kind.hCursor=LoadCursorW(nullptr,IDC_ARROW);kind.hbrBackground=reinterpret_cast<HBRUSH>(COLOR_WINDOW+1);
        kind.lpszClassName=className;
        if (!RegisterClassExW(&kind) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return;
        dpi_=GetDpiForWindow(owner);
        RECT bounds{0,0,px(760),px(610)};constexpr DWORD style=WS_OVERLAPPEDWINDOW|WS_CLIPCHILDREN;
        AdjustWindowRectExForDpi(&bounds,style,FALSE,WS_EX_CONTROLPARENT,dpi_);
        const auto [x,y,width,height]=editorWindowPlacement(owner,bounds,px(24));
        const auto window=CreateWindowExW(WS_EX_CONTROLPARENT,className,title.c_str(),style,x,y,width,height,
            owner,nullptr,GetModuleHandleW(nullptr),this);
        if (window) {ShowWindow(window,SW_SHOWNORMAL);SetForegroundWindow(window);SetFocus(situations_);}
    }
    void update(const AnimationComponent& animation) {
        for (auto& [trigger,draft]:drafts_)
            if (draft==effectiveClip(animation_,trigger)) draft=effectiveClip(animation,trigger);
        animation_=animation;
        // Preserve text/IME and unfinished local edits during unrelated scene refreshes.
        const auto focus=GetFocus();
        if (isOpen() && !submitting_ && !hasTextDraft() && focus!=window_ && !IsChild(window_,focus)) populate(false);
    }
private:
    static constexpr wchar_t className[]=L"WallpaperHUDAnimationEditor";
    static constexpr UINT autoApplyMessage=WM_APP+92;
    enum : int {SituationId=6301,PresetId,PresetApplyId,ClipEnabledId,PivotId,RepeatId,EffectsId,
        KindId,AddId,RemoveId,EffectEnabledId,FromId,ToId,FromYId,ToYId,EaseId,DelayId,DurationId,
        ApplyId,CloseId,AdvancedId,ResetId,CopyId,PasteId};
    HWND copyButton_{},pasteButton_{};
    ComponentClipboardActions clipboard_;
    HWND owner_{},window_{},situations_{},presets_{},presetApply_{},clipEnabled_{},pivot_{},repeat_{},effects_{},
        kinds_{},add_{},remove_{},effectEnabled_{},from_{},to_{},fromY_{},toY_{},ease_{},delay_{},duration_{},
        applyButton_{},closeButton_{},advancedButton_{},resetButton_{},hint_{};
    HWND situationLabel_{},presetLabel_{},pivotLabel_{},repeatLabel_{},kindLabel_{},fromLabel_{},toLabel_{},
        fromYLabel_{},toYLabel_{},easeLabel_{},delayLabel_{},durationLabel_{};
    HFONT font_{};UINT dpi_{96};
    AnimationComponent animation_;
    std::map<AnimationTrigger,AnimationClip> drafts_;
    AnimationTrigger trigger_{AnimationTrigger::Show};std::size_t selected_{};
    std::vector<const AnimationPreset*> choices_;
    Apply apply_;Advanced advanced_;
    bool updating_{},submitting_{},textDraft_{},composing_{},autoApplyPosted_{};
    int px(int dip) const { return MulDiv(dip,static_cast<int>(dpi_),96); }
    static bool readNumber(HWND control,double& value) {
        return readEditedNumber(editorWindowText(control),value);
    }
    static AnimationClip effectiveClip(const AnimationComponent& animation,AnimationTrigger trigger) {
        if (const auto* clip=animation.clip(trigger)) return *clip;
        AnimationClip clip;
        if (trigger==AnimationTrigger::Show) {
            clip.effects={{AnimationEffectKind::Scale,true,animation.showStartScale,1,0,0,animation.show},
                {AnimationEffectKind::Opacity,true,0,1,0,0,animation.show}};
        } else if (trigger==AnimationTrigger::Release) {
            clip.effects={{AnimationEffectKind::Scale,true,1,animation.releaseEndScale,0,0,animation.release},
                {AnimationEffectKind::Opacity,true,1,0,0,0,animation.release}};
        } else clip.enabled=false;
        return clip;
    }
    AnimationClip& draft() {
        return drafts_.try_emplace(trigger_,effectiveClip(animation_,trigger_)).first->second;
    }
    bool hasTextDraft() const { return textDraft_; }
    void hint(const wchar_t* text) { if (hint_) SetWindowTextW(hint_,text); }
    HWND child(const wchar_t* type,const wchar_t* label,DWORD style,int id=0,DWORD extended=0) {
        const auto control=CreateWindowExW(extended,type,label,WS_CHILD|WS_VISIBLE|style,0,0,1,1,window_,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),GetModuleHandleW(nullptr),nullptr);
        if (control) SendMessageW(control,WM_SETFONT,reinterpret_cast<WPARAM>(font_?font_:GetStockObject(DEFAULT_GUI_FONT)),TRUE);
        return control;
    }
    HWND combo(int id) {return child(L"COMBOBOX",L"",WS_TABSTOP|CBS_DROPDOWNLIST|WS_VSCROLL,id);}
    HWND label(const wchar_t* text) {return child(L"STATIC",text,SS_LEFT|SS_NOPREFIX);}
    HWND edit(int id) {
        const auto result=child(L"EDIT",L"",WS_TABSTOP|ES_AUTOHSCROLL,id,WS_EX_CLIENTEDGE);
        if (result) {
            SendMessageW(result,EM_SETLIMITTEXT,96,0);
            setDecimalInput(result);
        }
        return result;
    }
    void setFont() {
        const auto next=CreateFontW(-MulDiv(10,static_cast<int>(dpi_),72),0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,
            DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,DEFAULT_QUALITY,DEFAULT_PITCH,L"Segoe UI");
        if (!next) return;
        for (auto control=GetWindow(window_,GW_CHILD);control;control=GetWindow(control,GW_HWNDNEXT))
            SendMessageW(control,WM_SETFONT,reinterpret_cast<WPARAM>(next),TRUE);
        if (font_) DeleteObject(font_);font_=next;
    }
    void createControls() {
        situationLabel_=label(L"상황");situations_=combo(SituationId);
        for (unsigned i=0;i<static_cast<unsigned>(AnimationTrigger::Count);++i)
            SendMessageW(situations_,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(animationTriggerName(static_cast<AnimationTrigger>(i))));
        SendMessageW(situations_,CB_SETCURSEL,0,0);
        presetLabel_=label(L"프리셋");presets_=combo(PresetId);
        presetApply_=child(L"BUTTON",L"불러오기",WS_TABSTOP|BS_PUSHBUTTON,PresetApplyId);
        clipEnabled_=child(L"BUTTON",L"이 상황의 효과 사용",WS_TABSTOP|BS_AUTOCHECKBOX,ClipEnabledId);
        pivotLabel_=label(L"확대·회전 기준점");pivot_=combo(PivotId);
        for (const auto* text:{L"왼쪽 위",L"위",L"오른쪽 위",L"왼쪽",L"중앙",L"오른쪽",L"왼쪽 아래",L"아래",L"오른쪽 아래"})
            SendMessageW(pivot_,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(text));
        repeatLabel_=label(L"반복 방식");repeat_=combo(RepeatId);
        SendMessageW(repeat_,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"처음부터 반복"));
        SendMessageW(repeat_,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"왕복 반복"));
        effects_=child(L"LISTBOX",L"",WS_TABSTOP|WS_BORDER|WS_VSCROLL|LBS_NOTIFY|LBS_NOINTEGRALHEIGHT,EffectsId);
        kindLabel_=label(L"효과 추가");kinds_=combo(KindId);
        for (unsigned i=0;i<4;++i) SendMessageW(kinds_,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(animationEffectName(static_cast<AnimationEffectKind>(i))));
        SendMessageW(kinds_,CB_SETCURSEL,0,0);
        add_=child(L"BUTTON",L"추가",WS_TABSTOP|BS_PUSHBUTTON,AddId);
        remove_=child(L"BUTTON",L"선택 효과 제거",WS_TABSTOP|BS_PUSHBUTTON,RemoveId);
        effectEnabled_=child(L"BUTTON",L"선택 효과 사용",WS_TABSTOP|BS_AUTOCHECKBOX,EffectEnabledId);
        fromLabel_=label(L"시작값");from_=edit(FromId);toLabel_=label(L"종료값");to_=edit(ToId);
        fromYLabel_=label(L"시작 Y (DIP)");fromY_=edit(FromYId);toYLabel_=label(L"종료 Y (DIP)");toY_=edit(ToYId);
        easeLabel_=label(L"곡선");ease_=combo(EaseId);
        for (const auto* text:{L"즉시",L"Linear",L"Ease In",L"Ease Out",L"Ease In Out",L"Smoothstep",L"Ease In Back",L"Ease Out Back"})
            SendMessageW(ease_,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(text));
        delayLabel_=label(L"대기 (ms)");delay_=edit(DelayId);durationLabel_=label(L"지속 (ms)");duration_=edit(DurationId);
        hint_=label(L"");applyButton_=child(L"BUTTON",L"적용",WS_TABSTOP|BS_DEFPUSHBUTTON,ApplyId);
        ShowWindow(applyButton_,SW_HIDE);
        closeButton_=child(L"BUTTON",L"닫기",WS_TABSTOP|BS_PUSHBUTTON,CloseId);
        advancedButton_=child(L"BUTTON",L"값 보간·슬롯 전환…",WS_TABSTOP|BS_PUSHBUTTON,AdvancedId);
        resetButton_=child(L"BUTTON",L"입력 복원",WS_TABSTOP|BS_PUSHBUTTON,ResetId);
        copyButton_=child(L"BUTTON",L"속성 복사",WS_TABSTOP|BS_PUSHBUTTON,CopyId);
        pasteButton_=child(L"BUTTON",L"속성 붙여넣기",WS_TABSTOP|BS_PUSHBUTTON,PasteId);
        refreshClipboard();
        setFont();populate(true);layout();
    }
    void populate(bool rebuildPresets) {
        if (!window_) return;
        updating_=true;
        auto& clip=draft();
        SendMessageW(clipEnabled_,BM_SETCHECK,clip.enabled?BST_CHECKED:BST_UNCHECKED,0);
        SendMessageW(pivot_,CB_SETCURSEL,clip.pivotY*3+clip.pivotX,0);
        SendMessageW(repeat_,CB_SETCURSEL,static_cast<WPARAM>(clip.repeat),0);
        EnableWindow(repeat_,trigger_==AnimationTrigger::Idle);
        if (rebuildPresets) {
            SendMessageW(presets_,CB_RESETCONTENT,0,0);choices_.clear();
            SendMessageW(presets_,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"효과 없음"));
            choices_.push_back(nullptr);
            for (const auto& preset:animationPresets()) if (preset.trigger==trigger_) {
                const std::wstring name(preset.name);SendMessageW(presets_,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(name.c_str()));
                choices_.push_back(&preset);
            }
            SendMessageW(presets_,CB_SETCURSEL,0,0);
        }
        SendMessageW(effects_,LB_RESETCONTENT,0,0);
        for (const auto& effect:clip.effects) {
            const auto text=std::wstring(effect.enabled?L"● ":L"○ ")+animationEffectName(effect.kind);
            SendMessageW(effects_,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(text.c_str()));
        }
        if (!clip.effects.empty()) {
            selected_=std::min(selected_,clip.effects.size()-1);SendMessageW(effects_,LB_SETCURSEL,selected_,0);
        }
        updating_=false;textDraft_=false;writeEffect();
        hint(trigger_==AnimationTrigger::HoverLeave || trigger_==AnimationTrigger::PointerUp?
            L"설정이 없으면 진입/Down 설정으로 기본 상태에 복귀합니다. 변경값은 바로 적용됩니다.":
            L"프리셋과 유효한 입력값은 변경하면 바로 적용됩니다.");
    }
    void writeEffect() {
        updating_=true;
        const auto& clip=draft();const bool valid=selected_<clip.effects.size();
        for (auto control:{from_,to_,ease_,delay_,duration_,effectEnabled_,remove_}) EnableWindow(control,valid);
        const AnimationEffect fallback{};const auto& effect=valid?clip.effects[selected_]:fallback;
        const bool move=valid && effect.kind==AnimationEffectKind::Move;
        for (auto control:{fromY_,toY_,fromYLabel_,toYLabel_}) ShowWindow(control,move?SW_SHOWNA:SW_HIDE);
        SetWindowTextW(fromLabel_,move?L"시작 X (DIP)":valid && effect.kind==AnimationEffectKind::Rotate?L"시작 각도 (°)":
            valid && effect.kind==AnimationEffectKind::Opacity?L"시작 투명도 (0~1)":L"시작 배율 (1=100%)");
        SetWindowTextW(toLabel_,move?L"종료 X (DIP)":valid && effect.kind==AnimationEffectKind::Rotate?L"종료 각도 (°)":
            valid && effect.kind==AnimationEffectKind::Opacity?L"종료 투명도 (0~1)":L"종료 배율 (1=100%)");
        SetWindowTextW(from_,valid?editableNumber(effect.from).c_str():L"");SetWindowTextW(to_,valid?editableNumber(effect.to).c_str():L"");
        SetWindowTextW(fromY_,editableNumber(effect.fromY).c_str());SetWindowTextW(toY_,editableNumber(effect.toY).c_str());
        SetWindowTextW(delay_,valid?editableNumber(effect.transition.delayMs).c_str():L"");
        SetWindowTextW(duration_,valid?editableNumber(effect.transition.durationMs).c_str():L"");
        SendMessageW(ease_,CB_SETCURSEL,static_cast<WPARAM>(effect.transition.ease),0);
        SendMessageW(effectEnabled_,BM_SETCHECK,valid && effect.enabled?BST_CHECKED:BST_UNCHECKED,0);
        updating_=false;
    }
    bool flush() {
        auto candidate=draft();
        candidate.enabled=SendMessageW(clipEnabled_,BM_GETCHECK,0,0)==BST_CHECKED;
        const auto pivot=SendMessageW(pivot_,CB_GETCURSEL,0,0);
        const auto repeat=SendMessageW(repeat_,CB_GETCURSEL,0,0);
        if (pivot<0 || pivot>8 || repeat<0 || repeat>1) return false;
        candidate.pivotX=static_cast<unsigned>(pivot)%3;candidate.pivotY=static_cast<unsigned>(pivot)/3;
        candidate.repeat=static_cast<AnimationRepeat>(repeat);
        if (selected_<candidate.effects.size()) {
            auto& effect=candidate.effects[selected_];
            effect.enabled=SendMessageW(effectEnabled_,BM_GETCHECK,0,0)==BST_CHECKED;
            const auto curve=SendMessageW(ease_,CB_GETCURSEL,0,0);
            if (curve<0 || curve>7 || !readNumber(from_,effect.from) || !readNumber(to_,effect.to) ||
                !readNumber(delay_,effect.transition.delayMs) || !readNumber(duration_,effect.transition.durationMs) ||
                (effect.kind==AnimationEffectKind::Move && (!readNumber(fromY_,effect.fromY) || !readNumber(toY_,effect.toY)))) {
                hint(L"숫자와 곡선을 확인하세요. 아직 장면에 적용하지 않았습니다.");return false;
            }
            effect.transition.ease=static_cast<Ease>(curve);
        }
        if (!candidate.valid()) {hint(L"배율은 0 이상, 투명도는 0~1, 시간은 0 이상인 유한한 숫자여야 합니다.");return false;}
        draft()=std::move(candidate);textDraft_=false;return true;
    }
    void scheduleApply() {
        if (!window_ || updating_ || submitting_ || composing_ || autoApplyPosted_) return;
        autoApplyPosted_=PostMessageW(window_,autoApplyMessage,0,0)!=FALSE;
    }
    bool apply(bool force=false) {
        autoApplyPosted_=false;
        const bool edited=textDraft_;
        if (submitting_ || composing_ || !apply_ || !flush()) return false;
        const auto trigger=trigger_;const auto value=draft();const auto window=window_;const auto callback=apply_;
        if (!force && !edited && value==effectiveClip(animation_,trigger)) return true;
        if (const auto* saved=animation_.clip(trigger);saved && *saved==value) return true;
        submitting_=true;std::wstring error;
        try {error=callback(trigger,value);} catch (...) {error=L"애니메이션 설정을 적용하지 못했습니다.";}
        submitting_=false;
        if (!window_ || window_!=window) return false;
        if (error.empty()) {animation_.clips.insert_or_assign(trigger,value);hint(L"적용됨 · 저장 상태는 상단에서 확인하세요.");}
        else hint(error.c_str());
        return error.empty();
    }
    void loadPreset() {
        const auto choice=SendMessageW(presets_,CB_GETCURSEL,0,0);
        if (choice<0 || static_cast<std::size_t>(choice)>=choices_.size()) return;
        const auto* preset=choices_[static_cast<std::size_t>(choice)];
        draft()=preset?preset->clip:animationDisabledClip();selected_=0;populate(false);apply(true);
    }
    void addEffect() {
        if (!flush()) return;
        const auto kind=SendMessageW(kinds_,CB_GETCURSEL,0,0);if (kind<0 || kind>3) return;
        auto& clip=draft();
        const auto type=static_cast<AnimationEffectKind>(kind);
        const auto existing=std::find_if(clip.effects.begin(),clip.effects.end(),[&](const auto& effect){return effect.kind==type;});
        if (existing!=clip.effects.end()) {selected_=static_cast<std::size_t>(existing-clip.effects.begin());populate(false);return;}
        AnimationEffect effect;effect.kind=type;effect.transition={Ease::Out,0,180};
        if (type==AnimationEffectKind::Move || type==AnimationEffectKind::Rotate) effect.from=effect.to=0;
        if (type==AnimationEffectKind::Scale) effect.to=trigger_==AnimationTrigger::PointerDown?.94:1.1;
        if (type==AnimationEffectKind::Opacity && trigger_==AnimationTrigger::Show) effect.from=0;
        if (type==AnimationEffectKind::Opacity && trigger_==AnimationTrigger::Release) effect.to=0;
        clip.effects.push_back(effect);clip.enabled=true;selected_=clip.effects.size()-1;populate(false);apply(true);
    }
    void refreshClipboard() {
        if (!copyButton_ || !pasteButton_) return;
        ShowWindow(copyButton_,clipboard_.copy?SW_SHOWNA:SW_HIDE);
        ShowWindow(pasteButton_,clipboard_.paste?SW_SHOWNA:SW_HIDE);
        SetWindowTextW(copyButton_,clipboard_.copyLabel.c_str());SetWindowTextW(pasteButton_,clipboard_.pasteLabel.c_str());
        EnableWindow(pasteButton_,clipboard_.paste && clipboard_.canPaste && clipboard_.canPaste());
    }
    void invokeClipboard(bool paste) {
        if (submitting_ || composing_) return;
        if (!paste && !apply()) return;
        const auto callback=paste?clipboard_.paste:clipboard_.copy;if (!callback) return;
        const auto window=window_;submitting_=true;std::wstring error;
        try {error=callback();} catch (...) {error=L"컴포넌트 속성을 처리하지 못했습니다.";}
        submitting_=false;if (!window_ || window_!=window) return;
        if (paste && error.empty()) {drafts_.clear();textDraft_=false;populate(true);}
        refreshClipboard();hint(error.empty()?(paste?L"컴포넌트 속성 붙여넣음 · 저장 상태는 상단에서 확인하세요.":L"컴포넌트 속성 복사됨"):error.c_str());
    }
    void layout() {
        if (!window_) return;RECT client{};GetClientRect(window_,&client);
        const int width=client.right,height=client.bottom,margin=px(16),gap=px(12),left=px(210);
        const auto place=[&](HWND control,int x,int y,int w,int h){MoveWindow(control,x,y,std::max(1,w),std::max(1,h),TRUE);};
        place(situationLabel_,margin,px(18),px(45),px(22));place(situations_,px(68),px(14),px(170),px(260));
        place(presetLabel_,px(258),px(18),px(55),px(22));place(presets_,px(315),px(14),width-px(435),px(260));
        place(presetApply_,width-margin-px(88),px(14),px(88),px(28));
        place(clipEnabled_,margin,px(54),px(220),px(25));
        place(pivotLabel_,margin,px(91),px(145),px(22));place(pivot_,px(160),px(86),px(145),px(260));
        place(repeatLabel_,px(330),px(91),px(80),px(22));place(repeat_,px(414),px(86),width-px(430),px(200));
        const int contentTop=px(130),bottom=height-margin-px(110);
        place(effects_,margin,contentTop,left-margin-gap,std::max(px(100),bottom-contentTop-px(93)));
        place(kindLabel_,margin,bottom-px(86),px(100),px(22));place(kinds_,margin,bottom-px(61),px(112),px(200));
        place(add_,px(138),bottom-px(61),px(56),px(27));place(remove_,margin,bottom-px(27),left-margin-gap,px(27));
        const int colWidth=std::max(px(150),(width-left-margin-gap)/2),right=left+colWidth+gap;
        place(effectEnabled_,left,contentTop,width-left-margin,px(26));
        place(fromLabel_,left,contentTop+px(42),colWidth,px(22));place(toLabel_,right,contentTop+px(42),colWidth,px(22));
        place(from_,left,contentTop+px(68),colWidth,px(27));place(to_,right,contentTop+px(68),colWidth,px(27));
        place(fromYLabel_,left,contentTop+px(107),colWidth,px(22));place(toYLabel_,right,contentTop+px(107),colWidth,px(22));
        place(fromY_,left,contentTop+px(133),colWidth,px(27));place(toY_,right,contentTop+px(133),colWidth,px(27));
        place(easeLabel_,left,contentTop+px(173),colWidth,px(22));place(ease_,left,contentTop+px(199),width-left-margin,px(220));
        place(delayLabel_,left,contentTop+px(240),colWidth,px(22));place(durationLabel_,right,contentTop+px(240),colWidth,px(22));
        place(delay_,left,contentTop+px(266),colWidth,px(27));place(duration_,right,contentTop+px(266),colWidth,px(27));
        place(hint_,margin,height-margin-px(92),width-margin*2,px(42));
        place(advancedButton_,margin,height-margin-px(32),px(175),px(32));
        place(resetButton_,px(203),height-margin-px(32),px(130),px(32));
        place(copyButton_,width-margin-px(380),height-margin-px(32),px(120),px(32));
        place(pasteButton_,width-margin-px(250),height-margin-px(32),px(150),px(32));
        place(applyButton_,width-margin-px(188),height-margin-px(32),px(88),px(32));
        place(closeButton_,width-margin-px(88),height-margin-px(32),px(88),px(32));
    }
    static LRESULT CALLBACK procedure(HWND window,UINT message,WPARAM wp,LPARAM lp) {
        auto* self=reinterpret_cast<AnimationEditorDialog*>(GetWindowLongPtrW(window,GWLP_USERDATA));
        if (message==WM_NCCREATE) {self=static_cast<AnimationEditorDialog*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
            SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));self->window_=window;}
        if (!self) return DefWindowProcW(window,message,wp,lp);
        switch (message) {
        case WM_CREATE:self->dpi_=GetDpiForWindow(window);self->createControls();return 0;
        case WM_SIZE:self->layout();return 0;
        case WM_ACTIVATE:self->refreshClipboard();return 0;
        case autoApplyMessage:
            if (self->autoApplyPosted_) self->apply();
            return 0;
        case WM_DPICHANGED: {self->dpi_=HIWORD(wp);const auto* bounds=reinterpret_cast<RECT*>(lp);
            SetWindowPos(window,nullptr,bounds->left,bounds->top,bounds->right-bounds->left,bounds->bottom-bounds->top,SWP_NOZORDER|SWP_NOACTIVATE);
            self->setFont();self->layout();return 0;}
        case WM_GETMINMAXINFO:reinterpret_cast<MINMAXINFO*>(lp)->ptMinTrackSize={self->px(760),self->px(650)};return 0;
        case WM_COMMAND: {
            if (LOWORD(wp)==CopyId) {self->invokeClipboard(false);return 0;}
            if (LOWORD(wp)==PasteId) {self->invokeClipboard(true);return 0;}
            const auto id=LOWORD(wp),event=HIWORD(wp);
            if (self->updating_) return 0;
            if (event==EN_CHANGE) {self->textDraft_=true;self->scheduleApply();return 0;}
            if (event==EN_KILLFOCUS) {self->apply();return 0;}
            if (id==SituationId && event==CBN_SELCHANGE) {
                const auto selected=SendMessageW(self->situations_,CB_GETCURSEL,0,0);
                if (!self->apply()) {SendMessageW(self->situations_,CB_SETCURSEL,static_cast<WPARAM>(self->trigger_),0);return 0;}
                if (selected>=0 && selected<static_cast<LRESULT>(AnimationTrigger::Count)) {
                    self->trigger_=static_cast<AnimationTrigger>(selected);self->selected_=0;self->populate(true);
                }return 0;
            }
            if (id==EffectsId && event==LBN_SELCHANGE) {
                const auto selected=SendMessageW(self->effects_,LB_GETCURSEL,0,0);
                if (!self->apply()) {SendMessageW(self->effects_,LB_SETCURSEL,self->selected_,0);return 0;}
                if (selected>=0) {self->selected_=static_cast<std::size_t>(selected);self->writeEffect();}return 0;
            }
            if (event==BN_CLICKED) switch (id) {
            case PresetApplyId:self->loadPreset();return 0;
            case AddId:self->addEffect();return 0;
            case RemoveId:if (self->selected_<self->draft().effects.size()) {
                self->draft().effects.erase(self->draft().effects.begin()+self->selected_);self->populate(false);self->apply(true);
                }return 0;
            case ApplyId:self->apply();return 0;
            case CloseId:self->apply();self->close();return 0;
            case AdvancedId:if (self->advanced_ && self->apply()) {const auto callback=self->advanced_;callback();}return 0;
            case ResetId:self->drafts_[self->trigger_]=effectiveClip(self->animation_,self->trigger_);self->populate(false);return 0;
            case ClipEnabledId:case EffectEnabledId:self->textDraft_=true;self->scheduleApply();return 0;
            }
            if (id==PresetId && event==CBN_SELCHANGE) {self->loadPreset();return 0;}
            if (event==CBN_SELCHANGE && (id==PivotId || id==RepeatId || id==EaseId)) {
                self->textDraft_=true;self->scheduleApply();
            }
            return 0;
        }
        case WM_CLOSE:self->apply();self->close();return 0;
        case WM_NCDESTROY:
            self->window_=nullptr;self->owner_=nullptr;
            if (self->font_) {DeleteObject(self->font_);self->font_=nullptr;}
            self->apply_={};self->advanced_={};self->drafts_.clear();self->choices_.clear();
            self->copyButton_=self->pasteButton_=nullptr;self->clipboard_={};
            self->textDraft_=self->composing_=self->autoApplyPosted_=false;
            SetWindowLongPtrW(window,GWLP_USERDATA,0);break;
        }
        return DefWindowProcW(window,message,wp,lp);
    }
};
}
