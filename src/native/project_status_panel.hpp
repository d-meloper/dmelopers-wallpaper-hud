#pragma once
#include "native/domains/scene/scene_cache.hpp"
#include "native/domains/scene/child_size.hpp"
#include "native/domains/scene/text_component.hpp"
#include "native/domains/editor/project_edit_api.hpp"
#include "native/domains/persistence/state_identity.hpp"
#include "native/domains/rendering/text_runtime.hpp"
#include "native/domains/editor/project_component_dialog.hpp"
#include "native/domains/animation/animation_editor_dialog.hpp"
#include "native/domains/editor/project_update_ms_prompt.hpp"
#include "native/domains/editor/project_object_picker.hpp"
#include "launch_picker.hpp"
#include "native/domains/scene/object_action.hpp"
#include <commctrl.h>
#include <commdlg.h>
#include <shobjidl.h>
#include <wrl/client.h>
#include <cerrno>
#include <array>
#include <cstdlib>
#include <cwctype>
#include <map>
#include <set>
#include <sstream>
#include <iomanip>
#include <memory>
#include <string_view>

namespace hud {
// Owns presentation and a single transient text draft. Scene edits and their
// selection, validation and persistence remain with the native edit handler.
class ProjectStatusPanel {
public:
    static constexpr int treeId=210,detailsId=211,inputId=212,textInputId=220;
    static constexpr int fontFileId=221,systemFontId=222,fontFaceId=223;
    static constexpr int objectAddId=213,textEditId=214,textRemoveId=215,objectRemoveId=216,objectDuplicateId=217,imageLoadId=218;
    static constexpr int propertiesEditId=9400,componentAddId=9401,imageRemoveId=9402,
        objectActiveId=9434;
    static constexpr int slotEditId=9403,slotRemoveId=9404,rectangleEditId=9405,rectangleRemoveId=9406;
    static constexpr int clickEditId=9407,clickRemoveId=9408,childSizeEditId=9409,childSizeRemoveId=9410;
    static constexpr int editExposureEditId=9411,editExposureRemoveId=9412,outlineEditId=9413,outlineRemoveId=9414;
    static constexpr int batchImageFileId=9415;
    static constexpr int itemEditId=9417,itemRemoveId=9418,groupEditId=9419,groupRemoveId=9420;
    static constexpr int hoverReceiveEditId=9421,hoverReceiveRemoveId=9422,barEditId=9423,barRemoveId=9424,clockEditId=9425,clockRemoveId=9426;
    static constexpr int hoverSendEditId=9427,hoverSendRemoveId=9428;
    static constexpr int animationEditId=9429,animationRemoveId=9430;
    static constexpr int clockTextEditId=9431,clockTextRemoveId=9432,refreshNowId=9433;
    static constexpr int audioEditId=9440,audioRemoveId=9441;
    static constexpr int particleEditId=9442,particleRemoveId=9443;
    static constexpr int feedbackEditId=9444,feedbackRemoveId=9445;
    static constexpr UINT labelRefreshMessage=WM_APP+118;
    enum class TextAction { Edit, Remove };
    enum class ObjectAction { Add, Remove };
    using TextHandler=std::function<void(TextAction,const FieldTarget&)>;
    using ImageHandler=std::function<void(const FieldTarget&)>;
    using ImageSourceHandler=std::function<FieldCommitResult(const std::set<ObjectId>&,const FieldTarget&,HWND)>;
    using SelectionHandler=std::function<void()>;
    using ObjectHandler=std::function<void(ObjectAction,const FieldTarget&)>;
    using RefreshHandler=std::function<void(const FieldTarget&)>;
    using EditHandler=std::function<ProjectEditResult(const ProjectEditRequest&,const std::string&,std::uint64_t)>;
    std::vector<HWND> controls;

    void setPreviewing(bool value) {
        if (previewing_==value) return;
        previewing_=value;
        if (summary_) setText(summary_,summaryText_+(value?L"\r\n미리보기 · 저장 전":L""));
    }
    void setEditHandler(EditHandler handler) { editHandler_=std::move(handler); }
    void setIndicatorBarUnavailable(std::function<bool(ObjectId)> query) { indicatorBarUnavailable_=std::move(query); }
    void setTextHandler(TextHandler handler) { textHandler_=std::move(handler); }
    void setImageHandler(ImageHandler handler) { imageHandler_=std::move(handler); }
    void setImageSourceHandler(ImageSourceHandler handler) { imageSourceHandler_=std::move(handler); }
    using ParticlePlaybackOptions=std::function<std::vector<std::pair<std::string,std::wstring>>(ObjectId)>;
    void setParticlePlaybackOptions(ParticlePlaybackOptions query) { particlePlaybackOptions_=std::move(query); }
    void setRefreshHandler(RefreshHandler handler) { refreshHandler_=std::move(handler); }
    void setSelectionHandler(SelectionHandler handler) { selectionHandler_=std::move(handler); }
    std::optional<ObjectId> viewedObjectId() const { return viewed_; }
    const std::set<ObjectId>& selectedObjectIds() const { return selected_; }
    ComponentClipboardActions componentClipboardActions(ComponentType type) {return makeComponentClipboardActions(type);}
    bool fontSelectionCommand(int id,int notification) {
        if (id==systemFontId || id==fontFaceId) {
            if (notification==CBN_SELENDOK && !fontUpdating_ && batchFontReady()) {
                const auto combo=id==systemFontId?systemFonts_:fileFaces_;
                const auto index=static_cast<int>(SendMessageW(combo,CB_GETCURSEL,0,0));
                if (id==systemFontId && index>0) {
                    const auto length=static_cast<int>(SendMessageW(combo,CB_GETLBTEXTLEN,index,0));
                    if (length>=0) {
                        std::wstring family(static_cast<std::size_t>(length)+1,L'\0');
                        SendMessageW(combo,CB_GETLBTEXT,index,reinterpret_cast<LPARAM>(family.data()));
                        family.resize(length);
                        applyBatchFont(TextFont{std::move(family)});
                    }
                } else if (id==fontFaceId && index>0 && static_cast<std::size_t>(index)<=fontFaceRows_.size()) {
                    awaitingFontFaceChoice_=false;
                    applyBatchFont(fontFaceRows_[static_cast<std::size_t>(index)-1].font);
                }
            }
            return true;
        }
        return false;
    }
    void setObjectHandler(ObjectHandler handler) { objectHandler_=std::move(handler); }
    std::optional<FieldTarget> imageTarget() const {
        if (!visible_ || document_.targets.size()>1 || !viewed_ || !document_.object || document_.object->id!=*viewed_ || !document_.object->basic.image)
            return {};
        if (pendingSelection_ && (pendingSelection_->id!=viewed_ || pendingSelection_->scene!=document_.scene ||
                                  pendingSelection_->epoch!=document_.epoch)) return {};
        return FieldTarget{document_.scene,document_.generation,document_.epoch,*viewed_};
    }
    std::optional<FieldTarget> creationParent() const {
        if (document_.targets.size()>1 || !viewed_ || !document_.object || document_.object->id!=*viewed_) return {};
        return FieldTarget{document_.scene,document_.generation,document_.epoch,*viewed_};
    }
    void followSelection(std::optional<ObjectId> id,const std::string& scene,std::uint64_t epoch,
        const std::set<ObjectId>& targets={}) {
        // Finish transient UI before refresh borrows the current scene arrays;
        // cancelling a numeric preview may synchronously refresh native state.
        const auto next=id?(targets.contains(*id)?targets:std::set<ObjectId>{*id}):std::set<ObjectId>{};
        if (viewed_==id && document_.scene==scene && document_.epoch==epoch && selected_==next) {
            const auto item=treeItemOnExpandedPath(id);
            if (id && (!item || TreeView_GetSelection(tree_)!=item)) pendingSelection_=SceneSelection{id,scene,epoch,next};
            return;
        }
        cancelTreeDrag();
        objectPicker_.close();
        cancelNameEdit();
        if (draft_) endEdit(false);
        selected_=next;
        selectionAnchor_=id;
        pendingSelection_=SceneSelection{id,scene,epoch,next};
    }
    void setObjectCommandsEnabled(bool enabled) {
        if (!enabled) cancelTreeDrag();
        objectCommandsEnabled_=enabled;
        const bool single=document_.targets.size()<=1;
        EnableWindow(objectAdd_,enabled && single && !packPlacementOnly_);
        EnableWindow(objectRemove_,enabled && single && document_.object.has_value() && !packPlacementOnly_);
        EnableWindow(objectDuplicate_,enabled && single && document_.object.has_value() && !packPlacementOnly_);
        refreshComponents();
        refreshBatchFontVisibility();
    }
    void setPackPlacementOnly(bool enabled) {
        if (packPlacementOnly_==enabled) return;
        packPlacementOnly_=enabled;
        if (enabled) {
            cancelTreeDrag();
            objectPicker_.close(); componentDialog_.close(); animationDialog_.close(); cancelNameEdit();
            if (draft_) endEdit(false);
        }
        setObjectCommandsEnabled(objectCommandsEnabled_);
    }
    bool command(int id) {
        if (id==fontFileId) { chooseBatchFontFile(); return true; }
        if (id==refreshNowId) {
            if (refreshHandler_ && objectCommandsEnabled_ && document_.object && document_.targets.size()==1)
                refreshHandler_({document_.scene,document_.generation,document_.epoch,document_.object->id});
            return true;
        }
        if (id==propertiesEditId) { openComponentDialog(DialogGroup::Object); return true; }
        if (id==objectActiveId) {
            if (!document_.object || document_.targets.size()!=1) return true;
            const bool next=SendMessageW(objectActive_,BM_GETCHECK,0,0)==BST_CHECKED;
            if (!submitComponentEdit(ProjectPatchProperty{ProjectProperty::Active,next}))
                SendMessageW(objectActive_,BM_SETCHECK,document_.object->object.active?BST_CHECKED:BST_UNCHECKED,0);
            return true;
        }
        if (id==imageLoadId) {
            openComponentDialog(DialogGroup::ImageBatch);
            return true;
        }
        if (id==componentAddId) { showAddComponentMenu(); return true; }
        if (id==batchImageFileId) { chooseBatchImageFile(); return true; }
        if (handleComponentCommand(id)) return true;
        if (id==objectDuplicateId) {
            if (!editHandler_ || !objectCommandsEnabled_ || document_.targets.size()>1 || !document_.object) return true;
            const FieldTarget target{document_.scene,document_.generation,document_.epoch,document_.object->id};
            const auto parent=document_.configuration.parents.empty()?std::optional<ObjectId>{}:
                std::optional<ObjectId>{document_.configuration.parents.front()};
            const auto result=editHandler_(ProjectEditRequest{{target.objectId},ProjectDuplicateObject{parent},target},target.sceneId,target.generation);
            setText(hint_,FAILED(result.code)?result.message:result.durable?L"저장됨":L"적용됨 · 저장 결과는 상단 상태 확인");
            return true;
        }
        if (id==objectAddId || id==objectRemoveId) {
            if (!objectHandler_ || !objectCommandsEnabled_ || document_.targets.size()>1) return true;
            if (id==objectAddId) objectHandler_(ObjectAction::Add,creationParent().value_or(
                FieldTarget{document_.scene,document_.generation,document_.epoch,0}));
            else if (document_.object) objectHandler_(ObjectAction::Remove,
                {document_.scene,document_.generation,document_.epoch,document_.object->id});
            return true;
        }
        if (id!=textEditId && id!=textRemoveId) return false;
        if (document_.targets.size()>1) {
            if (id==textEditId) openComponentDialog(DialogGroup::TextBatch);
            return true;
        }
        if (!textHandler_ || !objectCommandsEnabled_) return true;
        if (document_.object) textHandler_(id==textEditId?TextAction::Edit:TextAction::Remove,
            {document_.scene,document_.generation,document_.epoch,document_.object->id});
        return true;
    }

    template<class Add> void create(Add add) {
        summary_=add(L"STATIC",L"장면을 불러오는 중입니다.",SS_LEFT|SS_NOPREFIX,0);
        treeTitle_=add(L"STATIC",L"장면 구성 · Ctrl/Shift 클릭",SS_LEFT,0);
        detailTitle_=add(L"STATIC",L"항목 상세",SS_LEFT,0);
        tree_=add(WC_TREEVIEWW,L"장면 구성",WS_TABSTOP|WS_BORDER|WS_VSCROLL|TVS_HASBUTTONS|
            TVS_HASLINES|TVS_LINESATROOT|TVS_SHOWSELALWAYS|TVS_DISABLEDRAGDROP|TVS_EDITLABELS,treeId);
        details_=add(L"STATIC",L"왼쪽에서 항목을 선택하세요.",SS_LEFT|SS_NOPREFIX,detailsId);
        hint_=add(L"STATIC",defaultHint,SS_LEFT|SS_NOPREFIX|SS_ENDELLIPSIS,0);
        objectAdd_=add(L"BUTTON",L"객체 추가",WS_TABSTOP|BS_PUSHBUTTON,objectAddId);
        objectDuplicate_=add(L"BUTTON",L"객체 복제",WS_TABSTOP|BS_PUSHBUTTON,objectDuplicateId);
        objectRemove_=add(L"BUTTON",L"객체 삭제",WS_TABSTOP|BS_PUSHBUTTON,objectRemoveId);
        textEdit_=add(L"BUTTON",L"텍스트 편집",WS_TABSTOP|BS_PUSHBUTTON,textEditId);
        imageLoad_=add(L"BUTTON",L"이미지 편집",WS_TABSTOP|BS_PUSHBUTTON|BS_MULTILINE,imageLoadId);
        textRemove_=add(L"BUTTON",L"삭제",WS_TABSTOP|BS_PUSHBUTTON,textRemoveId);
        propertiesEdit_=add(L"BUTTON",L"객체 속성 편집",WS_TABSTOP|BS_PUSHBUTTON,propertiesEditId);
        objectActive_=add(L"BUTTON",L"객체 Active",WS_TABSTOP|BS_AUTOCHECKBOX,objectActiveId);
        refreshNow_=add(L"BUTTON",L"지금 갱신",WS_TABSTOP|BS_PUSHBUTTON,refreshNowId);
        componentAdd_=add(L"BUTTON",L"+ 컴포넌트 추가",WS_TABSTOP|BS_PUSHBUTTON,componentAddId);
        imageRemove_=add(L"BUTTON",L"삭제",WS_TABSTOP|BS_PUSHBUTTON,imageRemoveId);
        slotEdit_=add(L"BUTTON",L"슬롯 편집",WS_TABSTOP|BS_PUSHBUTTON,slotEditId);
        slotRemove_=add(L"BUTTON",L"삭제",WS_TABSTOP|BS_PUSHBUTTON,slotRemoveId);
        rectangleEdit_=add(L"BUTTON",L"사각형 편집",WS_TABSTOP|BS_PUSHBUTTON,rectangleEditId);
        rectangleRemove_=add(L"BUTTON",L"삭제",WS_TABSTOP|BS_PUSHBUTTON,rectangleRemoveId);
        clickEdit_=add(L"BUTTON",L"클릭 동작 편집",WS_TABSTOP|BS_PUSHBUTTON,clickEditId);
        clickRemove_=add(L"BUTTON",L"삭제",WS_TABSTOP|BS_PUSHBUTTON,clickRemoveId);
        childSizeEdit_=add(L"BUTTON",L"자식 크기 연결 편집",WS_TABSTOP|BS_PUSHBUTTON,childSizeEditId);
        childSizeRemove_=add(L"BUTTON",L"삭제",WS_TABSTOP|BS_PUSHBUTTON,childSizeRemoveId);
        editExposureEdit_=add(L"BUTTON",L"노출 객체 편집",WS_TABSTOP|BS_PUSHBUTTON,editExposureEditId);
        editExposureRemove_=add(L"BUTTON",L"삭제",WS_TABSTOP|BS_PUSHBUTTON,editExposureRemoveId);
        outlineEdit_=add(L"BUTTON",L"Outline 편집",WS_TABSTOP|BS_PUSHBUTTON,outlineEditId);
        outlineRemove_=add(L"BUTTON",L"삭제",WS_TABSTOP|BS_PUSHBUTTON,outlineRemoveId);
        basicTitle_=add(L"STATIC",L"기본 컴포넌트",SS_LEFT,0);
        customTitle_=add(L"STATIC",L"커스텀 컴포넌트",SS_LEFT,0);
        itemEdit_=add(L"BUTTON",L"실행 객체 편집",WS_TABSTOP|BS_PUSHBUTTON,itemEditId);
        itemRemove_=add(L"BUTTON",L"삭제",WS_TABSTOP|BS_PUSHBUTTON,itemRemoveId);
        groupEdit_=add(L"BUTTON",L"객체 묶음 편집",WS_TABSTOP|BS_PUSHBUTTON,groupEditId);
        groupRemove_=add(L"BUTTON",L"삭제",WS_TABSTOP|BS_PUSHBUTTON,groupRemoveId);
        hoverSendEdit_=add(L"BUTTON",L"호버 호출 보내기 편집",WS_TABSTOP|BS_PUSHBUTTON,hoverSendEditId);
        hoverSendRemove_=add(L"BUTTON",L"삭제",WS_TABSTOP|BS_PUSHBUTTON,hoverSendRemoveId);
        hoverReceiveEdit_=add(L"BUTTON",L"호버 호출 받기 편집",WS_TABSTOP|BS_PUSHBUTTON,hoverReceiveEditId);
        hoverReceiveRemove_=add(L"BUTTON",L"삭제",WS_TABSTOP|BS_PUSHBUTTON,hoverReceiveRemoveId);
        animationEdit_=add(L"BUTTON",L"애니메이션 편집",WS_TABSTOP|BS_PUSHBUTTON,animationEditId);
        animationRemove_=add(L"BUTTON",L"삭제",WS_TABSTOP|BS_PUSHBUTTON,animationRemoveId);
        feedbackEdit_=add(L"BUTTON",L"마우스 강조 편집",WS_TABSTOP|BS_PUSHBUTTON,feedbackEditId);
        feedbackRemove_=add(L"BUTTON",L"삭제",WS_TABSTOP|BS_PUSHBUTTON,feedbackRemoveId);
        barEdit_=add(L"BUTTON",L"표시 막대 편집",WS_TABSTOP|BS_PUSHBUTTON,barEditId);
        barRemove_=add(L"BUTTON",L"삭제",WS_TABSTOP|BS_PUSHBUTTON,barRemoveId);
        clockEdit_=add(L"BUTTON",L"시계 편집",WS_TABSTOP|BS_PUSHBUTTON,clockEditId);
        clockRemove_=add(L"BUTTON",L"삭제",WS_TABSTOP|BS_PUSHBUTTON,clockRemoveId);
        clockTextEdit_=add(L"BUTTON",L"시계 텍스트 편집",WS_TABSTOP|BS_PUSHBUTTON,clockTextEditId);
        clockTextRemove_=add(L"BUTTON",L"삭제",WS_TABSTOP|BS_PUSHBUTTON,clockTextRemoveId);
        audioEdit_=add(L"BUTTON",L"오디오 재생 편집",WS_TABSTOP|BS_PUSHBUTTON,audioEditId);
        audioRemove_=add(L"BUTTON",L"삭제",WS_TABSTOP|BS_PUSHBUTTON,audioRemoveId);
        particleEdit_=add(L"BUTTON",L"파티클 재생 편집",WS_TABSTOP|BS_PUSHBUTTON,particleEditId);
        particleRemove_=add(L"BUTTON",L"삭제",WS_TABSTOP|BS_PUSHBUTTON,particleRemoveId);
        for (std::size_t i=0;i<componentToggle_.size();++i)
            componentToggle_[i]=add(L"BUTTON",L"사용",WS_TABSTOP|BS_AUTOCHECKBOX,9500+static_cast<int>(i));
        batchImageFile_=add(L"BUTTON",L"이미지 일괄 불러오기…",WS_TABSTOP|BS_PUSHBUTTON,batchImageFileId);
        fontFile_=add(L"BUTTON",L"폰트 파일…",WS_TABSTOP|BS_PUSHBUTTON,fontFileId);
        systemFonts_=add(L"COMBOBOX",L"",WS_TABSTOP|CBS_DROPDOWNLIST|WS_VSCROLL,systemFontId);
        fileFaces_=add(L"COMBOBOX",L"",WS_TABSTOP|CBS_DROPDOWNLIST|WS_VSCROLL,fontFaceId);
        SendMessageW(systemFonts_,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"설치 글꼴 선택"));
        SendMessageW(fileFaces_,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"파일 서체 선택"));
        SendMessageW(systemFonts_,CB_SETCURSEL,0,0);
        SendMessageW(fileFaces_,CB_SETCURSEL,0,0);
        ShowWindow(fontFile_,SW_HIDE);ShowWindow(systemFonts_,SW_HIDE);ShowWindow(fileFaces_,SW_HIDE);
        EnableWindow(objectAdd_,FALSE);EnableWindow(objectDuplicate_,FALSE);EnableWindow(objectRemove_,FALSE);
        EnableWindow(textEdit_,FALSE);EnableWindow(imageLoad_,FALSE);EnableWindow(textRemove_,FALSE);
        for (const auto& row:componentButtons()) {
            ShowWindow(row.edit,SW_HIDE);ShowWindow(row.remove,SW_HIDE);ShowWindow(row.toggle,SW_HIDE);
        }
        ShowWindow(basicTitle_,SW_HIDE);ShowWindow(customTitle_,SW_HIDE);
        ShowWindow(propertiesEdit_,SW_HIDE);ShowWindow(objectActive_,SW_HIDE);ShowWindow(refreshNow_,SW_HIDE);
        ShowWindow(componentAdd_,SW_HIDE);ShowWindow(batchImageFile_,SW_HIDE);
        input_=add(L"EDIT",L"",WS_TABSTOP|ES_AUTOHSCROLL,inputId);
        SendMessageW(input_,EM_SETLIMITTEXT,32767,0);
        ShowWindow(input_,SW_HIDE);
        textInput_=add(L"EDIT",L"",WS_TABSTOP|WS_BORDER|ES_MULTILINE|ES_AUTOVSCROLL|ES_WANTRETURN,textInputId);
        SendMessageW(textInput_,EM_SETLIMITTEXT,32767,0);
        ShowWindow(textInput_,SW_HIDE);
        SetWindowSubclass(tree_,treeProcedure,1,reinterpret_cast<DWORD_PTR>(this));
        fieldEditor_.bind(input_,[this](const FieldTarget& target,const std::wstring& input) { return submitInput(target,input); },
            [this](HWND,const std::wstring& error) { if (!error.empty()) setText(hint_,error); },
            [this](const FieldTarget& target,const std::wstring& input) { return previewInput(target,input,FieldEditIntent::Preview); },
            [this](const FieldTarget& target) { previewInput(target,L"",FieldEditIntent::CancelPreview); });
        fieldEditor_.bind(textInput_,[this](const FieldTarget& target,const std::wstring& input) { return submitInput(target,input); },
            [this](HWND,const std::wstring& error) { if (!error.empty()) setText(hint_,error); });
        controls={summary_,treeTitle_,detailTitle_,tree_,details_,hint_,objectAdd_,objectDuplicate_,objectRemove_,
            propertiesEdit_,objectActive_,refreshNow_,componentAdd_,batchImageFile_,textEdit_,imageLoad_,textRemove_,imageRemove_,
            slotEdit_,slotRemove_,rectangleEdit_,rectangleRemove_,clickEdit_,clickRemove_,childSizeEdit_,childSizeRemove_,
            editExposureEdit_,editExposureRemove_,outlineEdit_,outlineRemove_,
            basicTitle_,customTitle_,itemEdit_,itemRemove_,groupEdit_,groupRemove_,
            hoverSendEdit_,hoverSendRemove_,hoverReceiveEdit_,hoverReceiveRemove_,
            animationEdit_,animationRemove_,feedbackEdit_,feedbackRemove_,
            barEdit_,barRemove_,clockEdit_,clockRemove_,clockTextEdit_,clockTextRemove_,
            audioEdit_,audioRemove_,particleEdit_,particleRemove_,fontFile_,systemFonts_,fileFaces_};
        controls.insert(controls.end(),componentToggle_.begin(),componentToggle_.end());
    }
    template<class Move> void layout(Move move) {
        moveControl_=move;
        move(summary_,16,58,688,76);
        move(treeTitle_,16,148,248,22); move(detailTitle_,280,148,168,22);
        move(objectAdd_,16,174,78,28);move(objectDuplicate_,101,174,78,28);move(objectRemove_,186,174,78,28);
        move(tree_,16,210,248,308); move(details_,280,178,424,24);
        move(fontFile_,280,445,108,28);move(systemFonts_,396,445,148,180);move(fileFaces_,552,445,152,180);
        move(hint_,280,512,424,18);
        layoutComponentRows();
        positionInput();
    }
    void setVisible(bool visible) {
        visible_=visible;
        if (!visible) cancelTreeDrag();
        if (!visible) cancelNameEdit();
        if (!visible && draft_) endEdit(false);
        if (!visible) {
            objectPicker_.close();
            componentDialog_.close();
            animationDialog_.close();
            dialogGroup_.reset();
            dialogValues_.clear();
        }
        refreshComponents();
        refreshBatchFontVisibility();
        positionInput();
    }
    // Runs before the host's dialog/default-button and desktop Escape routing.
    bool routeMessage(const MSG& message) {
        if (objectPicker_.routeMessage(message)) return true;
        if (animationDialog_.routeMessage(message)) return true;
        if (componentDialog_.routeMessage(message)) return true;
        if (message.message!=WM_KEYDOWN) return false;
        if (message.hwnd==tree_ && treeDrag_) {
            if (message.wParam==VK_ESCAPE) cancelTreeDrag();
            return true;
        }
        if (message.hwnd==tree_ && message.wParam==VK_ESCAPE && !nameDraft_) {
            clearTreeSelection(); return true;
        }
        if (message.hwnd==tree_ && message.wParam==VK_F2) {
            if (packPlacementOnly_) return true;
            if (!nameDraft_ && !(message.lParam&(LPARAM(1)<<30)))
                if (const auto item=TreeView_GetSelection(tree_)) TreeView_EditLabel(tree_,item);
            return true;
        }
        if (nameDraft_ && message.hwnd==TreeView_GetEditControl(tree_) &&
            (message.wParam==VK_RETURN || message.wParam==VK_ESCAPE)) {
            // The native label editor owns Enter/IME. Keep both keys out of
            // dialog default-button and application Escape handling.
            TranslateMessage(&message); DispatchMessageW(&message); return true;
        }
        if ((message.hwnd==input_ || message.hwnd==textInput_) && draft_ && message.wParam==VK_ESCAPE) {
            fieldEditor_.cancel(message.hwnd); endEdit(true); return true;
        }
        if (fieldEditor_.routeMessage(message)) return true;
        return false;
    }
    void refresh(std::span<const SceneObject> objects,const ObjectGraph& graph,
                 const SceneHierarchy& hierarchy,const std::wstring& state,
                 const std::string& scene,std::uint64_t generation,std::uint64_t epoch) {
        if (!tree_) return;
        if (treeDrag_ && (treeDrag_->source.sceneId!=scene || treeDrag_->source.epoch!=epoch ||
            treeDrag_->source.generation!=generation)) cancelTreeDrag();
        const bool sceneChanged=treeScene_!=scene || treeEpoch_!=epoch;
        if (sceneChanged) {
            viewed_.reset(); selected_.clear(); selectionAnchor_.reset(); removed_=false;
            setText(hint_,defaultHint);
        }
        bool revealSelection=false;
        if (pendingSelection_) {
            const auto selection=std::move(*pendingSelection_); pendingSelection_.reset();
            if (selection.scene==scene && selection.epoch==epoch) {
                revealSelection=true;
                if (viewed_!=selection.id) {
                    viewed_=selection.id; removed_=false;
                    setText(hint_,defaultHint);
                }
                selected_=selection.targets;
                selectionAnchor_=viewed_;
            }
        }
        std::size_t basicCount=0,customCount=0;
        std::map<std::wstring,bool> resources;
        std::map<std::wstring,std::size_t> nameCounts;
        for (const auto& object:objects) if (!object.name.empty()) ++nameCounts[object.name];
        std::vector<Row> rows;
        for (auto index:hierarchy.traversal) {
            const auto& object=objects[index];
            for (const auto& descriptor:componentDescriptors) if (hasComponent(object,descriptor.type))
                ++(descriptor.category==ComponentCategory::Basic?basicCount:customCount);
            if (object.basic.image && !object.basic.image->path.empty()) {
                auto& animated=resources[object.basic.image->path];
                animated=animated || (object.image() && object.image()->animated());
            }
            auto label=object.name;
            if (label.empty()) label=L"#"+std::to_wstring(object.id);
            else if (nameCounts.at(object.name)>1) label+=L" #"+std::to_wstring(object.id);
            rows.push_back({object.id,graph.parent(object.id),std::move(label),object.slot()!=nullptr,
                object.item()!=nullptr,object.slotGroup()!=nullptr,object.basic.hoverReceive.has_value(),object.basic.text.has_value()});
        }
        const auto detailRoot=hierarchy.detailRoot,backdrop=hierarchy.detailBackdrop;
        if (detailRoot!=SceneHierarchy::none && backdrop!=SceneHierarchy::none && hierarchy.parents[backdrop]==detailRoot) {
            const auto rowAt=[&](std::size_t offset) {return rows.begin()+static_cast<std::ptrdiff_t>(offset);};
            std::rotate(rowAt(hierarchy.start[backdrop]),rowAt(hierarchy.end[backdrop]),rowAt(hierarchy.end[detailRoot]));
        }
        const auto gifs=std::count_if(resources.begin(),resources.end(),[](const auto& entry){return entry.second;});
        std::wstring summary=L"객체 "+std::to_wstring(objects.size())+L"개  ·  이미지/GIF 리소스 "+
            std::to_wstring(resources.size())+L"개 (확인된 GIF "+std::to_wstring(gifs)+L"개)\r\n";
        summary+=L"기본 컴포넌트 "+std::to_wstring(basicCount)+L"개 · 커스텀 컴포넌트 "+
            std::to_wstring(customCount)+L"개\r\n"+state;
        summaryText_=summary; setText(summary_,summary+(previewing_?L"\r\n미리보기 · 저장 전":L""));
        if (nameDraft_) {
            const auto& target=nameDraft_->target;
            if (target.sceneId!=scene || target.epoch!=epoch || target.generation>generation ||
                std::none_of(objects.begin(),objects.end(),[&](const auto& object) { return object.id==target.objectId; }))
                cancelNameEdit();
            else {
                // Summary/detail may advance, but never replace the native
                // edit HWND or its text for an ordinary background refresh.
                detail(objects,graph,scene,generation,epoch); return;
            }
        }
        bool structureChanged=sceneChanged || rows.size()!=rows_.size();
        if (!structureChanged) for (std::size_t i=0;i<rows.size();++i)
            if (rows[i].id!=rows_[i].id || rows[i].parent!=rows_[i].parent) { structureChanged=true; break; }
        updating_=true;
        std::optional<ObjectId> top;
        if (structureChanged) {
            cancelTreeDrag();
            std::set<ObjectId> expanded;
            if (!sceneChanged) {
                const auto first=TreeView_GetFirstVisible(tree_);
                for (const auto& [id,item]:items_) {
                    if (TreeView_GetItemState(tree_,item,TVIS_EXPANDED)) expanded.insert(id);
                    if (item==first) top=id;
                }
            } else {
                treeScene_=scene; treeEpoch_=epoch; built_=false;
            }
            SendMessageW(tree_,WM_SETREDRAW,FALSE,0);
            TreeView_DeleteAllItems(tree_); items_.clear();
            for (const auto& row:rows) {
                TVINSERTSTRUCTW insertion{};
                insertion.hParent=row.parent && items_.contains(*row.parent)?items_.at(*row.parent):TVI_ROOT;
                insertion.hInsertAfter=TVI_LAST;
                insertion.item.mask=TVIF_TEXT|TVIF_PARAM;
                insertion.item.pszText=const_cast<wchar_t*>(row.label.c_str());
                insertion.item.lParam=static_cast<LPARAM>(row.id);
                const auto item=TreeView_InsertItem(tree_,&insertion);
                if (item) items_[row.id]=item;
            }
            for (const auto& row:rows) if (items_.contains(row.id) &&
                (expanded.contains(row.id) || (!built_ && !row.parent)))
                TreeView_Expand(tree_,items_.at(row.id),TVE_EXPAND);
        } else {
            for (std::size_t i=0;i<rows.size();++i) if (rows[i].label!=rows_[i].label && items_.contains(rows[i].id)) {
                TVITEMW item{}; item.mask=TVIF_TEXT; item.hItem=items_.at(rows[i].id);
                item.pszText=const_cast<wchar_t*>(rows[i].label.c_str()); TreeView_SetItem(tree_,&item);
            }
        }
        if (structureChanged || revealSelection) {
            const auto item=viewed_?items_.find(*viewed_):items_.end();
            if (viewed_ && item==items_.end()) { viewed_.reset(); selected_.clear(); selectionAnchor_.reset(); removed_=true; }
            if (revealSelection) {
                TreeView_SelectItem(tree_,item==items_.end()?nullptr:item->second);
                if (item!=items_.end()) TreeView_EnsureVisible(tree_,item->second);
            } else {
                // Keep the logical detail selection even when its native row is under a collapsed parent.
                TreeView_SelectItem(tree_,treeItemOnExpandedPath(viewed_));
            }
        }
        if (structureChanged) {
            if (!revealSelection || !viewed_) {
                if (const auto first=treeItemOnExpandedPath(top)) TreeView_SelectSetFirstVisible(tree_,first);
            }
            SendMessageW(tree_,WM_SETREDRAW,TRUE,0); InvalidateRect(tree_,nullptr,TRUE);
        }
        rows_=std::move(rows); built_=built_ || !rows_.empty(); updating_=false;
        for (auto it=selected_.begin();it!=selected_.end();) {
            if (!items_.contains(*it)) it=selected_.erase(it); else ++it;
        }
        if (selectionAnchor_ && !items_.contains(*selectionAnchor_)) selectionAnchor_.reset();
        detail(objects,graph,scene,generation,epoch);
    }
    std::optional<LRESULT> notify(const NMHDR* event,std::span<const SceneObject> objects,const ObjectGraph& graph,
                const std::string& scene,std::uint64_t generation,std::uint64_t epoch) {
        if (!event || event->hwndFrom!=tree_) return {};
        if (event->code==NM_CUSTOMDRAW) {
            auto* draw=const_cast<NMTVCUSTOMDRAW*>(reinterpret_cast<const NMTVCUSTOMDRAW*>(event));
            if (draw->nmcd.dwDrawStage==CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
            if (draw->nmcd.dwDrawStage==CDDS_ITEMPREPAINT) {
                const auto id=static_cast<ObjectId>(draw->nmcd.lItemlParam);
                if (selected_.contains(id) && !(draw->nmcd.uItemState&CDIS_SELECTED)) {
                    draw->clrTextBk=GetSysColor(COLOR_HIGHLIGHT);
                    draw->clrText=GetSysColor(COLOR_HIGHLIGHTTEXT);
                }
            }
            return CDRF_DODEFAULT;
        }
        if (event->code==TVN_BEGINLABELEDITW) {
            if (!visible_ || !objectCommandsEnabled_ || packPlacementOnly_ || !editHandler_ || updating_ || nameDraft_ || selected_.size()>1) return TRUE;
            const auto item=reinterpret_cast<const NMTVDISPINFOW*>(event)->item.hItem;
            const auto row=std::find_if(items_.begin(),items_.end(),[&](const auto& entry) { return entry.second==item; });
            if (row==items_.end()) return TRUE;
            const auto object=std::find_if(objects.begin(),objects.end(),[&](const auto& value) { return value.id==row->first; });
            const auto input=TreeView_GetEditControl(tree_);
            if (object==objects.end() || !input) return TRUE;
            const FieldTarget target{scene,generation,epoch,object->id};
            const auto name=object->name;
            if (draft_) endEdit(false);
            nameDraft_=NameDraft{target,item};
            SendMessageW(input,EM_SETLIMITTEXT,stateLimits::stringUnits,0);
            SetWindowTextW(input,name.c_str()); SendMessageW(input,EM_SETSEL,0,-1);
            setText(hint_,L"객체 이름 · Enter 적용 · Esc 취소");
            return FALSE;
        }
        if (event->code==TVN_ENDLABELEDITW) {
            const auto& item=reinterpret_cast<const NMTVDISPINFOW*>(event)->item;
            setText(hint_,defaultHint);
            if (nameDraft_ && item.hItem==nameDraft_->item && item.pszText && editHandler_) {
                const auto target=nameDraft_->target;
                const std::wstring name=item.pszText;
                if (target.sceneId==scene && target.epoch==epoch && target.generation<=generation &&
                    std::any_of(objects.begin(),objects.end(),[&](const auto& object) { return object.id==target.objectId; })) {
                    const ProjectEditRequest request{{target.objectId},ProjectPatchProperty{ProjectProperty::Name,name},target};
                    const auto result=editHandler_(request,target.sceneId,target.generation);
                    setText(hint_,FAILED(result.code)?result.message:result.durable?L"저장됨":L"적용됨 · 저장 결과는 상단 상태 확인");
                }
            }
            nameDraft_.reset();
            // Rebuild canonical name/#ID labels after the native editor has
            // closed, including a deferred structural refresh or cancellation.
            PostMessageW(GetParent(tree_),labelRefreshMessage,0,0);
            return FALSE;
        }
        if (event->code==TVN_SELCHANGEDW && !updating_) {
            pendingSelection_.reset();
            cancelNameEdit();
            if (draft_) endEdit(false);
            viewed_.reset(); removed_=false;
            const auto item=reinterpret_cast<const NMTREEVIEWW*>(event)->itemNew.hItem;
            for (const auto& [id,handle]:items_) if (handle==item) { viewed_=id; break; }
            selected_.clear();
            if (viewed_) selected_.insert(*viewed_);
            selectionAnchor_=viewed_;
            InvalidateRect(tree_,nullptr,FALSE);
            setText(hint_,defaultHint);
            detail(objects,graph,scene,generation,epoch);
            if (selectionHandler_) selectionHandler_();
        }
        return 0;
    }
private:
    using Field=ProjectProperty;
    static bool packPlacementField(Field field) {
        switch (field) {
        case Field::X: case Field::Y: case Field::Width: case Field::Height:
        case Field::Scale: case Field::Rotation: case Field::Position:
        case Field::Active: case Field::BehindDesktopIcons:
        case Field::Sorting: case Field::Order:return true;
        default:return false;
        }
    }
    enum class ComponentKind { Text, Image, Rectangle, ClickAction, ChildSize, Outline, EditExposure, Animation,
        HoverSend, HoverReceive, Slot, Item, ObjectGroup, IndicatorBar, Clock, ClockText, AudioPlayback, ParticlePlayback, HoverFeedback };
    enum class DialogGroup { Object, Rectangle, Slot, ClickAction, ChildSize, Outline, EditExposure, Animation,
        HoverSend, HoverReceive, Item, ObjectGroup, IndicatorBar, Clock, ClockText, ImageBatch, TextBatch, AudioPlayback, ParticlePlayback, HoverFeedback };
    struct ComponentRow { ComponentKind kind; HWND edit{},remove{},toggle{}; };
    enum class BatchFieldKind { ImageShadow,ImageNineSlice,ImageFilter,Text };
    struct BatchField {
        BatchFieldKind kind;
        unsigned property{};
        bool operator==(const BatchField&) const = default;
    };
    struct ValueRange {
        Field field; DWORD start{},end{}; std::wstring input,label; bool editable{true};
        std::optional<ObjectId> owner;
        bool batchTextContent{};
        std::optional<BatchField> batchField;
        std::optional<double> decimal;
    };
    struct Document {
        std::wstring text;
        std::vector<ValueRange> values;
        std::set<ObjectId> targets;
        std::optional<SceneObject> object;
        std::set<ComponentType> addableComponents,componentsNeedingUpdate,commonComponents;
        std::int32_t minimumUpdateMs{};
        bool batchTextAvailable{};
        bool batchImageAvailable{};
        std::optional<TextFont> commonFont;
        std::optional<ObjectId> desktopOwner;
        bool behindDesktopIcons{};
        ObjectEdit configuration;
        std::map<ComponentKind,std::wstring> setupReasons;
        std::string scene;
        std::uint64_t generation{},epoch{};
    };
    struct Draft {
        ValueRange value;
        SceneObject object;
        ObjectEdit configuration;
        std::string scene;
        std::uint64_t generation{},epoch{};
        std::set<ObjectId> targets;
    };
    struct NameDraft { FieldTarget target; HTREEITEM item{}; };
    static constexpr const wchar_t* defaultHint=L"컴포넌트 버튼에서 편집 · 오른쪽 삭제는 즉시 적용";
    struct Row {
        ObjectId id;
        std::optional<ObjectId> parent;
        std::wstring label;
        bool slot{},item{},group{},hoverReceive{},text{};
    };
    HWND summary_{},treeTitle_{},detailTitle_{},tree_{},details_{},hint_{},input_{},textInput_{};
    HWND objectAdd_{},objectDuplicate_{},objectRemove_{},textEdit_{},imageLoad_{},textRemove_{};
    HWND propertiesEdit_{},objectActive_{},refreshNow_{},componentAdd_{},batchImageFile_{},imageRemove_{};
    HWND slotEdit_{},slotRemove_{},rectangleEdit_{},rectangleRemove_{},clickEdit_{},clickRemove_{};
    HWND childSizeEdit_{},childSizeRemove_{},editExposureEdit_{},editExposureRemove_{},outlineEdit_{},outlineRemove_{};
    HWND basicTitle_{},customTitle_{},itemEdit_{},itemRemove_{},groupEdit_{},groupRemove_{};
    HWND hoverSendEdit_{},hoverSendRemove_{},hoverReceiveEdit_{},hoverReceiveRemove_{},barEdit_{},barRemove_{},clockEdit_{},clockRemove_{},clockTextEdit_{},clockTextRemove_{};
    HWND audioEdit_{},audioRemove_{};
    HWND particleEdit_{},particleRemove_{};
    ParticlePlaybackOptions particlePlaybackOptions_;
    std::array<HWND,19> componentToggle_{};
    HWND animationEdit_{},animationRemove_{};
    HWND feedbackEdit_{},feedbackRemove_{};
    HWND fontFile_{},systemFonts_{},fileFaces_{};
    std::vector<TextFontFace> fontFaceRows_;
    std::set<ObjectId> fontOwnerTargets_;
    std::string fontOwnerScene_;
    std::uint64_t fontOwnerEpoch_{};
    bool fontUpdating_{},fontFamiliesLoaded_{},awaitingFontFaceChoice_{};
    TextHandler textHandler_;
    ImageHandler imageHandler_;
    ImageSourceHandler imageSourceHandler_;
    RefreshHandler refreshHandler_;
    SelectionHandler selectionHandler_;
    ObjectHandler objectHandler_;
    bool objectCommandsEnabled_{},packPlacementOnly_{};
    std::vector<Row> rows_;
    std::map<ObjectId,HTREEITEM> items_;
    std::string treeScene_;
    std::uint64_t treeEpoch_{};
    std::optional<ObjectId> viewed_;
    std::set<ObjectId> selected_;
    std::optional<ObjectId> selectionAnchor_;
    struct SceneSelection {
        std::optional<ObjectId> id; std::string scene; std::uint64_t epoch{};
        std::set<ObjectId> targets;
    };
    std::optional<SceneSelection> pendingSelection_;
    bool updating_{},built_{},removed_{},visible_{true};
    bool previewing_{};
    std::wstring summaryText_;
    EditHandler editHandler_;
    std::function<bool(ObjectId)> indicatorBarUnavailable_;
    NativeFieldEditor fieldEditor_;
    ProjectComponentDialog componentDialog_;
    AnimationEditorDialog animationDialog_;
    std::string animationDialogScene_;
    std::uint64_t animationDialogEpoch_{};
    std::set<ObjectId> animationDialogTargets_;
    ProjectObjectPicker objectPicker_;
    std::optional<DialogGroup> dialogGroup_;
    std::vector<ValueRange> dialogValues_;
    std::set<ObjectId> dialogTargets_;
    std::string dialogScene_;
    std::uint64_t dialogEpoch_{};
    std::function<void(HWND,int,int,int,int)> moveControl_;
    Document document_;
    std::optional<Document> pending_;
    std::optional<Draft> draft_;
    std::optional<NameDraft> nameDraft_;
    std::array<ComponentRow,19> componentButtons() const {
        auto rows=std::array<ComponentRow,19>{{{ComponentKind::Text,textEdit_,textRemove_},{ComponentKind::Image,imageLoad_,imageRemove_},
            {ComponentKind::Rectangle,rectangleEdit_,rectangleRemove_},{ComponentKind::ClickAction,clickEdit_,clickRemove_},
            {ComponentKind::ChildSize,childSizeEdit_,childSizeRemove_},{ComponentKind::Outline,outlineEdit_,outlineRemove_},
            {ComponentKind::EditExposure,editExposureEdit_,editExposureRemove_},
            {ComponentKind::HoverSend,hoverSendEdit_,hoverSendRemove_},
            {ComponentKind::HoverReceive,hoverReceiveEdit_,hoverReceiveRemove_},
            {ComponentKind::Animation,animationEdit_,animationRemove_},
            {ComponentKind::HoverFeedback,feedbackEdit_,feedbackRemove_},
            {ComponentKind::Slot,slotEdit_,slotRemove_},{ComponentKind::Item,itemEdit_,itemRemove_},
            {ComponentKind::ObjectGroup,groupEdit_,groupRemove_},
            {ComponentKind::IndicatorBar,barEdit_,barRemove_},{ComponentKind::Clock,clockEdit_,clockRemove_},
            {ComponentKind::ClockText,clockTextEdit_,clockTextRemove_},
            {ComponentKind::AudioPlayback,audioEdit_,audioRemove_},
            {ComponentKind::ParticlePlayback,particleEdit_,particleRemove_}}};
        for (std::size_t i=0;i<rows.size();++i) rows[i].toggle=componentToggle_[i];
        return rows;
    }
    static ComponentType componentType(ComponentKind kind) {
        switch(kind) {
        case ComponentKind::Text:return ComponentType::Text;
        case ComponentKind::Image:return ComponentType::Image;
        case ComponentKind::Rectangle:return ComponentType::Rectangle;
        case ComponentKind::ClickAction:return ComponentType::ClickAction;
        case ComponentKind::ChildSize:return ComponentType::ChildSize;
        case ComponentKind::Outline:return ComponentType::Outline;
        case ComponentKind::EditExposure:return ComponentType::EditExposure;
        case ComponentKind::HoverSend:return ComponentType::HoverSend;
        case ComponentKind::HoverReceive:return ComponentType::HoverReceive;
        case ComponentKind::Animation:return ComponentType::Animation;
        case ComponentKind::HoverFeedback:return ComponentType::HoverFeedback;
        case ComponentKind::Slot:return ComponentType::Slot;
        case ComponentKind::Item:return ComponentType::Item;
        case ComponentKind::ObjectGroup:return ComponentType::ObjectGroup;
        case ComponentKind::IndicatorBar:return ComponentType::IndicatorBar;
        case ComponentKind::Clock:return ComponentType::Clock;
        case ComponentKind::ClockText:return ComponentType::ClockText;
        case ComponentKind::AudioPlayback:return ComponentType::AudioPlayback;
        case ComponentKind::ParticlePlayback:return ComponentType::ParticlePlayback;
        }
        return ComponentType::Image;
    }
    static bool basicComponent(ComponentKind kind) {
        return componentDescriptor(componentType(kind))->category==ComponentCategory::Basic;
    }
    bool componentPresent(ComponentKind kind) const {
        if (!document_.object) return false;
        const auto& object=*document_.object;
        if (document_.targets.size()>1) {
            if (kind==ComponentKind::AudioPlayback || kind==ComponentKind::ParticlePlayback) return false;
            if (kind==ComponentKind::Image) return document_.batchImageAvailable;
            if (kind==ComponentKind::Text) return document_.batchTextAvailable;
            if (!basicComponent(kind)) return false;
            const auto group=kind==ComponentKind::Rectangle?DialogGroup::Rectangle:
                kind==ComponentKind::ClickAction?DialogGroup::ClickAction:
                kind==ComponentKind::Outline?DialogGroup::Outline:
                kind==ComponentKind::ChildSize?DialogGroup::ChildSize:
                kind==ComponentKind::HoverSend?DialogGroup::HoverSend:
                kind==ComponentKind::HoverReceive?DialogGroup::HoverReceive:
                kind==ComponentKind::HoverFeedback?DialogGroup::HoverFeedback:
                kind==ComponentKind::Animation?DialogGroup::Animation:DialogGroup::EditExposure;
            return std::any_of(document_.values.begin(),document_.values.end(),
                [group](const auto& value) { return groupForValue(value)==group; });
        }
        return hasComponent(object,componentType(kind));
    }
    void layoutComponentRows() {
        if (!moveControl_) return;
        const bool batch=document_.targets.size()>1;
        moveControl_(propertiesEdit_,280,204,batch?424:210,24);
        moveControl_(objectActive_,494,204,104,24);
        moveControl_(refreshNow_,602,204,102,24);
        moveControl_(basicTitle_,280,230,batch?424:205,20);
        moveControl_(customTitle_,500,230,204,20);
        int basicY=252,customY=252;
        int batchCount=0,batchIndex=0;
        if (batch) for (const auto& row:componentButtons())
            if (componentPresent(row.kind)) ++batchCount;
        const int batchSplit=(batchCount+1)/2;
        for (const auto& row:componentButtons()) if (componentPresent(row.kind)) {
            const bool basic=basicComponent(row.kind);
            const bool secondColumn=batch && batchIndex>=batchSplit;
            const int x=batch?(secondColumn?500:280):(basic?280:500);
            const int y=batch?252+23*(secondColumn?batchIndex-batchSplit:batchIndex):(basic?basicY:customY);
            moveControl_(row.edit,x,y,batch?204:112,22);
            if (!batch) moveControl_(row.toggle,x+115,y,48,22);
            moveControl_(row.remove,x+164,y,40,22);
            if (batch) ++batchIndex;
            else (basic?basicY:customY)+=23;
        }
        if (batch && document_.batchImageAvailable)
            moveControl_(batchImageFile_,500,252+23*(batchCount-batchSplit)+2,204,24);
        int componentBottom=std::max(basicY,customY);
        if (batch) {
            componentBottom=252+23*batchSplit;
            if (document_.batchImageAvailable)
                componentBottom=std::max(componentBottom,252+23*(batchCount-batchSplit)+28);
        }
        moveControl_(componentAdd_,280,std::max(414,componentBottom+4),424,25);
    }
    void refreshComponents() {
        if (!propertiesEdit_) return;
        const bool hasObject=visible_ && document_.object.has_value();
        const bool single=document_.targets.size()<=1;
        const bool enabled=hasObject && objectCommandsEnabled_ && !pendingSelection_ && !nameDraft_;
        const bool contentEnabled=enabled && !packPlacementOnly_;
        ShowWindow(propertiesEdit_,hasObject?SW_SHOWNA:SW_HIDE);
        EnableWindow(propertiesEdit_,contentEnabled && !document_.values.empty());
        setText(propertiesEdit_,single?L"객체 속성 편집":L"공통 객체 속성 편집");
        if (hasObject && single)
            SendMessageW(objectActive_,BM_SETCHECK,document_.object->object.active?BST_CHECKED:BST_UNCHECKED,0);
        ShowWindow(objectActive_,hasObject && single?SW_SHOWNA:SW_HIDE);
        EnableWindow(objectActive_,enabled && single);
        ShowWindow(refreshNow_,hasObject && single?SW_SHOWNA:SW_HIDE);
        EnableWindow(refreshNow_,contentEnabled && single && static_cast<bool>(refreshHandler_));
        for (const auto& row:componentButtons()) {
            const bool present=hasObject && componentPresent(row.kind);
            if (single) {
                std::wstring label=componentDescriptor(componentType(row.kind))->name;
                if (document_.setupReasons.contains(row.kind)) label+=L" · 설정 필요";
                setText(row.edit,label);
                if (document_.object)
                    SendMessageW(row.toggle,BM_SETCHECK,document_.object->componentEnabled(componentType(row.kind))?
                        BST_CHECKED:BST_UNCHECKED,0);
            }
            ShowWindow(row.edit,present?SW_SHOWNA:SW_HIDE);
            const bool removable=present && single;
            ShowWindow(row.remove,removable?SW_SHOWNA:SW_HIDE);
            ShowWindow(row.toggle,removable?SW_SHOWNA:SW_HIDE);
            EnableWindow(row.edit,present && contentEnabled);
            EnableWindow(row.remove,removable && contentEnabled);
            EnableWindow(row.toggle,removable && contentEnabled);
        }
        if (!single) { setText(textEdit_,L"텍스트 일괄 편집");setText(imageLoad_,L"이미지 일괄 편집"); }
        const bool batchImage=hasObject && !single && document_.batchImageAvailable;
        ShowWindow(batchImageFile_,batchImage?SW_SHOWNA:SW_HIDE);
        EnableWindow(batchImageFile_,batchImage && !packPlacementOnly_ && batchImageReady());
        ShowWindow(basicTitle_,hasObject?SW_SHOWNA:SW_HIDE);
        ShowWindow(customTitle_,hasObject && single?SW_SHOWNA:SW_HIDE);
        const bool add=hasObject;
        setText(componentAdd_,single?L"+ 컴포넌트 추가":L"+ 컴포넌트 일괄 추가");
        ShowWindow(componentAdd_,add?SW_SHOWNA:SW_HIDE);
        EnableWindow(componentAdd_,add && contentEnabled);
        layoutComponentRows();
    }
#include "native/domains/editor/project_audio_component_ui.inl"
#include "native/domains/editor/project_particle_component_ui.inl"
    static DialogGroup groupForValue(const ValueRange& value) {
        if (value.batchField)
            return value.batchField->kind==BatchFieldKind::Text?DialogGroup::TextBatch:DialogGroup::ImageBatch;
        switch (value.field) {
        case Field::Color: case Field::Opacity: case Field::FillViewport:
        case Field::RectangleWidth: case Field::RectangleHeight:return DialogGroup::Rectangle;
        case Field::ClickType: case Field::ClickPath: case Field::ClickConfirm:return DialogGroup::ClickAction;
        case Field::ItemName:
        case Field::ItemTooltipEnabled: case Field::ItemTooltipDisplayId: case Field::ItemTooltipTextId:
        case Field::ItemTooltipOffsetX: case Field::ItemTooltipOffsetY:
        case Field::ItemTooltipMargin:return DialogGroup::Item;
        case Field::HoverFeedbackScaleEnabled: case Field::HoverFeedbackScale:
        case Field::HoverFeedbackPressEnabled: case Field::HoverFeedbackPressScale:
        case Field::HoverFeedbackPressEase: case Field::HoverFeedbackPressDelay: case Field::HoverFeedbackPressDuration:
        case Field::HoverFeedbackClickEnabled: case Field::HoverFeedbackClickScale:
        case Field::HoverFeedbackClickExpandEase: case Field::HoverFeedbackClickExpandDelay: case Field::HoverFeedbackClickExpandDuration:
        case Field::HoverFeedbackClickReturnEase: case Field::HoverFeedbackClickReturnDelay: case Field::HoverFeedbackClickReturnDuration:
        case Field::HoverFeedbackEnterEase: case Field::HoverFeedbackEnterDelay: case Field::HoverFeedbackEnterDuration:
        case Field::HoverFeedbackExitEase: case Field::HoverFeedbackExitDelay: case Field::HoverFeedbackExitDuration:
        case Field::HoverFeedbackPivotX: case Field::HoverFeedbackPivotY:
        case Field::HoverFeedbackOutlineEnabled: case Field::HoverFeedbackOutlineColor:
        case Field::HoverFeedbackOutlineWidth:return DialogGroup::HoverFeedback;
        case Field::HoverTargets:return DialogGroup::HoverSend;
        case Field::HoverReceiveKind: case Field::HoverDisplayMode:return DialogGroup::HoverReceive;
        case Field::ClockUse24Hour: case Field::ClockShowAmPm:return DialogGroup::ClockText;
        case Field::AnimationShowStartScale: case Field::AnimationReleaseEndScale:
        case Field::AnimationShowEase: case Field::AnimationShowDelay: case Field::AnimationShowDuration:
        case Field::AnimationValueEase: case Field::AnimationValueDelay: case Field::AnimationValueDuration:
        case Field::AnimationReleaseEase: case Field::AnimationReleaseDelay: case Field::AnimationReleaseDuration:
            return DialogGroup::Animation;
        case Field::GroupTemplate: case Field::CountX: case Field::CountY: case Field::SpaceX: case Field::SpaceY:
        case Field::GroupHoverRadius: case Field::GroupHoverExtraSpacing:
            return DialogGroup::ObjectGroup;
        case Field::BarSource: case Field::BarValueMode: case Field::BarDirection: case Field::BarDrive:
        case Field::BarManualPercent:return DialogGroup::IndicatorBar;
        case Field::ChildSizeChildId: case Field::ChildSizeWidthEnabled: case Field::ChildSizeHeightEnabled:
        case Field::ChildSizeWidthOffset: case Field::ChildSizeHeightOffset:return DialogGroup::ChildSize;
        case Field::Outline: case Field::OutlineColor: case Field::OutlineWidth:return DialogGroup::Outline;
        case Field::ImagePath: case Field::ImagePixelGrid: case Field::ImageCropTop: case Field::ImageCropBottom:
        case Field::ImageOffsetX: case Field::ImageOffsetY: case Field::ImageScale:
        case Field::ImageCropLeft: case Field::ImageCropRight: case Field::Dynamic:
        case Field::Playback:return DialogGroup::ImageBatch;
        default:return DialogGroup::Object;
        }
    }
    static bool toggleBatchField(BatchField field) {
        if (field.kind==BatchFieldKind::ImageShadow)
            return field.property==static_cast<unsigned>(ImageShadowProperty::Enabled);
        if (field.kind==BatchFieldKind::ImageNineSlice)
            return field.property==static_cast<unsigned>(ImageNineSliceProperty::Enabled);
        if (field.kind!=BatchFieldKind::Text) return false;
        switch (static_cast<TextProperty>(field.property)) {
        case TextProperty::Italic: case TextProperty::Underline: case TextProperty::Strikeout:
        case TextProperty::Smooth: case TextProperty::Wrap: case TextProperty::OutlineEnabled:
        case TextProperty::ShadowEnabled:return true;
        default:return false;
        }
    }
    static bool toggleField(const ValueRange& value) {
        if (value.batchField) return toggleBatchField(*value.batchField);
        switch(value.field) {
        case Field::Active: case Field::DragEnabled: case Field::DragSnapAlways:
        case Field::BehindDesktopIcons: case Field::Outline:
        case Field::LeftClickAllowed: case Field::DragAllowed: case Field::RightClickAllowed: case Field::Hover: case Field::Dynamic:
        case Field::TransparentClickThrough: case Field::BlockEditInput:
        case Field::ClickConfirm: case Field::FillViewport:
        case Field::ChildSizeWidthEnabled: case Field::ChildSizeHeightEnabled:
        case Field::HoverFeedbackScaleEnabled: case Field::HoverFeedbackOutlineEnabled:
        case Field::HoverFeedbackPressEnabled: case Field::HoverFeedbackClickEnabled:
        case Field::ItemTooltipEnabled:
        case Field::ClockUse24Hour: case Field::ClockShowAmPm:return true;
        default:return false;
        }
    }
    static const wchar_t* clickActionTypeLabel(LaunchType type) {
        switch (type) {
        case LaunchType::Text:return L"직접 경로 입력";
        case LaunchType::File:return L"파일";
        case LaunchType::Folder:return L"폴더";
        case LaunchType::Application:return L"프로그램";
        case LaunchType::Object:return L"객체 활성화 제어";
        case LaunchType::DetailScene:return L"하위 장면 열기";
        }
        return L"알 수 없음";
    }
    static const wchar_t* dialogTitle(DialogGroup group) {
        switch (group) {
        case DialogGroup::Object:return L"객체 속성 편집";
        case DialogGroup::Rectangle:return L"사각형 편집";
        case DialogGroup::Slot:return L"슬롯 편집";
        case DialogGroup::Item:return L"실행 객체 편집";
        case DialogGroup::ObjectGroup:return L"객체 묶음 편집";
        case DialogGroup::HoverSend:return L"호버 호출 보내기 편집";
        case DialogGroup::HoverReceive:return L"호버 호출 받기 편집";
        case DialogGroup::IndicatorBar:return L"표시 막대 편집";
        case DialogGroup::Clock:return L"시계 편집";
        case DialogGroup::ClockText:return L"시계 텍스트 편집";
        case DialogGroup::AudioPlayback:return L"오디오 재생 편집";
        case DialogGroup::ParticlePlayback:return L"파티클 재생 편집";
        case DialogGroup::ClickAction:return L"클릭 동작 편집";
        case DialogGroup::ChildSize:return L"자식 크기 연결 편집";
        case DialogGroup::Outline:return L"Outline 편집";
        case DialogGroup::EditExposure:return L"노출 객체 편집";
        case DialogGroup::Animation:return L"애니메이션 편집";
        case DialogGroup::HoverFeedback:return L"마우스 강조 편집";
        case DialogGroup::ImageBatch:return L"이미지 일괄 편집";
        case DialogGroup::TextBatch:return L"텍스트 일괄 편집";
        }
        return L"컴포넌트 편집";
    }
    static std::optional<ComponentKind> componentKindForDialog(DialogGroup group) {
        switch(group) {
        case DialogGroup::ImageBatch:return ComponentKind::Image;
        case DialogGroup::TextBatch:return ComponentKind::Text;
        case DialogGroup::Rectangle:return ComponentKind::Rectangle;
        case DialogGroup::Slot:return ComponentKind::Slot;
        case DialogGroup::ClickAction:return ComponentKind::ClickAction;
        case DialogGroup::ChildSize:return ComponentKind::ChildSize;
        case DialogGroup::Outline:return ComponentKind::Outline;
        case DialogGroup::EditExposure:return ComponentKind::EditExposure;
        case DialogGroup::Animation:return ComponentKind::Animation;
        case DialogGroup::HoverFeedback:return ComponentKind::HoverFeedback;
        case DialogGroup::HoverSend:return ComponentKind::HoverSend;
        case DialogGroup::HoverReceive:return ComponentKind::HoverReceive;
        case DialogGroup::Item:return ComponentKind::Item;
        case DialogGroup::ObjectGroup:return ComponentKind::ObjectGroup;
        case DialogGroup::IndicatorBar:return ComponentKind::IndicatorBar;
        case DialogGroup::Clock:return ComponentKind::Clock;
        case DialogGroup::ClockText:return ComponentKind::ClockText;
        case DialogGroup::AudioPlayback:return ComponentKind::AudioPlayback;
        case DialogGroup::ParticlePlayback:return ComponentKind::ParticlePlayback;
        default:return {};
        }
    }
    static bool objectReferenceField(Field field) {
        switch (field) {
        case Field::Parents: case Field::ChildSizeChildId: case Field::GroupTemplate:
        case Field::HoverTargets: case Field::ClickPath:
        case Field::ItemTooltipDisplayId: case Field::ItemTooltipTextId:return true;
        default:return false;
        }
    }
    std::vector<ProjectObjectPickerEntry> objectPickerCandidates(Field field) const {
        std::vector<ProjectObjectPickerEntry> result;
        if (!document_.object || document_.targets.size()!=1) return result;
        const auto source=document_.object->id;
        std::map<ObjectId,const Row*> indexed;
        for (const auto& row:rows_) indexed.emplace(row.id,&row);
        const auto lineageContains=[&](ObjectId node,ObjectId ancestor) {
            for (std::size_t hops=0;hops<rows_.size();++hops) {
                if (node==ancestor) return true;
                const auto found=indexed.find(node);
                if (found==indexed.end() || !found->second->parent) break;
                node=*found->second->parent;
            }
            return false;
        };
        for (const auto& row:rows_) {
            bool eligible=false;
            switch (field) {
            case Field::Parents:
                eligible=row.id!=source && !lineageContains(row.id,source);
                if (eligible && row.slot && document_.object->item())
                    eligible=std::none_of(rows_.begin(),rows_.end(),[&](const Row& child) {
                        return child.parent==row.id && child.item && child.id!=source;
                    });
                break;
            case Field::ChildSizeChildId:
                eligible=row.parent==source &&
                    std::find(document_.configuration.children.begin(),document_.configuration.children.end(),row.id)
                        !=document_.configuration.children.end();
                break;
            case Field::GroupTemplate:
                eligible=!lineageContains(source,row.id) &&
                    (!document_.object->custom.indicatorBar || row.parent==source);
                break;
            case Field::HoverTargets:eligible=row.hoverReceive && row.id!=source;break;
            case Field::ItemTooltipDisplayId:
                eligible=row.id!=source && !lineageContains(source,row.id) && !lineageContains(row.id,source);
                break;
            case Field::ItemTooltipTextId: {
                const auto tooltip=document_.object->custom.item?document_.object->custom.item->tooltip:std::nullopt;
                eligible=row.text && tooltip && tooltip->displayObjectId && lineageContains(row.id,tooltip->displayObjectId);
                break;
            }
            case Field::ClickPath:eligible=true;break;
            default:break;
            }
            if (!eligible) continue;
            int depth=0;
            for (auto parent=row.parent;parent && depth<20;) {
                ++depth;
                const auto found=indexed.find(*parent);
                parent=found==indexed.end()?std::nullopt:found->second->parent;
            }
            result.push_back({row.id,row.label,depth});
        }
        return result;
    }
    std::vector<ProjectComponentDialogField> dialogFields(DialogGroup group) {
        std::vector<ProjectComponentDialogField> fields;
        dialogValues_.clear();
        // Single-image editing belongs entirely to ImageEditor and its tabs.
        if (group==DialogGroup::ImageBatch && document_.targets.size()==1) return fields;
        if (document_.object && document_.targets.size()==1)
            if (const auto kind=componentKindForDialog(group);kind && componentPresent(*kind)) {
                const bool enabled=document_.object->componentEnabled(componentType(*kind));
                const auto input=enabled?std::wstring(L"1"):std::wstring(L"0");
                dialogValues_.push_back({Field::Name,0,0,input,L"컴포넌트 활성화",true,{}});
                fields.push_back({L"컴포넌트 활성화",enabled?L"켜짐":L"꺼짐",input,true,false,false,L"",true});
            }
        if (group==DialogGroup::AudioPlayback) appendAudioDialogFields(fields);
        if (group==DialogGroup::ParticlePlayback) appendParticleDialogFields(fields);
        for (const auto& value:document_.values) {
            if (groupForValue(value)!=group) continue;
            if (group==DialogGroup::Animation && value.field!=Field::AnimationValueEase &&
                value.field!=Field::AnimationValueDelay && value.field!=Field::AnimationValueDuration) continue;
            auto display=value.start<=value.end && value.end<=document_.text.size()?
                document_.text.substr(value.start,value.end-value.start):value.input;
            std::replace(display.begin(),display.end(),L'\r',L' ');
            std::replace(display.begin(),display.end(),L'\n',L' ');
            auto label=value.label;
            if (value.field==Field::CountX || value.field==Field::CountY)
                label+=L" · 줄이면 범위 밖 칸과 후손 삭제";
            if (value.batchField) {
                const auto& batch=*value.batchField;
                if (batch.kind==BatchFieldKind::ImageShadow) label=L"그림자 · "+label;
                else if (batch.kind==BatchFieldKind::ImageNineSlice) label=L"9 슬라이스 · "+label;
                else if (batch.kind==BatchFieldKind::ImageFilter) label=L"축소 필터 · "+label;
                else {
                    const auto field=static_cast<TextProperty>(batch.property);
                    const wchar_t* section=field>=TextProperty::ShadowEnabled?L"텍스트 그림자 · ":
                        field>=TextProperty::OutlineEnabled?L"텍스트 외곽선 · ":
                        field>=TextProperty::Color?L"텍스트 색상 · ":
                        field>=TextProperty::SizeMode?L"텍스트 배치 · ":L"텍스트 본문 · ";
                    label=std::wstring(section)+label;
                }
            }
            dialogValues_.push_back(value);
            const bool objectReference=value.editable && !value.batchField && document_.targets.size()==1 &&
                objectReferenceField(value.field) &&
                (value.field!=Field::ClickPath || (document_.object && document_.object->basic.clickAction &&
                    document_.object->basic.clickAction->type==LaunchType::Object));
            const bool imageFile=value.editable && value.field==Field::ImagePath && group==DialogGroup::ImageBatch;
            const auto pickerLabel=imageFile?L"이미지 불러오기…":
                value.field==Field::ClickType?L"유형/대상 선택…":
                objectReference?L"객체 선택…":L"";
            fields.push_back({std::move(label),std::move(display),value.input,value.editable,value.batchTextContent,
                objectReference,pickerLabel,toggleField(value),value.decimal.has_value()});
        }
        if (group==DialogGroup::ClickAction && fields.empty() && document_.object &&
            document_.targets.size()==1 && !document_.object->basic.clickAction) {
            dialogValues_.push_back({Field::ClickType,0,0,L"",L"실행 유형",false,{}});
            fields.push_back({L"실행 유형",L"연결 없음",L"",false,false,false,L"유형/대상 선택…"});
            dialogValues_.push_back({Field::ClickPath,0,0,L"",L"실행 대상",true,{}});
            fields.push_back({L"실행 대상",L"연결 없음",L"",true,false,false});
            dialogValues_.push_back({Field::ClickConfirm,0,0,L"0",L"실행 전 확인",true,{}});
            fields.push_back({L"실행 전 확인",L"0",L"0",true,false,false,L"",true});
        }
        if (group==DialogGroup::Object && document_.object && document_.targets.size()==1) {
            const std::wstring label=L"객체 전체 정보 (읽기 전용)";
            dialogValues_.push_back({Field::Name,0,0,L"",label,false,{}});
            fields.push_back({label,L"ID · 연결 · 기본/커스텀 컴포넌트",document_.text,false,true,false});
        }
        const auto customKind=[&]() -> std::optional<ComponentKind> {
            switch(group) {
            case DialogGroup::Slot:return ComponentKind::Slot;
            case DialogGroup::Item:return ComponentKind::Item;
            case DialogGroup::HoverFeedback:return ComponentKind::HoverFeedback;
            case DialogGroup::ObjectGroup:return ComponentKind::ObjectGroup;
            case DialogGroup::HoverSend:return ComponentKind::HoverSend;
            case DialogGroup::HoverReceive:return ComponentKind::HoverReceive;
            case DialogGroup::IndicatorBar:return ComponentKind::IndicatorBar;
            case DialogGroup::Clock:return ComponentKind::Clock;
            case DialogGroup::ClockText:return ComponentKind::ClockText;
        case DialogGroup::AudioPlayback:return ComponentKind::AudioPlayback;
        case DialogGroup::ParticlePlayback:return ComponentKind::ParticlePlayback;
            default:return {};
            }
        }();
        if (customKind && document_.object && componentPresent(*customKind)) {
            const std::wstring label=L"구성 상태";
            const auto reason=document_.setupReasons.find(*customKind);
            dialogValues_.push_back({Field::Name,0,0,L"",label,false,{}});
            fields.push_back({label,reason==document_.setupReasons.end()?L"설정 완료":L"설정 필요 · "+reason->second,
                L"",false,false,false});
        }
        if (group==DialogGroup::Item && document_.object) {
            const auto parent=std::find_if(document_.values.begin(),document_.values.end(),[](const auto& value){return value.field==Field::Parents;});
            if (parent!=document_.values.end()) {
                dialogValues_.push_back(*parent);
                fields.push_back({L"부모 객체 ID",parent->input.empty()?L"없음":parent->input,parent->input,true,false,true,L"객체 선택…"});
            }
        }
        if (group==DialogGroup::Clock && document_.object) {
            const auto grid=std::find_if(document_.values.begin(),document_.values.end(),[](const auto& value){return value.field==Field::ImagePixelGrid;});
            if (grid!=document_.values.end()) {
                dialogValues_.push_back(*grid);
                fields.push_back({L"이미지 픽셀 격자 (16 또는 64)",grid->input,grid->input,true,false,false});
            }
        }
        return fields;
    }
    void refreshOpenDialog() {
        if (animationDialog_.isOpen()) {
            if (!document_.object || !document_.object->basic.animation) animationDialog_.close();
            else animationDialog_.update(*document_.object->basic.animation);
        }
        if (!componentDialog_.isOpen() || !dialogGroup_ || !document_.object) return;
        auto fields=dialogFields(*dialogGroup_);
        if (fields.empty()) {
            objectPicker_.close();
            componentDialog_.close();
            dialogGroup_.reset();
            dialogValues_.clear();
            return;
        }
        componentDialog_.update(std::move(fields));
    }
    void openAnimationEditor() {
        if (!visible_ || !objectCommandsEnabled_ || !editHandler_ || !document_.object ||
            !document_.object->basic.animation || pendingSelection_) return;
        objectPicker_.close();componentDialog_.close();dialogGroup_.reset();dialogValues_.clear();
        animationDialogScene_=document_.scene;animationDialogEpoch_=document_.epoch;animationDialogTargets_=document_.targets;
        const auto scene=animationDialogScene_;const auto epoch=animationDialogEpoch_;const auto targets=animationDialogTargets_;
        animationDialog_.show(GetParent(tree_),L"애니메이션 조합 · #"+std::to_wstring(document_.object->id),
            *document_.object->basic.animation,
            [this,scene,epoch,targets](AnimationTrigger trigger,const AnimationClip& clip) -> std::wstring {
                if (!visible_ || !objectCommandsEnabled_ || !editHandler_ || !document_.object || pendingSelection_ ||
                    document_.scene!=scene || document_.epoch!=epoch || document_.targets!=targets ||
                    !document_.object->basic.animation) return L"장면 또는 선택이 변경되었습니다. 편집창을 다시 여세요.";
                const FieldTarget target{scene,document_.generation,epoch,0};
                const auto result=editHandler_(ProjectEditRequest{targets,
                    ProjectBatchComponentEdit{BatchSetAnimationClip{trigger,clip}},target},scene,target.generation);
                if (FAILED(result.code) || result.phase==ProjectEditPhase::Rejected)
                    return result.message.empty()?L"애니메이션을 적용하지 못했습니다.":result.message;
                setText(hint_,result.durable?L"저장됨":L"적용됨 · 저장 결과는 상단 상태 확인");return {};
            },[this] {openComponentDialog(DialogGroup::Animation,true);});
        animationDialog_.setClipboardActions(makeComponentClipboardActions(ComponentType::Animation));
    }
    void openComponentDialog(DialogGroup group,bool legacyAnimation=false) {
        if (!visible_ || !objectCommandsEnabled_ || !editHandler_ || !document_.object || pendingSelection_) return;
        if (group==DialogGroup::ImageBatch && document_.targets.size()==1) {
            objectPicker_.close();componentDialog_.close();dialogGroup_.reset();dialogValues_.clear();
            if (imageHandler_) if (const auto target=imageTarget()) imageHandler_(*target);
            return;
        }
        if (group==DialogGroup::Animation && !legacyAnimation) {openAnimationEditor();return;}
        objectPicker_.close();
        auto fields=dialogFields(group);
        if (fields.empty()) {setText(hint_,L"이 컴포넌트에서 편집할 값을 찾지 못했습니다.");return;}
        dialogGroup_=group;dialogTargets_=document_.targets;dialogScene_=document_.scene;dialogEpoch_=document_.epoch;
        const auto title=std::wstring(group==DialogGroup::Object && document_.targets.size()>1?
            L"공통 객체 속성 편집":
            dialogTitle(group))+L" · #"+std::to_wstring(document_.object->id);
        const auto scene=dialogScene_;
        const auto targets=dialogTargets_;
        const auto epoch=dialogEpoch_;
        componentDialog_.show(GetParent(tree_),title,std::move(fields),
            [this,scene,epoch,targets](std::size_t index,const std::wstring& input) {
                return applyDialogField(scene,epoch,targets,index,input);
            },[this](std::size_t index) { openObjectPicker(index); });
        const auto component=componentKindForDialog(group);
        componentDialog_.setClipboardActions(component?makeComponentClipboardActions(componentType(*component)):ComponentClipboardActions{});
    }
    void chooseClickActionTarget() {
        if (!componentDialog_.isOpen() || !editHandler_ || !document_.object || !dialogGroup_ ||
            *dialogGroup_!=DialogGroup::ClickAction || document_.targets.size()!=1 || pendingSelection_) return;
        const FieldTarget context{document_.scene,document_.generation,document_.epoch,document_.object->id};
        auto previous=document_.object->basic.clickAction.value_or(LaunchAction{});
        std::vector<LaunchObjectChoice> objects;
        objects.reserve(rows_.size());
        for (const auto& row:rows_) objects.push_back({row.id,row.label});
        auto picked=chooseLaunchTarget(componentDialog_.handle(),componentDialog_.pickerButton(),false,
            std::span<const LaunchObjectChoice>(objects),&previous,true);
        if (FAILED(picked.code)) { componentDialog_.showError(L"실행 대상을 선택하지 못했습니다.");return; }
        if (!picked.action) return;
        if (!componentDialog_.isOpen() || !editHandler_ || !dialogGroup_ || *dialogGroup_!=DialogGroup::ClickAction ||
            !document_.object || document_.scene!=context.sceneId || document_.epoch!=context.epoch ||
            document_.generation!=context.generation || document_.object->id!=context.objectId ||
            document_.targets!=std::set<ObjectId>{context.objectId}) {
            componentDialog_.showError(L"장면 또는 선택이 변경되었습니다. 편집창을 다시 여세요.");return;
        }
        picked.action->confirmBeforeRun=previous.confirmBeforeRun;
        const auto result=editHandler_(ProjectEditRequest{{context.objectId},
            ProjectSetClickAction{std::move(picked.action)},context},context.sceneId,context.generation);
        if (FAILED(result.code) || result.phase==ProjectEditPhase::Rejected)
            componentDialog_.showError(result.message.empty()?L"실행 대상을 적용하지 못했습니다.":result.message);
        else {
            setText(hint_,result.durable?L"저장됨":result.phase==ProjectEditPhase::Queued?
                L"처리 중 · 저장 결과는 상단 상태 확인":L"적용됨 · 저장 결과는 상단 상태 확인");
        }
    }
    void openObjectPicker(std::size_t index) {
        if (!componentDialog_.isOpen() || !dialogGroup_ || !document_.object || pendingSelection_ ||
            index>=dialogValues_.size()) return;
        const auto value=dialogValues_[index];
        if (*dialogGroup_==DialogGroup::AudioPlayback) { chooseAudioDialogFile(index); return; }
        if (*dialogGroup_==DialogGroup::ParticlePlayback) { chooseParticleDialogTarget(index); return; }
        if (*dialogGroup_==DialogGroup::ImageBatch && value.field==Field::ImagePath && value.editable) {
            if (document_.targets.size()>1) chooseBatchImageFile();
            else if (imageHandler_ && objectCommandsEnabled_)
                if (const auto target=imageTarget()) imageHandler_(*target);
            return;
        }
        if (document_.targets.size()!=1) return;
        if (value.field==Field::ClickType && *dialogGroup_==DialogGroup::ClickAction) {
            chooseClickActionTarget();return;
        }
        if (!value.editable || value.batchField || !objectReferenceField(value.field)) return;
        auto entries=objectPickerCandidates(value.field);
        if (entries.empty()) { componentDialog_.showError(L"선택할 수 있는 객체가 없습니다.");return; }
        std::set<ObjectId> allowed;
        for (const auto& entry:entries) allowed.insert(entry.id);
        const auto scene=document_.scene;
        const auto epoch=document_.epoch;
        const auto targets=document_.targets;
        const auto group=*dialogGroup_;
        const auto title=L"객체 선택 · "+value.label;
        objectPicker_.show(componentDialog_.handle(),title,std::move(entries),
            [this,scene,epoch,targets,group,value,index,allowed=std::move(allowed)](ObjectId id) {
                if (!componentDialog_.isOpen() || !dialogGroup_ || *dialogGroup_!=group ||
                    !document_.object || pendingSelection_ || document_.scene!=scene ||
                    document_.epoch!=epoch || document_.targets!=targets || index>=dialogValues_.size() ||
                    !dialogValues_[index].editable || dialogValues_[index].field!=value.field ||
                    dialogValues_[index].owner!=value.owner ||
                    dialogValues_[index].batchField!=value.batchField || dialogValues_[index].label!=value.label ||
                    !allowed.contains(id)) {
                    componentDialog_.showError(L"장면 또는 편집 항목이 변경되었습니다. 객체를 다시 선택하세요.");
                    return;
                }
                const auto current=objectPickerCandidates(value.field);
                if (std::none_of(current.begin(),current.end(),[&](const auto& entry) {return entry.id==id;})) {
                    componentDialog_.showError(L"이 객체는 더 이상 연결할 수 없습니다. 객체를 다시 선택하세요.");
                    return;
                }
                auto input=std::to_wstring(id);
                if (value.field==Field::HoverTargets) {
                    auto existing=dialogValues_[index].input;
                    std::replace(existing.begin(),existing.end(),L',',L' ');
                    std::wistringstream stream(existing);ObjectId member{};bool found=false;
                    while (stream>>member) if (member==id) {found=true;break;}
                    input=found?dialogValues_[index].input:
                        dialogValues_[index].input.empty()?input:dialogValues_[index].input+L", "+input;
                }
                if (value.field==Field::ClickPath) {
                    const auto previous=parseObjectAction(dialogValues_[index].input);
                    input=makeObjectAction({id,previous?previous->mode:ObjectActionMode::Toggle}).path;
                }
                componentDialog_.applyPickedValue(index,input);
            });
    }
    std::wstring applyDialogField(const std::string& scene,std::uint64_t epoch,
        const std::set<ObjectId>& targets,std::size_t index,const std::wstring& input) {
        if (!editHandler_ || !document_.object || document_.scene!=scene || document_.epoch!=epoch ||
            document_.targets!=targets || index>=dialogValues_.size())
            return L"장면 또는 선택이 변경되었습니다. 편집창을 다시 여세요.";
        const auto selected=dialogValues_[index];
        if (!selected.editable) return L"읽기 전용 값입니다.";
        if (selected.label==L"컴포넌트 활성화" && dialogGroup_ && targets.size()==1) {
            const auto kind=componentKindForDialog(*dialogGroup_);
            if (!kind || !componentPresent(*kind)) return L"컴포넌트가 변경되었습니다. 창을 다시 여세요.";
            std::wstring error;
            const auto parsed=parseProjectProperty(Field::Active,input,error);
            if (!parsed) return error;
            const FieldTarget target{scene,document_.generation,epoch,document_.object->id};
            const auto result=editHandler_(ProjectEditRequest{targets,
                ProjectEditComponent{componentType(*kind),ComponentOperation::SetEnabled,std::get<bool>(parsed->value)},target},
                scene,target.generation);
            if (FAILED(result.code) || result.phase==ProjectEditPhase::Rejected)
                return result.message.empty()?L"활성화 설정을 적용하지 못했습니다.":result.message;
            setText(hint_,result.durable?L"저장됨":L"적용됨 · 저장 결과는 상단 상태 확인");
            return {};
        }
        if (dialogGroup_ && *dialogGroup_==DialogGroup::AudioPlayback && selected.label==L"오디오 파일")
            return applyAudioDialogPath(input);
        if (dialogGroup_ && *dialogGroup_==DialogGroup::ParticlePlayback && selected.label==L"대상 파티클")
            return applyParticleDialogTarget(input);
        const auto found=std::find_if(document_.values.begin(),document_.values.end(),[&](const auto& value) {
            return value.field==selected.field && value.batchField==selected.batchField &&
                value.owner==selected.owner && value.label==selected.label;
        });
        if (found==document_.values.end() && !((selected.field==Field::ClickPath || selected.field==Field::ClickConfirm) &&
            dialogGroup_==DialogGroup::ClickAction && targets.size()==1 && !document_.object->basic.clickAction))
            return L"편집 항목이 변경되었습니다. 창을 다시 여세요.";
        const auto value=found==document_.values.end()?selected:*found;
        if (!value.editable) return L"읽기 전용 값입니다.";
        std::wstring error;
        const FieldTarget context{scene,document_.generation,epoch,
            targets.size()>1?0:value.owner.value_or(document_.object->id)};
        ProjectEditRequest request;
        if (value.batchField) {
            const auto patch=parseBatchField(*value.batchField,input,error);
            if (!patch) return error;
            request=ProjectEditRequest{targets,*patch,FieldTarget{scene,context.generation,epoch,0}};
        } else if ((value.field==Field::ClickPath || value.field==Field::ClickConfirm) &&
            !document_.object->basic.clickAction) {
            auto action=LaunchAction{};
            if (value.field==Field::ClickPath) {
                action.path=input;
            } else {
                const auto patch=parseProjectProperty(value.field,input,error);
                if (!patch) return error;
                action.confirmBeforeRun=std::get<bool>(patch->value);
            }
            request=ProjectEditRequest{{context.objectId},ProjectSetClickAction{std::move(action)},context};
        } else {
            const auto patch=value.field==Field::Rotation?parseDraftProperty(value,input,error):
                parseProjectProperty(value.field,input,error);
            if (!patch) return error;
            if (value.field==Field::BarSource && targets.size()==1 &&
                document_.object->custom.indicatorBar) {
                const auto source=std::get_if<IndicatorBarSource>(&patch->value);
                const auto currentMs=document_.object->object.updateMs;
                const bool pdh=source && (*source==IndicatorBarSource::Cpu || *source==IndicatorBarSource::Gpu);
                const auto minimum=pdh?1000:1;
                if (source && *source!=IndicatorBarSource::Manual && currentMs<minimum) {
                    const auto updateMs=promptProjectUpdateMs(componentDialog_.handle(),
                        L"자동 표시 막대의 갱신 간격을 지정하세요.",minimum);
                    if (!updateMs) return L"UpdateMs 입력을 취소했습니다.";
                    if (!document_.object || !document_.object->custom.indicatorBar ||
                        document_.scene!=scene || document_.epoch!=epoch ||
                        document_.generation!=context.generation || document_.object->id!=context.objectId)
                        return L"장면 또는 선택이 변경되었습니다. 편집창을 다시 여세요.";
                    auto config=*document_.object->custom.indicatorBar;
                    config.source=*source;
                    request=ProjectEditRequest{{context.objectId},
                        ProjectSetIndicatorBar{std::move(config),updateMs},context};
                }
            }
            if (request.targets.empty()) request=targets.size()>1?
                ProjectEditRequest{targets,ProjectBatchComponentEdit{BatchPatchField{*patch}},
                    FieldTarget{scene,context.generation,epoch,0}}:
                ProjectEditRequest{{context.objectId},*patch,context};
        }
        const auto result=editHandler_(request,scene,context.generation);
        if (FAILED(result.code) || result.phase==ProjectEditPhase::Rejected)
            return result.message.empty()?L"입력값을 확인하세요.":result.message;
        setText(hint_,result.durable?L"저장됨":result.phase==ProjectEditPhase::Queued?
            L"처리 중 · 저장 결과는 상단 상태 확인":L"적용됨 · 저장 결과는 상단 상태 확인");
        return {};
    }
    bool submitComponentEdit(ProjectEditValue value) {
        const bool batch=std::holds_alternative<ProjectBatchComponentEdit>(value);
        if (!editHandler_ || !objectCommandsEnabled_ || !visible_ || !document_.object ||
            document_.targets.empty() || (!batch && document_.targets.size()!=1) ||
            (batch && document_.targets!=selected_) || pendingSelection_) return false;
        const FieldTarget target{document_.scene,document_.generation,document_.epoch,batch?0:document_.object->id};
        const auto result=editHandler_(ProjectEditRequest{document_.targets,std::move(value),target},
            target.sceneId,target.generation);
        setText(hint_,FAILED(result.code)?result.message:result.durable?L"저장됨":
            result.phase==ProjectEditPhase::Queued?L"처리 중 · 저장 결과는 상단 상태 확인":
            L"적용됨 · 저장 결과는 상단 상태 확인");
        return SUCCEEDED(result.code) && result.phase!=ProjectEditPhase::Rejected;
    }
    bool handleComponentCommand(int id) {
        for (const auto& row:componentButtons()) {
            if (id==GetDlgCtrlID(row.toggle)) {
                if (!componentPresent(row.kind) || !document_.object || document_.targets.size()!=1) return true;
                const auto next=SendMessageW(row.toggle,BM_GETCHECK,0,0)==BST_CHECKED;
                if (!submitComponentEdit(ProjectEditComponent{componentType(row.kind),ComponentOperation::SetEnabled,next}))
                    SendMessageW(row.toggle,BM_SETCHECK,document_.object->componentEnabled(componentType(row.kind))?
                        BST_CHECKED:BST_UNCHECKED,0);
                return true;
            }
            if (id==GetDlgCtrlID(row.edit)) {
                if (row.kind==ComponentKind::Text || row.kind==ComponentKind::Image) return false;
                const auto group=row.kind==ComponentKind::Rectangle?DialogGroup::Rectangle:
                    row.kind==ComponentKind::Slot?DialogGroup::Slot:
                    row.kind==ComponentKind::ClickAction?DialogGroup::ClickAction:
                    row.kind==ComponentKind::ChildSize?DialogGroup::ChildSize:
                    row.kind==ComponentKind::Outline?DialogGroup::Outline:
                    row.kind==ComponentKind::Item?DialogGroup::Item:
                    row.kind==ComponentKind::ObjectGroup?DialogGroup::ObjectGroup:
                    row.kind==ComponentKind::HoverSend?DialogGroup::HoverSend:
                    row.kind==ComponentKind::HoverReceive?DialogGroup::HoverReceive:
                    row.kind==ComponentKind::Animation?DialogGroup::Animation:
                    row.kind==ComponentKind::HoverFeedback?DialogGroup::HoverFeedback:
                    row.kind==ComponentKind::IndicatorBar?DialogGroup::IndicatorBar:
                    row.kind==ComponentKind::Clock?DialogGroup::Clock:
                    row.kind==ComponentKind::ClockText?DialogGroup::ClockText:
                    row.kind==ComponentKind::AudioPlayback?DialogGroup::AudioPlayback:
                    row.kind==ComponentKind::ParticlePlayback?DialogGroup::ParticlePlayback:DialogGroup::EditExposure;
                openComponentDialog(group);
                return true;
            }
            if (id!=GetDlgCtrlID(row.remove)) continue;
            if (!componentPresent(row.kind) || !document_.object || document_.targets.size()!=1) return true;
            componentDialog_.close();dialogGroup_.reset();dialogValues_.clear();
            submitComponentEdit(ProjectEditComponent{componentType(row.kind),ComponentOperation::Remove,{}});
            return true;
        }
        return false;
    }
    static BatchComponentKind batchAddKind(ComponentKind kind) {
        switch (kind) {
        case ComponentKind::Image:return BatchComponentKind::Image;
        case ComponentKind::Text:return BatchComponentKind::Text;
        case ComponentKind::Rectangle:return BatchComponentKind::Rectangle;
        case ComponentKind::Outline:return BatchComponentKind::Outline;
        case ComponentKind::ClickAction:return BatchComponentKind::ClickAction;
        case ComponentKind::ChildSize:return BatchComponentKind::ChildSize;
        case ComponentKind::EditExposure:return BatchComponentKind::EditExposure;
        case ComponentKind::HoverSend:return BatchComponentKind::HoverSend;
        case ComponentKind::HoverReceive:return BatchComponentKind::HoverReceive;
        case ComponentKind::HoverFeedback:return BatchComponentKind::HoverFeedback;
        case ComponentKind::Animation:return BatchComponentKind::Animation;
        case ComponentKind::AudioPlayback:return BatchComponentKind::AudioPlayback;
        case ComponentKind::ParticlePlayback:return BatchComponentKind::ParticlePlayback;
        case ComponentKind::Slot:return BatchComponentKind::Slot;
        case ComponentKind::Item:return BatchComponentKind::Item;
        case ComponentKind::ObjectGroup:return BatchComponentKind::ObjectGroup;
        case ComponentKind::IndicatorBar:return BatchComponentKind::IndicatorBar;
        case ComponentKind::Clock:return BatchComponentKind::Clock;
        case ComponentKind::ClockText:return BatchComponentKind::ClockText;
        }
        throw E_INVALIDARG;
    }
    void showAddComponentMenu(bool atPointer=false) {
        if (!visible_ || !objectCommandsEnabled_ || packPlacementOnly_ || !document_.object || document_.targets.empty() || pendingSelection_) return;
        const auto target=FieldTarget{document_.scene,document_.generation,document_.epoch,document_.object->id};
        const auto targets=document_.targets;
        const bool batch=targets.size()>1;
        const auto current=[&] {
            return visible_ && objectCommandsEnabled_ && !packPlacementOnly_ && !pendingSelection_ && document_.object &&
                document_.scene==target.sceneId && document_.epoch==target.epoch && document_.generation==target.generation &&
                document_.object->id==target.objectId && document_.targets==targets && (!batch || selected_==targets);
        };
        const auto menu=CreatePopupMenu();
        if (!menu) return;
        const auto basicMenu=CreatePopupMenu(),customMenu=CreatePopupMenu();
        if (!basicMenu || !customMenu) {
            if (basicMenu) DestroyMenu(basicMenu);
            if (customMenu) DestroyMenu(customMenu);
            DestroyMenu(menu);return;
        }
        std::vector<ComponentKind> options;
        for (const auto& row:componentButtons()) {
            if (!document_.addableComponents.contains(componentType(row.kind))) continue;
            const auto descriptor=componentDescriptor(componentType(row.kind));
            if (!descriptor || !descriptor->addable) continue;
            options.push_back(row.kind);
            AppendMenuW(basicComponent(row.kind)?basicMenu:customMenu,MF_STRING,
                static_cast<UINT>(options.size()),descriptor->name);
        }
        if (options.empty()) {
            DestroyMenu(basicMenu);DestroyMenu(customMenu);DestroyMenu(menu);
            setText(hint_,L"추가할 수 있는 컴포넌트가 없습니다.");return;
        }
        AppendMenuW(menu,MF_POPUP,reinterpret_cast<UINT_PTR>(basicMenu),L"기본 컴포넌트");
        AppendMenuW(menu,MF_POPUP,reinterpret_cast<UINT_PTR>(customMenu),L"커스텀 컴포넌트");
        RECT anchor{};GetWindowRect(componentAdd_,&anchor);
        POINT position{anchor.left,anchor.bottom};
        if (atPointer) GetCursorPos(&position);
        const auto choice=TrackPopupMenuEx(menu,TPM_RETURNCMD|TPM_NONOTIFY|TPM_RIGHTBUTTON,
            position.x,position.y,GetParent(tree_),nullptr);
        DestroyMenu(menu);
        if (!choice || choice>options.size() || !current()) return;
        componentDialog_.close();dialogGroup_.reset();dialogValues_.clear();
        const auto selected=options[choice-1];
        std::optional<std::int32_t> updateMs;
        if (document_.componentsNeedingUpdate.contains(componentType(selected))) {
            updateMs=promptProjectUpdateMs(GetParent(tree_),L"시계 객체의 갱신 간격을 지정하세요.");
            if (!updateMs) return;
            if (!current()) {
                setText(hint_,L"장면 또는 선택이 변경되었습니다. 컴포넌트를 다시 추가하세요.");return;
            }
        }
        if (batch) {
            submitComponentEdit(ProjectBatchComponentEdit{BatchSetPresence{batchAddKind(selected),true,updateMs}});
            return;
        }
        if (!submitComponentEdit(ProjectEditComponent{componentType(selected),ComponentOperation::Add,{},updateMs})) return;
        if (selected==ComponentKind::Text) {
            if (textHandler_ && document_.object && document_.object->id==target.objectId)
                textHandler_(TextAction::Edit,FieldTarget{document_.scene,document_.generation,document_.epoch,target.objectId});
        } else if (selected==ComponentKind::Image) {
            if (imageHandler_) if (const auto next=imageTarget()) imageHandler_(*next);
        } else {
            for (const auto& row:componentButtons()) if (row.kind==selected) {
                handleComponentCommand(GetDlgCtrlID(row.edit));break;
            }
        }
    }
    bool batchImageReady() const {
        return visible_ && objectCommandsEnabled_ && editHandler_ && document_.batchImageAvailable &&
            document_.targets.size()>1 && document_.targets==selected_ && !pendingSelection_ && !draft_ && !nameDraft_;
    }
    void chooseBatchImageFile() {
        if (!batchImageReady()) return;
        if (!imageSourceHandler_) return;
        const FieldTarget context{document_.scene,document_.generation,document_.epoch,0};
        const auto result=imageSourceHandler_(document_.targets,context,GetParent(tree_));
        if (FAILED(result.code)) setText(hint_,result.message);
    }
    bool batchFontReady() const {
        return visible_ && objectCommandsEnabled_ && editHandler_ && document_.batchTextAvailable &&
            document_.targets.size()>1 && document_.targets==selected_ && !pendingSelection_ && !draft_ && !nameDraft_;
    }
    void refreshBatchFontVisibility() {
        if (!fontFile_) return;
        if (!visible_) {
            if (!fontOwnerTargets_.empty() || !fontFaceRows_.empty()) {
                fontOwnerTargets_.clear();fontOwnerScene_.clear();fontOwnerEpoch_=0;fontFaceRows_.clear();
                awaitingFontFaceChoice_=false;
                fontUpdating_=true;
                SendMessageW(fileFaces_,CB_RESETCONTENT,0,0);
                SendMessageW(fileFaces_,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"파일 서체 선택"));
                SendMessageW(fileFaces_,CB_SETCURSEL,0,0);
                fontUpdating_=false;
            }
            for (auto control:{fontFile_,systemFonts_,fileFaces_}) ShowWindow(control,SW_HIDE);
            return;
        }
        const bool show=visible_ && document_.batchTextAvailable && document_.targets.size()>1;
        if (!show && !fontFaceRows_.empty()) {
            fontFaceRows_.clear();
            awaitingFontFaceChoice_=false;
            fontUpdating_=true;
            SendMessageW(fileFaces_,CB_RESETCONTENT,0,0);
            SendMessageW(fileFaces_,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"파일 서체 선택"));
            SendMessageW(fileFaces_,CB_SETCURSEL,0,0);
            fontUpdating_=false;
        }
        if (show && !fontFamiliesLoaded_) {
            fontFamiliesLoaded_=true;
            try {
                fontUpdating_=true;
                for (const auto& family:installedTextFonts())
                    SendMessageW(systemFonts_,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(family.c_str()));
                fontUpdating_=false;
            } catch (...) {
                fontUpdating_=false;
                setText(hint_,L"설치 글꼴 목록을 읽지 못했습니다. 폰트 파일은 선택할 수 있습니다.");
            }
        }
        if (fontOwnerScene_!=document_.scene || fontOwnerEpoch_!=document_.epoch ||
            fontOwnerTargets_!=document_.targets) {
            fontOwnerScene_=document_.scene;fontOwnerEpoch_=document_.epoch;fontOwnerTargets_=document_.targets;
            fontFaceRows_.clear();
            awaitingFontFaceChoice_=false;
            fontUpdating_=true;
            SendMessageW(fileFaces_,CB_RESETCONTENT,0,0);
            SendMessageW(fileFaces_,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"파일 서체 선택"));
            SendMessageW(fileFaces_,CB_SETCURSEL,0,0);
            fontUpdating_=false;
        }
        for (auto control:{fontFile_,systemFonts_,fileFaces_})
            ShowWindow(control,show?SW_SHOWNA:SW_HIDE);
        const bool enabled=show && objectCommandsEnabled_ && !packPlacementOnly_ && !draft_ && !nameDraft_;
        EnableWindow(fontFile_,enabled);
        EnableWindow(systemFonts_,enabled && SendMessageW(systemFonts_,CB_GETCOUNT,0,0)>1);
        EnableWindow(fileFaces_,enabled && !fontFaceRows_.empty());
        fontUpdating_=true;
        int systemIndex=0,faceIndex=0;
        if (document_.commonFont) {
            const auto& font=*document_.commonFont;
            if (font.path.empty()) {
                const auto found=SendMessageW(systemFonts_,CB_FINDSTRINGEXACT,static_cast<WPARAM>(-1),
                    reinterpret_cast<LPARAM>(font.family.c_str()));
                if (found!=CB_ERR) systemIndex=static_cast<int>(found);
            } else if (!awaitingFontFaceChoice_) for (std::size_t i=0;i<fontFaceRows_.size();++i)
                if (fontFaceRows_[i].font.hash==font.hash && fontFaceRows_[i].font.faceIndex==font.faceIndex) {
                    faceIndex=static_cast<int>(i)+1;break;
                }
        }
        SendMessageW(systemFonts_,CB_SETCURSEL,systemIndex,0);
        SendMessageW(fileFaces_,CB_SETCURSEL,faceIndex,0);
        fontUpdating_=false;
    }
    void applyBatchFont(const TextFont& font) {
        if (!batchFontReady()) return;
        const FieldTarget context{document_.scene,document_.generation,document_.epoch,0};
        const ProjectEditRequest request{document_.targets,
            ProjectBatchComponentEdit{BatchPatchText{TextPatch{TextProperty::Font,font}}},context};
        const auto result=editHandler_(request,context.sceneId,context.generation);
        setText(hint_,FAILED(result.code)?result.message:result.durable?L"저장됨":
            result.phase==ProjectEditPhase::Queued?L"처리 중 · 저장 결과는 상단 상태 확인":
            L"적용됨 · 저장 결과는 상단 상태 확인");
    }
    void chooseBatchFontFile() {
        if (!batchFontReady()) return;
        const auto scene=document_.scene;
        const auto generation=document_.generation,epoch=document_.epoch;
        const auto targets=document_.targets;
        std::vector<wchar_t> path(32768);
        OPENFILENAMEW chooser{sizeof(chooser)};
        chooser.hwndOwner=GetParent(tree_);chooser.lpstrFile=path.data();chooser.nMaxFile=static_cast<DWORD>(path.size());
        chooser.lpstrTitle=L"선택한 텍스트 객체에 사용할 폰트 파일";
        chooser.lpstrFilter=L"폰트 파일 (*.ttf;*.otf;*.ttc;*.otc)\0*.ttf;*.otf;*.ttc;*.otc\0\0";
        chooser.Flags=OFN_EXPLORER|OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR|OFN_ENABLESIZING;
        if (!GetOpenFileNameW(&chooser)) return;
        if (!batchFontReady() || document_.scene!=scene || document_.generation!=generation ||
            document_.epoch!=epoch || document_.targets!=targets) {
            setText(hint_,L"장면 또는 선택이 변경되었습니다. 폰트를 다시 선택하세요.");return;
        }
        try {
            auto faces=textFontFileFaces(std::filesystem::path(path.data()));
            if (!batchFontReady() || document_.scene!=scene || document_.generation!=generation ||
                document_.epoch!=epoch || document_.targets!=targets) {
                setText(hint_,L"장면 또는 선택이 변경되었습니다. 폰트를 다시 선택하세요.");return;
            }
            if (faces.empty()) {setText(hint_,L"이 파일에서 사용할 수 있는 서체를 찾지 못했습니다.");return;}
            fontFaceRows_=std::move(faces);
            awaitingFontFaceChoice_=fontFaceRows_.size()>1;
            fontUpdating_=true;
            SendMessageW(fileFaces_,CB_RESETCONTENT,0,0);
            SendMessageW(fileFaces_,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"파일 서체 선택"));
            for (const auto& face:fontFaceRows_)
                SendMessageW(fileFaces_,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(face.name.c_str()));
            SendMessageW(fileFaces_,CB_SETCURSEL,fontFaceRows_.size()==1?1:0,0);
            fontUpdating_=false;
            EnableWindow(fileFaces_,TRUE);
            if (fontFaceRows_.size()==1) applyBatchFont(fontFaceRows_.front().font);
            else setText(hint_,L"파일 내 서체를 선택하면 선택한 객체 전체에 적용합니다.");
        } catch (const std::wstring& error) { fontUpdating_=false;setText(hint_,error); }
          catch (...) { fontUpdating_=false;setText(hint_,L"폰트 파일을 읽지 못했습니다. 정상 폰트 파일을 선택하세요."); }
    }
    void clearTreeSelection() {
        cancelTreeDrag();
        cancelNameEdit();
        if (draft_) endEdit(false);
        pendingSelection_.reset(); viewed_.reset(); selected_.clear(); selectionAnchor_.reset(); removed_=false;
        const bool wasUpdating=updating_;
        updating_=true;
        TreeView_SelectItem(tree_,nullptr);
        updating_=wasUpdating;
        InvalidateRect(tree_,nullptr,FALSE);
        Document document; document.scene=document_.scene; document.generation=document_.generation; document.epoch=document_.epoch;
        document.text=L"선택된 객체가 없습니다. 객체 추가 시 최상위에 생성합니다.";
        present(std::move(document));
        setText(hint_,L"트리 항목 선택: 자식으로 추가 · 선택 없음: 최상위에 추가");
        if (!wasUpdating && selectionHandler_) selectionHandler_();
    }
    void cancelNameEdit() {
        if (!nameDraft_) return;
        nameDraft_.reset();
        TreeView_EndEditLabelNow(tree_,TRUE);
    }
    HTREEITEM treeItemOnExpandedPath(std::optional<ObjectId> id) const {
        if (!id) return nullptr;
        const auto item=items_.find(*id);
        if (item==items_.end()) return nullptr;
        for (auto parent=TreeView_GetParent(tree_,item->second);parent;parent=TreeView_GetParent(tree_,parent)) {
            if (!TreeView_GetItemState(tree_,parent,TVIS_EXPANDED)) return nullptr;
        }
        return item->second;
    }
    static void setText(HWND window,const std::wstring& value) {
        const auto length=GetWindowTextLengthW(window);
        std::wstring previous(static_cast<std::size_t>(length)+1,L'\0');
        GetWindowTextW(window,previous.data(),length+1); previous.resize(length);
        if (previous!=value) SetWindowTextW(window,value.c_str());
    }
#include "native/domains/editor/project_component_clipboard.inl"
#include "project_status_tree_drag.inl"

    static LRESULT CALLBACK treeProcedure(HWND window,UINT message,WPARAM wp,LPARAM lp,
                                         UINT_PTR id,DWORD_PTR data) {
        auto& panel=*reinterpret_cast<ProjectStatusPanel*>(data);
        if (message==WM_MOUSEMOVE && panel.treeDrag_) {
            if (!(wp&MK_LBUTTON)) panel.cancelTreeDrag();
            else panel.moveTreeDrag({static_cast<short>(LOWORD(lp)),static_cast<short>(HIWORD(lp))});
            return 0;
        }
        if (message==WM_LBUTTONUP && panel.treeDrag_) {
            panel.dropTreeDrag({static_cast<short>(LOWORD(lp)),static_cast<short>(HIWORD(lp))});
            return 0;
        }
        if (message==WM_CANCELMODE || message==WM_CAPTURECHANGED || (message==WM_ENABLE && !wp))
            panel.cancelTreeDrag();
        if (message==WM_KEYDOWN && wp==VK_ESCAPE && panel.treeDrag_) { panel.cancelTreeDrag();return 0; }
        if (message==WM_SETCURSOR && panel.treeDrag_ && panel.treeDrag_->started) {
            SetCursor(LoadCursorW(nullptr,panel.treeDrag_->dropAllowed?IDC_ARROW:IDC_NO));return TRUE;
        }
        if (message==WM_LBUTTONDOWN && !panel.updating_) {
            TVHITTESTINFO hit{};
            hit.pt={static_cast<short>(LOWORD(lp)),static_cast<short>(HIWORD(lp))};
            TreeView_HitTest(window,&hit);
            if (!(hit.flags&(TVHT_ONITEM|TVHT_ONITEMBUTTON|TVHT_ONITEMINDENT))) {
                panel.clearTreeSelection();SetFocus(window);return 0;
            }
            if (hit.hItem && (hit.flags&(TVHT_ONITEMICON|TVHT_ONITEMLABEL|TVHT_ONITEMSTATEICON))) {
                panel.selectTreeItem(hit.hItem,(wp&MK_CONTROL)!=0,(wp&MK_SHIFT)!=0);
                SetFocus(window);
                if (!(wp&(MK_CONTROL|MK_SHIFT))) panel.armTreeDrag(hit.hItem,hit.pt);
                return 0;
            }
        }
        if (message==WM_NCDESTROY) { panel.cancelTreeDrag();RemoveWindowSubclass(window,treeProcedure,id); }
        return DefSubclassProc(window,message,wp,lp);
    }
    void selectTreeItem(HTREEITEM item,bool control,bool shift) {
        const auto found=std::find_if(items_.begin(),items_.end(),[&](const auto& entry) { return entry.second==item; });
        if (found==items_.end()) return;
        const auto id=found->first;
        auto next=selected_;
        std::optional<ObjectId> primary=id;
        if (shift && selectionAnchor_ && items_.contains(*selectionAnchor_)) {
            std::vector<ObjectId> visible;
            for (auto cursor=TreeView_GetRoot(tree_);cursor;cursor=TreeView_GetNextVisible(tree_,cursor))
                for (const auto& [rowId,handle]:items_) if (handle==cursor) { visible.push_back(rowId); break; }
            const auto first=std::find(visible.begin(),visible.end(),*selectionAnchor_);
            const auto last=std::find(visible.begin(),visible.end(),id);
            if (!control) next.clear();
            if (first!=visible.end() && last!=visible.end()) {
                const auto a=std::distance(visible.begin(),first),b=std::distance(visible.begin(),last);
                for (auto index=std::min(a,b);index<=std::max(a,b);++index)
                    next.insert(visible[static_cast<std::size_t>(index)]);
            } else next.insert(id);
        } else if (control) {
            if (!next.erase(id)) next.insert(id);
            if (!next.empty() && !next.contains(id))
                primary=*next.begin();
            else if (next.empty()) primary.reset();
            selectionAnchor_=id;
        } else {
            next={id}; selectionAnchor_=id;
        }
        if (next==selected_ && primary==viewed_) return;
        cancelNameEdit();
        if (draft_) endEdit(false);
        pendingSelection_.reset(); selected_=std::move(next); viewed_=primary; removed_=false;
        updating_=true;
        TreeView_SelectItem(tree_,treeItemOnExpandedPath(viewed_));
        updating_=false;
        InvalidateRect(tree_,nullptr,FALSE);
        setText(hint_,defaultHint);
        PostMessageW(GetParent(tree_),labelRefreshMessage,0,0);
        if (selectionHandler_) selectionHandler_();
    }
    static LRESULT CALLBACK detailProcedure(HWND window,UINT message,WPARAM wp,LPARAM lp,
                                             UINT_PTR id,DWORD_PTR data) {
        auto& panel=*reinterpret_cast<ProjectStatusPanel*>(data);
        // Multiline EDIT must not turn an unhandled Escape into a parent close.
        if (message==WM_KEYDOWN && wp==VK_ESCAPE) return 0;
        if (message==WM_NCDESTROY) RemoveWindowSubclass(window,detailProcedure,id);
        const auto result=DefSubclassProc(window,message,wp,lp);
        if (message==WM_LBUTTONDBLCLK) {
            const auto hit=SendMessageW(window,EM_CHARFROMPOS,0,lp);
            if (hit!=-1) {
                const auto lineStart=SendMessageW(window,EM_LINEINDEX,HIWORD(hit),0);
                if (lineStart!=-1) {
                    // EDIT packs the absolute UTF-16 index into a WORD. Use
                    // the clicked display line to retain indices above 64K.
                    const auto character=static_cast<DWORD>(lineStart)+
                        static_cast<WORD>(LOWORD(hit)-LOWORD(lineStart));
                    panel.beginEdit(character,false);
                }
            }
        } else if (message==WM_VSCROLL || message==WM_MOUSEWHEEL || message==WM_SIZE) panel.positionInput();
        return result;
    }
    void present(Document next) {
        const bool ownerChanged=next.desktopOwner!=document_.desktopOwner;
        if (animationDialog_.isOpen() && (next.scene!=animationDialogScene_ || next.epoch!=animationDialogEpoch_ ||
            next.targets!=animationDialogTargets_ || !next.object || !next.object->basic.animation || ownerChanged))
            animationDialog_.close();
        if (objectPicker_.isOpen() && (next.scene!=dialogScene_ || next.epoch!=dialogEpoch_ ||
            next.targets!=dialogTargets_ || !next.object || ownerChanged)) objectPicker_.close();
        if (draft_ && (!next.object || next.object->id!=draft_->object.id || next.targets!=draft_->targets ||
            next.scene!=draft_->scene || next.epoch!=draft_->epoch ||
            (draft_->value.owner && next.desktopOwner!=draft_->value.owner))) endEdit(false);
        if (draft_) { pending_=std::move(next); return; }
        if (componentDialog_.isOpen() && (next.scene!=dialogScene_ || next.epoch!=dialogEpoch_ ||
            next.targets!=dialogTargets_ || !next.object || ownerChanged)) {
            componentDialog_.close();
            dialogGroup_.reset();
            dialogValues_.clear();
        }
        const auto heading=next.object?
            next.targets.size()>1?
                L"선택한 객체 "+std::to_wstring(next.targets.size())+L"개 · 기준 #"+std::to_wstring(next.object->id):
                objectDisplayName(*next.object)+L"  ·  #"+std::to_wstring(next.object->id):
            next.text;
        setText(details_,heading);
        document_=std::move(next);
        const bool single=document_.targets.size()<=1;
        EnableWindow(objectAdd_,objectCommandsEnabled_ && single && !packPlacementOnly_);
        EnableWindow(objectRemove_,objectCommandsEnabled_ && single && document_.object.has_value() && !packPlacementOnly_);
        EnableWindow(objectDuplicate_,objectCommandsEnabled_ && single && document_.object.has_value() && !packPlacementOnly_);
        refreshComponents();
        refreshBatchFontVisibility();
        refreshOpenDialog();
    }
    static void value(std::wostringstream& out,Document& document,Field field,const wchar_t* label,
                      const std::wstring& display,const std::wstring& input,bool editable=true) {
        const auto start=static_cast<DWORD>(static_cast<std::streamoff>(out.tellp()));
        out<<display;
        document.values.push_back({field,start,static_cast<DWORD>(static_cast<std::streamoff>(out.tellp())),input,label,
            editable && document.object});
    }
    template<class T> requires std::is_arithmetic_v<T>
    static void value(std::wostringstream& out,Document& document,Field field,
                                       const wchar_t* label,T number,bool editable=true) {
        if constexpr (std::is_floating_point_v<T>) {
            const auto text=editableNumber(number);
            value(out,document,field,label,text,text,editable);
            document.values.back().decimal=number;
        } else {
            std::wostringstream text;
            text<<number;
            const auto formatted=text.str();
            value(out,document,field,label,formatted,formatted,editable);
        }
    }
    static void flag(std::wostringstream& out,Document& document,Field field,const wchar_t* label,
                     bool enabled,bool editable=true) {
        value(out,document,field,label,enabled?L"켜짐":L"꺼짐",enabled?L"1":L"0",editable);
    }
    void beginEdit(DWORD character,bool lineFallback) {
        if (!editHandler_ || !document_.object) return;
        const auto line=SendMessageW(details_,EM_LINEFROMCHAR,character,0);
        auto found=std::find_if(document_.values.begin(),document_.values.end(),[&](const auto& entry) {
            return character>=entry.start && (character<entry.end || (lineFallback && character==entry.end));
        });
        if (found==document_.values.end() && lineFallback)
            found=std::find_if(document_.values.begin(),document_.values.end(),[&](const auto& entry) {
                return SendMessageW(details_,EM_LINEFROMCHAR,entry.start,0)==line;
            });
        if (found==document_.values.end()) {
            setText(hint_,L"읽기 전용 값입니다. 편집할 값 위에서 F2를 누르세요."); return;
        }
        if (packPlacementOnly_ && !packPlacementField(found->field)) {
            setText(hint_,L"프리셋에서는 에셋 내용을 편집할 수 없습니다. 에셋을 열어 새 개정으로 저장하세요."); return;
        }
        if (packPlacementOnly_ && (found->field==Field::Width || found->field==Field::Height) &&
            document_.object->basic.text && document_.object->basic.text->sizeMode==TextSizeMode::Automatic) {
            setText(hint_,L"자동 크기 텍스트는 프리셋에서 크기를 바꿀 수 없습니다. 에셋을 열어 수정하세요."); return;
        }
        if (!found->editable) {
            const auto* binding=activeChildSizeBinding(*document_.object);
            setText(hint_,binding && ((found->field==Field::Width && binding->widthEnabled) ||
                (found->field==Field::Height && binding->heightEnabled))?
                    L"자식 크기에 연결된 축입니다. 연결을 끄거나 오프셋을 편집하세요.":
                found->field==Field::ChildSizeChildId?L"자동 텍스트는 자신의 내용으로 크기가 정해집니다.":
                found->field==Field::ClickPath?L"프로그램 대상은 클릭 동작의 유형/대상 선택에서 변경하세요.":
                found->field==Field::ImagePath || found->field==Field::Playback?L"슬롯 배경은 읽기 전용입니다. Item의 이미지 항목을 여세요.":
                L"묶음 칸의 좌표·배율은 객체 묶음 항목에서 편집하세요.");
            return;
        }
        const auto field=found->field;
        const auto textContent=found->batchTextContent;
        const auto batchField=found->batchField;
        const auto objectId=document_.object->id;
        if (draft_) {
            endEdit(false);
            if (!document_.object || document_.object->id!=objectId) return;
            found=std::find_if(document_.values.begin(),document_.values.end(),[&](const auto& entry) {
                return entry.field==field && entry.batchTextContent==textContent && entry.batchField==batchField;
            });
            if (found==document_.values.end() || !found->editable) return;
        }
        // Capture before any focus or window messages can refresh the panel.
        Draft next{*found,*document_.object,document_.configuration,document_.scene,document_.generation,document_.epoch,document_.targets};
        draft_=std::move(next);
        const auto editor=activeInput();
        setDecimalInput(input_,draft_->value.decimal.has_value());
        fieldEditor_.refresh(editor,{draft_->scene,draft_->generation,draft_->epoch,
            draft_->targets.size()>1?0:draft_->value.owner.value_or(draft_->object.id)},draft_->value.input);
        fieldEditor_.cancel(editor);
        SendMessageW(details_,EM_SETSEL,draft_->value.start,draft_->value.start);
        SendMessageW(details_,EM_SCROLLCARET,0,0);
        setText(hint_,draft_->value.label+(draft_->value.batchTextContent?
            L" · Enter 적용 · Shift+Enter 줄바꿈 · Esc 취소":L" · Enter 적용 · Esc 취소"));
        positionInput(); SetFocus(editor); SendMessageW(editor,EM_SETSEL,0,-1);
        refreshComponents();
        refreshBatchFontVisibility();
    }
    HWND activeInput() const { return draft_ && draft_->value.batchTextContent?textInput_:input_; }
    void positionInput() {
        if (!input_ || !textInput_) return;
        if (!visible_ || !draft_) { ShowWindow(input_,SW_HIDE); ShowWindow(textInput_,SW_HIDE); return; }
        const auto editor=activeInput();
        ShowWindow(editor==input_?textInput_:input_,SW_HIDE);
        const auto position=SendMessageW(details_,EM_POSFROMCHAR,draft_->value.start,0);
        RECT client{}; GetClientRect(details_,&client);
        const auto x=static_cast<short>(LOWORD(position)),y=static_cast<short>(HIWORD(position));
        if (position==-1 || y<0 || y>=client.bottom) { ShowWindow(editor,SW_HIDE); return; }
        POINT origin{x,y}; MapWindowPoints(details_,GetParent(input_),&origin,1);
        const auto dc=GetDC(details_);
        TEXTMETRICW metrics{};
        if (dc) {
            const auto font=reinterpret_cast<HFONT>(SendMessageW(details_,WM_GETFONT,0,0));
            const auto old=font?SelectObject(dc,font):nullptr;
            GetTextMetricsW(dc,&metrics);
            if (old) SelectObject(dc,old);
            ReleaseDC(details_,dc);
        }
        const int padding=MulDiv(6,static_cast<int>(GetDpiForWindow(details_)),96);
        const int height=draft_->value.batchTextContent?std::max(metrics.tmHeight*4,metrics.tmHeight+padding):metrics.tmHeight+padding;
        POINT bottom{0,client.bottom};MapWindowPoints(details_,GetParent(editor),&bottom,1);
        const auto top=draft_->value.batchTextContent?std::min(origin.y-padding/2,bottom.y-height):origin.y-padding/2;
        SetWindowPos(editor,HWND_TOP,origin.x,top,std::max(1,static_cast<int>(client.right)-int(x)),
            height,SWP_NOACTIVATE|SWP_SHOWWINDOW);
    }
    void endEdit(bool focusDetails) {
        fieldEditor_.cancel(input_);
        fieldEditor_.cancel(textInput_);
        draft_.reset(); ShowWindow(input_,SW_HIDE); ShowWindow(textInput_,SW_HIDE);
        if (pending_) { auto next=std::move(*pending_); pending_.reset(); present(std::move(next)); }
        if (focusDetails) SetFocus(details_);
        setText(hint_,defaultHint);
        refreshComponents();
        refreshBatchFontVisibility();
    }
    static std::wstring trimmed(std::wstring value) {
        const auto first=value.find_first_not_of(L" \t\r\n");
        return first==value.npos?std::wstring{}:value.substr(first,value.find_last_not_of(L" \t\r\n")-first+1);
    }
    static std::wstring folded(std::wstring value) {
        value=trimmed(std::move(value));
        std::transform(value.begin(),value.end(),value.begin(),[](wchar_t c) { return std::towlower(c); });
        return value;
    }
    static bool readFlag(const std::wstring& text,bool& result) {
        const auto key=folded(text);
        if (key==L"true" || key==L"1" || key==L"on" || key==L"켜짐" || key==L"허용") { result=true; return true; }
        if (key==L"false" || key==L"0" || key==L"off" || key==L"꺼짐" || key==L"잠금" || key==L"비활성") { result=false; return true; }
        return false;
    }
    static bool readUnsigned(const std::wstring& text,std::uint64_t& result) {
        const auto key=trimmed(text); result=0;
        if (key.empty()) return false;
        for (const auto c:key) {
            if (c<L'0' || c>L'9' || result>(UINT64_MAX-static_cast<unsigned>(c-L'0'))/10) return false;
            result=result*10+static_cast<unsigned>(c-L'0');
        }
        return true;
    }
    FieldCommitResult previewInput(const FieldTarget& target,const std::wstring& input,FieldEditIntent intent) {
        if (!draft_ || !editHandler_) return {E_ABORT,{}};
        if (draft_->targets.size()>1) return {E_NOTIMPL,{}};
        if (!continuousProjectProperty(draft_->value.field)) return {E_NOTIMPL,{}};
        if (intent==FieldEditIntent::CancelPreview) {
            const auto field=draft_->value.field;
            const ProjectEditRequest request{{target.objectId},ProjectPatchProperty{field,0.0},target,intent};
            const auto result=editHandler_(request,target.sceneId,target.generation);
            const auto& latest=pending_?*pending_:document_;
            if (latest.object && latest.object->id==target.objectId && latest.scene==target.sceneId && latest.epoch==target.epoch)
                for (const auto& value:latest.values) if (value.field==field) { fieldEditor_.refresh(input_,target,value.input); break; }
            return {result.code,result.message};
        }
        std::wstring error; const auto patch=parseDraftProperty(draft_->value,input,error);
        if (!patch) return {E_INVALIDARG,{}};
        const ProjectEditRequest request{{target.objectId},*patch,target,intent};
        const auto result=editHandler_(request,target.sceneId,target.generation); return {result.code,result.message};
    }
    static std::optional<ProjectPatchProperty> parseDraftProperty(const ValueRange& value,
        const std::wstring& input,std::wstring& error) {
        if (value.field==Field::Rotation) {
            const auto angle=parseEditableNumber(input);
            if (!angle || !validAngleInput(*angle) || *angle!=wholeObjectUnit(*angle)) {
                error=L"0°부터 360°까지 정수로 입력하세요.";
                return {};
            }
            return ProjectPatchProperty{value.field,*angle};
        }
        if (value.decimal) {
            if (input==value.input) return ProjectPatchProperty{value.field,*value.decimal};
            if (!parseEditableNumber(input)) {
                error=L"숫자를 소수점 둘째 자리까지 입력하세요.";
                return {};
            }
        }
        return parseProjectProperty(value.field,input,error);
    }
    static std::optional<ProjectBatchComponentEdit> parseBatchField(BatchField field,
        const std::wstring& input,std::wstring& error) {
        const auto boolean=[&]() -> std::optional<bool> {
            bool value{};error=L"0 또는 1을 입력하세요.";
            if (!readFlag(input,value)) return {};
            return value;
        };
        const auto number=[&](bool angle=false) -> std::optional<double> {
            error=angle?L"0°부터 360°까지 입력하세요.":L"숫자를 소수점 둘째 자리까지 입력하세요.";
            const auto value=parseEditableNumber(input);
            return angle && value && !validAngleInput(*value)?std::nullopt:value;
        };
        const auto integer=[&]() -> std::optional<std::uint32_t> {
            std::uint64_t value{};error=L"0 이상의 32비트 정수를 입력하세요.";
            if (!readUnsigned(input,value) || value>UINT32_MAX) return {};
            return static_cast<std::uint32_t>(value);
        };
        const auto color=[&]() -> std::optional<std::uint32_t> {
            const auto patch=parseProjectProperty(Field::Color,input,error);
            if (!patch) return {};
            const auto value=std::get_if<std::uint64_t>(&patch->value);
            if (!value || *value>0xffffff) return {};
            return static_cast<std::uint32_t>(*value);
        };
        switch (field.kind) {
        case BatchFieldKind::ImageShadow: {
            const auto property=static_cast<ImageShadowProperty>(field.property);
            if (property==ImageShadowProperty::Enabled) {
                if (auto value=boolean()) return ProjectBatchComponentEdit{BatchPatchImageShadow{{property,*value}}};
            } else if (property==ImageShadowProperty::Color) {
                if (auto value=color()) return ProjectBatchComponentEdit{BatchPatchImageShadow{{property,*value}}};
            } else if (property==ImageShadowProperty::Type) {
                const auto key=folded(input);
                error=L"원본(original/0) 또는 바닥(floor/1)을 입력하세요.";
                if (key==L"original" || key==L"0" || key==L"원본" || key==L"원본 그림자")
                    return ProjectBatchComponentEdit{BatchPatchImageShadow{{property,ImageShadowType::Original}}};
                if (key==L"floor" || key==L"1" || key==L"바닥" || key==L"바닥 그림자")
                    return ProjectBatchComponentEdit{BatchPatchImageShadow{{property,ImageShadowType::Floor}}};
            } else if (property<=ImageShadowProperty::Spread) {
                if (auto value=number(property==ImageShadowProperty::Angle))
                    return ProjectBatchComponentEdit{BatchPatchImageShadow{{property,*value}}};
            }
            break;
        }
        case BatchFieldKind::ImageNineSlice: {
            const auto property=static_cast<ImageNineSliceProperty>(field.property);
            if (property==ImageNineSliceProperty::Enabled) {
                if (auto value=boolean()) return ProjectBatchComponentEdit{BatchPatchImageNineSlice{{property,*value}}};
            } else if (property==ImageNineSliceProperty::BorderDensity) {
                if (auto value=number()) return ProjectBatchComponentEdit{BatchPatchImageNineSlice{{property,*value}}};
            } else if (property<=ImageNineSliceProperty::Bottom) {
                if (auto value=integer()) return ProjectBatchComponentEdit{BatchPatchImageNineSlice{{property,*value}}};
            }
            break;
        }
        case BatchFieldKind::ImageFilter: {
            const auto key=folded(input);
            error=L"부드럽게(0) 또는 픽셀(1)을 입력하세요.";
            if (key==L"0" || key==L"smooth" || key==L"부드럽게")
                return ProjectBatchComponentEdit{BatchSetImageFilterMode{ImageFilterMode::Smooth}};
            if (key==L"1" || key==L"nearest" || key==L"픽셀")
                return ProjectBatchComponentEdit{BatchSetImageFilterMode{ImageFilterMode::Nearest}};
            break;
        }
        case BatchFieldKind::Text: {
            const auto property=static_cast<TextProperty>(field.property);
            if (property==TextProperty::Content) {
                error=L"텍스트 내용을 확인하세요.";
                if (validTextString(input)) return ProjectBatchComponentEdit{BatchPatchText{{property,input}}};
            } else if (property==TextProperty::Italic || property==TextProperty::Underline ||
                property==TextProperty::Strikeout || property==TextProperty::Smooth ||
                property==TextProperty::Wrap || property==TextProperty::OutlineEnabled ||
                property==TextProperty::ShadowEnabled) {
                if (auto value=boolean()) return ProjectBatchComponentEdit{BatchPatchText{{property,*value}}};
            } else if (property==TextProperty::Weight || property==TextProperty::SizeMode ||
                property==TextProperty::Horizontal || property==TextProperty::Vertical ||
                property==TextProperty::Overflow) {
                if (auto value=integer()) return ProjectBatchComponentEdit{BatchPatchText{{property,*value}}};
            } else if (property==TextProperty::Color || property==TextProperty::OutlineColor ||
                property==TextProperty::ShadowColor) {
                if (auto value=color()) return ProjectBatchComponentEdit{BatchPatchText{{property,*value}}};
            } else if (property>TextProperty::Font && property<=TextProperty::ShadowSpread) {
                if (auto value=number(property==TextProperty::ShadowAngle))
                    return ProjectBatchComponentEdit{BatchPatchText{{property,*value}}};
            }
            break;
        }
        }
        if (error.empty()) error=L"이 필드는 다중 편집을 지원하지 않습니다.";
        return {};
    }
    FieldCommitResult submitInput(const FieldTarget& target,const std::wstring& input) {
        if (!draft_ || !editHandler_) return {E_ABORT,L"편집 대상이 닫혔습니다."};
        std::wstring error;
        ProjectEditRequest request;
        const FieldTarget batchContext{target.sceneId,target.generation,target.epoch,0};
        if (draft_->value.batchField) {
            const auto value=parseBatchField(*draft_->value.batchField,input,error);
            if (!value) return {E_INVALIDARG,std::move(error)};
            request=ProjectEditRequest{draft_->targets,*value,batchContext};
        } else {
            const auto value=parseDraftProperty(draft_->value,input,error);
            if (!value) return {E_INVALIDARG,std::move(error)};
            request=draft_->targets.size()>1?
                ProjectEditRequest{draft_->targets,ProjectBatchComponentEdit{BatchPatchField{*value}},batchContext}:
                ProjectEditRequest{{target.objectId},*value,target};
        }
        const auto result=editHandler_(request,target.sceneId,target.generation);
        if (FAILED(result.code) || result.phase==ProjectEditPhase::Rejected)
            return {result.code,result.message.empty()?L"입력값을 확인하세요.":result.message};
        endEdit(GetFocus()==input_ || GetFocus()==textInput_);
        setText(hint_,result.durable?L"저장됨":result.phase==ProjectEditPhase::Queued?
            L"처리 중 · 저장 결과는 상단 상태 확인":L"적용됨 · 저장 결과는 상단 상태 확인");
        return {S_OK,{}};
    }
    Document makeDetail(std::span<const SceneObject> objects,const ObjectGraph& graph,
                const std::string& scene,std::uint64_t generation,std::uint64_t epoch,ObjectId id) {
        Document document; document.scene=scene; document.generation=generation; document.epoch=epoch;
        const auto found=std::find_if(objects.begin(),objects.end(),[&](const auto& object){return object.id==id;});
        if (found==objects.end()) {
            document.text=removed_?L"열람하던 객체가 삭제되었습니다. 다른 항목을 선택하세요.":
                objects.empty()?L"현재 장면에 객체가 없습니다. 객체 추가 시 최상위에 생성합니다.":
                L"선택된 객체가 없습니다. 객체 추가 시 최상위에 생성합니다.";
            return document;
        }
        const auto& object=*found; const auto& value=object.object;
        document.object=object;
        document.targets.insert(object.id);
        document.minimumUpdateMs=value.updateMs;
        for (const auto& descriptor:componentDescriptors) if (hasComponent(object,descriptor.type)) document.commonComponents.insert(descriptor.type);
        for (const auto& descriptor:componentDescriptors) if (descriptor.addable && !hasComponent(object,descriptor.type)) {
            document.addableComponents.insert(descriptor.type);
            if ((descriptor.type==ComponentType::Clock || descriptor.type==ComponentType::ClockText) && value.updateMs<=0)
                document.componentsNeedingUpdate.insert(descriptor.type);
        }
        auto owner=object.id;
        while (const auto parent=graph.parent(owner)) owner=*parent;
        const auto root=std::find_if(objects.begin(),objects.end(),[&](const auto& candidate) { return candidate.id==owner; });
        if (root!=objects.end() && root->object.position==ObjectPosition::Desktop) {
            document.desktopOwner=owner; document.behindDesktopIcons=root->object.behindDesktopIcons;
        }
        // A text draft needs value metadata, never a lease on decoded pixels.
        if (document.object->basic.image) document.object->basic.image->image.reset();
        auto& configuration=document.configuration;
        configuration.leftClickAllowed=value.leftClickAllowed; configuration.dragAllowed=value.dragAllowed;
        configuration.rightClickAllowed=value.rightClickAllowed; configuration.hover=value.hoverEnabled;
        configuration.active=value.active; configuration.position=value.position; configuration.loadOrder=value.loadOrder;
        configuration.dragEnabled=value.dragEnabled;
        configuration.sortingLayer=value.sortingLayer;
        configuration.width=value.width;configuration.height=value.height;
        if (const auto parent=graph.parent(object.id)) configuration.parents.push_back(*parent);
        const auto& children=graph.children(object.id); configuration.children.assign(children.begin(),children.end());
        if (object.basic.image) {
            configuration.width=object.basic.image->displayWidth(); configuration.height=object.basic.image->displayHeight();
            configuration.dynamic=object.basic.image->animation.has_value();
        }
        const auto parent=graph.parent(object.id);
        const bool fixedSlot=parent && ownsObjectGroup(objects,*parent);
        std::wostringstream out;
        const auto nameStart=static_cast<DWORD>(static_cast<std::streamoff>(out.tellp()));
        out<<objectDisplayName(object);
        const auto nameEnd=static_cast<DWORD>(static_cast<std::streamoff>(out.tellp()));
        document.values.push_back({Field::Name,nameStart,nameEnd,object.name,L"객체 이름",true,{}});
        out<<L"\r\nID: "<<object.id<<L"\r\n\r\n상태와 배치\r\n객체 Active: ";
        flag(out,document,Field::Active,L"객체 Active",value.active);
        out<<L"\r\n자동 갱신 간격: ";
        ProjectStatusPanel::value(out,document,Field::UpdateMs,
            L"UpdateMs (-1 중지, 0 GIF FPS, 1~86400000 ms 간격)",value.updateMs);
        out<<L"\r\n드래그 활성화: "; flag(out,document,Field::DragEnabled,L"드래그 활성화",value.dragEnabled);
        out<<L"\r\n드래그 스냅 항상 사용: "; flag(out,document,Field::DragSnapAlways,L"드래그 스냅 항상 사용",value.dragSnapAlways);
        out<<L"\r\n좌클릭 허용: "; flag(out,document,Field::LeftClickAllowed,L"좌클릭 허용",value.leftClickAllowed);
        out<<L"\r\n드래그 허용: "; flag(out,document,Field::DragAllowed,L"드래그 허용",value.dragAllowed,value.leftClickAllowed);
        out<<L"\r\n우클릭 허용: "; flag(out,document,Field::RightClickAllowed,L"우클릭 허용",value.rightClickAllowed);
        out<<L"\r\n투명 영역 클릭 통과: "; flag(out,document,Field::TransparentClickThrough,L"투명 영역 클릭 통과",value.transparentClickThrough);
        out<<L"\r\n편집 입력 막기: "; flag(out,document,Field::BlockEditInput,L"편집 입력 막기",value.blockEditInput);
        out<<L"\r\n좌표: X "; ProjectStatusPanel::value(out,document,Field::X,L"좌표 X",value.x,!fixedSlot);
        out<<L", Y "; ProjectStatusPanel::value(out,document,Field::Y,L"좌표 Y",value.y,!fixedSlot);
        out<<L" ("<<(graph.parent(object.id)?L"부모 기준":L"화면 기준")<<L" DIP)\r\n배율: ";
        ProjectStatusPanel::value(out,document,Field::Scale,L"배율",value.scale,!fixedSlot);
        out<<L"\r\n회전: ";
        ProjectStatusPanel::value(out,document,Field::Rotation,L"회전 (0°~360°)",displayAngleDegrees(value.rotation));
        out<<L"°";
        const auto pivotX=value.resizePivotX==ResizePivotX::Left?L"왼쪽":
            value.resizePivotX==ResizePivotX::Right?L"오른쪽":L"가운데";
        const auto pivotY=value.resizePivotY==ResizePivotY::Top?L"위":
            value.resizePivotY==ResizePivotY::Bottom?L"아래":L"가운데";
        out<<L"\r\n크기 변경 기준점 (가로): ";
        ProjectStatusPanel::value(out,document,Field::PivotX,L"크기 변경 기준점 가로 (왼쪽/가운데/오른쪽)",pivotX,pivotX);
        out<<L"\r\n크기 변경 기준점 (세로): ";
        ProjectStatusPanel::value(out,document,Field::PivotY,L"크기 변경 기준점 세로 (위/가운데/아래)",pivotY,pivotY);
        out<<L"\r\n표시 위치(자체): ";
        const std::wstring position=value.position==ObjectPosition::Desktop?L"바탕화면":value.position==ObjectPosition::Topmost?L"최상단":L"기본";
        ProjectStatusPanel::value(out,document,Field::Position,L"표시 위치(자체)",position,position);
        if (document.desktopOwner) {
            out<<L"\r\n바탕화면 아이콘 보다 뒤에 표시: ";
            flag(out,document,Field::BehindDesktopIcons,L"바탕화면 아이콘 보다 뒤에 표시",document.behindDesktopIcons);
            document.values.back().owner=document.desktopOwner;
            if (*document.desktopOwner!=object.id) out<<L" (루트 #"<<*document.desktopOwner<<L")";
        }
        out<<L"\r\nSorting Layer: ";
        const std::wstring sorting=sortingLayerName(value.sortingLayer);
        ProjectStatusPanel::value(out,document,Field::Sorting,L"Sorting Layer",sorting,sorting);
        out<<L"\r\nOrder In Layer: "; ProjectStatusPanel::value(out,document,Field::Order,L"Order In Layer (자동)",value.loadOrder,false);
        if (object.basic.outline) {
            const auto& outline=*object.basic.outline;
            std::wostringstream outlineColor;outlineColor<<L'#'<<std::uppercase<<std::hex<<std::setw(6)<<std::setfill(L'0')<<outline.resolved.color;
            out<<L"\r\nOutline 색상: ";ProjectStatusPanel::value(out,document,Field::OutlineColor,L"Outline 색상 (#RRGGBB)",outlineColor.str(),outlineColor.str());
            out<<L"\r\nOutline 굵기: ";ProjectStatusPanel::value(out,document,Field::OutlineWidth,L"Outline 굵기 (짧은 변 대비 0.1~32%, 소수 입력 가능)",outline.resolved.width);
            out<<L"%";
        }
        if (const auto& animation=object.basic.animation) {
            out<<L"\r\n\r\n애니메이션";
            if (object.basic.hoverFeedback)
                out<<L"\r\n호버 크기는 마우스 강조에서 관리합니다. 다른 애니메이션 채널은 그대로 사용합니다.";
            const auto profile=[&](const wchar_t* title,const TransitionProfile& style,Field ease,Field delay,Field duration) {
                out<<L"\r\n"<<title<<L" 곡선: ";
                ProjectStatusPanel::value(out,document,ease,(std::wstring(title)+L" 곡선 (0 꺼짐, 1 선형, 2 가속, 3 감속, 4 가속·감속, 5 Smoothstep, 6 Ease In Back, 7 Ease Out Back)").c_str(),
                    std::wstring(easeNames[static_cast<unsigned>(style.ease)]),std::to_wstring(static_cast<unsigned>(style.ease)));
                out<<L"\r\n"<<title<<L" 대기: ";
                ProjectStatusPanel::value(out,document,delay,(std::wstring(title)+L" 대기 (ms, 0 이상)").c_str(),style.delayMs);
                out<<L"\r\n"<<title<<L" 지속: ";
                ProjectStatusPanel::value(out,document,duration,(std::wstring(title)+L" 지속 (ms, 0 이상)").c_str(),style.durationMs);
            };
            if (!animation->clip(AnimationTrigger::Show)) {
                profile(L"켜짐",animation->show,Field::AnimationShowEase,Field::AnimationShowDelay,Field::AnimationShowDuration);
                out<<L"\r\n켜짐 시작 배율: ";
                ProjectStatusPanel::value(out,document,Field::AnimationShowStartScale,
                    L"켜짐 시작 배율 (0 초과, 1 이하, 0.2=20%)",animation->showStartScale);
            }
            profile(L"값 변화",animation->value,Field::AnimationValueEase,Field::AnimationValueDelay,Field::AnimationValueDuration);
            if (!animation->clip(AnimationTrigger::Release)) {
                profile(L"표시 종료",animation->release,Field::AnimationReleaseEase,Field::AnimationReleaseDelay,Field::AnimationReleaseDuration);
                out<<L"\r\n표시 종료 배율: ";
                ProjectStatusPanel::value(out,document,Field::AnimationReleaseEndScale,
                    L"표시 종료 배율 (0 이상, 1 이하, 0=0%)",animation->releaseEndScale);
            }
            for (const auto& [trigger,clip]:animation->clips)
                out<<L"\r\n"<<animationTriggerName(trigger)<<L": "<<(!clip.enabled?L"효과 꺼짐":L"효과 조합")<<
                    L" · "<<clip.effects.size()<<L"개";
            if (object.custom.indicatorBar && object.custom.indicatorBar->kind==IndicatorBarKind::Air)
                out<<L"\r\n공기 표시 막대는 값 보간을 사용하지 않습니다.";
        }
        out<<L"\r\n부모 객체 ID: ";
        const auto parentInput=parent?std::to_wstring(*parent):std::wstring{};
        ProjectStatusPanel::value(out,document,Field::Parents,L"부모 객체 ID (비우면 부모 없음)",
            parent?parentInput:L"없음",parentInput);
        out<<L" (비우면 부모 없음)";
        out<<L"\r\n자식: "<<graph.children(object.id).size()<<L"개";
        ProbeState componentState;
        componentState.objects.reserve(objects.size());
        for (const auto& entry:objects) componentState.objects.push_back(saveObject(entry));
        const auto& links=graph.links();
        componentState.links.assign(links.begin(),links.end());
        const auto saved=saveObject(object);
        for (const auto category:{ComponentCategory::Basic,ComponentCategory::Custom}) {
            out<<L"\r\n\r\n"<<(category==ComponentCategory::Basic?L"기본 컴포넌트":L"커스텀 컴포넌트");
            bool any=false;
            for (const auto& row:componentButtons()) {
                const auto descriptor=componentDescriptor(componentType(row.kind));
                if (descriptor->category!=category || !hasComponent(saved,descriptor->type)) continue;
                any=true;out<<L"\r\n· "<<descriptor->name;
                if (category==ComponentCategory::Custom || descriptor->type==ComponentType::HoverSend ||
                    descriptor->type==ComponentType::HoverReceive)
                    if (const auto reason=componentSetupReason(componentState,saved,descriptor->type)) {
                        document.setupReasons.emplace(row.kind,*reason);
                        out<<L" · 설정 필요: "<<*reason;
                    }
            }
            if (!any) out<<L"\r\n· 없음";
        }
        const auto* binding=activeChildSizeBinding(object);
        out<<L"\r\n너비: ";ProjectStatusPanel::value(out,document,Field::Width,L"너비",value.width,
            !binding || !binding->widthEnabled);
        out<<L"\r\n높이: ";ProjectStatusPanel::value(out,document,Field::Height,L"높이",value.height,
            !binding || !binding->heightEnabled);
        out<<L" DIP (이 객체의 입력 영역과 모든 렌더러가 공유)";
        if (object.basic.childSize) {
            const auto& size=object.basic.childSize;
            const auto childInput=size?std::to_wstring(size->childId):std::wstring{};
            const bool autoText=object.basic.text && object.basic.text->sizeMode==TextSizeMode::Automatic;
            out<<L"\r\n\r\n자식 크기 연결\r\n자식 객체 ID: ";
            ProjectStatusPanel::value(out,document,Field::ChildSizeChildId,
                L"직접 자식 ID (비우면 연결 해제)",size?childInput:L"연결 없음",childInput,!autoText);
            if (size) {
                out<<L"\r\n너비 연결: ";flag(out,document,Field::ChildSizeWidthEnabled,L"너비 연결",size->widthEnabled);
                out<<L"\r\n높이 연결: ";flag(out,document,Field::ChildSizeHeightEnabled,L"높이 연결",size->heightEnabled);
                out<<L"\r\n너비 오프셋: ";ProjectStatusPanel::value(out,document,Field::ChildSizeWidthOffset,L"너비 오프셋 (DIP)",size->widthOffset);
                out<<L"\r\n높이 오프셋: ";ProjectStatusPanel::value(out,document,Field::ChildSizeHeightOffset,L"높이 오프셋 (DIP)",size->heightOffset);
                out<<L" DIP";
            }
        }
        if (object.basic.rectangle) {
            const auto& rectangle=*object.basic.rectangle;
            out<<L"\r\n\r\n사각형";
            std::wostringstream color; color<<L'#'<<std::hex<<std::setw(6)<<std::setfill(L'0')<<rectangle.color;
            out<<L"\r\n색상: "; ProjectStatusPanel::value(out,document,Field::Color,L"색상",color.str(),color.str());
            out<<L"\r\n불투명도: "; ProjectStatusPanel::value(out,document,Field::Opacity,L"불투명도",rectangle.opacity);
            out<<L"\r\n모니터 전체 채우기: "; flag(out,document,Field::FillViewport,L"모니터 전체 채우기",rectangle.fillViewport);
        }
        if (object.basic.text) {
            const auto& text=*object.basic.text;
            const auto rgb=[](std::uint32_t color) {std::wostringstream s;s<<L'#'<<std::uppercase<<std::hex<<std::setw(6)<<std::setfill(L'0')<<color;return s.str();};
            out<<L"\r\n\r\n텍스트\r\n내용: "<<text.content<<L"\r\n폰트: "<<text.font.family<<(text.font.path.empty()?L" (설치 폰트)":L" (포함 폰트)")
                <<L"\r\n크기 / 굵기: "<<text.fontSize<<L" DIP / "<<text.weight<<L" · 기울임 "<<text.italic
                <<L"\r\n밑줄 / 취소선: "<<text.underline<<L" / "<<text.strikeout<<L" · 부드럽게 "<<text.smooth
                <<L"\r\n자간 / 줄간격: "<<text.characterSpacing<<L" / "<<text.lineSpacing
                <<L"\r\n영역: "<<(text.sizeMode==TextSizeMode::Automatic?L"자동":L"고정")<<L" · "<<object.textWidth<<L" × "<<object.textHeight
                <<L"\r\n줄바꿈 / 말줄임: "<<text.wrap<<L" / "<<(text.overflow==TextOverflow::Ellipsis)
                <<L"\r\n가로 / 세로 정렬: "<<static_cast<unsigned>(text.horizontal)<<L" / "<<static_cast<unsigned>(text.vertical)
                <<L"\r\n글자색 / 불투명도: "<<rgb(text.color)<<L" / "<<text.opacity
                <<L"\r\n외곽선: "<<text.outline.enabled<<L" · "<<text.outline.width<<L" DIP · "<<rgb(text.outline.color)<<L" · "<<text.outline.opacity
                <<L"\r\n그림자: "<<text.shadow.enabled<<L" · "<<rgb(text.shadow.color)<<L" · "<<text.shadow.opacity
                <<L"\r\n흐림 / 각도 / 거리 / 확장: "<<text.shadow.blur<<L" / "<<text.shadow.angle<<L" / "<<text.shadow.distance<<L" / "<<text.shadow.spread;
            if (object.preparedText && !object.preparedText->warning.empty()) out<<L"\r\n"<<object.preparedText->warning;
        }
        if (object.basic.clickAction) {
            const auto& action=*object.basic.clickAction;
            out<<L"\r\n\r\n클릭 동작\r\n실행 유형: ";
            const auto type=std::wstring(clickActionTypeLabel(action.type));
            ProjectStatusPanel::value(out,document,Field::ClickType,L"실행 유형",type,type,false);
            out<<L"\r\n실행 대상: ";
            ProjectStatusPanel::value(out,document,Field::ClickPath,L"실행 대상",
                action.path.empty()?L"연결 없음":action.path,action.path,action.type!=LaunchType::Application);
            out<<L"\r\n실행 전 확인: ";
            flag(out,document,Field::ClickConfirm,L"실행 전 확인",action.confirmBeforeRun);
        }
        if (object.basic.image) {
            out<<L"\r\n\r\n이미지 / GIF";
            out<<L"\r\n리소스: "<<(object.basic.image->path.empty()?L"연결 없음":object.image()?L"로드됨":L"로드되지 않음");
            if (!object.basic.image->label.empty()) out<<L"\r\n이름: "<<object.basic.image->label;
            out<<L"\r\n경로: "; ProjectStatusPanel::value(out,document,Field::ImagePath,L"이미지 경로",
                object.basic.image->path.empty()?L"연결 없음":object.basic.image->path,object.basic.image->path);
            if (!object.basic.image->path.empty()) {
                out<<L"\r\nX 오프셋: "; ProjectStatusPanel::value(out,document,Field::ImageOffsetX,L"X 오프셋 (DIP)",object.basic.image->offsetX);
                out<<L"\r\nY 오프셋: "; ProjectStatusPanel::value(out,document,Field::ImageOffsetY,L"Y 오프셋 (DIP)",object.basic.image->offsetY);
                out<<L"\r\n배율 오프셋: "; ProjectStatusPanel::value(out,document,Field::ImageScale,L"배율 오프셋 (1=원래 크기)",object.basic.image->scale);
            }
            out<<L"\r\nCrop 상: "; ProjectStatusPanel::value(out,document,Field::ImageCropTop,L"Crop 상 (0~1)",object.basic.image->cropTop);
            out<<L"\r\nCrop 하: "; ProjectStatusPanel::value(out,document,Field::ImageCropBottom,L"Crop 하 (0~1)",object.basic.image->cropBottom);
            out<<L"\r\nCrop 좌: "; ProjectStatusPanel::value(out,document,Field::ImageCropLeft,L"Crop 좌 (0~1)",object.basic.image->cropLeft);
            out<<L"\r\nCrop 우: "; ProjectStatusPanel::value(out,document,Field::ImageCropRight,L"Crop 우 (0~1)",object.basic.image->cropRight);
            out<<L"\r\n픽셀 격자: "; ProjectStatusPanel::value(out,document,Field::ImagePixelGrid,L"픽셀 격자 (0/16/64)",object.basic.image->pixelGrid);
            out<<L"\r\n동적 재생: ";flag(out,document,Field::Dynamic,L"동적 재생",object.basic.image->animation.has_value());
            if (object.basic.image->animation) {
                out<<L"\r\n배속: "; ProjectStatusPanel::value(out,document,Field::Playback,L"배속",object.basic.image->animation->playback.speed);
            }
        }
        if (const auto grid=object.slotGroup()) {
            out<<L"\r\n\r\n객체 묶음\r\n구성: "; ProjectStatusPanel::value(out,document,Field::CountX,L"객체 가로 개수",grid->countX);
            out<<L" × "; ProjectStatusPanel::value(out,document,Field::CountY,L"객체 세로 개수",grid->countY);
            out<<L"\r\n간격: X "; ProjectStatusPanel::value(out,document,Field::SpaceX,L"객체 가로 간격",grid->spaceX);
            out<<L", Y "; ProjectStatusPanel::value(out,document,Field::SpaceY,L"객체 세로 간격",grid->spaceY);
            out<<L"\r\n복제 원본 ID: "; ProjectStatusPanel::value(out,document,Field::GroupTemplate,L"복제 원본 객체 ID",grid->templateId);
            out<<L" (외부 원본은 복제)\r\n칸 크기: "<<grid->cellWidth<<L" × "<<grid->cellHeight<<L" DIP";
            out<<L"\r\n가로·세로 개수를 줄이면 범위 밖 칸과 모든 후손이 삭제됩니다.";
            if (grid->hoverLayout && !grid->publicPrefab) {
                out<<L"\r\n이웃 반경: ";ProjectStatusPanel::value(out,document,
                    Field::GroupHoverRadius,L"이웃 반경 (슬롯 수, 0 이상)",grid->hoverLayout->radius);
                out<<L"\r\n이웃 추가 간격: ";ProjectStatusPanel::value(out,document,
                    Field::GroupHoverExtraSpacing,L"이웃 추가 간격 (DIP, 0 이상)",grid->hoverLayout->extraSpacing);
            }
        }
        if (const auto& bar=object.custom.indicatorBar) {
            out<<L"\r\n\r\n인디케이터 바";
            out<<L"\r\n동작 종류: "<<(bar->kind==IndicatorBarKind::Air?L"공기":
                bar->kind==IndicatorBarKind::Experience?L"경험치":L"일반");
            const auto source=bar->source==IndicatorBarSource::Manual?L"수동":bar->source==IndicatorBarSource::Cpu?L"CPU":
                bar->source==IndicatorBarSource::Gpu?L"GPU":bar->source==IndicatorBarSource::Ram?L"RAM":
                bar->source==IndicatorBarSource::Disk?L"디스크":L"배터리";
            out<<L"\r\n값 원천: "; ProjectStatusPanel::value(out,document,Field::BarSource,L"값 원천 (수동/CPU/GPU/RAM/디스크/배터리)",std::wstring(source),std::wstring(source));
            const auto mode=bar->valueMode==IndicatorBarValueMode::Usage?L"사용량":L"잔량";
            out<<L"\r\n표시 값: "; ProjectStatusPanel::value(out,document,Field::BarValueMode,L"표시 값 (사용량/잔량)",std::wstring(mode),std::wstring(mode));
            const auto direction=bar->direction==IndicatorBarDirection::LeftToRight?L"왼쪽에서 오른쪽":L"오른쪽에서 왼쪽";
            out<<L"\r\n채우는 방향: "; ProjectStatusPanel::value(out,document,Field::BarDirection,L"채우는 방향",std::wstring(direction),std::wstring(direction));
            out<<L"\r\n디스크 드라이브: "; ProjectStatusPanel::value(out,document,Field::BarDrive,L"디스크 드라이브 (비우면 시스템 볼륨)",
                bar->drive.empty()?L"시스템 볼륨":bar->drive,bar->drive);
            out<<L"\r\n수동 백분율: "; ProjectStatusPanel::value(out,document,Field::BarManualPercent,L"수동 백분율 (0~100)",bar->manualPercent);
            out<<L"%";
            out<<L"\r\n측정 상태: "<<(bar->source==IndicatorBarSource::Manual?L"수동":
                indicatorBarUnavailable_ && indicatorBarUnavailable_(object.id)?L"측정 불가":L"측정 중 또는 사용 가능");
        }
        if (const auto slot=object.slot()) {
            out<<L"\r\n\r\n슬롯";
            if (slot->cell) out<<L"\r\n칸: "<<slot->cell->x+1<<L", "<<slot->cell->y+1;
            out<<L"\r\n실행 객체 ID: ";
            if (const auto item=slotItem(objects,graph,object.id)) out<<*item;
            else out<<L"비어 있음";
        }
        if (const auto item=object.item()) {
            out<<L"\r\n\r\n실행 객체\r\n실행 객체 이름: ";
            ProjectStatusPanel::value(out,document,Field::ItemName,L"실행 객체 이름",item->name,item->name);
            appendItemTooltipDetails(out,document,*item);
        }
        if (object.basic.hoverFeedback) appendHoverFeedbackDetails(out,document,*object.basic.hoverFeedback);
        if (const auto& sender=object.basic.hoverSend) {
            out<<L"\r\n\r\n호버 호출 보내기\r\n대상 객체 ID: ";
            std::wstring targetIds;
            for (const auto targetId:sender->targetIds) {
                if (!targetIds.empty()) targetIds+=L", ";
                targetIds+=std::to_wstring(targetId);
            }
            ProjectStatusPanel::value(out,document,Field::HoverTargets,
                L"호버 호출 대상 ID (쉼표로 여러 개 입력, 비우면 없음)",targetIds.empty()?L"없음":targetIds,targetIds);
        }
        if (const auto& receiver=object.basic.hoverReceive) {
            out<<L"\r\n\r\n호버 호출 받기\r\n종류: ";
            const auto display=hoverReceiveDisplays(receiver->kind);
            const auto kindName=receiver->kind==HoverReceiveKind::SlotItemTextDisplay?L"슬롯 실행 객체 텍스트 표시":
                receiver->kind==HoverReceiveKind::HoverDisplay?L"호버 표시":L"수신만";
            const auto kindKey=receiver->kind==HoverReceiveKind::SlotItemTextDisplay?L"slot-item-text":
                receiver->kind==HoverReceiveKind::HoverDisplay?L"hover-display":L"receive-only";
            ProjectStatusPanel::value(out,document,Field::HoverReceiveKind,
                L"종류 (수신만/호버 표시/슬롯 실행 객체 텍스트 표시)",kindName,kindKey);
            if (display) out<<L"\r\n표시 방식: ";
            const auto follow=receiver->mode==HoverDisplayMode::FollowHoveredObject;
            const auto followX=receiver->mode==HoverDisplayMode::FollowHoveredX;
            if (display)
            ProjectStatusPanel::value(out,document,Field::HoverDisplayMode,
                L"표시 방식 (호버 객체 따라가기/호버 객체 X 따라가기/제자리 표시)",
                follow?L"호버 객체 따라가기":followX?L"호버 객체 X 따라가기":L"제자리 표시",
                follow?L"follow-hovered":followX?L"follow-hovered-x":L"fixed");
        }
        if (object.custom.clock) out<<L"\r\n\r\n시계 · 이미지의 16×16 또는 64×64 픽셀 격자를 사용";
        if (const auto& clockText=object.custom.clockText) {
            out<<L"\r\n\r\n시계 텍스트\r\n24시 체계: ";
            ProjectStatusPanel::value(out,document,Field::ClockUse24Hour,L"24시 체계",
                clockText->use24Hour?L"켜짐":L"꺼짐",clockText->use24Hour?L"1":L"0");
            out<<L"\r\n오전·오후 표시: ";
            ProjectStatusPanel::value(out,document,Field::ClockShowAmPm,L"오전·오후 표시",
                clockText->showAmPm?L"켜짐":L"꺼짐",clockText->showAmPm?L"1":L"0");
        }
        document.text=out.str(); return document;
    }
#include "native/domains/editor/project_hover_feedback_ui.inl"
    static const wchar_t* batchSection(Field field) {
        switch (field) {
        case Field::HoverFeedbackScaleEnabled: case Field::HoverFeedbackScale:
        case Field::HoverFeedbackPressEnabled: case Field::HoverFeedbackPressScale:
        case Field::HoverFeedbackPressEase: case Field::HoverFeedbackPressDelay: case Field::HoverFeedbackPressDuration:
        case Field::HoverFeedbackClickEnabled: case Field::HoverFeedbackClickScale:
        case Field::HoverFeedbackClickExpandEase: case Field::HoverFeedbackClickExpandDelay: case Field::HoverFeedbackClickExpandDuration:
        case Field::HoverFeedbackClickReturnEase: case Field::HoverFeedbackClickReturnDelay: case Field::HoverFeedbackClickReturnDuration:
        case Field::HoverFeedbackEnterEase: case Field::HoverFeedbackEnterDelay: case Field::HoverFeedbackEnterDuration:
        case Field::HoverFeedbackExitEase: case Field::HoverFeedbackExitDelay: case Field::HoverFeedbackExitDuration:
        case Field::HoverFeedbackPivotX: case Field::HoverFeedbackPivotY:
        case Field::HoverFeedbackOutlineEnabled: case Field::HoverFeedbackOutlineColor:
        case Field::HoverFeedbackOutlineWidth:return L"마우스 강조";
        case Field::ItemTooltipEnabled: case Field::ItemTooltipDisplayId: case Field::ItemTooltipTextId:
        case Field::ItemTooltipOffsetX: case Field::ItemTooltipOffsetY:
        case Field::ItemTooltipMargin:return L"실행 객체";
        case Field::Active: case Field::UpdateMs: case Field::DragEnabled: case Field::DragSnapAlways: case Field::LeftClickAllowed: case Field::DragAllowed: case Field::RightClickAllowed:
        case Field::TransparentClickThrough: case Field::BlockEditInput:
        case Field::X: case Field::Y: case Field::Scale: case Field::Rotation: case Field::PivotX: case Field::PivotY:
        case Field::Width: case Field::Height:
        case Field::Position: case Field::Sorting: case Field::Order: return L"객체";
        case Field::AnimationShowStartScale: case Field::AnimationReleaseEndScale:
        case Field::AnimationShowEase: case Field::AnimationShowDelay: case Field::AnimationShowDuration:
        case Field::AnimationValueEase: case Field::AnimationValueDelay: case Field::AnimationValueDuration:
        case Field::AnimationReleaseEase: case Field::AnimationReleaseDelay: case Field::AnimationReleaseDuration:
            return L"애니메이션";
        case Field::Outline: case Field::OutlineColor: case Field::OutlineWidth: return L"Outline";
        case Field::Color: case Field::Opacity: case Field::FillViewport: return L"사각형";
        case Field::ImageCropTop: case Field::ImageCropBottom: case Field::ImageCropLeft:
        case Field::ImageOffsetX: case Field::ImageOffsetY: case Field::ImageScale:
        case Field::ImageCropRight: case Field::ImagePixelGrid: case Field::Dynamic: case Field::Playback: return L"이미지 / GIF";
        case Field::ClickType: case Field::ClickPath: case Field::ClickConfirm: return L"클릭 동작";
        case Field::HoverTargets: return L"호버 호출 보내기";
        case Field::HoverReceiveKind: case Field::HoverDisplayMode: return L"호버 호출 받기";
        case Field::ClockUse24Hour: case Field::ClockShowAmPm: return L"시계 텍스트";
        case Field::CountX: case Field::CountY: case Field::SpaceX: case Field::SpaceY:
        case Field::GroupHoverRadius: case Field::GroupHoverExtraSpacing:
        case Field::GroupTemplate: return L"객체 묶음";
        case Field::BarSource: case Field::BarValueMode: case Field::BarDirection: case Field::BarDrive:
        case Field::BarManualPercent: return L"인디케이터 바";
        default: return nullptr;
        }
    }
    struct BatchValueText {
        std::wstring text;
        std::optional<double> decimal;
        bool operator==(const BatchValueText&) const=default;
    };
    template<class Variant> static BatchValueText batchValueText(const Variant& value,bool color=false) {
        return std::visit([&](const auto& item) -> BatchValueText {
            using T=std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T,bool>) return {item?L"1":L"0"};
            else if constexpr (std::is_same_v<T,std::wstring>) return {item};
            else if constexpr (std::is_same_v<T,TextFont>)
                return {item.family+(item.path.empty()?L" (설치 폰트)":L" (포함 폰트)")};
            else if constexpr (std::is_same_v<T,ImageShadowType>)
                return {item==ImageShadowType::Floor?L"floor":L"original"};
            else if constexpr (std::is_same_v<T,std::uint32_t>) {
                if (!color) return {std::to_wstring(item)};
                std::wostringstream out;out<<L'#'<<std::uppercase<<std::hex<<std::setw(6)<<std::setfill(L'0')<<item;
                return {out.str()};
            } else return {editableNumber(item),item};
        },value);
    }
    static ImageShadowValue batchShadowValue(const ImageShadow& value,ImageShadowProperty field) {
        switch (field) {
        case ImageShadowProperty::Enabled:return value.enabled;
        case ImageShadowProperty::Color:return value.color;
        case ImageShadowProperty::Opacity:return value.opacity;
        case ImageShadowProperty::Blur:return value.blur;
        case ImageShadowProperty::Angle:return value.angle;
        case ImageShadowProperty::Distance:return value.distance;
        case ImageShadowProperty::Spread:return value.spread;
        case ImageShadowProperty::Type:return value.type;
        }
        return false;
    }
    static ImageNineSliceValue batchSliceValue(const ImageNineSlice& value,ImageNineSliceProperty field) {
        switch (field) {
        case ImageNineSliceProperty::Enabled:return value.enabled;
        case ImageNineSliceProperty::Left:return value.left;
        case ImageNineSliceProperty::Top:return value.top;
        case ImageNineSliceProperty::Right:return value.right;
        case ImageNineSliceProperty::Bottom:return value.bottom;
        case ImageNineSliceProperty::BorderDensity:return value.borderDensity;
        }
        return false;
    }
    void detail(std::span<const SceneObject> objects,const ObjectGraph& graph,
                const std::string& scene,std::uint64_t generation,std::uint64_t epoch) {
        if (!viewed_ || selected_.size()<=1) {
            if (viewed_) present(makeDetail(objects,graph,scene,generation,epoch,*viewed_));
            else {
                Document document; document.scene=scene; document.generation=generation; document.epoch=epoch;
                document.text=removed_?L"열람하던 객체가 삭제되었습니다. 다른 항목을 선택하세요.":
                    objects.empty()?L"현재 장면에 객체가 없습니다. 객체 추가 시 최상위에 생성합니다.":
                    L"선택된 객체가 없습니다. 객체 추가 시 최상위에 생성합니다.";
                present(std::move(document));
            }
            return;
        }
        auto document=makeDetail(objects,graph,scene,generation,epoch,*viewed_);
        if (!document.object) { present(std::move(document)); return; }
        std::vector<Document> others;
        others.reserve(selected_.size()-1);
        for (auto id:selected_) if (id!=*viewed_) {
            auto next=makeDetail(objects,graph,scene,generation,epoch,id);
            if (!next.object) { present(std::move(document)); return; }
            others.push_back(std::move(next));
        }
        auto primary=std::move(document);
        Document batch;batch.scene=scene;batch.generation=generation;batch.epoch=epoch;
        batch.object=std::move(primary.object);batch.targets=selected_;
        batch.addableComponents=std::move(primary.addableComponents);
        batch.componentsNeedingUpdate=std::move(primary.componentsNeedingUpdate);
        batch.commonComponents=std::move(primary.commonComponents);
        batch.minimumUpdateMs=primary.minimumUpdateMs;
        for (const auto& other:others) {
            batch.addableComponents.insert(other.addableComponents.begin(),other.addableComponents.end());
            batch.componentsNeedingUpdate.insert(other.componentsNeedingUpdate.begin(),other.componentsNeedingUpdate.end());
            batch.minimumUpdateMs=std::min(batch.minimumUpdateMs,other.minimumUpdateMs);
            std::erase_if(batch.commonComponents,[&](const auto type){return !other.commonComponents.contains(type);});
        }
        std::wostringstream out;
        out<<L"선택한 객체 "<<selected_.size()<<L"개 · 기준 #"<<*viewed_
           <<L"\r\n공통 필드의 값만 편집합니다. 혼합 값은 새 값을 입력하세요.";
        std::wstring section=L"객체";
        out<<L"\r\n\r\n객체\r\n객체 이름: ";
        const auto nameStart=static_cast<DWORD>(static_cast<std::streamoff>(out.tellp()));
        const auto mixedName=std::any_of(others.begin(),others.end(),[&](const auto& other) {
            return other.object->name!=batch.object->name;
        });
        out<<(mixedName?std::wstring(L"혼합"):
            batch.object->name.empty()?std::wstring(L"없음"):batch.object->name);
        const auto nameEnd=static_cast<DWORD>(static_cast<std::streamoff>(out.tellp()));
        batch.values.push_back({Field::Name,nameStart,nameEnd,
            mixedName?L"<혼합 값>":batch.object->name,L"객체 이름",true,{}});
        const auto supportsOutline=[](const SceneObject& object) {
            return object.basic.image.has_value() || object.slotGroup()!=nullptr;
        };
        const bool commonOutline=supportsOutline(*batch.object) &&
            std::all_of(others.begin(),others.end(),[&](const auto& other) {
                return supportsOutline(*other.object);
            });
        for (const auto& entry:primary.values) {
            const auto group=batchSection(entry.field);
            if (!group || !entry.editable || entry.owner) continue;
            if (std::wstring_view(group)==L"Outline" && !commonOutline) continue;
            bool all=true,mixed=false;
            for (const auto& other:others) {
                const auto found=std::find_if(other.values.begin(),other.values.end(),[&](const auto& candidate) {
                    return candidate.field==entry.field && candidate.editable && !candidate.owner;
                });
                if (found==other.values.end()) { all=false; break; }
                if (found->input!=entry.input || found->decimal!=entry.decimal) mixed=true;
            }
            if (!all) continue;
            if (section!=group) { out<<L"\r\n\r\n"<<group; section=group; }
            out<<L"\r\n"<<entry.label<<L": ";
            const auto start=static_cast<DWORD>(static_cast<std::streamoff>(out.tellp()));
            out<<(mixed?L"혼합":primary.text.substr(entry.start,entry.end-entry.start));
            const auto end=static_cast<DWORD>(static_cast<std::streamoff>(out.tellp()));
            batch.values.push_back({entry.field,start,end,mixed?L"<혼합 값>":entry.input,entry.label,true,{}});
            batch.values.back().decimal=entry.decimal;
        }
        if (batch.object->basic.image && std::all_of(others.begin(),others.end(),[](const auto& other) {
            return other.object && other.object->basic.image.has_value();
        })) {
            batch.batchImageAvailable=true;
            const auto& path=batch.object->basic.image->path;
            const bool mixed=std::any_of(others.begin(),others.end(),[&](const auto& other) {
                return other.object->basic.image->path!=path;
            });
            if (section!=L"이미지 / GIF") {out<<L"\r\n\r\n이미지 / GIF";section=L"이미지 / GIF";}
            out<<L"\r\n경로: "<<(mixed?std::wstring(L"혼합"):
                path.empty()?std::wstring(L"연결 없음"):path)
               <<L"\r\n이미지 일괄 불러오기는 위의 버튼에서 선택합니다.";
        }
        const auto appendBatch=[&](const wchar_t* group,const wchar_t* label,BatchField field,
            const auto& getter,bool multiline=false) {
            const auto first=getter(*batch.object);
            if (!first) return;
            bool mixed=false;
            for (const auto& other:others) {
                const auto current=getter(*other.object);
                if (!current) return;
                if (*current!=*first) mixed=true;
            }
            if (section!=group) { out<<L"\r\n\r\n"<<group;section=group; }
            out<<L"\r\n"<<label<<L": ";
            const auto start=static_cast<DWORD>(static_cast<std::streamoff>(out.tellp()));
            auto shown=first->text;
            if (multiline) {
                std::replace(shown.begin(),shown.end(),L'\r',L' ');
                std::replace(shown.begin(),shown.end(),L'\n',L' ');
            }
            if (toggleBatchField(field)) shown=shown==L"1"?L"켜짐":L"꺼짐";
            out<<(mixed?L"혼합":shown);
            const auto end=static_cast<DWORD>(static_cast<std::streamoff>(out.tellp()));
            batch.values.push_back({Field::Name,start,end,mixed?L"<혼합 값>":first->text,label,true,{},multiline,field,first->decimal});
        };
        constexpr std::pair<ImageShadowProperty,const wchar_t*> shadows[]{
            {ImageShadowProperty::Enabled,L"이미지 그림자 사용"},
            {ImageShadowProperty::Type,L"그림자 유형 (original/floor)"},
            {ImageShadowProperty::Color,L"그림자 색 (#RRGGBB)"},
            {ImageShadowProperty::Opacity,L"그림자 불투명도 (0~1)"},
            {ImageShadowProperty::Blur,L"그림자 흐림 (DIP)"},
            {ImageShadowProperty::Angle,L"그림자 각도 (도)"},
            {ImageShadowProperty::Distance,L"그림자 거리 (DIP)"},
            {ImageShadowProperty::Spread,L"그림자 확장 (DIP)"}
        };
        for (const auto& [property,label]:shadows)
            appendBatch(L"이미지 그림자",label,{BatchFieldKind::ImageShadow,static_cast<unsigned>(property)},
                [property](const SceneObject& object) -> std::optional<BatchValueText> {
                    if (!object.basic.image) return {};
                    return batchValueText(batchShadowValue(object.basic.image->shadow,property),property==ImageShadowProperty::Color);
                });
        appendBatch(L"이미지",L"축소 필터 (0=부드럽게, 1=픽셀)",{BatchFieldKind::ImageFilter,0},
            [](const SceneObject& object) -> std::optional<BatchValueText> {
                if (!object.basic.image) return {};
                return BatchValueText{object.basic.image->filterMode==ImageFilterMode::Nearest?L"1":L"0"};
            });
        constexpr std::pair<ImageNineSliceProperty,const wchar_t*> slices[]{
            {ImageNineSliceProperty::Enabled,L"9 슬라이스 사용"},
            {ImageNineSliceProperty::Left,L"왼쪽 경계 (px)"},
            {ImageNineSliceProperty::Top,L"위쪽 경계 (px)"},
            {ImageNineSliceProperty::Right,L"오른쪽 경계 (px)"},
            {ImageNineSliceProperty::Bottom,L"아래쪽 경계 (px)"},
            {ImageNineSliceProperty::BorderDensity,L"모서리 밀도 배율"}
        };
        for (const auto& [property,label]:slices)
            appendBatch(L"9 슬라이스",label,{BatchFieldKind::ImageNineSlice,static_cast<unsigned>(property)},
                [property](const SceneObject& object) -> std::optional<BatchValueText> {
                    if (!object.basic.image) return {};
                    return batchValueText(batchSliceValue(object.basic.image->nineSlice,property));
                });
        if (batch.object->basic.text && std::all_of(others.begin(),others.end(),[](const auto& other) {
            return other.object && other.object->basic.text.has_value();
        })) {
            batch.batchTextAvailable=true;
            const auto font=batchValueText(TextValue{batch.object->basic.text->font}).text;
            const bool mixed=std::any_of(others.begin(),others.end(),[&](const auto& other) {
                return other.object->basic.text->font!=batch.object->basic.text->font;
            });
            if (!mixed) batch.commonFont=batch.object->basic.text->font;
            out<<L"\r\n\r\n텍스트\r\n폰트: "<<(mixed?std::wstring(L"혼합"):font)
               <<L" (아래 설치 글꼴/폰트 파일/서체 목록에서 변경)";
            section=L"텍스트";
        }
        struct TextFieldLabel { TextProperty property;const wchar_t* group;const wchar_t* label; };
        constexpr TextFieldLabel textFields[]{
            {TextProperty::Content,L"텍스트",L"내용"},
            {TextProperty::FontSize,L"텍스트",L"글자 크기 (DIP)"},
            {TextProperty::Weight,L"텍스트",L"굵기 (100~900)"},
            {TextProperty::Italic,L"텍스트",L"기울임"},
            {TextProperty::Underline,L"텍스트",L"밑줄"},
            {TextProperty::Strikeout,L"텍스트",L"취소선"},
            {TextProperty::Smooth,L"텍스트",L"부드럽게"},
            {TextProperty::CharacterSpacing,L"텍스트",L"자간 (DIP)"},
            {TextProperty::LineSpacing,L"텍스트",L"줄간격 (배수)"},
            {TextProperty::SizeMode,L"텍스트 배치",L"영역 (0=자동, 1=고정)"},
            {TextProperty::Width,L"텍스트 배치",L"고정 너비 (DIP)"},
            {TextProperty::Height,L"텍스트 배치",L"고정 높이 (DIP)"},
            {TextProperty::Wrap,L"텍스트 배치",L"줄바꿈"},
            {TextProperty::Horizontal,L"텍스트 배치",L"가로 정렬 (0=왼쪽, 1=가운데, 2=오른쪽)"},
            {TextProperty::Vertical,L"텍스트 배치",L"세로 정렬 (0=위, 1=가운데, 2=아래)"},
            {TextProperty::Overflow,L"텍스트 배치",L"영역 넘침 (0=자르기, 1=말줄임)"},
            {TextProperty::Color,L"텍스트 색상",L"글자색 (#RRGGBB)"},
            {TextProperty::Opacity,L"텍스트 색상",L"글자 불투명도 (0~1)"},
            {TextProperty::OutlineEnabled,L"텍스트 외곽선",L"사용"},
            {TextProperty::OutlineWidth,L"텍스트 외곽선",L"굵기 (DIP)"},
            {TextProperty::OutlineColor,L"텍스트 외곽선",L"색 (#RRGGBB)"},
            {TextProperty::OutlineOpacity,L"텍스트 외곽선",L"불투명도 (0~1)"},
            {TextProperty::ShadowEnabled,L"텍스트 그림자",L"사용"},
            {TextProperty::ShadowColor,L"텍스트 그림자",L"색 (#RRGGBB)"},
            {TextProperty::ShadowOpacity,L"텍스트 그림자",L"불투명도 (0~1)"},
            {TextProperty::ShadowBlur,L"텍스트 그림자",L"흐림 (DIP)"},
            {TextProperty::ShadowAngle,L"텍스트 그림자",L"각도 (도)"},
            {TextProperty::ShadowDistance,L"텍스트 그림자",L"거리 (DIP)"},
            {TextProperty::ShadowSpread,L"텍스트 그림자",L"확장 (DIP)"}
        };
        for (const auto& [property,group,label]:textFields)
            appendBatch(group,label,{BatchFieldKind::Text,static_cast<unsigned>(property)},
                [property](const SceneObject& object) -> std::optional<BatchValueText> {
                    if (!object.basic.text) return {};
                    if (object.basic.childSize && property==TextProperty::SizeMode) return {};
                    if (const auto* binding=activeChildSizeBinding(object);binding &&
                        ((property==TextProperty::Width && binding->widthEnabled) ||
                         (property==TextProperty::Height && binding->heightEnabled))) return {};
                    const bool color=property==TextProperty::Color || property==TextProperty::OutlineColor ||
                        property==TextProperty::ShadowColor;
                    return batchValueText(textPropertyValue(*object.basic.text,property),color);
                },property==TextProperty::Content);
        if (batch.values.empty()) out<<L"\r\n\r\n함께 편집할 수 있는 필드가 없습니다.";
        batch.text=out.str();present(std::move(batch));
    }
};
}
