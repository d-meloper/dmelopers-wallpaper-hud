#include "text_editor.hpp"
#include "native/editor_window_utils.hpp"
#include "native/domains/rendering/text_runtime.hpp"
#include "native/number.hpp"
#include <commctrl.h>
#include <commdlg.h>
#include <windowsx.h>
#include <array>
#include <cerrno>
#include <cstdlib>
#include <cwchar>
#include <cwctype>
#include <filesystem>
#include <set>
#include <string_view>
#include <utility>
#include <vector>

namespace hud {
namespace {
constexpr wchar_t className[]=L"WallpaperHUD.TextEditor";
constexpr int tabId=5002,closeId=5001,fontFileId=4001,fontFaceId=4002,systemFontId=4003;
constexpr wchar_t helpText[]=L"각 값은 Enter 또는 포커스 해제 시 반영됩니다. Shift+Enter: 줄바꿈 · Esc: 현재 입력 복원";
bool adjustmentKey(WPARAM key) {
    return key==VK_LEFT || key==VK_RIGHT || key==VK_UP || key==VK_DOWN ||
        key==VK_HOME || key==VK_END || key==VK_PRIOR || key==VK_NEXT;
}
}

struct TextEditor::Impl {
    enum class Kind { Number,Color,Text,Font,Choice,Check,Slider };
    struct Field {
        Impl* owner{};
        TextProperty property{};
        Kind kind{};
        int page{},index{},y{},height{42};
        std::wstring label;
        HWND caption{},control{},slider{},button{},binding{};
        bool pointer{};
        std::wstring error;
        double multiplier{1};
        int rangeMin{},rangeMax{100},sliderPosition{};
        std::set<WPARAM> heldKeys;
    };
    HWND window{},body{},tabs{},hint{},closeButton{},faceLabel{},facesControl{},systemLabel{},systemControl{};
    HFONT font{};
    UINT dpi{96};
    int page{},scroll{},maxScroll{},updating{};
    bool closing{},submitting{};
    std::uint64_t epoch{};
    FieldTarget target;
    NativeFieldEditor edits;
    TextComponent accepted;
    bool previewing{};
    CommitHandler commit;
    std::vector<Field> fields;
    std::vector<TextFontFace> faces;
    std::wstring saveStatus;

    int px(int value) const { return MulDiv(value,static_cast<int>(dpi),96); }
    Field* find(HWND control) {
        if(!control) return nullptr;
        for(auto& field:fields) if(field.control==control || field.slider==control || field.button==control ||
            (field.kind==Kind::Font && IsChild(field.control,control))) return &field;
        return control==facesControl || control==systemControl?fontField():nullptr;
    }
    Field* fontField() {
        for(auto& field:fields) if(field.property==TextProperty::Font) return &field;
        return nullptr;
    }
    void message(const std::wstring& value) {
        if(hint) SetWindowTextW(hint,value.empty()?helpText:value.c_str());
    }
    HWND child(const wchar_t* type,const wchar_t* text,DWORD style,int id,HWND parent) {
        const auto result=CreateWindowExW(std::wstring_view(type)==L"EDIT"?WS_EX_CLIENTEDGE:0,type,text,
            WS_CHILD|WS_VISIBLE|style,0,0,1,1,parent,reinterpret_cast<HMENU>(INT_PTR(id)),GetModuleHandleW(nullptr),nullptr);
        if(result) SendMessageW(result,WM_SETFONT,font?reinterpret_cast<WPARAM>(font):
            reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)),TRUE);
        return result;
    }
    void setFont() {
        const auto next=CreateFontW(-MulDiv(10,static_cast<int>(dpi),72),0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,
            DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,DEFAULT_QUALITY,DEFAULT_PITCH,L"Segoe UI");
        if(!next) return;
        for(auto control:{tabs,hint,closeButton,faceLabel,facesControl,systemLabel,systemControl})
            if(control) SendMessageW(control,WM_SETFONT,reinterpret_cast<WPARAM>(next),TRUE);
        for(auto& field:fields) for(auto control:{field.caption,field.control,field.slider,field.button})
            if(control) SendMessageW(control,WM_SETFONT,reinterpret_cast<WPARAM>(next),TRUE);
        if(font) DeleteObject(font); font=next;
    }
    void add(TextProperty property,Kind kind,int section,const wchar_t* label,
             std::initializer_list<const wchar_t*> choices={},int minimum=0,int maximum=100,double multiplier=1) {
        Field next; next.owner=this; next.property=property; next.kind=kind; next.page=section;
        next.label=label; next.index=static_cast<int>(fields.size()); next.rangeMin=minimum; next.rangeMax=maximum; next.multiplier=multiplier;
        if(kind==Kind::Text) next.height=148;
        if(kind==Kind::Font) next.height=130;
        if(kind==Kind::Check) next.height=36;
        fields.push_back(std::move(next)); auto& field=fields.back();
        const auto id=1000+field.index;
        field.caption=child(L"STATIC",label,SS_LEFT|SS_NOPREFIX,0,body);
        if(kind==Kind::Check) {
            field.control=child(L"BUTTON",label,WS_TABSTOP|BS_AUTOCHECKBOX,id,body);
            ShowWindow(field.caption,SW_HIDE);
        } else if(kind==Kind::Choice) {
            field.control=child(L"COMBOBOX",L"",WS_TABSTOP|WS_VSCROLL|CBS_AUTOHSCROLL|
                CBS_DROPDOWNLIST,id,body);
            for(const auto* name:choices) SendMessageW(field.control,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(name));
        } else {
            DWORD style=WS_TABSTOP|ES_AUTOHSCROLL;
            if(kind==Kind::Text) style=WS_TABSTOP|WS_VSCROLL|ES_MULTILINE|ES_AUTOVSCROLL|ES_WANTRETURN;
            field.control=child(L"EDIT",L"",style,id,body);
            SendMessageW(field.control,EM_SETLIMITTEXT,32767,0);
            field.binding=field.control;
            if(kind==Kind::Font) {
                field.button=child(L"BUTTON",L"폰트 파일…",WS_TABSTOP|BS_PUSHBUTTON,fontFileId,body);
                systemLabel=child(L"STATIC",L"설치 폰트 목록",SS_LEFT,0,body);
                systemControl=child(L"COMBOBOX",L"",WS_TABSTOP|WS_VSCROLL|CBS_DROPDOWNLIST,systemFontId,body);
                try {
                    for(const auto& family:installedTextFonts())
                        SendMessageW(systemControl,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(family.c_str()));
                } catch(...) { message(L"설치 폰트 목록을 읽지 못했습니다. 폰트 이름을 직접 입력할 수 있습니다."); }
                faceLabel=child(L"STATIC",L"파일 내 서체",SS_LEFT,0,body);
                facesControl=child(L"COMBOBOX",L"",WS_TABSTOP|WS_VSCROLL|CBS_DROPDOWNLIST,fontFaceId,body);
            }
            if(kind==Kind::Color) field.button=child(L"BUTTON",L"색상 선택…",WS_TABSTOP|BS_PUSHBUTTON,3000+field.index,body);
            if(kind==Kind::Slider) {
                field.slider=child(TRACKBAR_CLASSW,L"",WS_TABSTOP|TBS_HORZ|TBS_NOTICKS,2000+field.index,body);
                SendMessageW(field.slider,TBM_SETRANGEMIN,FALSE,minimum);
                SendMessageW(field.slider,TBM_SETRANGEMAX,FALSE,maximum);
                SendMessageW(field.slider,TBM_SETPAGESIZE,0,maximum>100?10:5);
                SetWindowSubclass(field.slider,fieldProcedure,1,reinterpret_cast<DWORD_PTR>(&field));
            }
        }
        SetWindowSubclass(field.control,fieldProcedure,1,reinterpret_cast<DWORD_PTR>(&field));
        if(field.binding) bind(field);
    }
    void createControls() {
        fields.reserve(40);
        tabs=child(WC_TABCONTROLW,L"",WS_TABSTOP|TCS_FOCUSNEVER,tabId,window);
        for(const auto* name:{L"내용 · 폰트",L"배치",L"색상 · 외곽선",L"그림자"}) {
            TCITEMW item{}; item.mask=TCIF_TEXT; item.pszText=const_cast<wchar_t*>(name);
            TabCtrl_InsertItem(tabs,TabCtrl_GetItemCount(tabs),&item);
        }
        body=CreateWindowExW(WS_EX_CONTROLPARENT,L"STATIC",L"텍스트 옵션",WS_CHILD|WS_VISIBLE|WS_CLIPCHILDREN|WS_VSCROLL,
            0,0,1,1,window,nullptr,GetModuleHandleW(nullptr),nullptr);
        SetWindowSubclass(body,bodyProcedure,1,reinterpret_cast<DWORD_PTR>(this));
        hint=child(L"STATIC",helpText,SS_LEFT|SS_NOPREFIX,0,window);
        closeButton=child(L"BUTTON",L"닫기",WS_TABSTOP|BS_PUSHBUTTON,closeId,window);
        add(TextProperty::Content,Kind::Text,0,L"텍스트 내용");
        add(TextProperty::Font,Kind::Font,0,L"폰트");
        add(TextProperty::FontSize,Kind::Number,0,L"글자 크기 (DIP)");
        add(TextProperty::Weight,Kind::Choice,0,L"굵기",{L"100 · Thin",L"200 · Extra light",L"300 · Light",L"400 · Regular",L"500 · Medium",L"600 · Semibold",L"700 · Bold",L"800 · Extra bold",L"900 · Black"});
        add(TextProperty::Italic,Kind::Check,0,L"기울임");
        add(TextProperty::Underline,Kind::Check,0,L"밑줄");
        add(TextProperty::Strikeout,Kind::Check,0,L"취소선");
        add(TextProperty::Smooth,Kind::Check,0,L"부드럽게 표시 (끄면 픽셀 표시)");
        add(TextProperty::CharacterSpacing,Kind::Number,0,L"자간 (DIP)");
        add(TextProperty::LineSpacing,Kind::Number,0,L"줄간격 (0 = 기본, 배수)");
        add(TextProperty::SizeMode,Kind::Choice,1,L"영역 크기",{L"내용에 맞춰 자동 크기",L"고정 너비 · 높이"});
        add(TextProperty::Width,Kind::Number,1,L"고정 너비 (DIP)");
        add(TextProperty::Height,Kind::Number,1,L"고정 높이 (DIP)");
        add(TextProperty::Wrap,Kind::Check,1,L"고정 영역에서 자동 줄바꿈");
        add(TextProperty::Horizontal,Kind::Choice,1,L"가로 정렬",{L"왼쪽",L"가운데",L"오른쪽"});
        add(TextProperty::Vertical,Kind::Choice,1,L"세로 정렬",{L"위",L"가운데",L"아래"});
        add(TextProperty::Overflow,Kind::Choice,1,L"영역 넘침",{L"잘라내기",L"말줄임"});
        add(TextProperty::Color,Kind::Color,2,L"글자색 (#RRGGBB)");
        add(TextProperty::Opacity,Kind::Slider,2,L"글자 불투명도 (%)",{},0,100,100);
        add(TextProperty::OutlineEnabled,Kind::Check,2,L"텍스트 외곽선 사용");
        add(TextProperty::OutlineWidth,Kind::Slider,2,L"외곽선 굵기 (DIP)",{},0,32);
        add(TextProperty::OutlineColor,Kind::Color,2,L"외곽선 색 (#RRGGBB)");
        add(TextProperty::OutlineOpacity,Kind::Slider,2,L"외곽선 불투명도 (%)",{},0,100,100);
        add(TextProperty::ShadowEnabled,Kind::Check,3,L"텍스트 그림자 사용");
        add(TextProperty::ShadowColor,Kind::Color,3,L"그림자 색 (#RRGGBB)");
        add(TextProperty::ShadowOpacity,Kind::Slider,3,L"그림자 불투명도 (%)",{},0,100,100);
        add(TextProperty::ShadowBlur,Kind::Slider,3,L"그림자 흐림 반경 (DIP)",{},0,128);
        add(TextProperty::ShadowAngle,Kind::Slider,3,L"그림자 각도 (0° →, 90° ↓)",{},0,fullTurnDegrees);
        add(TextProperty::ShadowDistance,Kind::Slider,3,L"그림자 거리 (DIP)",{},0,128);
        add(TextProperty::ShadowSpread,Kind::Slider,3,L"그림자 확장 (DIP)",{},0,128);
        ++updating; for(auto& field:fields) write(field); --updating;
        loadFaces(accepted.font);
        setFont(); layout();
    }
    std::wstring canonical(const Field& field) const {
        const auto value=textPropertyValue(accepted,field.property);
        if(field.kind==Kind::Font) return std::get<TextFont>(value).family;
        if(field.kind==Kind::Text) return std::get<std::wstring>(value);
        if(field.kind==Kind::Color) return editorColorText(std::get<std::uint32_t>(value));
        if(field.kind==Kind::Number || field.kind==Kind::Slider)
            return editableNumber(std::get<double>(value)*field.multiplier);
        return {};
    }
    bool hasDraft(const Field& field) const {
        return field.binding && (editorWindowText(field.binding)!=canonical(field) ||
            SendMessageW(field.binding,EM_GETMODIFY,0,0) || edits.invalid(field.binding));
    }
    void presentStatus() {
        for(const auto& field:fields) if(!field.error.empty()) { message(field.error);return; }
        message(saveStatus+(previewing?L" · 미리보기 · 저장 전":L""));
    }
    void write(Field& field) {
        const auto value=textPropertyValue(accepted,field.property);
        if(field.kind==Kind::Check) SendMessageW(field.control,BM_SETCHECK,std::get<bool>(value)?BST_CHECKED:BST_UNCHECKED,0);
        else if(field.kind==Kind::Choice) {
            auto index=std::get<std::uint32_t>(value);
            if(field.property==TextProperty::Weight) index=std::clamp(index/100,1u,9u)-1;
            SendMessageW(field.control,CB_SETCURSEL,index,0);
        } else {
            edits.refresh(field.binding,target,canonical(field));
            if(field.slider && !hasDraft(field) && !field.pointer && field.heldKeys.empty()) {
                const auto position=std::clamp(std::get<double>(value)*field.multiplier,static_cast<double>(field.rangeMin),static_cast<double>(field.rangeMax));
                field.sliderPosition=static_cast<int>(std::lround(position));
                SendMessageW(field.slider,TBM_SETPOS,TRUE,field.sliderPosition);
            }
            if(field.kind==Kind::Font && !hasDraft(field)) {
                const auto index=accepted.font.path.empty()?SendMessageW(systemControl,CB_FINDSTRINGEXACT,
                    static_cast<WPARAM>(-1),reinterpret_cast<LPARAM>(accepted.font.family.c_str())):CB_ERR;
                SendMessageW(systemControl,CB_SETCURSEL,index,0);
            }
        }
    }
    std::optional<TextValue> read(Field& field,const std::wstring* input=nullptr) {
        if(field.kind==Kind::Check) return SendMessageW(field.control,BM_GETCHECK,0,0)==BST_CHECKED;
        if(field.kind==Kind::Choice) {
            const auto index=SendMessageW(field.control,CB_GETCURSEL,0,0); if(index==CB_ERR) return {};
            return static_cast<std::uint32_t>(field.property==TextProperty::Weight?(index+1)*100:index);
        }
        auto text=input?*input:editorWindowText(field.control);
        if(field.kind==Kind::Text) return text;
        if(field.kind==Kind::Font) {
            if(text.empty()) return {};
            TextFont value; value.family=std::move(text); return value;
        }
        if(field.kind==Kind::Color) {
            if(!text.empty() && text.front()==L'#') text.erase(text.begin());
            if(text.size()!=6) return {};
            std::uint32_t rgb{};
            for(const auto c:text) {
                const auto digit=c>=L'0' && c<=L'9'?c-L'0':c>=L'a' && c<=L'f'?c-L'a'+10:c>=L'A' && c<=L'F'?c-L'A'+10:16;
                if(digit>=16) return {}; rgb=(rgb<<4)|static_cast<std::uint32_t>(digit);
            }
            return rgb;
        }
        const auto acceptedValue=std::get<double>(textPropertyValue(accepted,field.property));
        if (text==editableNumber(acceptedValue*field.multiplier)) return acceptedValue;
        const auto number=parseEditableNumber(text);
        if (!number) return {};
        return *number/field.multiplier;
    }
    FieldCommitResult submit(Field& field,const std::optional<TextValue>& value,const FieldTarget& owner,FieldEditIntent intent=FieldEditIntent::Commit) {
        if(updating || closing || submitting || !window)
            return {E_ABORT,L"현재 이 값을 반영할 수 없습니다."};
        if(!target.sameOwner(owner))
            return {HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"편집 대상 장면이 변경되었습니다."};
        auto candidate=accepted;
        if(!value || !applyTextPatch(candidate,{field.property,*value}))
            return {E_INVALIDARG,field.label+L": 입력한 값과 범위를 확인하세요."};
        if(textPropertyValue(accepted,field.property)==*value && field.kind!=Kind::Number && field.kind!=Kind::Slider) return {S_OK,{},canonical(field)};
        const auto originalEpoch=epoch; const auto property=field.property;
        TextEditResult result;
        submitting=true;
        try { if(commit) result=commit({property,*value},intent); }
        catch(HRESULT code) { result.code=code; }
        catch(...) { result.code=E_FAIL; }
        submitting=false;
        if(!window || epoch!=originalEpoch || !target.sameOwner(owner))
            return {HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"편집 대상 장면이 변경되었습니다."};
        if(FAILED(result.code))
            return {result.code,result.message.empty()?field.label+L": 변경을 반영하지 못했습니다.":result.message};
        if(intent==FieldEditIntent::Preview) return {result.code,{}};
        accepted=result.value.value_or(std::move(candidate));
        if(property==TextProperty::Font) {
            for(auto& face:faces) if(face.font.hash==accepted.font.hash) face.font.path=accepted.font.path;
            if(accepted.font.path.empty()) { faces.clear(); ++updating; SendMessageW(facesControl,CB_RESETCONTENT,0,0); EnableWindow(facesControl,FALSE); --updating; }
        }
        ++updating; for(auto& entry:fields) write(entry); --updating;
        return {S_OK,{},canonical(field)};
    }
    void bind(Field& field) {
        edits.bind(field.binding,[this,&field](const FieldTarget& owner,const std::wstring& input) {
            return submit(field,read(field,&input),owner);
        },[this,&field](HWND,const std::wstring& error) {
            if(!window || closing) return;
            field.error=error;
            ++updating; write(field); --updating;
            presentStatus();
        },(field.kind==Kind::Number || field.kind==Kind::Slider)?NativeFieldEditor::Commit([this,&field](const FieldTarget& owner,const std::wstring& input) {
            return submit(field,read(field,&input),owner,FieldEditIntent::Preview);
        }):NativeFieldEditor::Commit{},[this,&field](const FieldTarget& owner) {
            if (commit && target.sameOwner(owner)) commit({field.property,0.0},FieldEditIntent::CancelPreview);
        });
        if (field.kind==Kind::Number || field.kind==Kind::Slider) setDecimalInput(field.binding);
    }
    void finish(Field& field) {
        if(updating || closing || !window) return;
        if(field.binding) { edits.commit(field.binding);return; }
        const auto originalEpoch=epoch;
        const auto result=submit(field,read(field),target);
        if(!window || epoch!=originalEpoch) return;
        field.error=FAILED(result.code)?result.message:std::wstring{};
        presentStatus();
    }
    void selectFont(const TextFont& value) {
        auto* field=fontField(); if(!field || !window) return;
        const auto originalEpoch=epoch;
        const auto result=submit(*field,TextValue{value},target);
        if(!window || epoch!=originalEpoch) return;
        field->error=FAILED(result.code)?result.message:std::wstring{};
        if(SUCCEEDED(result.code)) edits.cancel(field->binding);
        presentStatus();
    }
    void sliderDraft(Field& field) {
        if(updating) return;
        const auto position=SendMessageW(field.slider,TBM_GETPOS,0,0);
        if(position==field.sliderPosition) return;
        field.sliderPosition=static_cast<int>(position);
        ++updating; SetWindowTextW(field.control,editableNumber(static_cast<double>(position)).c_str()); --updating;
        SendMessageW(field.binding,EM_SETMODIFY,TRUE,0);
        edits.preview(field.binding);
    }
    void loadFaces(const TextFont& selected) {
        faces.clear(); ++updating; SendMessageW(facesControl,CB_RESETCONTENT,0,0); --updating;
        if(!selected.path.empty()) {
            try { faces=textFontFileFaces(std::filesystem::path(selected.path)); }
            catch(...) { message(L"폰트 파일의 서체 목록을 읽지 못했습니다. 다른 폰트를 선택할 수 있습니다."); }
        }
        ++updating;
        for(const auto& face:faces) SendMessageW(facesControl,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(face.name.c_str()));
        for(std::size_t index=0;index<faces.size();++index) if(faces[index].font.faceIndex==selected.faceIndex)
            SendMessageW(facesControl,CB_SETCURSEL,index,0);
        EnableWindow(facesControl,!faces.empty()); --updating;
    }
    void chooseFont() {
        const auto originalWindow=window; const auto originalEpoch=epoch;
        std::vector<wchar_t> path(32768);
        OPENFILENAMEW chooser{sizeof(chooser)}; chooser.hwndOwner=window; chooser.lpstrFile=path.data(); chooser.nMaxFile=static_cast<DWORD>(path.size());
        chooser.lpstrTitle=L"텍스트에 사용할 폰트 파일 선택";
        chooser.lpstrFilter=L"폰트 파일 (*.ttf;*.otf;*.ttc;*.otc)\0*.ttf;*.otf;*.ttc;*.otc\0\0";
        chooser.Flags=OFN_EXPLORER|OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR|OFN_ENABLESIZING;
        if(!GetOpenFileNameW(&chooser) || window!=originalWindow || epoch!=originalEpoch) return;
        try {
            const auto next=textFontFileFaces(std::filesystem::path(path.data()));
            if(next.empty()) { message(L"이 파일에서 사용할 수 있는 서체를 찾지 못했습니다."); return; }
            faces=next; ++updating; SendMessageW(facesControl,CB_RESETCONTENT,0,0);
            for(const auto& face:faces) SendMessageW(facesControl,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(face.name.c_str()));
            SendMessageW(facesControl,CB_SETCURSEL,0,0); EnableWindow(facesControl,TRUE);
            --updating;
            selectFont(faces.front().font);
        } catch(const std::wstring& error) { message(error); }
          catch(...) { message(L"폰트 파일을 읽지 못했습니다. 지원하는 정상 폰트 파일을 선택하세요."); }
    }
    void chooseColor(Field& field) {
        const auto originalWindow=window; const auto originalEpoch=epoch;
        static std::array<COLORREF,16> custom{};
        const auto rgb=std::get<std::uint32_t>(textPropertyValue(accepted,field.property));
        CHOOSECOLORW chooser{sizeof(chooser)}; chooser.hwndOwner=window; chooser.lpCustColors=custom.data();
        chooser.rgbResult=RGB((rgb>>16)&255,(rgb>>8)&255,rgb&255); chooser.Flags=CC_FULLOPEN|CC_RGBINIT;
        if(!ChooseColorW(&chooser) || window!=originalWindow || epoch!=originalEpoch) return;
        const auto value=(std::uint32_t(GetRValue(chooser.rgbResult))<<16)|(std::uint32_t(GetGValue(chooser.rgbResult))<<8)|GetBValue(chooser.rgbResult);
        ++updating; SetWindowTextW(field.control,editorColorText(value).c_str()); --updating;
        SendMessageW(field.binding,EM_SETMODIFY,TRUE,0); edits.commit(field.binding);
    }
    void layout() {
        if(!window || !body) return;
        const auto [width,height]=editorClientSizeDip(window,dpi);
        MoveWindow(tabs,px(12),px(10),px(width-24),px(30),TRUE);
        MoveWindow(body,px(12),px(48),px(width-24),px(std::max(60,height-120)),TRUE);
        MoveWindow(hint,px(16),px(height-62),px(std::max(160,width-132)),px(48),TRUE);
        MoveWindow(closeButton,px(width-108),px(height-54),px(92),px(32),TRUE);
        int contentHeight=8;
        for(auto& field:fields) if(field.page==page) { field.y=contentHeight; contentHeight+=field.height; }
        RECT bodyRect{}; GetClientRect(body,&bodyRect);
        const auto bodyHeight=MulDiv(bodyRect.bottom,96,static_cast<int>(dpi));
        maxScroll=std::max(0,contentHeight-bodyHeight);
        scroll=std::clamp(scroll,0,maxScroll);
        SCROLLINFO info{sizeof(info),SIF_RANGE|SIF_PAGE|SIF_POS}; info.nMin=0; info.nMax=std::max(0,px(contentHeight)-1);
        info.nPage=std::max(1,static_cast<int>(bodyRect.bottom)); info.nPos=px(scroll); SetScrollInfo(body,SB_VERT,&info,TRUE);
        GetClientRect(body,&bodyRect); const auto available=MulDiv(bodyRect.right,96,static_cast<int>(dpi));
        const int labelWidth=194,x=204,margin=12;
        const auto inputWidth=std::max(80,available-x-margin);
        for(auto& field:fields) {
            const bool visible=field.page==page; const auto show=visible?SW_SHOW:SW_HIDE;
            ShowWindow(field.caption,visible && field.kind!=Kind::Check?SW_SHOW:SW_HIDE);
            for(auto control:{field.control,field.slider,field.button}) if(control) ShowWindow(control,show);
            if(!visible) continue;
            const auto y=field.y-scroll;
            MoveWindow(field.caption,px(4),px(y+5),px(labelWidth),px(25),TRUE);
            if(field.kind==Kind::Check) MoveWindow(field.control,px(x),px(y),px(inputWidth),px(28),TRUE);
            else if(field.kind==Kind::Font) {
                MoveWindow(field.button,px(available-margin-116),px(y),px(116),px(28),TRUE);
                MoveWindow(field.control,px(x),px(y),px(std::max(70,inputWidth-128)),px(28),TRUE);
                MoveWindow(systemLabel,px(4),px(y+47),px(labelWidth),px(25),TRUE);
                MoveWindow(systemControl,px(x),px(y+42),px(inputWidth),px(240),TRUE);
                MoveWindow(faceLabel,px(4),px(y+89),px(labelWidth),px(25),TRUE);
                MoveWindow(facesControl,px(x),px(y+84),px(inputWidth),px(240),TRUE);
            } else if(field.kind==Kind::Slider) {
                MoveWindow(field.control,px(x),px(y),px(96),px(28),TRUE);
                MoveWindow(field.slider,px(x+108),px(y),px(std::max(40,inputWidth-108)),px(30),TRUE);
            } else if(field.kind==Kind::Color) {
                MoveWindow(field.control,px(x),px(y),px(std::max(90,inputWidth-128)),px(28),TRUE);
                MoveWindow(field.button,px(available-margin-116),px(y),px(116),px(28),TRUE);
            } else MoveWindow(field.control,px(x),px(y),px(inputWidth),px(field.kind==Kind::Text?134:field.kind==Kind::Choice?240:28),TRUE);
        }
        for(auto control:{faceLabel,facesControl,systemLabel,systemControl})
            ShowWindow(control,page==0?SW_SHOW:SW_HIDE);
    }
    void scrollTo(int next) {
        next=std::clamp(next,0,maxScroll);
        if(next==scroll) return;
        scroll=next; layout();
    }
    void scrollBy(int delta) { scrollTo(scroll+delta); }
    void reveal(const Field& field) {
        if(!body || field.page!=page) return;
        RECT viewport{}; GetClientRect(body,&viewport);
        const auto height=MulDiv(viewport.bottom,96,static_cast<int>(dpi));
        if(field.y<scroll) scrollTo(field.y);
        else if(field.y+field.height>scroll+height) {
            scrollTo(field.y+std::min(height,field.height)-height);
        }
    }
    void flushFocused() {
        if(auto* field=find(GetFocus())) {
            if(field->binding) edits.finishGesture(field->binding);
            else finish(*field);
        }
    }
    void destroy(bool flush) {
        if(!window || closing) return;
        if(flush) flushFocused();
        if(!window) return;
        ++epoch;
        closing=true; edits.clear();
        DestroyWindow(window); closing=false;
    }
    void onCommand(WPARAM wp,LPARAM lp) {
        if(updating || closing || !window) return;
        const auto id=LOWORD(wp),notification=HIWORD(wp); auto control=reinterpret_cast<HWND>(lp);
        if(id==closeId && notification==BN_CLICKED) { destroy(true); return; }
        if(id==fontFileId && notification==BN_CLICKED) { chooseFont(); return; }
        if(id==systemFontId && notification==CBN_SELENDOK) {
            TextFont selected; selected.family=editorWindowText(systemControl); selectFont(selected);return;
        }
        if(id==fontFaceId && notification==CBN_SELENDOK) {
            const auto index=SendMessageW(facesControl,CB_GETCURSEL,0,0);
            if(index>=0 && static_cast<std::size_t>(index)<faces.size()) {
                const auto selected=faces[index].font; selectFont(selected);
            }
            return;
        }
        auto* field=find(control); if(!field) return;
        if(control==field->button && notification==BN_CLICKED && field->kind==Kind::Color) { chooseColor(*field); return; }
        if(field->kind==Kind::Check && notification==BN_CLICKED) finish(*field);
        else if(field->kind==Kind::Choice && notification==CBN_SELENDOK) finish(*field);
        else if(field->kind==Kind::Font && notification==EN_CHANGE) {
            const auto input=editorWindowText(field->control);
            const auto match=SendMessageW(systemControl,CB_FINDSTRING,static_cast<WPARAM>(-1),reinterpret_cast<LPARAM>(input.c_str()));
            if(match!=CB_ERR) SendMessageW(systemControl,CB_SETTOPINDEX,match,0);
        }
    }
    static LRESULT CALLBACK bodyProcedure(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR,DWORD_PTR data) {
        auto& self=*reinterpret_cast<Impl*>(data);
        if(msg==WM_COMMAND) { self.onCommand(wp,lp); return 0; }
        if(msg==WM_LBUTTONDOWN) { SetFocus(self.window); return 0; }
        if(msg==WM_HSCROLL) {
            if(auto* field=self.find(reinterpret_cast<HWND>(lp));field && field->slider==reinterpret_cast<HWND>(lp)) {
                if(LOWORD(wp)!=TB_ENDTRACK) self.sliderDraft(*field);
            }
            return 0;
        }
        if(msg==WM_NOTIFY) {
            const auto* notify=reinterpret_cast<NMHDR*>(lp);
            if(notify && notify->code==NM_RELEASEDCAPTURE) if(auto* field=self.find(notify->hwndFrom))
                if(field->pointer) { field->pointer=false;self.edits.finishGesture(field->binding); }
        }
        if(msg==WM_VSCROLL) {
            SCROLLINFO info{sizeof(info),SIF_ALL}; GetScrollInfo(hwnd,SB_VERT,&info);
            switch(LOWORD(wp)) {
            case SB_LINEUP:self.scrollBy(-36);break;
            case SB_LINEDOWN:self.scrollBy(36);break;
            case SB_PAGEUP:self.scrollBy(-std::max(36,MulDiv(static_cast<int>(info.nPage),96,static_cast<int>(self.dpi))-36));break;
            case SB_PAGEDOWN:self.scrollBy(std::max(36,MulDiv(static_cast<int>(info.nPage),96,static_cast<int>(self.dpi))-36));break;
            case SB_THUMBTRACK:self.scrollTo(MulDiv(info.nTrackPos,96,static_cast<int>(self.dpi)));break;
            case SB_TOP:self.scrollTo(0);break;
            case SB_BOTTOM:self.scrollTo(self.maxScroll);break;
            }
            return 0;
        }
        if(msg==WM_MOUSEWHEEL) { self.scrollBy(-GET_WHEEL_DELTA_WPARAM(wp)/WHEEL_DELTA*72); return 0; }
        if(msg==WM_NCDESTROY) RemoveWindowSubclass(hwnd,bodyProcedure,1);
        return DefSubclassProc(hwnd,msg,wp,lp);
    }
    static LRESULT CALLBACK fieldProcedure(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR,DWORD_PTR data) {
        auto& field=*reinterpret_cast<Field*>(data); auto& self=*field.owner;
        if(msg==WM_SETFOCUS) self.reveal(field);
        if(field.slider==hwnd) {
            if(msg==WM_LBUTTONDOWN) {
                field.pointer=true; field.heldKeys.clear(); self.edits.beginGesture(field.binding);
            }
            if(msg==WM_KEYDOWN && adjustmentKey(wp)) {
                field.heldKeys.insert(wp); self.edits.beginGesture(field.binding);
            }
            if(msg==WM_KEYDOWN && (wp==VK_RETURN || wp==VK_ESCAPE)) {
                field.pointer=false; field.heldKeys.clear();
                if(GetCapture()==hwnd) ReleaseCapture();
                if(wp==VK_ESCAPE) self.edits.cancel(field.binding);
                else self.edits.finishGesture(field.binding);
                return 0;
            }
            if(msg==WM_LBUTTONUP || msg==WM_CAPTURECHANGED) {
                const auto originalEpoch=self.epoch;
                const auto result=DefSubclassProc(hwnd,msg,wp,lp);
                if(self.epoch==originalEpoch && field.pointer) {
                    field.pointer=false; self.edits.finishGesture(field.binding);
                }
                return result;
            }
            if(msg==WM_KEYUP && adjustmentKey(wp)) {
                const auto originalEpoch=self.epoch;
                const auto result=DefSubclassProc(hwnd,msg,wp,lp);
                if(self.epoch==originalEpoch) {
                    field.heldKeys.erase(wp);
                    if(field.heldKeys.empty()) self.edits.finishGesture(field.binding);
                }
                return result;
            }
            if(msg==WM_MOUSEWHEEL) {
                self.edits.wheel(field.binding);
                return DefSubclassProc(hwnd,msg,wp,lp);
            }
            if(msg==WM_KILLFOCUS) {
                const auto originalEpoch=self.epoch;
                field.pointer=false; field.heldKeys.clear(); self.edits.finishGesture(field.binding);
                if(self.epoch!=originalEpoch) return 0;
            }
        }
        if(msg==WM_NCDESTROY) RemoveWindowSubclass(hwnd,fieldProcedure,1);
        return DefSubclassProc(hwnd,msg,wp,lp);
    }
    static LRESULT CALLBACK procedure(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp) {
        auto* self=reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
        if(msg==WM_NCCREATE) {
            self=static_cast<Impl*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
            SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self)); self->window=hwnd;
        }
        if(!self) return DefWindowProcW(hwnd,msg,wp,lp);
        switch(msg) {
        case WM_CREATE:self->dpi=GetDpiForWindow(hwnd);self->createControls();return 0;
        case WM_SIZE:self->layout();return 0;
        case WM_DPICHANGED: {
            self->dpi=HIWORD(wp); const auto* bounds=reinterpret_cast<RECT*>(lp);
            SetWindowPos(hwnd,nullptr,bounds->left,bounds->top,bounds->right-bounds->left,bounds->bottom-bounds->top,SWP_NOZORDER|SWP_NOACTIVATE);
            self->setFont(); self->layout(); return 0;
        }
        case WM_GETMINMAXINFO: {
            auto* info=reinterpret_cast<MINMAXINFO*>(lp); info->ptMinTrackSize={self->px(620),self->px(470)}; return 0;
        }
        case WM_COMMAND:self->onCommand(wp,lp);return 0;
        case WM_LBUTTONDOWN:SetFocus(hwnd);return 0;
        case WM_NOTIFY: {
            const auto* notify=reinterpret_cast<NMHDR*>(lp);
            if(notify && notify->hwndFrom==self->tabs && notify->code==TCN_SELCHANGE) {
                self->flushFocused();
                if(!self->window) return 0;
                SetFocus(self->tabs); self->page=TabCtrl_GetCurSel(self->tabs); self->scroll=0; self->layout();
            }
            return 0;
        }
        case WM_CLOSE:self->destroy(true);return 0;
        case WM_NCDESTROY:
            self->window=nullptr;self->body=self->tabs=self->hint=self->closeButton=self->faceLabel=self->facesControl=nullptr;
            self->systemLabel=self->systemControl=nullptr; self->edits.clear();
            if(self->font) {DeleteObject(self->font);self->font=nullptr;}
            SetWindowLongPtrW(hwnd,GWLP_USERDATA,0);break;
        }
        return DefWindowProcW(hwnd,msg,wp,lp);
    }
};

TextEditor::TextEditor():impl_(std::make_unique<Impl>()) {}
TextEditor::~TextEditor() { if(impl_) impl_->destroy(false); }
void TextEditor::open(HWND owner,const FieldTarget& target,const TextComponent& value,CommitHandler commit) {
    if(impl_->window && impl_->target.sameOwner(target)) {
        impl_->target=target; impl_->commit=std::move(commit);
        refresh(value); ShowWindow(impl_->window,SW_SHOWNORMAL); SetForegroundWindow(impl_->window); return;
    }
    impl_->destroy(impl_->target.sceneId==target.sceneId && impl_->target.epoch==target.epoch);
    ++impl_->epoch;
    impl_->fields.clear();impl_->faces.clear();impl_->scroll=impl_->maxScroll=impl_->page=0;impl_->saveStatus.clear();
    impl_->accepted=value;impl_->target=target;impl_->commit=std::move(commit);
    WNDCLASSEXW kind{sizeof(kind)};kind.lpfnWndProc=Impl::procedure;kind.hInstance=GetModuleHandleW(nullptr);
    kind.hCursor=LoadCursorW(nullptr,IDC_ARROW);kind.hbrBackground=reinterpret_cast<HBRUSH>(COLOR_WINDOW+1);kind.lpszClassName=className;
    if(!RegisterClassExW(&kind) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return;
    impl_->dpi=owner?GetDpiForWindow(owner):GetDpiForSystem();
    RECT bounds{0,0,impl_->px(760),impl_->px(690)};
    constexpr DWORD style=WS_OVERLAPPEDWINDOW|WS_CLIPCHILDREN;
    AdjustWindowRectExForDpi(&bounds,style,FALSE,WS_EX_CONTROLPARENT,impl_->dpi);
    const auto [x,y,width,height]=editorWindowPlacement(owner,bounds,impl_->px(24));
    const auto title=L"텍스트 구성 · ID "+std::to_wstring(target.objectId);
    const auto window=CreateWindowExW(WS_EX_CONTROLPARENT,className,title.c_str(),style,x,y,width,height,owner,nullptr,GetModuleHandleW(nullptr),impl_.get());
    if(window) { ShowWindow(window,SW_SHOWNORMAL);SetForegroundWindow(window); }
}
void TextEditor::refresh(std::optional<TextComponent> value,const std::wstring& saveStatus) {
    if(!impl_->window) return;
    if(!value) { impl_->destroy(false);return; }
    const auto previousFont=impl_->accepted.font;impl_->accepted=std::move(*value);
    ++impl_->updating;for(auto& field:impl_->fields) impl_->write(field);--impl_->updating;
    if(previousFont!=impl_->accepted.font && !impl_->hasDraft(*impl_->fontField())) impl_->loadFaces(impl_->accepted.font);
    if(!saveStatus.empty()) impl_->saveStatus=saveStatus;
    impl_->presentStatus();
}
void TextEditor::setBoundAxes(bool width,bool height) {
    if (!impl_->window) return;
    for (auto& field:impl_->fields) {
        if (field.property!=TextProperty::Width && field.property!=TextProperty::Height &&
            field.property!=TextProperty::SizeMode) continue;
        const bool bound=field.property==TextProperty::Width?width:
            field.property==TextProperty::Height?height:width || height;
        if (bound && IsWindowEnabled(field.control)) {
            if (field.binding) impl_->edits.cancel(field.control);
            if (GetFocus()==field.control) SetFocus(impl_->tabs);
        }
        EnableWindow(field.control,bound?FALSE:TRUE);
    }
}
bool TextEditor::routeMessage(const MSG& message) {
    if(!impl_->window || (message.hwnd!=impl_->window && !IsChild(impl_->window,message.hwnd))) return false;
    if(impl_->edits.routeMessage(message)) return true;
    if(message.message==WM_KEYDOWN && (message.wParam==VK_RETURN || message.wParam==VK_ESCAPE))
        if(auto* field=impl_->find(message.hwnd);field && field->slider==message.hwnd) {
            SendMessageW(message.hwnd,message.message,message.wParam,message.lParam); return true;
        }
    if(message.message==WM_KEYDOWN && message.wParam==VK_ESCAPE && !impl_->find(message.hwnd)) { impl_->destroy(true);return true; }
    auto input=message;
    return IsDialogMessageW(impl_->window,&input)!=FALSE;
}
void TextEditor::close() { if(impl_) impl_->destroy(true); }
HWND TextEditor::window() const { return impl_->window; }
}

namespace hud {
void TextEditor::setPreviewing(bool value) {
    if (impl_->previewing==value) return;
    impl_->previewing=value; if(impl_->window) impl_->presentStatus();
}
}
