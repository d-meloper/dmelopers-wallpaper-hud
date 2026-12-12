#pragma once

#include "native/domains/scene/component_contract.hpp"
#include "native/domains/editor/project_edit_api.hpp"
#include "field_edit.hpp"
#include "editor_window_utils.hpp"
#include "logging_system.hpp"
#include "third_party/nlohmann/json.hpp"
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <map>
#include <new>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace hud {

// Catalog browsing, authoring-file browsing and scene editing have distinct owners.
class AssetQuickPanel {
public:
    using Json=nlohmann::json;
    using Submit=std::function<void(Json)>;
    using OpenScript=std::function<void(const std::string&,const FieldTarget&)>;
    static constexpr int listId=9210, openId=9212, scriptListId=9213, treeId=scriptListId,
        saveId=9215, openScriptId=9216, optionTabId=9218, componentTabId=9229,
        componentTypeId=9230, componentFieldId=9231, componentAddId=9232,
        componentListId=9233, componentRemoveId=9234,
        optionId=20000, optionCapacity=256, optionStride=4;
    void setSubmitHandler(Submit submit) { submit_=std::move(submit); }
    std::vector<HWND> controls;

    template<class Create> void create(Create child) {
        const auto make=[&](const wchar_t* kind,const wchar_t* label,DWORD style,int id=0) {
            const auto window=child(kind,label,style,id); controls.push_back(window); return window;
        };
        title_=make(L"STATIC",L"에셋",SS_LEFT);
        list_=make(L"LISTBOX",L"에셋 목록",WS_TABSTOP|WS_BORDER|WS_VSCROLL|WS_HSCROLL|LBS_NOTIFY|LBS_NOINTEGRALHEIGHT,listId);
        open_=make(L"BUTTON",L"이 에셋 열기",WS_TABSTOP|BS_PUSHBUTTON,openId);
        save_=make(L"BUTTON",L"현재 에셋 저장",WS_TABSTOP|BS_PUSHBUTTON,saveId);
        current_=make(L"STATIC",L"현재 열린 대상: 불러오는 중",SS_LEFT|SS_NOPREFIX);
        script_=make(L"STATIC",L"에셋 스크립트",SS_LEFT|SS_NOPREFIX);
        scriptsList_=make(L"LISTBOX",L"에셋 스크립트 파일",WS_TABSTOP|WS_BORDER|WS_VSCROLL|WS_HSCROLL|
            LBS_NOTIFY|LBS_NOINTEGRALHEIGHT,scriptListId);
        openScript_=make(L"BUTTON",L"파일로 열기",WS_TABSTOP|BS_PUSHBUTTON,openScriptId);
        optionTab_=make(L"BUTTON",L"노출 옵션",WS_TABSTOP|BS_PUSHBUTTON,optionTabId);
        componentTab_=make(L"BUTTON",L"컴포넌트 옵션",WS_TABSTOP|BS_PUSHBUTTON,componentTabId);
        pane_=make(L"STATIC",L"에셋 스크립트 노출 옵션",WS_BORDER|WS_VSCROLL|WS_CLIPCHILDREN);
        SetWindowLongPtrW(pane_,GWL_EXSTYLE,GetWindowLongPtrW(pane_,GWL_EXSTYLE)|WS_EX_CONTROLPARENT);
        if (!SetWindowSubclass(pane_,paneProcedure,paneSubclass,reinterpret_cast<DWORD_PTR>(this))) throw std::bad_alloc{};
        empty_=paneChild(L"STATIC",L"에셋을 편집용으로 열면 스크립트가 표시됩니다.",SS_LEFT|SS_NOPREFIX,0);
        componentHint_=paneChild(L"STATIC",L"컴포넌트 옵션은 이 에셋의 모든 스크립트에 적용됩니다.",SS_LEFT|SS_NOPREFIX,0);
        componentType_=paneChild(L"COMBOBOX",L"",WS_TABSTOP|WS_VSCROLL|CBS_DROPDOWNLIST,componentTypeId);
        componentField_=paneChild(L"COMBOBOX",L"",WS_TABSTOP|WS_VSCROLL|CBS_DROPDOWNLIST,componentFieldId);
        componentAdd_=paneChild(L"BUTTON",L"필드 추가",WS_TABSTOP|BS_PUSHBUTTON,componentAddId);
        componentList_=paneChild(L"LISTBOX",L"",WS_TABSTOP|WS_BORDER|WS_VSCROLL|LBS_NOTIFY|LBS_NOINTEGRALHEIGHT,componentListId);
        componentRemove_=paneChild(L"BUTTON",L"선택 항목 제거",WS_TABSTOP|BS_PUSHBUTTON,componentRemoveId);
        componentStatus_=paneChild(L"STATIC",L"",SS_LEFT|SS_NOPREFIX,0);
        for (const auto& descriptor:componentDescriptors) {
            componentLabels_.emplace_back(descriptor.commandKey,descriptor.name);
            SendMessageW(componentType_,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(descriptor.name));
        }
        SendMessageW(componentType_,CB_SETCURSEL,0,0);
        showComponentControls(false);
    }
    template<class Move> void layout(Move move) const {
        move(title_,16,58,688,22); move(list_,16,86,688,104);
        move(open_,16,198,338,30); move(save_,366,198,338,30);
        move(current_,16,236,688,28); move(script_,16,270,688,24);
        move(scriptsList_,16,299,242,211);
        move(openScript_,16,518,242,30);
        move(optionTab_,270,299,138,24);
        move(componentTab_,417,299,140,24);
        move(pane_,270,327,434,221);
        updateListExtent(list_,catalogLabels_);
        updateListExtent(scriptsList_,scriptLabels_);
    }
    void setVisible(bool visible) const {
        for (const auto window:controls) ShowWindow(window,visible?SW_SHOWNA:SW_HIDE);
    }
    std::string selectedScriptId() const { return selectedScriptId_; }

    void refresh(const Json& library,bool enabled,
                 const std::string& sceneId,std::uint64_t generation,std::uint64_t epoch) {
        try {
            Labels catalog;
            if (library.is_object() && library.contains("assets") && library["assets"].is_array())
                for (const auto& asset:library["assets"])
                    if (asset.is_object() && !asset.value("id",std::string{}).empty() && !asset.value("deleted",false))
                        catalog.emplace_back(asset.at("id").get<std::string>(),
                            wide(asset.value("name",std::string{}))+L"  · r1.dev."+std::to_wstring(asset.value("latestRevision",0u)));
            updateList(list_,catalog,catalogLabels_,selectedAssetId_,true);
            const Json emptyWorkspace=Json::object();
            const auto& projected=library.contains("studioWorkspace")?library.at("studioWorkspace"):emptyWorkspace;
            if (!projected.is_object()) throw std::bad_alloc{};
            const auto kind=projected.value("kind",std::string{});
            workspace_={{"kind",kind},{"id",projected.value("id",std::string{})},{"dirty",projected.value("dirty",false)},
                {"name",projected.value("name",std::string{})},{"baseDevRevision",projected.value("baseDevRevision",std::string{})}};
            const bool active=kind=="asset" && projected.value("sceneId",std::string{})==sceneId;
            const auto assetId=active?projected.value("id",std::string{}):std::string{};
            const bool newScene=assetId!=displayedAssetId_ || sceneId!=sceneId_ || epoch!=epoch_;
            const auto userEdit=library.value("userEdit",Json::object());
            const auto bindingToken=userEdit.value("bindingToken",std::string{});
            const bool interactive=userEdit.value("interactiveVersion",0)==1 && !bindingToken.empty();
            const bool changedBindings=interactive!=interactive_ || bindingToken!=bindingToken_;
            if (newScene) {
                if (!activeRequest_.empty() && submit_ && !cancelRequested_) {
                    cancelRequested_=true;
                    submit_(Json{{"action","app.cancel"},{"targetRequestId",activeRequest_}});
                }
                selectedScriptId_.clear();operations_.clear();deferred_.clear();
                componentPending_=false;componentRequest_.clear();componentStatusText_.clear();
                activeRequest_.clear();cancelRequested_=false;
            }
            if (newScene || changedBindings) {
                operations_.clear();deferred_.clear();acceptedGeneration_=durableGeneration_=0;
                if (newScene) {clearRows();renderedScriptId_.clear();}
            }
            interactive_=interactive;bindingToken_=bindingToken;
            interactiveFilePicker_=interactive && userEdit.value("interactiveFilePickerVersion",0)==1;
            const bool staleOptions=interactive_ && !newScene && !changedBindings &&
                wireUnsigned(userEdit.value("acceptedGeneration",Json(0)))<acceptedGeneration_;
            displayedAssetId_=assetId; sceneId_=sceneId; generation_=generation; epoch_=epoch;
            if (interactive_) generation_=std::max(generation_,acceptedGeneration_);
            enabled_=enabled && library.value("writable",false);
            busy_=library.value("busy",false);
            updateWorkspaceLabel();

            std::vector<Script> scripts;
            std::set<std::string> scriptIds,optionIds;
            std::size_t optionCount=0;
            const auto declared=active?projected.value("scripts",Json::array()):Json::array();
            if (!declared.is_array()) throw std::bad_alloc{};
            componentControls_=Json::array();
            for (const auto& entry:declared) {
                Script script;
                script.id=entry.at("id").get<std::string>(); script.path=entry.at("path").get<std::string>();
                if (script.id=="component") {
                    componentControls_=entry.value("componentControls",Json::array());
                    if (!componentControls_.is_array()) throw std::bad_alloc{};
                }
                script.instanceId=entry.at("instanceId").get<std::string>();
                if (script.id.empty() || script.path.empty() || !scriptIds.insert(script.id).second) throw std::bad_alloc{};
                const auto& options=entry.at("controls");
                if (!options.is_array()) throw std::bad_alloc{};
                for (const auto& value:options) {
                    if (++optionCount>optionCapacity) throw std::bad_alloc{};
                    Option option;
                    option.id=value.at("id").get<std::string>(); option.label=wide(value.at("label").get<std::string>());
                    option.kind=value.at("kind").get<std::string>();option.definition=value;
                    if (interactive_ && staleOptions) {
                        const auto previous=std::find_if(scripts_.begin(),scripts_.end(),[&](const auto& old){return old.id==script.id;});
                        if (previous!=scripts_.end()) {
                            const auto old=std::find_if(previous->options.begin(),previous->options.end(),[&](const auto& item){return item.id==option.id;});
                            if (old!=previous->options.end() && old->definition.contains("value")) option.definition["value"]=old->definition.at("value");
                        }
                    }
                    if (option.id.empty() || !optionIds.insert(option.id).second) throw std::bad_alloc{};
                    option.available=!value.value("disabled",false);
                    script.options.push_back(std::move(option));
                }
                scripts.push_back(std::move(script));
            }
            if (changedBindings && !newScene && !rows_.empty()) {
                const auto selected=std::find_if(scripts.begin(),scripts.end(),[&](const Script& script) {
                    return script.id==renderedScriptId_;
                });
                const auto previous=std::find_if(scripts_.begin(),scripts_.end(),[&](const Script& script) {
                    return script.id==renderedScriptId_;
                });
                const auto sameDeclaration=[](Json oldValue,Json newValue) {
                    for (const auto* key:{"value","disabled","reason"}) {
                        oldValue.erase(key);newValue.erase(key);
                    }
                    return oldValue==newValue;
                };
                const bool sameOwner=renderedScriptId_==selectedScriptId_ && selected!=scripts.end() &&
                    previous!=scripts_.end() && selected->instanceId==previous->instanceId &&
                    selected->path==previous->path && selected->options.size()==rows_.size() &&
                    std::equal(rows_.begin(),rows_.end(),selected->options.begin(),[&](const Row& row,const Option& option) {
                        return row.option.id==option.id && row.option.kind==option.kind &&
                            sameDeclaration(row.option.definition,option.definition);
                    });
                // A binding revision can be caused by a slot link change while
                // every visible control still has the same owner and declaration.
                // Retire drafts only when that owner or declaration really changes.
                if (!sameOwner) {clearRows();renderedScriptId_.clear();}
            }
            scripts_=std::move(scripts);
            refreshComponentFields(library);
            std::erase_if(operations_,[&](const auto& entry) {
                const auto script=std::find_if(scripts_.begin(),scripts_.end(),[&](const auto& value){return value.id==entry.first.first;});
                return script==scripts_.end() || std::none_of(script->options.begin(),script->options.end(),[&](const auto& option) {
                    return option.id==entry.first.second;
                });
            });
            if (interactive_) receiveInteractiveStatus(userEdit);
            receiveOperation(library.value("operation",Json::object()));
            receiveComponentOperation(library.value("operation",Json::object()));
            Labels files;
            for (const auto& script:scripts_) files.emplace_back(script.id,wide(script.path));
            updateList(scriptsList_,files,scriptLabels_,selectedScriptId_,true,newScene);
            const auto heading=active?L"에셋 스크립트 · "+std::to_wstring(scripts_.size())+L"개 파일":L"에셋 스크립트";
            SetWindowTextW(script_,heading.c_str());
            showSelectedSection(active?L"노출된 옵션 없음":L"에셋을 편집용으로 열면 스크립트가 표시됩니다.");
            updateEnabled();
            if (!library.value("busy",false)) flushDeferred();
        } catch (...) {
            enabled_=false;busy_=false;selectedScriptId_.clear(); scripts_.clear(); operations_.clear();deferred_.clear();activeRequest_.clear();
            componentControls_=Json::array();componentFieldCatalog_.clear();componentFieldChoices_.clear();
            workspace_=Json::object();
            scriptLabels_.clear(); SendMessageW(scriptsList_,LB_RESETCONTENT,0,0);
            SetWindowTextW(current_,L"에셋 작업 정보를 갱신하지 못했습니다.");
            showSelectedSection(L"에셋 스크립트를 표시하지 못했습니다."); updateEnabled();
        }
    }
    // Application acknowledgements and durable progress do not recreate rows,
    // reselect files, or replace an active editor/IME draft.
    void applyUserEditPatch(const Json& patch) {
        try {
            if (!interactive_ || patch.value("sceneId",std::string{})!=sceneId_ ||
                wireUnsigned(patch.value("epoch",Json(UINT64_MAX)))!=epoch_) return;
            const auto status=patch.value("userEdit",Json::object());
            const auto generation=wireUnsigned(status.value("acceptedGeneration",Json(0)));
            const bool current=generation>=acceptedGeneration_;
            receiveInteractiveStatus(status);
            if (current) {
                generation_=std::max(generation_,wireUnsigned(patch.value("generation",Json(generation))));
                // Package baseline dirtiness is independent of scene durability.
                if (const auto workspace=patch.find("studioWorkspace");workspace!=patch.end() && workspace->is_object()) {
                    const auto dirty=workspace->find("dirty");
                    if (dirty!=workspace->end() && dirty->is_boolean() && workspace_.value("dirty",false)!=dirty->get<bool>()) {
                        workspace_["dirty"]=*dirty;updateWorkspaceLabel();
                    }
                }
                for (const auto& value:patch.value("values",Json::array())) {
                    const auto instance=value.value("instanceId",std::string{}),control=value.value("controlId",std::string{});
                    if (!value.contains("value")) continue;
                    for (auto& script:scripts_) if (script.instanceId==instance) for (auto& option:script.options) if (option.id==control) {
                        const auto operation=operations_.find({script.id,option.id});
                        if (operation==operations_.end() || !operation->second.interactive || !operation->second.pending)
                            option.definition["value"]=value.at("value");
                    }
                }
            }
            if (const auto* selected=selectedScript();selected && rows_.size()==selected->options.size())
                for (std::size_t index=0;index<rows_.size();++index)
                    if (rows_[index].option.id==selected->options[index].id) rows_[index].option=selected->options[index];
            updateRows();updateEnabled();
        } catch (...) { /* Invalid patches never replace the current controls. */ }
    }
    // Kept for the native host's shared WM_NOTIFY dispatch; files use LISTBOX.
    bool notify(const NMHDR*) { return false; }

    bool command(int id,int notification,const Submit& submit,const OpenScript& openScript={}) {
        submit_=submit;
        if (id==optionTabId || id==componentTabId) {
            if (notification==BN_CLICKED) {
                componentSection_=id==componentTabId;
                scroll_=0;
                showSelectedSection(L"노출된 옵션 없음");
            }
            return true;
        }
        if (id==componentTypeId || id==componentFieldId || id==componentListId) {
            if (notification==CBN_SELCHANGE || notification==LBN_SELCHANGE) {
                if (id==componentTypeId) {
                    updateComponentFieldChoices();
                    if (componentSection_) showComponents();
                }
                updateEnabled();
            }
            return true;
        }
        if (id==componentAddId || id==componentRemoveId) {
            if (notification==BN_CLICKED) editComponentControls(id);
            return true;
        }
        if (id==listId) {
            if (notification==LBN_SELCHANGE) { selectedAssetId_=listSelection(list_,catalogLabels_); updateEnabled(); }
            return true;
        }
        if (id==scriptListId) {
            if (notification==LBN_SELCHANGE) {
                selectedScriptId_=listSelection(scriptsList_,scriptLabels_);
                showSelectedSection(L"노출된 옵션 없음"); updateEnabled();
            }
            return true;
        }
        if (id==openScriptId) {
            if (notification==BN_CLICKED && selectedScript() && openScript)
                openScript(selectedScriptId_,FieldTarget{sceneId_,generation_,epoch_,0});
            return true;
        }
        if (id>=optionId && id<optionId+optionCapacity*optionStride) {
            const auto index=static_cast<std::size_t>((id-optionId)/optionStride);
            const auto part=(id-optionId)%optionStride;
            if (index>=rows_.size()) return true;
            if (notification==EN_SETFOCUS || notification==BN_SETFOCUS || notification==CBN_SETFOCUS) ensureVisible(index);
            if (!enabled_ || !rows_[index].option.available) return true;
            const auto kind=rows_[index].option.kind;
            if (part==0 && kind=="boolean" && notification==BN_CLICKED) {
                const bool value=SendMessageW(rows_[index].input,BM_GETCHECK,0,0)!=BST_CHECKED;
                SendMessageW(rows_[index].input,BM_SETCHECK,value?BST_CHECKED:BST_UNCHECKED,0);
                rows_[index].shownChecked=value;
                submitControl(index,value);
            }
            else if (part==0 && kind=="select" && notification==CBN_SELCHANGE) {
                const auto selected=SendMessageW(rows_[index].input,CB_GETCURSEL,0,0);
                rows_[index].shownSelection=static_cast<int>(selected);
                const auto options=rows_[index].option.definition.at("options");
                if (selected>=0 && static_cast<std::size_t>(selected)<options.size()) submitControl(index,options[static_cast<std::size_t>(selected)].at("value"));
            } else if (part==1 && notification==BN_CLICKED) {
                if (kind=="imageFile" || kind=="launchTargetFile" || kind=="launchTarget") submitControl(index,nullptr,true);
                else fields_.commit(rows_[index].input);
            } else if (part==2 && kind=="color" && notification==BN_CLICKED) chooseColor(index);
            return true;
        }
        if (id==saveId) {
            if (notification==BN_CLICKED && enabled_ && !busy_ && !mutationPending() && workspace_.value("kind",std::string{})=="asset" &&
                workspace_.value("dirty",false) && submit) submit(Json{{"action","studio.saveCurrent"}});
            return true;
        }
        if (id!=openId) return false;
        if (notification!=BN_CLICKED || !enabled_ || busy_ || mutationPending() || !submit || selectedAssetId_.empty()) return true;
        Json intent={{"action","asset.openForEditing"},{"id",selectedAssetId_}};
        if (workspace_.value("dirty",false) &&
            (workspace_.value("kind",std::string{})!="asset" || workspace_.value("id",std::string{})!=selectedAssetId_)) {
            const auto answer=MessageBoxW(GetParent(list_),
                L"현재 변경을 저장하고 다른 대상을 여시겠습니까?\n예: 저장 후 전환\n아니요: 변경 버리고 전환\n취소: 돌아가기",
                L"편집 대상 전환",MB_YESNOCANCEL|MB_ICONQUESTION);
            if (answer==IDCANCEL || answer==0) return true;
            intent["decision"]=answer==IDYES?"save":"discard";
        }
        submit(std::move(intent)); return true;
    }
private:
    struct Option {
        std::string id,kind;
        std::wstring label;
        Json definition;
        bool available{};

        double inputStep() const {
            const auto field=definition.find("field");
            const bool integer=field!=definition.end() && *field=="updateMs";
            const auto step=definition.value("step",integer?1.0:defaultEditableDecimalStep);
            return integer && std::trunc(step)!=step?1.0:step;
        }
    };
    struct Script {
        std::string id,path,instanceId;
        std::vector<Option> options;
    };
    struct Row {
        Option option;
        HWND label{},input{},button{},secondary{},status{};
        std::wstring shownLabel,shownStatus;
        std::optional<std::wstring> shownValue;
        std::optional<bool> shownChecked;
        std::optional<int> shownSelection;
    };
    struct ComponentFieldChoice {
        std::string field,kind;
        std::wstring label;
        bool operator==(const ComponentFieldChoice&) const = default;
    };
    struct Operation {
        std::string requestId;
        bool pending{},failed{};
        std::wstring text;
        bool interactive{},picking{};
        std::uint64_t sequence{},acceptedGeneration{};
        std::optional<Json> value;
    };
    using OptionKey=std::pair<std::string,std::string>;
    using Labels=std::vector<std::pair<std::string,std::wstring>>;
    static constexpr UINT_PTR paneSubclass=0x48554153;
    static constexpr UINT_PTR paneChildSubclass=0x48554143;
    static constexpr int rowHeight=84;
    static std::uint64_t wireUnsigned(const Json& value) {
        if (value.is_number_unsigned()) return value.get<std::uint64_t>();
        if (value.is_number_integer()) {const auto number=value.get<std::int64_t>();return number>=0?static_cast<std::uint64_t>(number):0;}
        if (!value.is_string()) return 0;
        const auto& text=value.get_ref<const std::string&>();std::uint64_t result{};
        const auto parsed=std::from_chars(text.data(),text.data()+text.size(),result);
        return parsed.ec==std::errc{} && parsed.ptr==text.data()+text.size()?result:0;
    }
    static std::wstring wide(const std::string& input) {
        if (input.empty()) return {};
        const auto count=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,input.data(),static_cast<int>(input.size()),nullptr,0);
        if (count<=0) throw std::bad_alloc{};
        std::wstring result(count,L'\0');
        MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,input.data(),static_cast<int>(input.size()),result.data(),count);
        return result;
    }
    static std::wstring componentFieldLabel(const std::string& field) {
        constexpr std::pair<const char*,const wchar_t*> labels[]{
            {"name",L"객체 이름"},{"item.name",L"실행 객체 이름"},{"active",L"요소 켜기"},
            {"scale",L"크기 배율"},{"dragEnabled",L"드래그 활성화"},{"leftClickAllowed",L"좌클릭 허용"},
            {"dragAllowed",L"드래그 허용"},{"rightClickAllowed",L"우클릭 허용"},{"dragSnapAlways",L"드래그 위치 스냅"},
            {"updateMs",L"갱신 간격"},{"text.content",L"텍스트 내용"},{"text.color",L"글자 색상"},
            {"text.opacity",L"글자 불투명도"},{"text.fontSize",L"글자 크기"},
            {"image.path",L"이미지"},{"image.playback",L"재생 배속"},{"image.filter",L"이미지 필터"},
            {"image.offsetX",L"이미지 X 오프셋"},{"image.offsetY",L"이미지 Y 오프셋"},
            {"image.scale",L"이미지 배율"},{"click.path",L"실행 경로"},{"click.target",L"실행 대상"},
            {"click.confirm",L"실행 전 확인"},{"rectangle.color",L"사각형 색상"},
            {"rectangle.opacity",L"사각형 불투명도"},{"outline.color",L"외곽선 색상"},
            {"outline.width",L"외곽선 두께 (%)"},{"clockText.use24Hour",L"24시간 형식"},
            {"clockText.showAmPm",L"오전·오후 표시"},
            {"slotPresentation.sourceEnabled",L"원본 슬롯 표시"},
            {"indicatorBar.manualPercent",L"수동 표시 비율"}
        };
        for (const auto& [key,label]:labels) if (field==key) return label;
        return wide(field);
    }
    void refreshComponentFields(const Json& library) {
        std::vector<ComponentFieldChoice> next;
        const auto fields=library.value("userEditFields",Json::array());
        if (!fields.is_array()) throw std::bad_alloc{};
        for (const auto& entry:fields) {
            if (entry.value("target",std::string{})!="objectId") continue;
            const auto field=entry.at("field").get<std::string>();
            next.push_back({field,entry.at("kind").get<std::string>(),componentFieldLabel(field)});
        }
        if (next==componentFieldCatalog_) return;
        componentFieldCatalog_=std::move(next);
        updateComponentFieldChoices();
    }
    void updateComponentFieldChoices() {
        const auto componentIndex=SendMessageW(componentType_,CB_GETCURSEL,0,0);
        const auto component=componentIndex>=0 && static_cast<std::size_t>(componentIndex)<componentLabels_.size()?
            componentLabels_[static_cast<std::size_t>(componentIndex)].first:std::string{};
        std::vector<ComponentFieldChoice> next;
        for (const auto& choice:componentFieldCatalog_)
            if (asset_script::componentAllowsField(component,choice.field)) next.push_back(choice);
        if (next==componentFieldChoices_) return;
        const auto prior=SendMessageW(componentField_,CB_GETCURSEL,0,0);
        const auto selected=prior>=0 && static_cast<std::size_t>(prior)<componentFieldChoices_.size()?componentFieldChoices_[static_cast<std::size_t>(prior)].field:std::string{};
        SendMessageW(componentField_,CB_RESETCONTENT,0,0);
        int nextSelection=0;
        for (std::size_t index=0;index<next.size();++index) {
            const auto label=next[index].label+L"  ·  "+wide(next[index].field);
            SendMessageW(componentField_,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(label.c_str()));
            if (next[index].field==selected) nextSelection=static_cast<int>(index);
        }
        SendMessageW(componentField_,CB_SETCURSEL,next.empty()?-1:nextSelection,0);
        componentFieldChoices_=std::move(next);
    }
    static std::string listSelection(HWND list,const Labels& labels) {
        const auto index=SendMessageW(list,LB_GETCURSEL,0,0);
        return index>=0 && static_cast<std::size_t>(index)<labels.size()?labels[static_cast<std::size_t>(index)].first:std::string{};
    }
    static void updateList(HWND list,const Labels& next,Labels& shown,std::string& selected,bool chooseFirst,bool force=false) {
        if (next==shown && !force) return;
        const auto top=SendMessageW(list,LB_GETTOPINDEX,0,0);
        const bool visible=(GetWindowLongPtrW(list,GWL_STYLE)&WS_VISIBLE)!=0;
        SendMessageW(list,WM_SETREDRAW,FALSE,0); SendMessageW(list,LB_RESETCONTENT,0,0);
        int chosen=-1;
        for (std::size_t index=0;index<next.size();++index) {
            if (SendMessageW(list,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(next[index].second.c_str()))<0) {
                SendMessageW(list,LB_RESETCONTENT,0,0); shown.clear(); selected.clear();
                SendMessageW(list,WM_SETREDRAW,TRUE,0); if (!visible) ShowWindow(list,SW_HIDE); throw std::bad_alloc{};
            }
            if (next[index].first==selected) chosen=static_cast<int>(index);
        }
        if (chosen<0 && chooseFirst && !next.empty()) chosen=0;
        SendMessageW(list,LB_SETCURSEL,chosen,0);
        if (top>=0 && !next.empty()) SendMessageW(list,LB_SETTOPINDEX,std::min<std::size_t>(static_cast<std::size_t>(top),next.size()-1),0);
        shown=next; selected=chosen>=0?next[static_cast<std::size_t>(chosen)].first:std::string{};
        updateListExtent(list,shown);
        SendMessageW(list,WM_SETREDRAW,TRUE,0); if (!visible) ShowWindow(list,SW_HIDE); InvalidateRect(list,nullptr,FALSE);
    }
    static void updateListExtent(HWND list,const Labels& labels) {
        const auto dc=GetDC(list); if (!dc) return;
        const auto font=reinterpret_cast<HFONT>(SendMessageW(list,WM_GETFONT,0,0));
        const auto old=font?SelectObject(dc,font):nullptr;
        LONG width=0;
        for (const auto& [_,label]:labels) { SIZE size{}; if (GetTextExtentPoint32W(dc,label.c_str(),static_cast<int>(label.size()),&size)) width=std::max(width,size.cx); }
        if (old) SelectObject(dc,old);
        ReleaseDC(list,dc); SendMessageW(list,LB_SETHORIZONTALEXTENT,static_cast<WPARAM>(width+16),0);
    }
    const Script* selectedScript() const {
        const auto found=std::find_if(scripts_.begin(),scripts_.end(),[&](const auto& script){return script.id==selectedScriptId_;});
        return found==scripts_.end()?nullptr:&*found;
    }
    bool mutationPending() const {
        return componentPending_ || std::any_of(operations_.begin(),operations_.end(),[](const auto& entry){return entry.second.pending;});
    }
    static std::string utf8(const std::wstring& value) {
        if (value.empty()) return {};
        const auto count=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,value.data(),static_cast<int>(value.size()),nullptr,0,nullptr,nullptr);
        if (!count) throw std::bad_alloc{};
        std::string result(count,'\0');
        if (!WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,value.data(),static_cast<int>(value.size()),result.data(),count,nullptr,nullptr)) throw std::bad_alloc{};
        return result;
    }
    static std::wstring valueText(const Json& value) {
        if (value.is_number_float()) return editableNumber(value.get<double>());
        if (value.is_object() && value.contains("type") && value.contains("path")) {
            const auto type=value.value("type",std::string{});
            const auto label=type=="file"?L"파일":type=="folder"?L"폴더":type=="application"?L"앱":type=="url"?L"웹 링크":L"대상";
            return std::wstring(label)+L" · "+wide(value.value("path",std::string{}));
        }
        return wide(value.is_string()?value.get<std::string>():value.dump());
    }
    void receiveInteractiveStatus(const Json& status) {
        acceptedGeneration_=std::max(acceptedGeneration_,wireUnsigned(status.value("acceptedGeneration",Json(0))));
        durableGeneration_=std::max(durableGeneration_,wireUnsigned(status.value("durableGeneration",Json(0))));
        generation_=std::max(generation_,acceptedGeneration_);
        for (const auto& ack:status.value("applied",Json::array())) {
            if (ack.value("clientId",std::string{})!=clientId_) continue;
            for (auto& script:scripts_) if (script.instanceId==ack.value("instanceId",std::string{})) {
                const OptionKey key{script.id,ack.value("controlId",std::string{})};
                const auto found=operations_.find(key);
                if (found==operations_.end() || !found->second.interactive ||
                    wireUnsigned(ack.value("sequence",Json(0)))<found->second.sequence) continue;
                auto& operation=found->second;
                // The bounded ack list is repeated in later status patches.
                // A settled ack must not rewind a subsequent cross-client edit.
                if (!operation.pending) continue;
                const auto result=ack.value("status",std::string{});
                if (result=="applied") {
                    operation.pending=false;operation.failed=false;operation.picking=false;
                    operation.acceptedGeneration=wireUnsigned(ack.value("acceptedGeneration",Json(0)));
                    if (ack.contains("value") && operation.acceptedGeneration>=acceptedGeneration_) {
                        operation.value=ack.at("value");
                        for (auto& option:script.options) if (option.id==key.second) option.definition["value"]=ack.at("value");
                    }
                } else if (result=="rejected" || result=="superseded") {
                    operation.pending=false;operation.failed=result=="rejected";operation.picking=false;operation.value.reset();
                    operation.text=operation.failed?wide(ack.value("error",std::string("옵션을 적용하지 못했습니다."))):L"새 입력으로 대체됨";
                } else if (result=="canceled" && operation.picking &&
                    wireUnsigned(ack.value("sequence",Json(0)))==operation.sequence &&
                    ack.value("requestId",std::string{})==operation.requestId) {
                    operation.pending=false;operation.failed=false;operation.picking=false;operation.value.reset();
                    operation.text=L"파일 선택 취소됨";
                }
            }
        }
        const auto persistence=status.value("persistence",Json::object());
        const auto phase=persistence.value("phase",std::string{});
        for (auto& [_,operation]:operations_) if (operation.interactive && !operation.pending && !operation.failed && operation.acceptedGeneration) {
            // The file is one cumulative checkpoint, including edits from the
            // asset WebView. An old save cannot settle a newer shared value.
            if (acceptedGeneration_<=durableGeneration_) operation.text=L"저장됨";
            else if (phase=="conflict") operation.text=L"적용됨 · 파일 상태 확인 필요";
            else if (phase=="error") operation.text=L"적용됨 · 저장 재시도 대기";
            else operation.text=L"적용됨 · 백그라운드 저장 중";
        }
    }
    void receiveOperation(const Json& result) {
        if (!result.is_object()) return;
        const auto request=result.value("requestId",std::string{});
        for (auto& [_,operation]:operations_) if (operation.requestId==request) {
            if (operation.interactive) continue;
            const bool terminal=result.value("terminal",false);
            operation.pending=!terminal;
            operation.failed=terminal && (result.value("hresult",std::int32_t{})<0 || result.value("status",std::string{})!="completed");
            operation.text=operation.failed?wide(result.value("message",std::string("변경을 적용하지 못했습니다."))):
                terminal && result.value("durable",false)?L"저장됨":terminal?L"변경 없음":L"저장 완료 대기";
            if (operation.failed && result.contains("errorCode")) operation.text+=L" ["+wide(result.at("errorCode").get<std::string>())+L"]";
        }
        if (result.value("terminal",false) && request==activeRequest_) {
            activeRequest_.clear();cancelRequested_=false;
        }
    }
    void receiveComponentOperation(const Json& result) {
        if (!componentPending_ || !result.is_object() || result.value("requestId",std::string{})!=componentRequest_ ||
            !result.value("terminal",false)) return;
        componentPending_=false;componentRequest_.clear();
        componentStatusText_=result.value("hresult",std::int32_t{})<0 || result.value("status",std::string{})!="completed"?
            wide(result.value("message",std::string("컴포넌트 옵션을 변경하지 못했습니다."))):L"컴포넌트 옵션을 적용했습니다.";
    }
    void editComponentControls(int commandId) {
        if (!enabled_ || busy_ || mutationPending() || !submit_ || workspace_.value("kind",std::string{})!="asset") return;
        auto next=componentControls_;
        if (commandId==componentRemoveId) {
            const auto index=SendMessageW(componentList_,LB_GETCURSEL,0,0);
            if (index<0 || static_cast<std::size_t>(index)>=next.size()) return;
            next.erase(next.begin()+index);
        } else if (commandId==componentAddId) {
            const auto componentIndex=SendMessageW(componentType_,CB_GETCURSEL,0,0);
            const auto fieldIndex=SendMessageW(componentField_,CB_GETCURSEL,0,0);
            if (componentIndex<0 || static_cast<std::size_t>(componentIndex)>=componentLabels_.size() ||
                fieldIndex<0 || static_cast<std::size_t>(fieldIndex)>=componentFieldChoices_.size()) return;
            const auto& component=componentLabels_[static_cast<std::size_t>(componentIndex)].first;
            const auto& choice=componentFieldChoices_[static_cast<std::size_t>(fieldIndex)];
            if (std::any_of(next.begin(),next.end(),[&](const Json& control) {
                return control.value("component",std::string{})==component && control.value("field",std::string{})==choice.field;
            })) {
                componentStatusText_=L"이미 등록된 컴포넌트 필드입니다.";
                SetWindowTextW(componentStatus_,componentStatusText_.c_str());return;
            }
            if (next.size()>=64) {
                componentStatusText_=L"컴포넌트 옵션은 최대 64개까지 등록할 수 있습니다.";
                SetWindowTextW(componentStatus_,componentStatusText_.c_str());return;
            }
            std::string id="component-"+component+"-"+choice.field;
            std::replace(id.begin(),id.end(),'.','-');
            if (id.size()>100) {
                componentStatusText_=L"컴포넌트 필드 ID가 너무 깁니다.";
                SetWindowTextW(componentStatus_,componentStatusText_.c_str());return;
            }
            Json declaration={{"id",id},{"component",component},{"field",choice.field},{"kind",choice.kind},
                {"label",utf8(choice.label)},{"group","object-editor/"+component},{"order",static_cast<int>(next.size())}};
            if (choice.kind=="select") {
                if (choice.field!="image.filter") {
                    componentStatusText_=L"선택 항목 정의가 필요한 필드는 파일에서 선언하세요.";
                    SetWindowTextW(componentStatus_,componentStatusText_.c_str());return;
                }
                declaration["options"]=Json::array({Json{{"value","nearest"},{"label","픽셀"}},
                    Json{{"value","smooth"},{"label","부드럽게"}}});
            }
            next.push_back(std::move(declaration));
        } else return;
        componentRequest_="studio-component-"+std::to_string(GetCurrentProcessId())+"-"+std::to_string(++nextRequest_);
        Json request={{"action","asset.script.setComponentControls"},{"scriptId","component"},
            {"componentControls",std::move(next)},{"sceneId",sceneId_},{"expectedGeneration",generation_},
            {"targetEpoch",epoch_},{"requestId",componentRequest_}};
        componentPending_=true;componentStatusText_=L"컴포넌트 옵션 적용 중";
        updateEnabled();SetWindowTextW(componentStatus_,componentStatusText_.c_str());
        try {submit_(std::move(request));}
        catch (...) {
            componentPending_=false;componentRequest_.clear();componentStatusText_=L"컴포넌트 옵션을 적용하지 못했습니다. 다시 시도하세요.";
            SetWindowTextW(componentStatus_,componentStatusText_.c_str());updateEnabled();
        }
    }
    bool submitControl(std::size_t index,Json value,bool pickFile=false,const FieldTarget* draft=nullptr) {
        const auto* script=selectedScript();
        if (!script || index>=rows_.size() || !enabled_ || !submit_ || !rows_[index].option.available) return false;
        if (draft && (draft->sceneId!=sceneId_ || draft->epoch!=epoch_)) return false;
        const auto option=rows_[index].option;
        const OptionKey key{script->id,option.id};
        if (interactive_ && (!pickFile || interactiveFilePicker_)) return issueControl(*script,option,std::move(value),pickFile,draft);
        if (busy_ || !activeRequest_.empty()) {
            if (pickFile) return false;
            deferred_[key]=std::move(value);
            if (const auto found=operations_.find(key);found!=operations_.end() && found->second.requestId==activeRequest_ &&
                !cancelRequested_) {
                cancelRequested_=true;
                submit_(Json{{"action","app.cancel"},{"targetRequestId",activeRequest_}});
            }
            updateRows();updateEnabled();return true;
        }
        return issueControl(*script,option,std::move(value),pickFile,draft);
    }
    bool issueControl(const Script& script,const Option& option,Json value,bool pickFile=false,const FieldTarget* draft=nullptr) {
        if (pickFile && option.kind=="launchTarget" && (!interactive_ || !interactiveFilePicker_)) return false;
        const auto request="studio-control-"+std::to_string(GetCurrentProcessId())+"-"+std::to_string(++nextRequest_);
        Json command={{"action",pickFile?(option.kind=="launchTarget"?"userEdit.pickTarget":"userEdit.pickFile"):"userEdit.set"},{"instanceId",script.instanceId},
            {"controlId",option.id},{"sceneId",sceneId_},{"expectedGeneration",draft?draft->generation:generation_},
            {"targetEpoch",epoch_},{"requestId",request}};
        if (!pickFile) command["value"]=std::move(value);
        const OptionKey key{script.id,option.id};
        if (interactive_ && (!pickFile || interactiveFilePicker_)) {
            const auto sequence=++inputSequence_;
            command.erase("expectedGeneration");
            command["intent"]="interactive";command["clientId"]=clientId_;command["sequence"]=std::to_string(sequence);
            command["bindingToken"]=bindingToken_;command["interactionId"]=request;
            Operation operation{request,true,false,L"적용 요청 중"};
            operation.interactive=true;operation.picking=pickFile;operation.sequence=sequence;
            if (!pickFile) operation.value=command.at("value");
            operations_[key]=std::move(operation);
            updateRows();updateEnabled();
            try {submit_(std::move(command));}
            catch (...) {operations_[key].pending=false;operations_[key].failed=true;operations_[key].text=L"옵션을 적용하지 못했습니다. 다시 시도하세요.";updateRows();return false;}
            return true;
        }
        operations_[key]={request,true,false,L"적용 요청 중"};
        activeRequest_=request;
        busy_=true;
        updateRows();updateEnabled();
        try { submit_(std::move(command)); }
        catch (...) { activeRequest_.clear();busy_=false;operations_[key]={request,false,true,L"옵션을 적용하지 못했습니다. 다시 시도하세요."}; updateRows();updateEnabled();return false; }
        return true;
    }
    void flushDeferred() {
        if (interactive_) return;
        if (!enabled_ || busy_ || !activeRequest_.empty() || !submit_) return;
        while (!deferred_.empty()) {
            auto next=deferred_.begin();
            const auto key=next->first;
            auto value=std::move(next->second);
            deferred_.erase(next);
            const auto script=std::find_if(scripts_.begin(),scripts_.end(),[&](const Script& entry){return entry.id==key.first;});
            if (script==scripts_.end()) continue;
            const auto option=std::find_if(script->options.begin(),script->options.end(),[&](const Option& entry){return entry.id==key.second;});
            if (option==script->options.end() || !option->available) continue;
            if (option->definition.contains("value") && option->definition.at("value")==value) {
                operations_.erase(key);continue;
            }
            issueControl(*script,*option,std::move(value));return;
        }
        updateRows();updateEnabled();
    }
    FieldCommitResult commitInput(std::size_t index,const FieldTarget& target,const std::wstring& input) {
        if (index>=rows_.size()) return {E_ABORT,L"노출 항목이 변경되었습니다."};
        try {
            const auto kind=rows_[index].option.kind;
            Json value=utf8(input);
            if (kind=="number") {
                const auto number=parseEditableNumber(input);
                if (!number) return {E_INVALIDARG,L"숫자를 소수점 둘째 자리까지 입력하세요."};
                value=Json::parse(utf8(input),nullptr,false);
                if (!value.is_number()) value=*number;
            }
            return submitControl(index,std::move(value),false,&target)?FieldCommitResult{}:
                FieldCommitResult{E_ABORT,L"진행 중인 작업이 끝난 뒤 다시 시도하세요."};
        } catch (...) { return {E_INVALIDARG,L"입력값을 확인하세요."}; }
    }
    void chooseColor(std::size_t index) {
        if (index>=rows_.size()) return;
        const auto id=rows_[index].option.id;const auto scene=sceneId_;const auto epoch=epoch_;
        const auto binding=bindingToken_;
        CHOOSECOLORW picker{sizeof(picker)};COLORREF custom[16]{};
        picker.hwndOwner=GetParent(pane_);picker.lpCustColors=custom;picker.Flags=CC_FULLOPEN|CC_RGBINIT;
        const auto text=rows_[index].option.definition.at("value").get<std::string>();
        if (text.size()==7) try {
            const auto color=std::stoul(text.substr(1),nullptr,16);
            picker.rgbResult=RGB((color>>16)&255,(color>>8)&255,color&255);
        } catch (...) {}
        if (!ChooseColorW(&picker) || scene!=sceneId_ || epoch!=epoch_ || binding!=bindingToken_ ||
            index>=rows_.size() || rows_[index].option.id!=id) return;
        char color[8]{};std::snprintf(color,sizeof(color),"#%02X%02X%02X",GetRValue(picker.rgbResult),GetGValue(picker.rgbResult),GetBValue(picker.rgbResult));
        submitControl(index,std::string(color));
    }
    void updateWorkspaceLabel() const {
        const auto kind=workspace_.value("kind",std::string{});
        const auto dirty=workspace_.value("dirty",false)?L" · 변경됨":L" · 저장된 상태";
        const auto current=kind=="asset"?L"현재 열린 에셋: "+wide(workspace_.value("name",std::string{}))+L"  "+
            wide(workspace_.value("baseDevRevision",std::string{}))+dirty:
            L"현재 열린 대상: "+(kind=="preset"?std::wstring(L"프리셋"):std::wstring(L"미저장 프리셋"));
        SetWindowTextW(current_,current.c_str());
    }
    void updateEnabled() const {
        EnableWindow(list_,enabled_ && !catalogLabels_.empty());
        EnableWindow(open_,enabled_ && !busy_ && !mutationPending() && !selectedAssetId_.empty());
        EnableWindow(save_,enabled_ && !busy_ && !mutationPending() && workspace_.value("kind",std::string{})=="asset" && workspace_.value("dirty",false));
        EnableWindow(scriptsList_,!scripts_.empty());
        EnableWindow(openScript_,selectedScript()!=nullptr);
        EnableWindow(optionTab_,componentSection_);
        EnableWindow(componentTab_,!componentSection_);
        const bool componentEdit=enabled_ && !busy_ && !mutationPending() && workspace_.value("kind",std::string{})=="asset";
        EnableWindow(componentType_,componentEdit);
        EnableWindow(componentField_,componentEdit && !componentFieldChoices_.empty());
        EnableWindow(componentAdd_,componentEdit && SendMessageW(componentType_,CB_GETCURSEL,0,0)>=0 &&
            SendMessageW(componentField_,CB_GETCURSEL,0,0)>=0);
        EnableWindow(componentList_,workspace_.value("kind",std::string{})=="asset" && !componentControls_.empty());
        EnableWindow(componentRemove_,componentEdit && SendMessageW(componentList_,LB_GETCURSEL,0,0)>=0);
#if !HUD_DISTRIBUTION_BUILD
#endif
        for (const auto& row:rows_) for (const auto window:{row.input,row.button,row.secondary})
            if (window) EnableWindow(window,enabled_ && row.option.available &&
                !(window==row.button && busy_ &&
                  (row.option.kind=="imageFile" || row.option.kind=="launchTargetFile" || row.option.kind=="launchTarget")));
    }
    HWND paneChild(const wchar_t* kind,const wchar_t* label,DWORD style,int id) const {
        const auto window=CreateWindowExW(0,kind,label,WS_CHILD|WS_VISIBLE|style,0,0,1,1,pane_,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(pane_,GWLP_HINSTANCE)),nullptr);
        if (!window) throw std::bad_alloc{};
        if (!SetWindowSubclass(window,paneChildProcedure,paneChildSubclass,reinterpret_cast<DWORD_PTR>(this))) {
            DestroyWindow(window); throw std::bad_alloc{};
        }
        SendMessageW(window,WM_SETFONT,SendMessageW(pane_,WM_GETFONT,0,0),FALSE);
        return window;
    }
    void clearRows() {
        fields_.clear();
        for (const auto& row:rows_) for (const auto window:{row.label,row.input,row.button,row.secondary,row.status}) if (window) DestroyWindow(window);
        rows_.clear();
    }
    void showComponentControls(bool shown) const {
        for (const auto window:{componentHint_,componentType_,componentField_,componentAdd_,componentList_,componentRemove_,componentStatus_})
            if (window) ShowWindow(window,shown?SW_SHOWNA:SW_HIDE);
    }
    void showSelectedSection(const wchar_t* emptyText) {
        if (componentSection_) showComponents();
        else showOptions(emptyText);
    }
    void showComponents() {
        if (renderedScriptId_!=selectedScriptId_) {clearRows();renderedScriptId_.clear();}
        for (const auto& row:rows_) for (const auto window:{row.label,row.input,row.button,row.secondary,row.status})
            if (window) ShowWindow(window,SW_HIDE);
        ShowWindow(empty_,SW_HIDE);
        showComponentControls(true);
        Labels rules;
        for (const auto& declaration:componentControls_) {
            const auto key=declaration.value("component",std::string{});
            const auto component=std::find_if(componentLabels_.begin(),componentLabels_.end(),[&](const auto& value){return value.first==key;});
            const auto label=component==componentLabels_.end()?wide(key):component->second;
            rules.emplace_back(declaration.dump(),label+L" · "+wide(declaration.value("label",std::string{}))+L" ("+
                wide(declaration.value("field",std::string{}))+L")");
        }
        updateList(componentList_,rules,componentRuleLabels_,selectedComponentRule_,false);
        const auto text=workspace_.value("kind",std::string{})!="asset"?L"에셋을 편집용으로 여세요.":
            !componentStatusText_.empty()?componentStatusText_.c_str():
            componentFieldChoices_.empty()?L"이 컴포넌트에는 공개 가능한 필드가 없습니다.":
            componentControls_.empty()?L"등록된 컴포넌트 옵션이 없습니다.":L"선택한 컴포넌트의 객체 편집 창에만 표시됩니다.";
        SetWindowTextW(componentStatus_,text);
        layoutRows();updateEnabled();
    }
    void showOptions(const wchar_t* emptyText) {
        using OptionClock=std::chrono::steady_clock;
        const auto started=OptionClock::now();
        const auto script=selectedScript();
        showComponentControls(false);
        const bool same=script && renderedScriptId_==script->id && rows_.size()==script->options.size() &&
            std::equal(rows_.begin(),rows_.end(),script->options.begin(),[](const Row& row,const Option& option) {
                return row.option.id==option.id && row.option.kind==option.kind &&
                    row.option.definition.value("options",Json::array())==option.definition.value("options",Json::array());
            });
        if (!same) {
            clearRows(); scroll_=0; renderedScriptId_=script?script->id:std::string{};
            if (script) for (const auto& option:script->options) {
                Row row; row.option=option;
                try {
                const auto index=rows_.size();const auto id=optionId+static_cast<int>(index)*optionStride;
                row.label=paneChild(L"STATIC",L"",SS_LEFT|SS_NOPREFIX|SS_ENDELLIPSIS,0);
                if (option.kind=="boolean") row.input=paneChild(L"BUTTON",L"사용",WS_TABSTOP|BS_CHECKBOX|BS_NOTIFY,id);
                else if (option.kind=="select") {
                    row.input=paneChild(L"COMBOBOX",L"",WS_TABSTOP|WS_VSCROLL|CBS_DROPDOWNLIST,id);
                    for (const auto& choice:option.definition.at("options")) SendMessageW(row.input,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(wide(choice.at("label").get<std::string>()).c_str()));
                } else {
                    const bool file=option.kind=="imageFile" || option.kind=="launchTargetFile" || option.kind=="launchTarget";
                    row.input=paneChild(L"EDIT",L"",WS_TABSTOP|WS_BORDER|ES_AUTOHSCROLL|(file?ES_READONLY:0),id);
                    row.button=paneChild(L"BUTTON",file?L"파일 선택":L"저장",WS_TABSTOP|BS_PUSHBUTTON,id+1);
                    if (option.kind=="color") row.secondary=paneChild(L"BUTTON",L"색상",WS_TABSTOP|BS_PUSHBUTTON,id+2);
                    if (!file) fields_.bind(row.input,[this,index](const FieldTarget& target,const std::wstring& input){return commitInput(index,target,input);},
                        [this,index](HWND,const std::wstring& error) { if (index<rows_.size() && !error.empty()) SetWindowTextW(rows_[index].status,error.c_str()); });
                    if (option.kind=="number") setDecimalInput(row.input,true,option.inputStep());
                }
                row.status=paneChild(L"STATIC",L"",SS_LEFT|SS_NOPREFIX,0);
                rows_.push_back(std::move(row));
                } catch (...) {
                    fields_.clear();
                    for (const auto window:{row.label,row.input,row.button,row.secondary,row.status}) if (window) DestroyWindow(window);
                    throw;
                }
            }
        } else for (std::size_t index=0;index<rows_.size();++index) {
            auto& row=rows_[index];
            const auto& option=script->options[index];
            if (option.kind=="number" && option.inputStep()!=row.option.inputStep())
                setDecimalInput(row.input,true,option.inputStep());
            row.option=option;
        }
        const auto rowsReady=OptionClock::now();
        for (const auto& row:rows_) for (const auto window:{row.label,row.input,row.button,row.secondary,row.status})
            if (window) ShowWindow(window,SW_SHOWNA);
        SetWindowTextW(empty_,emptyText); ShowWindow(empty_,rows_.empty()?SW_SHOWNA:SW_HIDE);
        const auto visibleDone=OptionClock::now();
        updateRows();
        const auto valuesDone=OptionClock::now();
        layoutRows();
        const auto layoutDone=OptionClock::now();
        updateEnabled();
        const auto done=OptionClock::now();
        const auto micros=[](OptionClock::time_point first,OptionClock::time_point last) {
            return std::chrono::duration_cast<std::chrono::microseconds>(last-first).count();
        };
        if (micros(started,done)>=10000) try {
            logEvent(LogLevel::Info,"studio","asset_options_slow",
                {{"totalUs",micros(started,done)},{"rowCount",rows_.size()},{"reusedRows",same},
                    {"rowsUs",micros(started,rowsReady)},{"visibilityUs",micros(rowsReady,visibleDone)},
                    {"valuesUs",micros(visibleDone,valuesDone)},{"layoutUs",micros(valuesDone,layoutDone)},
                    {"enabledUs",micros(layoutDone,done)}});
        } catch (...) {}
    }
    void updateRows() {
        using RowClock=std::chrono::steady_clock;
        const auto started=RowClock::now();
        std::int64_t labelUs=0,inputUs=0,statusUs=0,valueTextUs=0,fieldRefreshUs=0;
        for (std::size_t index=0;index<rows_.size();++index) {
            auto stage=RowClock::now();
            auto& row=rows_[index];const auto& definition=row.option.definition;
            auto label=row.option.label;
            if (!definition.value("group",std::string{}).empty()) label=wide(definition.at("group").get<std::string>())+L" · "+label;
            if (definition.contains("min") || definition.contains("max")) label+=L" ("+
                (definition.contains("min")?valueText(definition.at("min")):L"…")+L" ~ "+(definition.contains("max")?valueText(definition.at("max")):L"…")+L")";
            if (row.shownLabel!=label && SetWindowTextW(row.label,label.c_str())) row.shownLabel=std::move(label);
            labelUs+=std::chrono::duration_cast<std::chrono::microseconds>(RowClock::now()-stage).count();
            stage=RowClock::now();
            auto text=row.option.available?std::wstring{}:wide(definition.value("reason",std::string("현재 장면에서 사용할 수 없습니다.")));
            bool pending=false;
            const OptionKey key{selectedScriptId_,row.option.id};
            if (const auto found=operations_.find(key);found!=operations_.end()) {text=found->second.text;pending=found->second.pending;}
            if (deferred_.contains(key)) {text=L"저장 대기";pending=true;}
            if (!pending && definition.contains("value")) {
                if (row.option.kind=="boolean") {
                    const auto checked=definition.at("value").get<bool>();
                    if (row.shownChecked!=checked) {
                        SendMessageW(row.input,BM_SETCHECK,checked?BST_CHECKED:BST_UNCHECKED,0);
                        row.shownChecked=checked;
                    }
                }
                else if (row.option.kind=="select") {
                    int selected=-1;const auto& options=definition.at("options");
                    for (std::size_t i=0;i<options.size();++i) if (options[i].at("value")==definition.at("value")) selected=static_cast<int>(i);
                    if (row.shownSelection!=selected) {
                        SendMessageW(row.input,CB_SETCURSEL,selected,0);
                        row.shownSelection=selected;
                    }
                } else {
                    const auto valueStarted=RowClock::now();
                    const auto value=valueText(definition.at("value"));
                    valueTextUs+=std::chrono::duration_cast<std::chrono::microseconds>(RowClock::now()-valueStarted).count();
                    if (fields_.contains(row.input)) {
                        const auto refreshStarted=RowClock::now();
                        fields_.refresh(row.input,FieldTarget{sceneId_,generation_,epoch_,index+1},value);
                        fieldRefreshUs+=std::chrono::duration_cast<std::chrono::microseconds>(RowClock::now()-refreshStarted).count();
                    } else if (row.shownValue!=value && SetWindowTextW(row.input,value.c_str())) row.shownValue=value;
                }
            }
            inputUs+=std::chrono::duration_cast<std::chrono::microseconds>(RowClock::now()-stage).count();
            stage=RowClock::now();
            if (row.shownStatus!=text && SetWindowTextW(row.status,text.c_str())) row.shownStatus=std::move(text);
            statusUs+=std::chrono::duration_cast<std::chrono::microseconds>(RowClock::now()-stage).count();
        }
        const auto totalUs=std::chrono::duration_cast<std::chrono::microseconds>(RowClock::now()-started).count();
        if (totalUs>=10000) try {
            logEvent(LogLevel::Info,"studio","asset_option_values_slow",
                {{"totalUs",totalUs},{"rowCount",rows_.size()},
                    {"labelUs",labelUs},{"inputUs",inputUs},{"statusUs",statusUs},
                    {"valueTextUs",valueTextUs},{"fieldRefreshUs",fieldRefreshUs}});
        } catch (...) {}
    }
    int scaled(int value) const { return MulDiv(value,static_cast<int>(GetDpiForWindow(pane_)),96); }
    void layoutRows() {
        if (!pane_ || layingOut_) return;
        layingOut_=true;
        RECT client{}; GetClientRect(pane_,&client);
        if (componentSection_) {
            const int height=static_cast<int>(client.bottom),content=scaled(268);
            maxScroll_=std::max(0,content-height);
            scroll_=std::clamp(scroll_,0,maxScroll_);
            SCROLLINFO info{sizeof(info),SIF_RANGE|SIF_PAGE|SIF_POS,0,std::max(0,content-1),static_cast<UINT>(height),scroll_,0};
            SetScrollInfo(pane_,SB_VERT,&info,TRUE);GetClientRect(pane_,&client);
            const int padding=scaled(8),width=static_cast<int>(client.right),top=padding-scroll_;
            MoveWindow(componentHint_,padding,top,std::max(1,width-padding*2),scaled(23),TRUE);
            MoveWindow(componentType_,padding,top+scaled(27),std::max(1,width-padding*2),scaled(200),TRUE);
            MoveWindow(componentField_,padding,top+scaled(61),std::max(1,width-padding*2),scaled(200),TRUE);
            MoveWindow(componentAdd_,padding,top+scaled(96),scaled(112),scaled(27),TRUE);
            MoveWindow(componentList_,padding,top+scaled(130),std::max(1,width-padding*2),scaled(75),TRUE);
            MoveWindow(componentRemove_,padding,top+scaled(212),scaled(122),scaled(27),TRUE);
            MoveWindow(componentStatus_,padding+scaled(130),top+scaled(209),
                std::max(1,width-padding*2-scaled(130)),scaled(38),TRUE);
            layingOut_=false;return;
        }
        const int span=scaled(rowHeight),padding=scaled(8),height=static_cast<int>(client.bottom);
        const int content=rows_.empty()?height:padding+span*static_cast<int>(rows_.size());
        maxScroll_=std::max(0,content-height);
        scroll_=std::clamp(scroll_,0,maxScroll_);
        SCROLLINFO info{sizeof(info),SIF_RANGE|SIF_PAGE|SIF_POS,0,std::max(0,content-1),static_cast<UINT>(height),scroll_,0};
        SetScrollInfo(pane_,SB_VERT,&info,TRUE); GetClientRect(pane_,&client);
        const int width=static_cast<int>(client.right);
        MoveWindow(empty_,padding,padding,std::max(1,width-padding*2),scaled(48),TRUE);
        for (std::size_t index=0;index<rows_.size();++index) {
            const int y=padding+static_cast<int>(index)*span-scroll_;
            const auto& row=rows_[index];
            const auto buttonWidth=row.button?scaled(78):0,secondaryWidth=row.secondary?scaled(56):0;
            MoveWindow(row.label,padding,y,std::max(1,width-padding*2),scaled(20),TRUE);
            MoveWindow(row.input,padding,y+scaled(21),std::max(1,width-padding*2-buttonWidth-secondaryWidth),
                row.option.kind=="select"?scaled(220):scaled(26),TRUE);
            if (row.button) MoveWindow(row.button,width-padding-buttonWidth,y+scaled(21),buttonWidth-scaled(4),scaled(26),TRUE);
            if (row.secondary) MoveWindow(row.secondary,width-padding-buttonWidth-secondaryWidth,y+scaled(21),secondaryWidth-scaled(4),scaled(26),TRUE);
            MoveWindow(row.status,padding,y+scaled(49),std::max(1,width-padding*2),scaled(32),TRUE);
        }
        layingOut_=false;
    }
    void scrollRowsTo(int next) {
        next=std::clamp(next,0,maxScroll_);
        if (next==scroll_) return;
        scroll_=next;
        layoutRows();
    }
    void ensureVisible(std::size_t index) {
        if (index>=rows_.size()) return;
        RECT client{}; GetClientRect(pane_,&client);
        const int top=scaled(8)+static_cast<int>(index)*scaled(rowHeight),bottom=top+scaled(rowHeight-4);
        if (top<scroll_) scrollRowsTo(top);
        else if (bottom>scroll_+client.bottom) scrollRowsTo(bottom-client.bottom);
    }
    static LRESULT CALLBACK paneChildProcedure(HWND window,UINT message,WPARAM wp,LPARAM lp,UINT_PTR,DWORD_PTR data) {
        auto* self=reinterpret_cast<AssetQuickPanel*>(data);
        if (message==WM_MOUSEWHEEL && self->pane_) {
            if ((GetWindowLongPtrW(window,GWL_STYLE)&0x3)==CBS_DROPDOWNLIST) {
                if (SendMessageW(window,CB_GETDROPPEDSTATE,0,0)) return DefSubclassProc(window,message,wp,lp);
            }
            return SendMessageW(self->pane_,message,wp,lp);
        }
        if (message==WM_NCDESTROY) RemoveWindowSubclass(window,paneChildProcedure,paneChildSubclass);
        return DefSubclassProc(window,message,wp,lp);
    }
    static LRESULT CALLBACK paneProcedure(HWND window,UINT message,WPARAM wp,LPARAM lp,UINT_PTR,DWORD_PTR data) {
        auto* self=reinterpret_cast<AssetQuickPanel*>(data);
        if (message==WM_COMMAND) return SendMessageW(GetParent(window),message,wp,lp);
        if (message==WM_SIZE) self->layoutRows();
        else if (message==WM_SETFONT) {
            const auto result=DefSubclassProc(window,message,wp,lp);
            for (const auto& row:self->rows_) for (const auto child:{row.label,row.input,row.button,row.secondary,row.status}) if (child) SendMessageW(child,message,wp,lp);
            if (self->empty_) SendMessageW(self->empty_,message,wp,lp);
            for (const auto child:{self->componentHint_,self->componentType_,self->componentField_,self->componentAdd_,self->componentList_,self->componentRemove_,self->componentStatus_})
                if (child) SendMessageW(child,message,wp,lp);
            self->layoutRows(); return result;
        } else if (message==WM_VSCROLL) {
            SCROLLINFO info{sizeof(info),SIF_ALL};
            if (!GetScrollInfo(window,SB_VERT,&info)) return 0;
            int next=self->scroll_;
            switch (LOWORD(wp)) {
            case SB_LINEUP:next-=self->scaled(26);break;
            case SB_LINEDOWN:next+=self->scaled(26);break;
            case SB_PAGEUP:next-=static_cast<int>(info.nPage);break;
            case SB_PAGEDOWN:next+=static_cast<int>(info.nPage);break;
            case SB_TOP:next=0;break;
            case SB_BOTTOM:next=self->maxScroll_;break;
            case SB_THUMBTRACK:case SB_THUMBPOSITION:next=info.nTrackPos;break;
            default:return 0;
            }
            self->scrollRowsTo(next); return 0;
        } else if (message==WM_MOUSEWHEEL) {
            self->wheelRemainder_+=GET_WHEEL_DELTA_WPARAM(wp);
            const int steps=self->wheelRemainder_/WHEEL_DELTA; self->wheelRemainder_%=WHEEL_DELTA;
            if (steps) self->scrollRowsTo(self->scroll_-steps*self->scaled(78));
            return 0;
        } else if (message==WM_NCDESTROY) { RemoveWindowSubclass(window,paneProcedure,paneSubclass);self->pane_=nullptr; }
        return DefSubclassProc(window,message,wp,lp);
    }

    HWND title_{},list_{},open_{},save_{},current_{},script_{},scriptsList_{},openScript_{},optionTab_{},componentTab_{},pane_{},empty_{};
    HWND componentHint_{},componentType_{},componentField_{},componentAdd_{},componentList_{},componentRemove_{},componentStatus_{};
    Json workspace_=Json::object();
    Labels catalogLabels_,scriptLabels_,componentLabels_,componentRuleLabels_;
    std::vector<ComponentFieldChoice> componentFieldCatalog_,componentFieldChoices_;
    Json componentControls_=Json::array();
    std::vector<Script> scripts_;
    std::vector<Row> rows_;
    std::map<std::pair<std::string,std::string>,Operation> operations_;
    std::map<OptionKey,Json> deferred_;
    std::string activeRequest_;
    bool cancelRequested_{};
    bool interactive_{},interactiveFilePicker_{};
    std::string bindingToken_;
    const std::string clientId_="studio-options-"+std::to_string(GetCurrentProcessId())+"-"+std::to_string(++nextRequest_);
    std::uint64_t inputSequence_{},acceptedGeneration_{},durableGeneration_{};
    NativeFieldEditor fields_;
    Submit submit_;
    inline static std::atomic<std::uint64_t> nextRequest_{};
    std::string selectedAssetId_,displayedAssetId_,sceneId_,selectedScriptId_,renderedScriptId_;
    std::string selectedComponentRule_,componentRequest_;
    std::wstring componentStatusText_;
    std::uint64_t generation_{UINT64_MAX},epoch_{};
    int scroll_{},maxScroll_{},wheelRemainder_{};
    bool enabled_{},busy_{},layingOut_{},componentSection_{},componentPending_{};
};

} // namespace hud
