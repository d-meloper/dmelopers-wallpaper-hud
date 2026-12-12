#include "image_editor.hpp"
#include "native/domains/rendering/decoded_image.hpp"
#include "native/editor_window_utils.hpp"
#include "native/number.hpp"
#include <commctrl.h>
#include <commdlg.h>
#include <windowsx.h>
#include <algorithm>
#include <array>
#include <cerrno>
#include <cmath>
#include <cwchar>
#include <cwctype>
#include <limits>
#include <set>
#include <string_view>
#include <utility>
#include <vector>

namespace hud {
namespace {
constexpr wchar_t className[]=L"WallpaperHUD.ImageEditor";
constexpr int closeId=5001,tabId=5002,fileId=5003,filterId=5004,resetSizeId=5005,sliceEnableId=5006,imageEnableId=5007,openLocationId=5008,copyPropertiesId=5009,pastePropertiesId=5010;
constexpr wchar_t helpText[]=L"값은 Enter 또는 포커스 해제 시 저장됩니다. Esc: 현재 입력 복원";
ImageNineSliceValue slicePropertyValue(const ImageNineSlice& value,ImageNineSliceProperty property) {
    switch (property) {
    case ImageNineSliceProperty::Enabled:return value.enabled;
    case ImageNineSliceProperty::Left:return value.left;
    case ImageNineSliceProperty::Top:return value.top;
    case ImageNineSliceProperty::Right:return value.right;
    case ImageNineSliceProperty::Bottom:return value.bottom;
    case ImageNineSliceProperty::BorderDensity:return value.borderDensity;
    }
    return std::uint32_t{};
}
std::optional<std::uint32_t> sourcePixelValue(std::wstring_view input) {
    while (!input.empty() && std::iswspace(input.front())) input.remove_prefix(1);
    while (!input.empty() && std::iswspace(input.back())) input.remove_suffix(1);
    if (input.empty()) return {};
    std::uint32_t value{};
    for (const auto digit:input) {
        if (digit<L'0' || digit>L'9') return {};
        const auto number=static_cast<std::uint32_t>(digit-L'0');
        if (value>(std::numeric_limits<std::uint32_t>::max()-number)/10) return {};
        value=value*10+number;
    }
    return value;
}
std::optional<double> borderDensityValue(std::wstring_view input) {
    const auto value=parseEditableNumber(input);
    if (!value || *value<0.0 || *value>100.0) return {};
    return value;
}
bool adjustmentKey(WPARAM key) {
    return key==VK_LEFT || key==VK_RIGHT || key==VK_UP || key==VK_DOWN ||
        key==VK_HOME || key==VK_END || key==VK_PRIOR || key==VK_NEXT;
}
struct PreviewPixels {
    const std::uint8_t* data{};
    unsigned width{},height{},stride{};
};
PreviewPixels staticImagePixels(const DecodedImage& image) {
    if (!image.atlas.empty() || !image.width || !image.height ||
        std::uint64_t(image.stride)<std::uint64_t(image.width)*4 ||
        std::uint64_t(image.height-1)*image.stride+std::uint64_t(image.width)*4>image.pixels.size()) return {};
    return {image.pixels.data(),image.width,image.height,image.stride};
}
}

struct ImageEditor::Impl {
    enum class Kind { Check,Color,Slider,Choice,Number };
    struct Field {
        Impl* owner{};
        ImageShadowProperty property{};
        Kind kind{};
        int index{},y{},rangeMax{100},sliderPosition{};
        double multiplier{1};
        const wchar_t* label{};
        HWND caption{},control{},slider{},button{};
        bool pointer{};
        std::set<WPARAM> heldKeys;
        std::wstring error;
    };
    struct SliceField {
        ImageNineSliceProperty property{};
        const wchar_t* label{};
        HWND caption{},control{};
        std::wstring error;
    };
    struct PropertyField {
        std::size_t index{};
        HWND caption{},control{};
        std::wstring error;
    };
    HWND window{},tabs{},body{},fileButton{},resetSizeButton{},fileLabel{},openLocationButton{},filterLabel{},filterSelect{},filterHint{};
    HWND sliceEnable{},sliceSourceLabel{},sliceHint{},slicePreviewLabel{},slicePreview{};
    HWND imageEnable{};
    HWND floorTitle{};
    HWND hint{},closeButton{},selectionPrompt{};
    HWND copyPropertiesButton{},pastePropertiesButton{};
    ComponentClipboardActions clipboard;
    HFONT font{};
    UINT dpi{96};
    int page{},updating{},scrollDip{};
    bool closing{},submitting{},previewing{},hasLoadedImage{},promptVisible{};
    std::uint64_t epoch{};
    FieldTarget target;
    ImageShadow accepted;
    ImageFilterMode acceptedFilter{ImageFilterMode::Smooth};
    ImageNineSlice acceptedSlice;
    ImageEditorProperties acceptedProperties;
    unsigned sourceWidth{},sourceHeight{};
    std::shared_ptr<const DecodedImage> sourceImage;
    std::wstring sliceError;
    std::wstring imageLabel,saveStatus;
    CommitHandler commit;
    FilterHandler filterCommit;
    NineSliceHandler sliceCommit;
    ChooseHandler choose;
    SizeHandler resetSize;
    PropertyHandler propertyCommit;
    EnabledHandler enabledCommit;
    LocationHandler openLocation;
    NativeFieldEditor edits;
    std::vector<Field> fields;
    std::array<SliceField,5> sliceFields;
    std::array<PropertyField,imageEditorPropertyFields.size()> propertyFields;

    int px(int value) const {return MulDiv(value,static_cast<int>(dpi),96);}
    bool gifSource() const {return sourceImage && !sourceImage->atlas.empty();}
    HWND child(const wchar_t* type,const wchar_t* caption,DWORD style,int id,HWND parent) {
        const auto control=CreateWindowExW(std::wstring_view(type)==L"EDIT"?WS_EX_CLIENTEDGE:0,type,caption,
            WS_CHILD|WS_VISIBLE|style,0,0,1,1,parent,reinterpret_cast<HMENU>(INT_PTR(id)),GetModuleHandleW(nullptr),nullptr);
        if (control) SendMessageW(control,WM_SETFONT,reinterpret_cast<WPARAM>(font?font:GetStockObject(DEFAULT_GUI_FONT)),TRUE);
        return control;
    }
    Field* find(HWND control) {
        for (auto& field:fields) if (field.control==control || field.slider==control || field.button==control) return &field;
        return nullptr;
    }
    SliceField* findSlice(HWND control) {
        if (!control) return nullptr;
        for (auto& field:sliceFields) if (field.control==control) return &field;
        return nullptr;
    }
    PropertyField* findProperty(HWND control) {
        if (!control) return nullptr;
        for (auto& field:propertyFields) if (field.control==control) return &field;
        return nullptr;
    }
    std::wstring canonical(const Field& field) const {
        const auto value=imageShadowValue(accepted,field.property);
        if (field.kind==Kind::Color) return editorColorText(std::get<std::uint32_t>(value));
        if (field.kind==Kind::Slider || field.kind==Kind::Number) return editableNumber(std::get<double>(value)*field.multiplier);
        return {};
    }
    void message(const std::wstring& value) {
        if (hint) SetWindowTextW(hint,value.empty()?helpText:value.c_str());
    }
    void presentStatus() {
        if (page==1) for (const auto& field:propertyFields) if (!field.error.empty()) {message(field.error);return;}
        if (page==2) for (const auto& field:fields)
            if (!field.error.empty() && (field.property<ImageShadowProperty::FloorContactFraction || accepted.type==ImageShadowType::Floor))
                {message(field.error);return;}
        if (page==3) {
            for (const auto& field:sliceFields) if (!field.error.empty()) {message(field.error);return;}
            if (!sliceError.empty()) {message(sliceError);return;}
        }
        message(saveStatus+(previewing?L" · 미리보기 · 저장 전":L""));
    }
    void write(Field& field) {
        const auto value=imageShadowValue(accepted,field.property);
        if (field.kind==Kind::Check)
            SendMessageW(field.control,BM_SETCHECK,std::get<bool>(value)?BST_CHECKED:BST_UNCHECKED,0);
        else if (field.kind==Kind::Choice)
            SendMessageW(field.control,CB_SETCURSEL,std::get<ImageShadowType>(value)==ImageShadowType::Floor?1:0,0);
        else {
            edits.refresh(field.control,target,canonical(field));
            if (field.slider && GetCapture()!=field.slider && !edits.invalid(field.control)) {
                field.sliderPosition=static_cast<int>(std::lround(std::clamp(std::get<double>(value)*field.multiplier,0.0,static_cast<double>(field.rangeMax))));
                SendMessageW(field.slider,TBM_SETPOS,TRUE,field.sliderPosition);
            }
        }
    }
    std::wstring sliceCanonical(ImageNineSliceProperty property) const {
        const auto value=slicePropertyValue(acceptedSlice,property);
        if (property==ImageNineSliceProperty::BorderDensity)
            return editableNumber(std::get<double>(value));
        return std::to_wstring(std::get<std::uint32_t>(value));
    }
    std::wstring sliceCanonical(const SliceField& field) const {
        return sliceCanonical(field.property);
    }
    void writeSlice() {
        if (sliceEnable) {
            SendMessageW(sliceEnable,BM_SETCHECK,acceptedSlice.enabled?BST_CHECKED:BST_UNCHECKED,0);
            EnableWindow(sliceEnable,(hasLoadedImage && sourceWidth && sourceHeight && !gifSource()) || acceptedSlice.enabled);
        }
        if (sliceSourceLabel) {
            const auto label=sourceWidth && sourceHeight?
                L"원본 이미지: "+std::to_wstring(sourceWidth)+L" × "+std::to_wstring(sourceHeight)+L" px":
                std::wstring(L"원본 이미지 없음 · 사용 설정을 켜려면 이미지를 불러오세요.");
            SetWindowTextW(sliceSourceLabel,label.c_str());
        }
        if (sliceHint) SetWindowTextW(sliceHint,gifSource()?
            L"GIF에는 9 슬라이스를 적용하지 않습니다. 저장된 경계값은 정적 이미지로 교체하면 다시 사용합니다.":
            L"밀도 1은 작은 대상에서도 모서리 비율을 유지합니다. 낮추면 더 둥글고, 높이면 얇아집니다. 한 축이 꽉 차면 모서리 비율이 달라질 수 있습니다.");
        for (auto& field:sliceFields) if (field.control) edits.refresh(field.control,target,sliceCanonical(field));
    }
    void writeProperties() {
        if (imageEnable) SendMessageW(imageEnable,BM_SETCHECK,acceptedProperties.enabled?BST_CHECKED:BST_UNCHECKED,0);
        for (auto& field:propertyFields) if (field.control) {
            const auto property=imageEditorPropertyFields[field.index];
            if (imageEditorToggleProperty(property))
                SendMessageW(field.control,BM_SETCHECK,acceptedProperties.values[field.index]==L"1"?BST_CHECKED:BST_UNCHECKED,0);
            else edits.refresh(field.control,target,acceptedProperties.values[field.index]);
            const bool shared=property==ProjectProperty::ImageOffsetX || property==ProjectProperty::ImageOffsetY || property==ProjectProperty::ImageScale;
            EnableWindow(field.control,(!shared || acceptedProperties.sharedAvailable) &&
                (property!=ProjectProperty::Playback || acceptedProperties.values[9]==L"1"));
        }
    }
    FieldCommitResult submitProperty(PropertyField& field,const std::wstring& input,const FieldTarget& owner) {
        if (updating || closing || submitting || !window || !propertyCommit || !target.sameOwner(owner))
            return {HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"편집 대상 장면이 변경되었습니다."};
        const auto originalEpoch=epoch;
        submitting=true;FieldCommitResult result;
        try {result=propertyCommit(imageEditorPropertyFields[field.index],input);}
        catch (HRESULT code) {result={code,L"이미지 속성을 적용하지 못했습니다."};}
        catch (...) {result={E_FAIL,L"이미지 속성을 적용하지 못했습니다."};}
        submitting=false;
        if (!window || epoch!=originalEpoch || !target.sameOwner(owner))
            return {HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"편집 대상 장면이 변경되었습니다."};
        return result;
    }
    void bindProperty(PropertyField& field) {
        if (imageEditorToggleProperty(imageEditorPropertyFields[field.index])) return;
        edits.bind(field.control,[this,&field](const FieldTarget& owner,const std::wstring& input) {
            return submitProperty(field,input,owner);
        },[this,&field](HWND,const std::wstring& error) {
            if (!window || closing) return;
            field.error=error;presentStatus();
        });
    }
    ImageNineSlice previewSliceValues() const {
        auto value=acceptedSlice;
        for (const auto& field:sliceFields) {
            if (!field.control || field.property==ImageNineSliceProperty::BorderDensity) continue;
            const auto draft=sourcePixelValue(editorWindowText(field.control));
            if (!draft) continue;
            switch (field.property) {
            case ImageNineSliceProperty::Left:value.left=*draft;break;
            case ImageNineSliceProperty::Top:value.top=*draft;break;
            case ImageNineSliceProperty::Right:value.right=*draft;break;
            case ImageNineSliceProperty::Bottom:value.bottom=*draft;break;
            case ImageNineSliceProperty::Enabled:break;
            case ImageNineSliceProperty::BorderDensity:break;
            }
        }
        return value;
    }
    void paintSlicePreview(HWND control) {
        PAINTSTRUCT paint{};
        const auto dc=BeginPaint(control,&paint);
        if (!dc) return;
        RECT client{};GetClientRect(control,&client);
        FillRect(dc,&client,GetSysColorBrush(COLOR_WINDOW));
        FrameRect(dc,&client,GetSysColorBrush(COLOR_3DSHADOW));
        const auto pixels=sourceImage && hasLoadedImage?staticImagePixels(*sourceImage):PreviewPixels{};
        const auto availableWidth=std::clamp(static_cast<int>(client.right-client.left)-2*px(7),0,px(320));
        const auto availableHeight=std::max(0,static_cast<int>(client.bottom-client.top)-2*px(7));
        if (!pixels.data || !availableWidth || !availableHeight) {
            RECT label{client.left+px(8),client.top+px(8),client.right-px(8),client.bottom-px(8)};
            SetBkMode(dc,TRANSPARENT);SetTextColor(dc,GetSysColor(COLOR_GRAYTEXT));
            DrawTextW(dc,gifSource()?L"GIF 미리보기 없음":L"원본 이미지 없음",-1,&label,
                DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX);
            EndPaint(control,&paint);return;
        }
        const auto scale=std::min(double(availableWidth)/pixels.width,double(availableHeight)/pixels.height);
        const auto width=std::clamp(static_cast<int>(std::lround(pixels.width*scale)),1,availableWidth);
        const auto height=std::clamp(static_cast<int>(std::lround(pixels.height*scale)),1,availableHeight);
        const auto left=client.left+(client.right-client.left-width)/2;
        const auto top=client.top+(client.bottom-client.top-height)/2;
        std::vector<std::uint8_t> thumbnail(std::size_t(width)*height*4);
        const auto checker=std::max(1,px(8));
        for (int y=0;y<height;++y) {
            const auto sourceY=std::uint64_t(y)*pixels.height/height;
            for (int x=0;x<width;++x) {
                const auto sourceX=std::uint64_t(x)*pixels.width/width;
                const auto* source=pixels.data+sourceY*pixels.stride+sourceX*4;
                auto* destination=thumbnail.data()+(std::size_t(y)*width+x)*4;
                const auto background=((x/checker+y/checker)&1)?232:255;
                const auto remaining=255-source[3];
                for (int channel=0;channel<3;++channel)
                    destination[channel]=static_cast<std::uint8_t>(std::min(255,int(source[channel])+(background*remaining+127)/255));
                destination[3]=0;
            }
        }
        BITMAPINFO bitmap{};bitmap.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
        bitmap.bmiHeader.biWidth=width;bitmap.bmiHeader.biHeight=-height;
        bitmap.bmiHeader.biPlanes=1;bitmap.bmiHeader.biBitCount=32;bitmap.bmiHeader.biCompression=BI_RGB;
        SetDIBitsToDevice(dc,left,top,width,height,0,0,0,height,thumbnail.data(),&bitmap,DIB_RGB_COLORS);
        const RECT imageBounds{left,top,left+width,top+height};
        FrameRect(dc,&imageBounds,GetSysColorBrush(COLOR_3DSHADOW));
        const auto margins=previewSliceValues();
        const auto scaledX=[&](std::uint32_t margin) {
            return static_cast<int>(std::min<std::uint64_t>(width-1,
                (std::uint64_t(margin)*width+pixels.width/2)/pixels.width));
        };
        const auto scaledY=[&](std::uint32_t margin) {
            return static_cast<int>(std::min<std::uint64_t>(height-1,
                (std::uint64_t(margin)*height+pixels.height/2)/pixels.height));
        };
        const auto leftLine=left+scaledX(margins.left);
        const auto rightLine=left+width-1-scaledX(margins.right);
        const auto topLine=top+scaledY(margins.top);
        const auto bottomLine=top+height-1-scaledY(margins.bottom);
        const auto drawLines=[&] {
            for (const auto x:{leftLine,rightLine}) {MoveToEx(dc,x,top,nullptr);LineTo(dc,x,top+height);}
            for (const auto y:{topLine,bottomLine}) {MoveToEx(dc,left,y,nullptr);LineTo(dc,left+width,y);}
        };
        const auto outline=CreatePen(PS_SOLID,std::max(2,px(3)),RGB(255,255,255));
        const auto line=CreatePen(PS_SOLID,std::max(1,px(1)),RGB(218,30,80));
        if (outline && line) {
            const auto original=SelectObject(dc,outline);drawLines();
            SelectObject(dc,line);drawLines();SelectObject(dc,original);
        }
        if (outline) DeleteObject(outline);
        if (line) DeleteObject(line);
        EndPaint(control,&paint);
    }
    FieldCommitResult submitSlice(const ImageNineSlicePatch& patch,const FieldTarget& owner,const wchar_t* label) {
        if (updating || closing || submitting || !window) return {E_ABORT,L"현재 값을 반영할 수 없습니다."};
        if (!target.sameOwner(owner)) return {HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"편집 대상 장면이 변경되었습니다."};
        auto candidate=acceptedSlice;
        if (!applyImageNineSlicePatch(candidate,patch))
            return {E_INVALIDARG,std::wstring(label)+L": 입력한 값을 확인하세요."};
        if (gifSource() && candidate.enabled && patch.property==ImageNineSliceProperty::Enabled)
            return {E_INVALIDARG,L"GIF에는 9 슬라이스를 사용할 수 없습니다."};
        if (candidate.enabled && (!hasLoadedImage || !sourceWidth || !sourceHeight) &&
            patch.property==ImageNineSliceProperty::Enabled)
            return {E_INVALIDARG,L"9 슬라이스를 사용하려면 이미지를 먼저 불러오세요."};
        if (!gifSource() && sourceWidth && sourceHeight && !validImageNineSlice(candidate,sourceWidth,sourceHeight))
            return {E_INVALIDARG,L"좌·우 또는 상·하 경계의 합이 원본 이미지 크기보다 작아야 합니다."};
        if (slicePropertyValue(acceptedSlice,patch.property)==patch.value) {
            sliceError.clear();
            if (patch.property==ImageNineSliceProperty::Enabled) return {S_OK,{}};
            return {S_OK,{},sliceCanonical(patch.property)};
        }
        const auto originalEpoch=epoch;
        submitting=true;
        ImageNineSliceEditResult result;
        try {if (sliceCommit) result=sliceCommit(patch);}
        catch (HRESULT code) {result.code=code;}
        catch (...) {result.code=E_FAIL;}
        submitting=false;
        if (!window || epoch!=originalEpoch || !target.sameOwner(owner))
            return {HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"편집 대상 장면이 변경되었습니다."};
        if (FAILED(result.code))
            return {result.code,result.message.empty()?std::wstring(label)+L": 변경을 반영하지 못했습니다.":result.message};
        acceptedSlice=result.value.value_or(candidate);
        sliceError.clear();
        ++updating;writeSlice();--updating;
        if (slicePreview) InvalidateRect(slicePreview,nullptr,FALSE);
        if (patch.property==ImageNineSliceProperty::Enabled) return {S_OK,{}};
        return {S_OK,{},sliceCanonical(patch.property)};
    }
    void bindSlice(SliceField& field) {
        edits.bind(field.control,[this,&field](const FieldTarget& owner,const std::wstring& input) {
            if (field.property==ImageNineSliceProperty::BorderDensity) {
                const auto value=borderDensityValue(input);
                if (!value) return FieldCommitResult{E_INVALIDARG,
                    std::wstring(field.label)+L": 0부터 100까지의 숫자를 입력하세요."};
                return submitSlice({field.property,*value},owner,field.label);
            }
            const auto value=sourcePixelValue(input);
            if (!value) return FieldCommitResult{E_INVALIDARG,std::wstring(field.label)+L": 0 이상의 정수 픽셀 값을 입력하세요."};
            return submitSlice({field.property,*value},owner,field.label);
        },[this,&field](HWND,const std::wstring& error) {
            if (!window || closing) return;
            field.error=error;presentStatus();
        });
    }
    std::optional<ImageShadowValue> read(Field& field,const std::wstring* input=nullptr) {
        if (field.kind==Kind::Check) return SendMessageW(field.control,BM_GETCHECK,0,0)==BST_CHECKED;
        if (field.kind==Kind::Choice) {
            const auto selected=SendMessageW(field.control,CB_GETCURSEL,0,0);
            if (selected==0) return ImageShadowType::Original;
            if (selected==1) return ImageShadowType::Floor;
            return {};
        }
        auto value=input?*input:editorWindowText(field.control);
        if (field.kind==Kind::Color) {
            if (!value.empty() && value.front()==L'#') value.erase(value.begin());
            if (value.size()!=6) return {};
            std::uint32_t result{};
            for (const auto c:value) {
                const auto digit=c>=L'0'&&c<=L'9'?c-L'0':c>=L'a'&&c<=L'f'?c-L'a'+10:c>=L'A'&&c<=L'F'?c-L'A'+10:16;
                if (digit>=16) return {};
                result=(result<<4)|static_cast<std::uint32_t>(digit);
            }
            return result;
        }
        const auto acceptedValue=std::get<double>(imageShadowValue(accepted,field.property));
        if (value==editableNumber(acceptedValue*field.multiplier)) return acceptedValue;
        const auto number=parseEditableNumber(value);
        if (!number) return {};
        return *number/field.multiplier;
    }
    FieldCommitResult submit(Field& field,const std::optional<ImageShadowValue>& value,
        const FieldTarget& owner,FieldEditIntent intent=FieldEditIntent::Commit) {
        if (updating || closing || submitting || !window) return {E_ABORT,L"현재 값을 반영할 수 없습니다."};
        if (!target.sameOwner(owner)) return {HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"편집 대상 장면이 변경되었습니다."};
        auto candidate=accepted;
        if (!value || !applyImageShadowPatch(candidate,{field.property,*value}))
            return {E_INVALIDARG,std::wstring(field.label)+L": 입력한 값과 범위를 확인하세요."};
        // A slider may be returning from a live preview to its accepted value.
        // Let the native Preview/Commit path settle that effect before accepting it.
        if (field.kind!=Kind::Slider && imageShadowValue(accepted,field.property)==*value)
            return {S_OK,{},canonical(field)};
        const auto originalEpoch=epoch;
        submitting=true;
        ImageEditResult result;
        try {if (commit) result=commit({field.property,*value},intent);}
        catch (HRESULT code) {result.code=code;}
        catch (...) {result.code=E_FAIL;}
        submitting=false;
        if (!window || epoch!=originalEpoch || !target.sameOwner(owner))
            return {HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"편집 대상 장면이 변경되었습니다."};
        if (FAILED(result.code)) return {result.code,result.message.empty()?std::wstring(field.label)+L": 변경을 반영하지 못했습니다.":result.message};
        if (intent==FieldEditIntent::Preview) return {result.code,{}};
        const auto previousType=accepted.type;
        accepted=result.value.value_or(std::move(candidate));
        ++updating;for (auto& entry:fields) write(entry);--updating;
        if (accepted.type!=previousType) layout();
        return {S_OK,{},canonical(field)};
    }
    void bind(Field& field) {
        edits.bind(field.control,[this,&field](const FieldTarget& owner,const std::wstring& input) {
            return submit(field,read(field,&input),owner);
        },[this,&field](HWND,const std::wstring& error) {
            if (!window || closing) return;
            field.error=error;++updating;write(field);--updating;presentStatus();
        },field.kind==Kind::Slider?NativeFieldEditor::Commit([this,&field](const FieldTarget& owner,const std::wstring& input) {
            return submit(field,read(field,&input),owner,FieldEditIntent::Preview);
        }):NativeFieldEditor::Commit{},[this,&field](const FieldTarget& owner) {
            if (commit && target.sameOwner(owner)) commit({field.property,0.0},FieldEditIntent::CancelPreview);
        });
        if (field.kind==Kind::Slider || field.kind==Kind::Number) setDecimalInput(field.control);
    }
    void add(ImageShadowProperty property,Kind kind,const wchar_t* label,int rangeMax=100,double multiplier=1) {
        Field next;next.owner=this;next.property=property;next.kind=kind;next.label=label;
        next.index=static_cast<int>(fields.size());next.y=12+next.index*48;
        next.rangeMax=rangeMax;next.multiplier=multiplier;
        fields.push_back(next);auto& field=fields.back();
        const auto id=1000+field.index;
        field.caption=child(L"STATIC",label,SS_LEFT|SS_NOPREFIX,0,body);
        if (kind==Kind::Check) {
            field.control=child(L"BUTTON",label,WS_TABSTOP|BS_AUTOCHECKBOX,id,body);
            ShowWindow(field.caption,SW_HIDE);
        } else if (kind==Kind::Choice) {
            field.control=child(L"COMBOBOX",L"",WS_TABSTOP|CBS_DROPDOWNLIST|WS_VSCROLL,id,body);
            SendMessageW(field.control,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"원본 그림자"));
            SendMessageW(field.control,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"바닥 그림자"));
        } else {
            field.control=child(L"EDIT",L"",WS_TABSTOP|ES_AUTOHSCROLL,id,body);
            SendMessageW(field.control,EM_SETLIMITTEXT,64,0);
            if (kind==Kind::Color) field.button=child(L"BUTTON",L"색상 선택…",WS_TABSTOP|BS_PUSHBUTTON,3000+id,body);
            else if (kind==Kind::Slider) {
                field.slider=child(TRACKBAR_CLASSW,L"",WS_TABSTOP|TBS_HORZ|TBS_NOTICKS,2000+id,body);
                SendMessageW(field.slider,TBM_SETRANGEMIN,FALSE,0);
                SendMessageW(field.slider,TBM_SETRANGEMAX,FALSE,rangeMax);
                SendMessageW(field.slider,TBM_SETPAGESIZE,0,rangeMax>100?10:5);
                SetWindowSubclass(field.slider,fieldProcedure,1,reinterpret_cast<DWORD_PTR>(&field));
            }
        }
        SetWindowSubclass(field.control,fieldProcedure,1,reinterpret_cast<DWORD_PTR>(&field));
        if (kind!=Kind::Check && kind!=Kind::Choice) bind(field);
    }
    void createControls() {
        fields.reserve(12);
        tabs=child(WC_TABCONTROLW,L"",WS_TABSTOP|TCS_FOCUSNEVER,tabId,window);
        for (const auto* title:{L"이미지",L"속성",L"그림자",L"9 슬라이스"}) {
            TCITEMW item{};item.mask=TCIF_TEXT;item.pszText=const_cast<wchar_t*>(title);
            TabCtrl_InsertItem(tabs,TabCtrl_GetItemCount(tabs),&item);
        }
        body=CreateWindowExW(WS_EX_CONTROLPARENT,L"STATIC",L"이미지 옵션",WS_CHILD|WS_VISIBLE|WS_CLIPCHILDREN|WS_VSCROLL,
            0,0,1,1,window,nullptr,GetModuleHandleW(nullptr),nullptr);
        SetWindowSubclass(body,bodyProcedure,1,reinterpret_cast<DWORD_PTR>(this));
        fileLabel=child(L"STATIC",imageLabel.c_str(),SS_LEFT|SS_NOPREFIX,0,body);
        openLocationButton=child(L"BUTTON",L"대상 위치 열기",WS_TABSTOP|BS_PUSHBUTTON,openLocationId,body);
        EnableWindow(openLocationButton,openLocation && !acceptedProperties.values[0].empty());
        fileButton=child(L"BUTTON",L"이미지 불러오기…",WS_TABSTOP|BS_PUSHBUTTON,fileId,body);
        resetSizeButton=child(L"BUTTON",L"이 이미지 비율로 초기화",WS_TABSTOP|BS_PUSHBUTTON,resetSizeId,body);
        EnableWindow(resetSizeButton,hasLoadedImage);
        filterLabel=child(L"STATIC",L"이미지 축소 방식",SS_LEFT|SS_NOPREFIX,0,body);
        filterSelect=child(L"COMBOBOX",L"",WS_TABSTOP|CBS_DROPDOWNLIST|WS_VSCROLL,filterId,body);
        SendMessageW(filterSelect,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"부드럽게 축소 (일반 이미지)"));
        SendMessageW(filterSelect,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"원본 픽셀 유지 (픽셀아트)"));
        SendMessageW(filterSelect,CB_SETCURSEL,acceptedFilter==ImageFilterMode::Nearest?1:0,0);
        filterHint=child(L"STATIC",L"16/64 픽셀 고정 격자는 항상 원본 픽셀을 유지합니다.",SS_LEFT|SS_NOPREFIX,0,body);
        imageEnable=child(L"BUTTON",L"이미지 컴포넌트 활성화",WS_TABSTOP|BS_AUTOCHECKBOX,imageEnableId,body);
        constexpr std::array<const wchar_t*,imageEditorPropertyFields.size()> propertyLabels{
            L"이미지 경로",L"X 오프셋 (DIP)",L"Y 오프셋 (DIP)",L"배율 오프셋",L"Crop 상 (0~1)",L"Crop 하 (0~1)",
            L"Crop 좌 (0~1)",L"Crop 우 (0~1)",L"픽셀 격자 (0/16/64)",L"동적 재생",L"재생 배속",L"좌우 반전",L"상하 반전"};
        for (std::size_t index=0;index<propertyFields.size();++index) {
            auto& field=propertyFields[index];field.index=index;
            field.caption=child(L"STATIC",propertyLabels[index],SS_LEFT|SS_NOPREFIX,0,body);
            const bool toggle=imageEditorToggleProperty(imageEditorPropertyFields[index]);
            field.control=child(toggle?L"BUTTON":L"EDIT",toggle?propertyLabels[index]:L"",
                WS_TABSTOP|(toggle?BS_AUTOCHECKBOX:ES_AUTOHSCROLL),7000+static_cast<int>(index),body);
            if (!toggle) {
                SendMessageW(field.control,EM_SETLIMITTEXT,index==0?32767:64,0);
                bindProperty(field);
                if (index!=0 && imageEditorPropertyFields[index]!=ProjectProperty::ImagePixelGrid) setDecimalInput(field.control);
            }
        }
        sliceEnable=child(L"BUTTON",L"9 슬라이스 사용",WS_TABSTOP|BS_AUTOCHECKBOX,sliceEnableId,body);
        sliceSourceLabel=child(L"STATIC",L"",SS_LEFT|SS_NOPREFIX,0,body);
        sliceHint=child(L"STATIC",L"밀도 1은 작은 대상에서도 모서리 비율을 유지합니다. 낮추면 더 둥글고, 높이면 얇아집니다. 한 축이 꽉 차면 모서리 비율이 달라질 수 있습니다.",SS_LEFT|SS_NOPREFIX,0,body);
        slicePreviewLabel=child(L"STATIC",L"경계 미리보기",SS_LEFT|SS_NOPREFIX,0,body);
        slicePreview=child(L"STATIC",L"",SS_NOPREFIX,0,body);
        SetWindowSubclass(slicePreview,slicePreviewProcedure,1,reinterpret_cast<DWORD_PTR>(this));
        constexpr std::array properties{
            std::pair{ImageNineSliceProperty::Left,L"왼쪽 경계 (px)"},
            std::pair{ImageNineSliceProperty::Top,L"위쪽 경계 (px)"},
            std::pair{ImageNineSliceProperty::Right,L"오른쪽 경계 (px)"},
            std::pair{ImageNineSliceProperty::Bottom,L"아래쪽 경계 (px)"},
            std::pair{ImageNineSliceProperty::BorderDensity,L"모서리 밀도 배율"}};
        for (std::size_t i=0;i<sliceFields.size();++i) {
            auto& field=sliceFields[i];field.property=properties[i].first;field.label=properties[i].second;
            field.caption=child(L"STATIC",field.label,SS_LEFT|SS_NOPREFIX,0,body);
            field.control=child(L"EDIT",L"",WS_TABSTOP|ES_AUTOHSCROLL,6000+static_cast<int>(i),body);
            SendMessageW(field.control,EM_SETLIMITTEXT,field.property==ImageNineSliceProperty::BorderDensity?32:16,0);
            bindSlice(field);
            if (field.property==ImageNineSliceProperty::BorderDensity) setDecimalInput(field.control);
        }
        hint=child(L"STATIC",helpText,SS_LEFT|SS_NOPREFIX,0,window);
        closeButton=child(L"BUTTON",L"닫기",WS_TABSTOP|BS_PUSHBUTTON,closeId,window);
        copyPropertiesButton=child(L"BUTTON",L"속성 복사",WS_TABSTOP|BS_PUSHBUTTON,copyPropertiesId,window);
        pastePropertiesButton=child(L"BUTTON",L"속성 붙여넣기",WS_TABSTOP|BS_PUSHBUTTON,pastePropertiesId,window);
        selectionPrompt=child(L"STATIC",L"이미지 객체를 선택해주세요",SS_CENTER|SS_NOPREFIX,0,window);
        ShowWindow(selectionPrompt,SW_HIDE);
        add(ImageShadowProperty::Enabled,Kind::Check,L"이미지 그림자 사용");
        add(ImageShadowProperty::Type,Kind::Choice,L"그림자 유형");
        add(ImageShadowProperty::Color,Kind::Color,L"그림자 색 (#RRGGBB)");
        add(ImageShadowProperty::Opacity,Kind::Slider,L"그림자 불투명도 (%)",100,100);
        add(ImageShadowProperty::Blur,Kind::Slider,L"그림자 흐림 반경 (DIP)",128);
        add(ImageShadowProperty::Angle,Kind::Slider,L"그림자 각도 (0° →, 90° ↓)",fullTurnDegrees);
        add(ImageShadowProperty::Distance,Kind::Slider,L"그림자 거리 (DIP)",128);
        add(ImageShadowProperty::Spread,Kind::Slider,L"그림자 확장 (DIP)",128);
        floorTitle=child(L"STATIC",L"바닥 세부 옵션 · 개발 (권장: 20% / 4 DIP / 0%)",SS_LEFT|SS_NOPREFIX,0,body);
        add(ImageShadowProperty::FloorContactFraction,Kind::Number,L"하단 감지 범위 (%)",100,100);
        add(ImageShadowProperty::FloorThickness,Kind::Number,L"윤곽 두께 (DIP)");
        add(ImageShadowProperty::FloorAlphaThreshold,Kind::Number,L"알파 감지 기준 (%)",100,100);
        add(ImageShadowProperty::FloorFill,Kind::Check,L"빈틈 채우기");
        ++updating;for (auto& field:fields) write(field);writeSlice();--updating;
        setFont();layout();
    }
    void setFont() {
        const auto next=CreateFontW(-MulDiv(10,static_cast<int>(dpi),72),0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,
            DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,DEFAULT_QUALITY,DEFAULT_PITCH,L"Segoe UI");
        if (!next) return;
        for (auto control:{tabs,fileLabel,openLocationButton,fileButton,resetSizeButton,filterLabel,filterSelect,filterHint,copyPropertiesButton,pastePropertiesButton,
                           sliceEnable,sliceSourceLabel,sliceHint,slicePreviewLabel,hint,closeButton,selectionPrompt}) if (control)
            SendMessageW(control,WM_SETFONT,reinterpret_cast<WPARAM>(next),TRUE);
        for (auto& field:fields) for (auto control:{field.caption,field.control,field.slider,field.button}) if (control)
            SendMessageW(control,WM_SETFONT,reinterpret_cast<WPARAM>(next),TRUE);
        for (auto& field:sliceFields) for (auto control:{field.caption,field.control}) if (control)
            SendMessageW(control,WM_SETFONT,reinterpret_cast<WPARAM>(next),TRUE);
        if (imageEnable) SendMessageW(imageEnable,WM_SETFONT,reinterpret_cast<WPARAM>(next),TRUE);
        if (floorTitle) SendMessageW(floorTitle,WM_SETFONT,reinterpret_cast<WPARAM>(next),TRUE);
        for (auto& field:propertyFields) for (auto control:{field.caption,field.control}) if (control)
            SendMessageW(control,WM_SETFONT,reinterpret_cast<WPARAM>(next),TRUE);
        if (font) DeleteObject(font);font=next;
    }
    void refreshClipboard() {
        if (!copyPropertiesButton || !pastePropertiesButton) return;
        ShowWindow(copyPropertiesButton,clipboard.copy && !promptVisible?SW_SHOWNA:SW_HIDE);
        ShowWindow(pastePropertiesButton,clipboard.paste && !promptVisible?SW_SHOWNA:SW_HIDE);
        SetWindowTextW(copyPropertiesButton,clipboard.copyLabel.c_str());SetWindowTextW(pastePropertiesButton,clipboard.pasteLabel.c_str());
        EnableWindow(pastePropertiesButton,clipboard.paste && clipboard.canPaste && clipboard.canPaste());
    }
    void layout() {
        if (!window || !body) return;
        const auto [width,height]=editorClientSizeDip(window,dpi);
        if (promptVisible) {
            for (auto control:{tabs,body,hint,closeButton,copyPropertiesButton,pastePropertiesButton}) ShowWindow(control,SW_HIDE);
            MoveWindow(selectionPrompt,px(16),px(16),px(width-32),px(std::max(32,height-32)),TRUE);
            ShowWindow(selectionPrompt,SW_SHOW);
            return;
        }
        ShowWindow(selectionPrompt,SW_HIDE);
        for (auto control:{tabs,body,hint,closeButton}) ShowWindow(control,SW_SHOW);
        MoveWindow(tabs,px(12),px(10),px(width-24),px(30),TRUE);
        const int clipboardHeight=clipboard.copy?38:0;
        refreshClipboard();
        MoveWindow(copyPropertiesButton,px(16),px(48),px(134),px(30),TRUE);
        MoveWindow(pastePropertiesButton,px(160),px(48),px(170),px(30),TRUE);
        MoveWindow(body,px(12),px(48+clipboardHeight),px(width-24),px(std::max(60,height-120-clipboardHeight)),TRUE);
        MoveWindow(hint,px(16),px(height-62),px(std::max(160,width-132)),px(48),TRUE);
        MoveWindow(closeButton,px(width-108),px(height-54),px(92),px(32),TRUE);
        const bool imagePage=page==0,propertiesPage=page==1,shadowPage=page==2,slicePage=page==3;
        ShowWindow(imageEnable,propertiesPage?SW_SHOW:SW_HIDE);
        MoveWindow(imageEnable,px(16),px(12),px(width-72),px(28),TRUE);
        for (auto& field:propertyFields) {
            ShowWindow(field.caption,propertiesPage && !imageEditorToggleProperty(imageEditorPropertyFields[field.index])?SW_SHOW:SW_HIDE);
            ShowWindow(field.control,propertiesPage?SW_SHOW:SW_HIDE);
        }
        MoveWindow(propertyFields[0].caption,px(16),px(57),px(120),px(25),TRUE);
        MoveWindow(propertyFields[0].control,px(140),px(52),px(std::max(100,width-188)),px(28),TRUE);
        constexpr std::array<std::size_t,12> propertyOrder{1,2,3,8,11,12,4,5,6,7,9,10};
        const auto propertyColumn=(width-88)/2;
        for (std::size_t slot=0;slot<propertyOrder.size();++slot) {
            auto& field=propertyFields[propertyOrder[slot]];
            const auto x=16+static_cast<int>(slot%2)*(propertyColumn+16),y=96+static_cast<int>(slot/2)*38;
            MoveWindow(field.caption,px(x),px(y+5),px(120),px(25),TRUE);
            MoveWindow(field.control,px(imageEditorToggleProperty(imageEditorPropertyFields[field.index])?x:x+124),px(y),
                px(imageEditorToggleProperty(imageEditorPropertyFields[field.index])?propertyColumn:std::max(60,propertyColumn-124)),px(28),TRUE);
        }
        for (auto control:{fileLabel,openLocationButton,fileButton,resetSizeButton,filterLabel,filterSelect,filterHint})
            ShowWindow(control,imagePage?SW_SHOW:SW_HIDE);
        MoveWindow(fileLabel,px(16),px(16),px(std::max(100,width-236)),px(72),TRUE);
        MoveWindow(openLocationButton,px(width-204),px(16),px(148),px(32),TRUE);
        MoveWindow(fileButton,px(16),px(104),px(160),px(32),TRUE);
        MoveWindow(resetSizeButton,px(16),px(144),px(192),px(32),TRUE);
        MoveWindow(filterLabel,px(16),px(184),px(width-72),px(25),TRUE);
        MoveWindow(filterSelect,px(16),px(214),px(std::min(320,width-72)),px(180),TRUE);
        MoveWindow(filterHint,px(16),px(258),px(width-72),px(36),TRUE);
        for (auto control:{sliceEnable,sliceSourceLabel,sliceHint,slicePreviewLabel,slicePreview})
            ShowWindow(control,slicePage?SW_SHOW:SW_HIDE);
        MoveWindow(sliceEnable,px(16),px(16),px(width-72),px(28),TRUE);
        MoveWindow(sliceSourceLabel,px(16),px(54),px(width-72),px(26),TRUE);
        MoveWindow(sliceHint,px(16),px(84),px(width-72),px(40),TRUE);
        MoveWindow(slicePreviewLabel,px(340),px(128),px(std::max(120,width-372)),px(24),TRUE);
        MoveWindow(slicePreview,px(340),px(154),px(std::max(120,width-372)),px(140),TRUE);
        for (std::size_t i=0;i<sliceFields.size();++i) {
            auto& field=sliceFields[i];
            ShowWindow(field.caption,slicePage?SW_SHOW:SW_HIDE);
            ShowWindow(field.control,slicePage?SW_SHOW:SW_HIDE);
            const auto y=128+static_cast<int>(i)*40;
            MoveWindow(field.caption,px(16),px(y+4),px(180),px(26),TRUE);
            MoveWindow(field.control,px(204),px(y),px(112),px(28),TRUE);
        }
        const int labelWidth=194,x=204,margin=12;
        const auto available=width-24;
        const auto inputWidth=std::max(80,available-x-margin);
        const bool floorOptions=shadowPage && accepted.type==ImageShadowType::Floor;
        ShowWindow(floorTitle,floorOptions?SW_SHOW:SW_HIDE);
        MoveWindow(floorTitle,px(16),px(394),px(width-72),px(24),TRUE);
        for (auto& field:fields) {
            const bool floorField=field.property>=ImageShadowProperty::FloorContactFraction;
            const bool visible=floorField?floorOptions:shadowPage;
            const auto show=visible?SW_SHOW:SW_HIDE;
            if (field.kind!=Kind::Check) ShowWindow(field.caption,show);
            for (auto control:{field.control,field.slider,field.button}) if (control) ShowWindow(control,show);
            if (!visible) continue;
            if (floorField) {
                const auto slot=static_cast<int>(field.property)-static_cast<int>(ImageShadowProperty::FloorContactFraction);
                const auto fx=16+(slot%2)*(propertyColumn+16),fy=430+(slot/2)*46;
                MoveWindow(field.caption,px(fx),px(fy+5),px(148),px(25),TRUE);
                MoveWindow(field.control,px(field.kind==Kind::Check?fx:fx+156),px(fy),
                    px(field.kind==Kind::Check?propertyColumn:std::max(60,propertyColumn-156)),px(28),TRUE);
                continue;
            }
            const auto y=field.y;
            MoveWindow(field.caption,px(4),px(y+5),px(labelWidth),px(25),TRUE);
            if (field.kind==Kind::Check) MoveWindow(field.control,px(x),px(y),px(inputWidth),px(28),TRUE);
            else if (field.kind==Kind::Choice) MoveWindow(field.control,px(x),px(y),px(inputWidth),px(180),TRUE);
            else if (field.kind==Kind::Color) {
                MoveWindow(field.control,px(x),px(y),px(std::max(80,inputWidth-128)),px(28),TRUE);
                MoveWindow(field.button,px(available-margin-116),px(y),px(116),px(28),TRUE);
            } else {
                MoveWindow(field.control,px(x),px(y),px(96),px(28),TRUE);
                MoveWindow(field.slider,px(x+108),px(y),px(std::max(40,inputWidth-108)),px(30),TRUE);
            }
        }
        const auto contentHeight=shadowPage?(floorOptions?520:388):slicePage?344:propertiesPage?342:300;
        const auto viewport=std::max(60,height-120);
        scrollDip=std::clamp(scrollDip,0,std::max(0,contentHeight-viewport));
        SCROLLINFO scrolling{sizeof(scrolling),SIF_RANGE|SIF_PAGE|SIF_POS,0,contentHeight-1,static_cast<UINT>(viewport),scrollDip,0};
        SetScrollInfo(body,SB_VERT,&scrolling,TRUE);
        if (scrollDip) ScrollWindowEx(body,0,-px(scrollDip),nullptr,nullptr,nullptr,nullptr,SW_SCROLLCHILDREN|SW_INVALIDATE|SW_ERASE);
    }
    void scrollBody(int code,int wheel=0) {
        if (!window || !body || promptVisible) return;
        SCROLLINFO info{sizeof(info),SIF_ALL};
        if (!GetScrollInfo(body,SB_VERT,&info)) return;
        auto next=scrollDip;
        if (wheel) next-=MulDiv(wheel,48,WHEEL_DELTA);
        else switch (code) {
        case SB_LINEUP:next-=24;break;
        case SB_LINEDOWN:next+=24;break;
        case SB_PAGEUP:next-=static_cast<int>(info.nPage);break;
        case SB_PAGEDOWN:next+=static_cast<int>(info.nPage);break;
        case SB_THUMBPOSITION:case SB_THUMBTRACK:next=info.nTrackPos;break;
        case SB_TOP:next=0;break;
        case SB_BOTTOM:next=info.nMax;break;
        default:return;
        }
        next=std::clamp(next,0,std::max(0,info.nMax-static_cast<int>(info.nPage)+1));
        if (next!=scrollDip) {scrollDip=next;layout();}
    }
    void flushFocused() {
        if (auto* field=find(GetFocus())) {
            if (field->kind!=Kind::Check) edits.finishGesture(field->control);
        } else if (auto* sliceField=findSlice(GetFocus())) edits.finishGesture(sliceField->control);
        else if (auto* propertyField=findProperty(GetFocus())) edits.finishGesture(propertyField->control);
    }
    void destroy(bool flush) {
        if (!window || closing) return;
        if (flush) flushFocused();
        if (!window) return;
        ++epoch;closing=true;edits.clear();DestroyWindow(window);closing=false;
    }
    void chooseColor(Field& field) {
        const auto originalWindow=window;
        const auto originalEpoch=epoch;
        static std::array<COLORREF,16> custom{};
        const auto rgb=accepted.color;
        CHOOSECOLORW chooser{sizeof(chooser)};chooser.hwndOwner=window;chooser.lpCustColors=custom.data();
        chooser.rgbResult=RGB((rgb>>16)&255,(rgb>>8)&255,rgb&255);chooser.Flags=CC_FULLOPEN|CC_RGBINIT;
        if (!ChooseColorW(&chooser) || window!=originalWindow || epoch!=originalEpoch) return;
        const auto value=(std::uint32_t(GetRValue(chooser.rgbResult))<<16)|(std::uint32_t(GetGValue(chooser.rgbResult))<<8)|GetBValue(chooser.rgbResult);
        ++updating;SetWindowTextW(field.control,editorColorText(value).c_str());--updating;
        SendMessageW(field.control,EM_SETMODIFY,TRUE,0);edits.commit(field.control);
    }
    void finish(Field& field) {
        if (updating || closing || !window) return;
        FieldCommitResult result;
        if (field.kind==Kind::Check || field.kind==Kind::Choice) result=submit(field,read(field),target);
        else {edits.commit(field.control);return;}
        field.error=FAILED(result.code)?result.message:std::wstring{};
        if (FAILED(result.code)) {++updating;write(field);--updating;}
        presentStatus();
    }
    void sliderDraft(Field& field) {
        if (updating) return;
        const auto position=SendMessageW(field.slider,TBM_GETPOS,0,0);
        if (position==field.sliderPosition) return;
        field.sliderPosition=static_cast<int>(position);
        ++updating;SetWindowTextW(field.control,editableNumber(static_cast<double>(position)).c_str());--updating;
        SendMessageW(field.control,EM_SETMODIFY,TRUE,0);edits.preview(field.control);
    }
    void onCommand(WPARAM wp,LPARAM lp) {
        if (updating || closing || !window) return;
        const auto id=LOWORD(wp),notification=HIWORD(wp);
        if (id==closeId && notification==BN_CLICKED) {destroy(true);return;}
        if ((id==copyPropertiesId || id==pastePropertiesId) && notification==BN_CLICKED) {
            const bool paste=id==pastePropertiesId;
            if (!paste) flushFocused();
            const auto callback=paste?clipboard.paste:clipboard.copy;
            if (!callback || !window) return;
            const auto originalWindow=window;std::wstring error;
            try {error=callback();} catch (...) {error=L"컴포넌트 속성을 처리하지 못했습니다.";}
            if (window!=originalWindow) return;
            refreshClipboard();
            if (!error.empty()) message(error);
            else SetWindowTextW(hint,paste?L"컴포넌트 속성 붙여넣음 · 저장 상태는 상단에서 확인하세요.":L"컴포넌트 속성 복사됨");
            return;
        }
        if (id==openLocationId && notification==BN_CLICKED) {
            const auto originalWindow=window;
            const auto originalEpoch=epoch;
            FieldCommitResult result{E_FAIL,L"이미지 원본 위치를 열지 못했습니다."};
            try {if (openLocation) result=openLocation();}
            catch (HRESULT code) {result.code=code;} catch (...) {result.code=E_FAIL;}
            if (window==originalWindow && epoch==originalEpoch) {
                if (FAILED(result.code)) message(result.message.empty()?L"이미지 원본 위치를 열지 못했습니다.":result.message);
                else presentStatus();
            }
            return;
        }
        if (id==fileId && notification==BN_CLICKED) {
            const auto originalWindow=window;
            const auto originalEpoch=epoch;
            ImageEditResult result;try {if (choose) result=choose();} catch (HRESULT code) {result.code=code;} catch (...) {result.code=E_FAIL;}
            if (window==originalWindow && epoch==originalEpoch && FAILED(result.code)) message(result.message.empty()?L"이미지를 불러오지 못했습니다.":result.message);
            return;
        }
        if (id==resetSizeId && notification==BN_CLICKED) {
            const auto originalWindow=window;
            const auto originalEpoch=epoch;
            submitting=true;
            ImageEditResult result;try {if (resetSize) result=resetSize();} catch (HRESULT code) {result.code=code;} catch (...) {result.code=E_FAIL;}
            submitting=false;
            if (window==originalWindow && epoch==originalEpoch && FAILED(result.code))
                message(result.message.empty()?L"원본 이미지 비율을 적용하지 못했습니다.":result.message);
            return;
        }
        if (id==imageEnableId && notification==BN_CLICKED && reinterpret_cast<HWND>(lp)==imageEnable) {
            const auto originalEpoch=epoch;submitting=true;FieldCommitResult result{E_FAIL,L"이미지 활성화를 적용하지 못했습니다."};
            try {if (enabledCommit) result=enabledCommit(SendMessageW(imageEnable,BM_GETCHECK,0,0)==BST_CHECKED);}
            catch (HRESULT code) {result.code=code;} catch (...) {result.code=E_FAIL;}
            submitting=false;
            if (!window || epoch!=originalEpoch) return;
            ++updating;writeProperties();--updating;
            if (FAILED(result.code)) message(result.message);else presentStatus();
            return;
        }
        if (auto* field=findProperty(reinterpret_cast<HWND>(lp))) {
            if (imageEditorToggleProperty(imageEditorPropertyFields[field->index]) && notification==BN_CLICKED) {
                const auto originalEpoch=epoch;
                const auto result=submitProperty(*field,SendMessageW(field->control,BM_GETCHECK,0,0)==BST_CHECKED?L"1":L"0",target);
                if (!window || epoch!=originalEpoch) return;
                field->error=FAILED(result.code)?result.message:std::wstring{};
                ++updating;writeProperties();--updating;presentStatus();
            }
            return;
        }
        if (id==sliceEnableId && notification==BN_CLICKED && reinterpret_cast<HWND>(lp)==sliceEnable) {
            const auto enabled=SendMessageW(sliceEnable,BM_GETCHECK,0,0)==BST_CHECKED;
            const auto originalWindow=window;
            const auto originalEpoch=epoch;
            const auto result=submitSlice({ImageNineSliceProperty::Enabled,enabled},target,L"9 슬라이스 사용");
            if (window!=originalWindow || epoch!=originalEpoch) return;
            sliceError=FAILED(result.code)?result.message:std::wstring{};
            ++updating;writeSlice();--updating;presentStatus();
            return;
        }
        if (id==filterId && notification==CBN_SELCHANGE && reinterpret_cast<HWND>(lp)==filterSelect) {
            const auto selected=SendMessageW(filterSelect,CB_GETCURSEL,0,0);
            if (selected!=0 && selected!=1) return;
            const auto mode=selected==1?ImageFilterMode::Nearest:ImageFilterMode::Smooth;
            if (mode==acceptedFilter) return;
            const auto originalWindow=window;
            const auto originalEpoch=epoch;
            submitting=true;
            ImageFilterEditResult result;
            try {if (filterCommit) result=filterCommit(mode);} catch (HRESULT code) {result.code=code;} catch (...) {result.code=E_FAIL;}
            submitting=false;
            if (window!=originalWindow || epoch!=originalEpoch) return;
            if (FAILED(result.code)) message(result.message.empty()?L"이미지 축소 방식을 적용하지 못했습니다.":result.message);
            else acceptedFilter=result.value.value_or(mode);
            ++updating;SendMessageW(filterSelect,CB_SETCURSEL,acceptedFilter==ImageFilterMode::Nearest?1:0,0);--updating;
            return;
        }
        if (auto* field=findSlice(reinterpret_cast<HWND>(lp))) {
            if (notification==EN_CHANGE && slicePreview && field->property!=ImageNineSliceProperty::BorderDensity)
                InvalidateRect(slicePreview,nullptr,FALSE);
            return;
        }
        auto* field=find(reinterpret_cast<HWND>(lp));if (!field) return;
        if (reinterpret_cast<HWND>(lp)==field->button && notification==BN_CLICKED) {chooseColor(*field);return;}
        if (field->kind==Kind::Check && notification==BN_CLICKED) finish(*field);
        if (field->kind==Kind::Choice && notification==CBN_SELCHANGE) finish(*field);
    }
    static LRESULT CALLBACK fieldProcedure(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR,DWORD_PTR data) {
        auto& field=*reinterpret_cast<Field*>(data);auto& self=*field.owner;
        if (field.kind==Kind::Slider && hwnd==field.slider) {
            if (msg==WM_LBUTTONDOWN) {
                field.pointer=true;field.heldKeys.clear();self.edits.beginGesture(field.control);
            }
            if (msg==WM_KEYDOWN && adjustmentKey(wp)) {
                field.heldKeys.insert(wp);self.edits.beginGesture(field.control);
            }
            if (msg==WM_KEYDOWN && (wp==VK_RETURN || wp==VK_ESCAPE)) {
                field.pointer=false;field.heldKeys.clear();
                if (GetCapture()==hwnd) ReleaseCapture();
                if (wp==VK_ESCAPE) self.edits.cancel(field.control);
                else self.edits.finishGesture(field.control);
                return 0;
            }
            if (msg==WM_LBUTTONUP || msg==WM_CAPTURECHANGED) {
                const auto originalEpoch=self.epoch;
                const auto result=DefSubclassProc(hwnd,msg,wp,lp);
                if (self.epoch==originalEpoch && field.pointer) {field.pointer=false;self.edits.finishGesture(field.control);}
                return result;
            }
            if (msg==WM_KEYUP && adjustmentKey(wp)) {
                const auto originalEpoch=self.epoch;
                const auto result=DefSubclassProc(hwnd,msg,wp,lp);
                if (self.epoch==originalEpoch) {
                    field.heldKeys.erase(wp);
                    if (field.heldKeys.empty()) self.edits.finishGesture(field.control);
                }
                return result;
            }
            if (msg==WM_MOUSEWHEEL) {
                self.edits.wheel(field.control);return DefSubclassProc(hwnd,msg,wp,lp);
            }
            if (msg==WM_KILLFOCUS) {
                const auto originalEpoch=self.epoch;
                field.pointer=false;field.heldKeys.clear();self.edits.finishGesture(field.control);
                if (self.epoch!=originalEpoch) return 0;
            }
        }
        if (msg==WM_NCDESTROY) RemoveWindowSubclass(hwnd,fieldProcedure,1);
        return DefSubclassProc(hwnd,msg,wp,lp);
    }
    static LRESULT CALLBACK slicePreviewProcedure(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR,DWORD_PTR data) {
        auto& self=*reinterpret_cast<Impl*>(data);
        if (msg==WM_PAINT) {self.paintSlicePreview(hwnd);return 0;}
        if (msg==WM_ERASEBKGND) return 1;
        if (msg==WM_NCDESTROY) RemoveWindowSubclass(hwnd,slicePreviewProcedure,1);
        return DefSubclassProc(hwnd,msg,wp,lp);
    }
    static LRESULT CALLBACK bodyProcedure(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR,DWORD_PTR data) {
        auto& self=*reinterpret_cast<Impl*>(data);
        if (msg==WM_VSCROLL) {self.scrollBody(LOWORD(wp));return 0;}
        if (msg==WM_MOUSEWHEEL) {self.scrollBody(0,GET_WHEEL_DELTA_WPARAM(wp));return 0;}
        if (msg==WM_COMMAND) {self.onCommand(wp,lp);return 0;}
        if (msg==WM_HSCROLL) {
            if (auto* field=self.find(reinterpret_cast<HWND>(lp));field && field->slider==reinterpret_cast<HWND>(lp)) {
                if (LOWORD(wp)!=TB_ENDTRACK) self.sliderDraft(*field);
            }
            return 0;
        }
        if (msg==WM_NOTIFY) {
            const auto* notify=reinterpret_cast<NMHDR*>(lp);
            if (notify && notify->code==NM_RELEASEDCAPTURE)
                if (auto* field=self.find(notify->hwndFrom);field && field->pointer) {
                    field->pointer=false;self.edits.finishGesture(field->control);
                }
            return 0;
        }
        if (msg==WM_NCDESTROY) RemoveWindowSubclass(hwnd,bodyProcedure,1);
        return DefSubclassProc(hwnd,msg,wp,lp);
    }
    static LRESULT CALLBACK procedure(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp) {
        auto* self=reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
        if (msg==WM_NCCREATE) {
            self=static_cast<Impl*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
            SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));self->window=hwnd;
        }
        if (!self) return DefWindowProcW(hwnd,msg,wp,lp);
        switch (msg) {
        case WM_CREATE:self->dpi=GetDpiForWindow(hwnd);self->createControls();return 0;
        case WM_SIZE:self->layout();return 0;
        case WM_DPICHANGED: {
            self->dpi=HIWORD(wp);const auto* bounds=reinterpret_cast<RECT*>(lp);
            SetWindowPos(hwnd,nullptr,bounds->left,bounds->top,bounds->right-bounds->left,bounds->bottom-bounds->top,SWP_NOZORDER|SWP_NOACTIVATE);
            self->setFont();self->layout();return 0;
        }
        case WM_GETMINMAXINFO: {
            RECT minimum{0,0,0,self->px(520)};
            AdjustWindowRectExForDpi(&minimum,WS_OVERLAPPEDWINDOW|WS_CLIPCHILDREN,FALSE,WS_EX_CONTROLPARENT,self->dpi);
            auto* info=reinterpret_cast<MINMAXINFO*>(lp);
            info->ptMinTrackSize={self->px(520),minimum.bottom-minimum.top};return 0;
        }
        case WM_ACTIVATE:self->refreshClipboard();return 0;
        case WM_COMMAND:self->onCommand(wp,lp);return 0;
        case WM_MOUSEWHEEL:self->scrollBody(0,GET_WHEEL_DELTA_WPARAM(wp));return 0;
        case WM_NOTIFY: {
            const auto* notify=reinterpret_cast<NMHDR*>(lp);
            if (notify && notify->hwndFrom==self->tabs && notify->code==TCN_SELCHANGE) {
                self->flushFocused();if (!self->window) return 0;
                SetFocus(self->tabs);self->page=TabCtrl_GetCurSel(self->tabs);self->scrollDip=0;self->layout();self->presentStatus();
            }
            return 0;
        }
        case WM_CLOSE:self->destroy(true);return 0;
        case WM_NCDESTROY:
            self->window=self->tabs=self->body=self->fileLabel=self->fileButton=self->resetSizeButton=self->filterLabel=self->filterSelect=self->filterHint=self->hint=self->closeButton=self->selectionPrompt=nullptr;
            self->sliceEnable=self->sliceSourceLabel=self->sliceHint=self->slicePreviewLabel=self->slicePreview=nullptr;
            self->openLocationButton=nullptr;
            self->copyPropertiesButton=self->pastePropertiesButton=nullptr;self->clipboard={};
            for (auto& field:self->sliceFields) field.caption=field.control=nullptr;
            self->imageEnable=nullptr;
            self->floorTitle=nullptr;
            for (auto& field:self->propertyFields) field.caption=field.control=nullptr;
            self->sourceImage.reset();
            self->edits.clear();if (self->font) {DeleteObject(self->font);self->font=nullptr;}
            SetWindowLongPtrW(hwnd,GWLP_USERDATA,0);break;
        }
        return DefWindowProcW(hwnd,msg,wp,lp);
    }
};

ImageEditor::ImageEditor():impl_(std::make_unique<Impl>()) {}
ImageEditor::~ImageEditor() {if (impl_) impl_->destroy(false);}
void ImageEditor::open(HWND owner,const FieldTarget& target,const ImageShadow& value,ImageFilterMode filterMode,
    const ImageNineSlice& nineSlice,const ImageEditorProperties& properties,unsigned sourceWidth,unsigned sourceHeight,
    std::shared_ptr<const DecodedImage> sourceImage,
    std::wstring imageLabel,bool hasLoadedImage,CommitHandler commit,FilterHandler filterCommit,
    NineSliceHandler sliceCommit,ChooseHandler choose,SizeHandler resetSize,PropertyHandler propertyCommit,EnabledHandler enabledCommit,
    LocationHandler openLocation) {
    if (impl_->window && !impl_->promptVisible && impl_->target.sameOwner(target)) {
        impl_->target=target;impl_->commit=std::move(commit);impl_->filterCommit=std::move(filterCommit);
        impl_->sliceCommit=std::move(sliceCommit);impl_->choose=std::move(choose);impl_->resetSize=std::move(resetSize);
        impl_->propertyCommit=std::move(propertyCommit);impl_->enabledCommit=std::move(enabledCommit);impl_->openLocation=std::move(openLocation);
        refresh(value,filterMode,nineSlice,properties,sourceWidth,sourceHeight,std::move(sourceImage),imageLabel,hasLoadedImage);
        ShowWindow(impl_->window,SW_SHOWNORMAL);SetForegroundWindow(impl_->window);return;
    }
    if (impl_->window) {
        if (!impl_->promptVisible && impl_->target.sceneId==target.sceneId && impl_->target.epoch==target.epoch)
            impl_->flushFocused();
        if (impl_->window) {
            ++impl_->epoch;impl_->edits.clear();
            impl_->promptVisible=false;impl_->previewing=false;impl_->saveStatus.clear();
            impl_->target=target;impl_->accepted=value;impl_->acceptedFilter=filterMode;
            impl_->acceptedProperties=properties;
            impl_->imageLabel=std::move(imageLabel);impl_->hasLoadedImage=hasLoadedImage;
            impl_->commit=std::move(commit);impl_->filterCommit=std::move(filterCommit);
            impl_->sliceCommit=std::move(sliceCommit);impl_->choose=std::move(choose);impl_->resetSize=std::move(resetSize);
            impl_->propertyCommit=std::move(propertyCommit);impl_->enabledCommit=std::move(enabledCommit);impl_->openLocation=std::move(openLocation);
            for (auto& field:impl_->fields) {
                field.error.clear();field.pointer=false;field.heldKeys.clear();
                if (field.kind!=Impl::Kind::Check && field.kind!=Impl::Kind::Choice) impl_->bind(field);
            }
            impl_->sliceError.clear();
            for (auto& field:impl_->sliceFields) {field.error.clear();impl_->bindSlice(field);}
            for (auto& field:impl_->propertyFields) {field.error.clear();impl_->bindProperty(field);}
            const auto title=L"이미지 상세 설정 · ID "+std::to_wstring(target.objectId);
            SetWindowTextW(impl_->window,title.c_str());
            refresh(value,filterMode,nineSlice,properties,sourceWidth,sourceHeight,std::move(sourceImage),impl_->imageLabel,hasLoadedImage);
            impl_->layout();
            return;
        }
    }
    ++impl_->epoch;impl_->fields.clear();impl_->page=0;impl_->scrollDip=0;impl_->saveStatus.clear();impl_->sliceError.clear();
    impl_->accepted=value;impl_->acceptedFilter=filterMode;impl_->acceptedSlice=nineSlice;
    impl_->acceptedProperties=properties;
    for (auto& field:impl_->propertyFields) field.error.clear();
    impl_->sourceWidth=sourceWidth;impl_->sourceHeight=sourceHeight;
    impl_->sourceImage=std::move(sourceImage);
    impl_->target=target;impl_->imageLabel=std::move(imageLabel);impl_->hasLoadedImage=hasLoadedImage;
    impl_->commit=std::move(commit);impl_->filterCommit=std::move(filterCommit);impl_->sliceCommit=std::move(sliceCommit);
    impl_->choose=std::move(choose);impl_->resetSize=std::move(resetSize);
    impl_->propertyCommit=std::move(propertyCommit);impl_->enabledCommit=std::move(enabledCommit);impl_->openLocation=std::move(openLocation);
    WNDCLASSEXW kind{sizeof(kind)};kind.lpfnWndProc=Impl::procedure;kind.hInstance=GetModuleHandleW(nullptr);
    kind.hCursor=LoadCursorW(nullptr,IDC_ARROW);kind.hbrBackground=reinterpret_cast<HBRUSH>(COLOR_WINDOW+1);kind.lpszClassName=className;
    if (!RegisterClassExW(&kind) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return;
    impl_->dpi=owner?GetDpiForWindow(owner):GetDpiForSystem();
    RECT bounds{0,0,impl_->px(640),impl_->px(540)};
    constexpr DWORD style=WS_OVERLAPPEDWINDOW|WS_CLIPCHILDREN;
    AdjustWindowRectExForDpi(&bounds,style,FALSE,WS_EX_CONTROLPARENT,impl_->dpi);
    const auto [x,y,width,height]=editorWindowPlacement(owner,bounds,impl_->px(24));
    const auto title=L"이미지 상세 설정 · ID "+std::to_wstring(target.objectId);
    const auto window=CreateWindowExW(WS_EX_CONTROLPARENT,className,title.c_str(),style,x,y,width,height,owner,nullptr,GetModuleHandleW(nullptr),impl_.get());
    if (window) {ShowWindow(window,SW_SHOWNORMAL);SetForegroundWindow(window);}
}
void ImageEditor::showSelectionPrompt(bool flushDraft) {
    if (!impl_->window || impl_->promptVisible) return;
    if (flushDraft) impl_->flushFocused();
    if (!impl_->window) return;
    ++impl_->epoch;impl_->edits.clear();
    impl_->target={};impl_->commit={};impl_->filterCommit={};impl_->sliceCommit={};impl_->choose={};impl_->resetSize={};
    impl_->propertyCommit={};impl_->enabledCommit={};impl_->openLocation={};
    impl_->sourceImage.reset();
    impl_->previewing=false;impl_->promptVisible=true;
    SetWindowTextW(impl_->window,L"이미지 상세 설정");
    impl_->layout();
}
void ImageEditor::refresh(std::optional<ImageShadow> value,std::optional<ImageFilterMode> filterMode,
    std::optional<ImageNineSlice> nineSlice,const ImageEditorProperties& properties,unsigned sourceWidth,unsigned sourceHeight,
    std::shared_ptr<const DecodedImage> sourceImage,
    const std::wstring& imageLabel,bool hasLoadedImage,const std::wstring& saveStatus) {
    if (!impl_->window) return;
    if (!value) {impl_->destroy(false);return;}
    const bool typeChanged=impl_->accepted.type!=value->type;
    impl_->accepted=*value;
    impl_->acceptedProperties=properties;
    if (filterMode) impl_->acceptedFilter=*filterMode;
    const auto previewChanged=(nineSlice && impl_->acceptedSlice!=*nineSlice) ||
        impl_->sourceWidth!=sourceWidth || impl_->sourceHeight!=sourceHeight ||
        impl_->sourceImage.get()!=sourceImage.get() || impl_->hasLoadedImage!=hasLoadedImage;
    if (nineSlice) impl_->acceptedSlice=*nineSlice;
    impl_->sourceWidth=sourceWidth;impl_->sourceHeight=sourceHeight;
    impl_->sourceImage=std::move(sourceImage);
    if (!imageLabel.empty()) impl_->imageLabel=imageLabel;
    if (impl_->fileLabel) SetWindowTextW(impl_->fileLabel,impl_->imageLabel.c_str());
    impl_->hasLoadedImage=hasLoadedImage;
    if (impl_->resetSizeButton) EnableWindow(impl_->resetSizeButton,hasLoadedImage);
    if (impl_->openLocationButton) EnableWindow(impl_->openLocationButton,impl_->openLocation && !properties.values[0].empty());
    ++impl_->updating;for (auto& field:impl_->fields) impl_->write(field);impl_->writeSlice();impl_->writeProperties();
    if (impl_->filterSelect) SendMessageW(impl_->filterSelect,CB_SETCURSEL,impl_->acceptedFilter==ImageFilterMode::Nearest?1:0,0);
    --impl_->updating;
    if (previewChanged && impl_->slicePreview) InvalidateRect(impl_->slicePreview,nullptr,FALSE);
    if (!saveStatus.empty()) impl_->saveStatus=saveStatus;
    if (typeChanged) impl_->layout();
    impl_->presentStatus();
}
void ImageEditor::setClipboardActions(ComponentClipboardActions actions) {
    impl_->clipboard=std::move(actions);impl_->refreshClipboard();impl_->layout();
}
void ImageEditor::setPreviewing(bool value) {
    impl_->previewing=value;if (impl_->window) impl_->presentStatus();
}
bool ImageEditor::routeMessage(const MSG& message) {
    if (!impl_->window || (message.hwnd!=impl_->window && !IsChild(impl_->window,message.hwnd))) return false;
    if (impl_->edits.routeMessage(message)) return true;
    if (message.message==WM_KEYDOWN && message.wParam==VK_ESCAPE && !impl_->find(message.hwnd)) {impl_->destroy(true);return true;}
    auto input=message;return IsDialogMessageW(impl_->window,&input)!=FALSE;
}
void ImageEditor::close() {if (impl_) impl_->destroy(true);}
HWND ImageEditor::window() const {return impl_->window;}
}
