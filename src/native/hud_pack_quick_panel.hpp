#pragma once

#include "native/domains/editor/project_edit_api.hpp"
#include "third_party/nlohmann/json.hpp"
#include <windows.h>
#include <algorithm>
#include <cstdint>
#include <functional>
#include <new>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace hud {

// Catalog selection does not replace the active workspace. Instance rows use
// that workspace's coherent projection and issue transient scene selections.
class HudPackQuickPanel {
public:
    using Json=nlohmann::json;
    using Submit=std::function<void(Json)>;
    using SelectInstance=std::function<void(const std::string&,const FieldTarget&)>;
    static constexpr int listId=9310, openId=9311, instanceListId=9312, saveId=9314, blankSceneId=9315;
    std::vector<HWND> controls;

    template<class Create> void create(Create child) {
        const auto make=[&](const wchar_t* kind,const wchar_t* label,DWORD style,int id=0) {
            const auto window=child(kind,label,style,id); controls.push_back(window); return window;
        };
        title_=make(L"STATIC",L"프리셋",SS_LEFT);
        list_=make(L"LISTBOX",L"프리셋 목록",WS_TABSTOP|WS_BORDER|WS_VSCROLL|WS_HSCROLL|LBS_NOTIFY|LBS_NOINTEGRALHEIGHT,listId);
        open_=make(L"BUTTON",L"이 프리셋 열기",WS_TABSTOP|BS_PUSHBUTTON,openId);
        blankScene_=make(L"BUTTON",L"새 일반 장면",WS_TABSTOP|BS_PUSHBUTTON,blankSceneId);
        save_=make(L"BUTTON",L"현재 프리셋 저장",WS_TABSTOP|BS_PUSHBUTTON,saveId);
        current_=make(L"STATIC",L"현재 열린 대상: 불러오는 중",SS_LEFT|SS_NOPREFIX);
        instancesTitle_=make(L"STATIC",L"포함된 에셋 인스턴스",SS_LEFT|SS_NOPREFIX);
        instancesList_=make(L"LISTBOX",L"현재 프리셋의 에셋 인스턴스",WS_TABSTOP|WS_BORDER|WS_VSCROLL|WS_HSCROLL|
            LBS_NOTIFY|LBS_NOINTEGRALHEIGHT,instanceListId);
        hint_=make(L"STATIC",L"프리셋을 편집용으로 열면 포함된 에셋 인스턴스가 표시됩니다.",SS_LEFT|SS_NOPREFIX);
    }
    template<class Move> void layout(Move move) const {
        move(title_,16,58,688,22); move(list_,16,86,688,142);
        move(open_,16,236,220,30); move(blankScene_,250,236,220,30); move(save_,484,236,220,30);
        move(current_,16,274,688,42);
        move(instancesTitle_,16,322,688,22); move(instancesList_,16,350,688,160);
        move(hint_,16,518,688,32);
        updateListExtent(list_,presetLabels_);
        updateListExtent(instancesList_,instanceLabels_);
    }
    void setVisible(bool visible) const {
        for (const auto window:controls) ShowWindow(window,visible?SW_SHOWNA:SW_HIDE);
    }
    void refresh(const Json& library,bool enabled,const std::string& sceneId,
                 std::uint64_t generation,std::uint64_t epoch) {
        try {
            Labels next;
            if (library.is_object() && library.contains("presets") && library["presets"].is_array())
                for (const auto& preset:library["presets"])
                    if (preset.is_object() && !preset.value("id",std::string{}).empty() && !preset.value("deleted",false)) {
                        const auto id=preset.at("id").get<std::string>();
                        next.emplace_back(id,wide(preset.value("name",id))+L"  · "+wide(preset.value("devRevision",std::string{})));
                    }
            updateList(list_,next,presetLabels_,selectedPresetId_,true);
            const Json emptyWorkspace=Json::object();
            const auto& projected=library.contains("studioWorkspace")?library.at("studioWorkspace"):emptyWorkspace;
            if (!projected.is_object()) throw std::bad_alloc{};
            const auto kind=projected.value("kind",std::string{});
            const auto workspaceId=projected.value("id",std::string{});
            workspace_={{"kind",kind},{"id",workspaceId},{"dirty",projected.value("dirty",false)}};
            const bool changedScene=sceneId!=sceneId_ || epoch!=epoch_ || workspaceId!=workspaceId_;
            if (changedScene) { selectedInstanceId_.clear(); selectionMessage_.clear(); }
            sceneId_=sceneId; generation_=generation; epoch_=epoch; workspaceId_=workspaceId;
            const bool active=(kind=="preset" || kind=="unsaved-preset") &&
                projected.value("sceneId",std::string{})==sceneId;
            enabled_=enabled && library.value("writable",false);
            selectionEnabled_=enabled && active;
            saveEnabled_=enabled_ && active && workspace_.value("dirty",false);
            std::wstring current=L"현재 열린 대상: ";
            if (kind=="preset") current+=L"프리셋 · "+wide(projected.value("name",std::string{}))+L"  "+
                wide(projected.value("baseDevRevision",std::string{}));
            else if (kind=="unsaved-preset") current+=L"일반 장면 (미저장 프리셋)";
            else current+=L"에셋 · "+wide(projected.value("name",std::string{}));
            current+=workspace_.value("dirty",false)?L" · 변경됨":L" · 저장된 상태";
            SetWindowTextW(current_,current.c_str());

            std::vector<Instance> rows;
            Labels labels;
            std::set<std::string> ids;
            if (active) {
                const auto model=projected.value("instances",Json::array());
                if (!model.is_array()) throw std::bad_alloc{};
                for (const auto& item:model) {
                    Instance instance;
                    instance.id=item.at("instanceId").get<std::string>();
                    instance.available=item.value("available",true);
                    instance.error=wide(item.value("error",std::string{}));
                    if (instance.id.empty() || !ids.insert(instance.id).second) throw std::bad_alloc{};
                    const auto assetId=item.value("assetId",std::string{});
                    const auto name=wide(item.value("name",assetId));
                    const auto revision=wide(item.value("devRevision",std::string{}));
                    labels.emplace_back(instance.id,name+L"  · "+revision+L"  · "+wide(instance.id)+
                        (instance.available?L"":L" · 사용 불가"));
                    rows.push_back(std::move(instance));
                }
            }
            instances_=std::move(rows);
            updateList(instancesList_,labels,instanceLabels_,selectedInstanceId_,false,changedScene);
            const auto heading=L"포함된 에셋 인스턴스 · "+std::to_wstring(instances_.size())+L"개";
            SetWindowTextW(instancesTitle_,heading.c_str());
            if (!active) SetWindowTextW(hint_,L"프리셋을 편집용으로 열면 포함된 에셋 인스턴스가 표시됩니다.");
            else if (instances_.empty()) SetWindowTextW(hint_,L"현재 열린 프리셋에 에셋 인스턴스가 없습니다.");
            else if (!selectionMessage_.empty()) SetWindowTextW(hint_,selectionMessage_.c_str());
            else SetWindowTextW(hint_,L"목록에서 인스턴스를 선택하면 해당 인스턴스의 전체 객체를 선택합니다.");
            updateEnabled();
        } catch (...) {
            enabled_=false; selectionEnabled_=false; saveEnabled_=false;
            instances_.clear(); selectedInstanceId_.clear(); selectionMessage_.clear();
            workspace_=Json::object();
            instanceLabels_.clear(); SendMessageW(instancesList_,LB_RESETCONTENT,0,0);
            SetWindowTextW(hint_,L"현재 프리셋의 인스턴스 목록을 갱신하지 못했습니다.");
            updateEnabled();
        }
    }
    void setInstanceSelectionResult(const std::string& instanceId,const FieldTarget& submitted,
                                    const std::wstring& message,bool success) {
        if (submitted.sceneId!=sceneId_ || submitted.epoch!=epoch_ || selectedInstanceId_!=instanceId) return;
        selectionMessage_=message.empty()?(success?L"인스턴스의 전체 객체를 선택했습니다.":L"인스턴스를 선택하지 못했습니다."):message;
        SetWindowTextW(hint_,selectionMessage_.c_str());
    }
    bool command(int id,int notification,const Submit& submit,const SelectInstance& select) {
        if (id==listId) {
            if (notification==LBN_SELCHANGE) { selectedPresetId_=listSelection(list_,presetLabels_); updateEnabled(); }
            return true;
        }
        if (id==instanceListId) {
            if (notification!=LBN_SELCHANGE || !selectionEnabled_ || !select) return true;
            selectedInstanceId_=listSelection(instancesList_,instanceLabels_);
            const auto found=std::find_if(instances_.begin(),instances_.end(),[&](const auto& instance){return instance.id==selectedInstanceId_;});
            if (found==instances_.end()) return true;
            if (!found->available) {
                selectionMessage_=found->error.empty()?L"이 인스턴스를 현재 장면에서 선택할 수 없습니다.":found->error;
                SetWindowTextW(hint_,selectionMessage_.c_str()); return true;
            }
            const auto instanceId=found->id;
            const FieldTarget target{sceneId_,generation_,epoch_,0};
            selectionMessage_=L"인스턴스 전체 선택 요청"; SetWindowTextW(hint_,selectionMessage_.c_str());
            select(instanceId,target);
            return true;
        }
        if (id==saveId) {
            if (notification==BN_CLICKED && saveEnabled_ && submit)
                submit(Json{{"action","studio.saveCurrent"}});
            return true;
        }
        if (id==blankSceneId) {
            if (notification==BN_CLICKED && enabled_ && !sceneId_.empty() && submit)
                submit(Json{{"action","studio.openBlankScene"},{"sceneId",sceneId_},{"expectedGeneration",generation_}});
            return true;
        }
        if (id!=openId) return false;
        if (notification!=BN_CLICKED || !enabled_ || !submit || selectedPresetId_.empty()) return true;
        Json intent={{"action","preset.openForEditing"},{"id",selectedPresetId_}};
        if (workspace_.value("dirty",false) &&
            (workspace_.value("kind",std::string{})!="preset" || workspace_.value("id",std::string{})!=selectedPresetId_)) {
            const auto answer=MessageBoxW(GetParent(list_),
                L"현재 변경을 저장하고 다른 대상을 여시겠습니까?\n예: 저장 후 전환\n아니요: 변경 버리고 전환\n취소: 돌아가기",
                L"편집 대상 전환",MB_YESNOCANCEL|MB_ICONQUESTION);
            if (answer==IDCANCEL || answer==0) return true;
            intent["decision"]=answer==IDYES?"save":"discard";
        }
        submit(std::move(intent)); return true;
    }
private:
    struct Instance { std::string id; bool available{}; std::wstring error; };
    using Labels=std::vector<std::pair<std::string,std::wstring>>;
    static std::wstring wide(const std::string& input) {
        if (input.empty()) return {};
        const auto count=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,input.data(),static_cast<int>(input.size()),nullptr,0);
        if (count<=0) throw std::bad_alloc{};
        std::wstring result(count,L'\0');
        MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,input.data(),static_cast<int>(input.size()),result.data(),count);
        return result;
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
        const auto dc=GetDC(list);
        if (dc) {
            const auto font=reinterpret_cast<HFONT>(SendMessageW(list,WM_GETFONT,0,0));
            const auto old=font?SelectObject(dc,font):nullptr;
            LONG width=0;
            for (const auto& [_,label]:labels) { SIZE size{}; if (GetTextExtentPoint32W(dc,label.c_str(),static_cast<int>(label.size()),&size)) width=std::max(width,size.cx); }
            if (old) SelectObject(dc,old); ReleaseDC(list,dc);
            SendMessageW(list,LB_SETHORIZONTALEXTENT,static_cast<WPARAM>(width+16),0);
        }
    }
    void updateEnabled() const {
        EnableWindow(list_,enabled_ && !presetLabels_.empty());
        EnableWindow(open_,enabled_ && !selectedPresetId_.empty());
        EnableWindow(blankScene_,enabled_ && !sceneId_.empty());
        EnableWindow(save_,saveEnabled_);
#if !HUD_DISTRIBUTION_BUILD
#endif
        EnableWindow(instancesList_,selectionEnabled_ && !instances_.empty());
    }
    HWND title_{},list_{},open_{},blankScene_{},save_{},current_{},instancesTitle_{},instancesList_{},hint_{};
    Json workspace_=Json::object();
    Labels presetLabels_,instanceLabels_;
    std::vector<Instance> instances_;
    std::string selectedPresetId_,selectedInstanceId_,workspaceId_,sceneId_;
    std::wstring selectionMessage_;
    std::uint64_t generation_{UINT64_MAX},epoch_{};
    bool enabled_{},selectionEnabled_{},saveEnabled_{};
};

} // namespace hud
