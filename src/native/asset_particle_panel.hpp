#pragma once
#include <windows.h>
#include <commdlg.h>
#include "core/object_graph.hpp"
#include "particle_emitter_component.hpp"
#include "particle_clip_tuning.hpp"
#include "asset_particle.hpp"
#include "editor_window_utils.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cerrno>
#include <cwchar>
#include <cwctype>
#include <functional>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace hud {
class StudioParticlePanel {
public:
    struct Target {
        ObjectId id{};
        std::wstring label;
        bool operator==(const Target&) const=default;
    };
    enum class Action { Select,Apply,ToggleEnabled,Play,Stop,ResetTuning,SelectPreset,NewPreset,SavePreset,DeletePreset };
    struct Request {
        Action action{};
        ObjectId target{};
        ParticleEmitterComponent config;
        bool enabled{};
        std::string preset;
        std::wstring name;
        std::string bindingParticleId;
        bool playOnClick{};
    };
    static constexpr int targetId=12000,imageId=12001,browseId=12002,enabledId=12003;
    static constexpr int applyId=12004,playId=12005,stopId=12006,resetId=12007;
    static constexpr int emitterBaseId=12020,tuningBaseId=12040;
    static constexpr int presetId=12080,nameId=12081,newId=12082,saveId=12083,deleteId=12084,layerId=12085,orderId=12086;
    static constexpr int bindingId=12087,clickId=12088;
    std::vector<HWND> controls;
    void setHandler(std::function<void(const Request&)> handler) { handler_=std::move(handler); }
    template<class Create> void create(Create child) {
        const auto make=[&](const wchar_t* type,const wchar_t* label,DWORD style,int id=0) {
            const auto window=child(type,label,style,id);controls.push_back(window);return window;
        };
        presetLabel_=make(L"STATIC",L"에셋 파티클",SS_LEFT);
        presetsBox_=make(L"COMBOBOX",L"",WS_TABSTOP|CBS_DROPDOWNLIST|WS_VSCROLL,presetId);
        name_=make(L"EDIT",L"",WS_TABSTOP|ES_AUTOHSCROLL,nameId);
        SendMessageW(name_,EM_SETLIMITTEXT,120,0);
        new_=make(L"BUTTON",L"새로 / 복제",WS_TABSTOP|BS_PUSHBUTTON,newId);
        save_=make(L"BUTTON",L"파티클 저장",WS_TABSTOP|BS_PUSHBUTTON,saveId);
        delete_=make(L"BUTTON",L"삭제",WS_TABSTOP|BS_PUSHBUTTON,deleteId);
        layerLabel_=make(L"STATIC",L"Sorting Layer",SS_LEFT);
        layer_=make(L"COMBOBOX",L"",WS_TABSTOP|CBS_DROPDOWNLIST|WS_VSCROLL,layerId);
        for (const auto value:sortingLayers) SendMessageW(layer_,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(sortingLayerName(value)));
        orderLabel_=make(L"STATIC",L"Order In Layer",SS_LEFT);
        order_=make(L"EDIT",L"",WS_TABSTOP|ES_AUTOHSCROLL,orderId);
        SendMessageW(order_,EM_SETLIMITTEXT,21,0);
        targetLabel_=make(L"STATIC",L"적용 객체",SS_LEFT);
        targetsBox_=make(L"COMBOBOX",L"",WS_TABSTOP|CBS_DROPDOWNLIST|WS_VSCROLL,targetId);
        enabled_=make(L"BUTTON",L"활성화",WS_TABSTOP|BS_AUTOCHECKBOX,enabledId);
        bindingLabel_=make(L"STATIC",L"재생 컴포넌트 대상",SS_LEFT);
        binding_=make(L"COMBOBOX",L"",WS_TABSTOP|CBS_DROPDOWNLIST|WS_VSCROLL,bindingId);
        click_=make(L"BUTTON",L"클릭 → 재생",WS_TABSTOP|BS_AUTOCHECKBOX,clickId);
        imageLabel_=make(L"STATIC",L"입자 이미지",SS_LEFT);
        image_=make(L"EDIT",L"",WS_TABSTOP|ES_AUTOHSCROLL,imageId);
        SendMessageW(image_,EM_SETLIMITTEXT,32767,0);
        browse_=make(L"BUTTON",L"찾아보기…",WS_TABSTOP|BS_PUSHBUTTON,browseId);
        emitterTitle_=make(L"STATIC",L"에셋 파티클 정의 · 여러 객체에서 공유",SS_LEFT);
        constexpr std::array<const wchar_t*,6> names{
            L"입자 수 (권장 1~64)",L"방출 시간 (ms·권장)",L"최소 수명 (ms·권장)",L"최대 수명 (ms·권장)",L"최소 크기 (DIP·권장)",L"최대 크기 (DIP·권장)"};
        for (std::size_t index=0;index<emitter_.size();++index) {
            emitterLabels_[index]=make(L"STATIC",names[index],SS_LEFT);
            emitter_[index]=make(L"EDIT",L"",WS_TABSTOP|ES_AUTOHSCROLL,emitterBaseId+static_cast<int>(index));
            SendMessageW(emitter_[index],EM_SETLIMITTEXT,40,0);
            if (index>=4) setDecimalInput(emitter_[index]);
        }
        tuningTitle_=make(L"STATIC",L"파티클별 모션 설정 · 현재 상승 효과",SS_LEFT);
        for (std::size_t index=0;index<particleTuneFields.size();++index) {
            const auto label=std::wstring(particleTuneFields[index].label)+L" (권장)";
            tuningLabels_[index]=make(L"STATIC",label.c_str(),SS_LEFT);
            tuning_[index]=make(L"EDIT",L"",WS_TABSTOP|ES_AUTOHSCROLL,tuningBaseId+static_cast<int>(index));
            SendMessageW(tuning_[index],EM_SETLIMITTEXT,40,0);
            if (!particleTuneFields[index].integer) setDecimalInput(tuning_[index]);
        }
        apply_=make(L"BUTTON",L"재생 컴포넌트 저장",WS_TABSTOP|BS_PUSHBUTTON,applyId);
        play_=make(L"BUTTON",L"재생",WS_TABSTOP|BS_PUSHBUTTON,playId);
        stop_=make(L"BUTTON",L"중지",WS_TABSTOP|BS_PUSHBUTTON,stopId);
        reset_=make(L"BUTTON",L"튜닝 기본값",WS_TABSTOP|BS_PUSHBUTTON,resetId);
        hint_=make(L"STATIC",L"정의 수정 → 파티클 저장 · 객체에는 재생할 대상만 지정\r\n정의 수정은 다음 재생부터 반영 · 누락된 대상은 내부 로그에만 기록",SS_LEFT|SS_NOPREFIX);
        status_=make(L"STATIC",L"",SS_LEFT|SS_NOPREFIX);
    }
    template<class Move> void layout(Move move) {
        move(presetLabel_,16,63,56,22);move(presetsBox_,80,58,306,240);move(name_,398,58,306,26);
        move(new_,80,90,132,26);move(save_,224,90,132,26);move(delete_,368,90,104,26);
        const auto original=move;
        const auto shifted=[&](HWND window,int x,int y,int width,int height) { original(window,x,y+64,width,height); };
        layoutFields(shifted);
    }
    template<class Move> void layoutFields(Move move) {
        move(targetLabel_,16,63,56,22);move(targetsBox_,80,58,472,240);move(enabled_,568,58,136,26);
        move(bindingLabel_,16,96,172,22);move(binding_,204,92,348,220);move(click_,568,92,136,26);
        const auto original=move;
        const auto shifted=[&](HWND window,int x,int y,int width,int height) { original(window,x,y+36,width,height); };
        layoutDefinition(shifted);
    }
    template<class Move> void layoutDefinition(Move move) {
        move(imageLabel_,16,97,64,22);move(image_,80,92,510,26);move(browse_,600,92,104,26);
        move(emitterTitle_,16,124,688,22);
        for (std::size_t index=0;index<emitter_.size();++index) {
            const auto x=index%2?368:16,y=148+static_cast<int>(index/2)*26;
            move(emitterLabels_[index],x,y+4,180,22);move(emitter_[index],x+188,y,148,24);
        }
        move(layerLabel_,16,234,180,22);move(layer_,204,230,148,200);
        move(orderLabel_,368,234,180,22);move(order_,556,230,148,24);
        move(tuningTitle_,16,258,688,22);
        for (std::size_t index=0;index<tuning_.size();++index) {
            const auto x=index%2?368:16,y=282+static_cast<int>(index/2)*24;
            move(tuningLabels_[index],x,y+4,180,22);move(tuning_[index],x+188,y,148,24);
        }
        const auto buttons=282+static_cast<int>((tuning_.size()+1)/2)*24+4;
        move(apply_,16,buttons,136,28);move(play_,164,buttons,124,28);
        move(stop_,300,buttons,124,28);move(reset_,436,buttons,148,28);
        move(hint_,16,buttons+36,688,38);move(status_,16,buttons+78,688,32);
    }
    int bottom() const { return 382+static_cast<int>((tuning_.size()+1)/2)*24+4+110; }
    void setVisible(bool visible) { for (auto window:controls) ShowWindow(window,visible?SW_SHOWNA:SW_HIDE); }
    ObjectId target() const noexcept { return target_; }
    void status(const std::wstring& message) { if (status_) SetWindowTextW(status_,message.c_str()); }
    void resetDraft() { dirty_=false;bindingDirty_=false;status(L""); }
    bool hasDraft() const noexcept { return dirty_; }
    void refreshPresets(std::span<const AssetParticleDefinition> entries,const std::string& selected,bool editable) {
        std::vector<std::pair<std::string,std::wstring>> next;
        for (const auto& entry:entries) next.emplace_back(entry.id,entry.name);
        if (next!=presets_ || SendMessageW(presetsBox_,CB_GETCOUNT,0,0)==0) {
            presets_=std::move(next);SendMessageW(presetsBox_,CB_RESETCONTENT,0,0);
            SendMessageW(presetsBox_,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"새 에셋 파티클"));
            for (const auto& entry:presets_) SendMessageW(presetsBox_,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(entry.second.c_str()));
        }
        const bool selectionChanged=preset_!=selected;
        preset_=selected;int selection=0;
        for (std::size_t i=0;i<presets_.size();++i) if (presets_[i].first==selected) selection=static_cast<int>(i)+1;
        SendMessageW(presetsBox_,CB_SETCURSEL,selection,0);
        if (selectionChanged && selection>0) { loading_=true;SetWindowTextW(name_,presets_[static_cast<std::size_t>(selection)-1].second.c_str());loading_=false; }
        for (auto window:{presetsBox_,name_,new_,save_}) EnableWindow(window,editable);
        EnableWindow(delete_,editable && !selected.empty());
    }
    void loadDraft(const ParticleEmitterComponent& value,const std::wstring& name) {
        loadFields(value);loading_=true;SetWindowTextW(name_,name.c_str());loading_=false;dirty_=true;
    }
    // Retain user drafts across unrelated scene/telemetry refreshes. Selecting
    // another target deliberately starts a fresh draft for that object.
    void refresh(std::span<const Target> targets,ObjectId target,const std::optional<ParticleEmitterComponent>& config,
        bool componentEnabled,bool editable,bool playbackAllowed,const std::optional<ParticlePlaybackComponent>& playback,bool playOnClick) {
        if (!targetsBox_) return;
        const bool replaced=target_!=target;
        if (replaced) { dirty_=false;status(L""); }
        target_=target;editable_=editable;
        const std::vector<Target> next(targets.begin(),targets.end());
        if (next!=targets_) {
            targets_=next;
            SendMessageW(targetsBox_,CB_RESETCONTENT,0,0);
            for (const auto& entry:targets_) SendMessageW(targetsBox_,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(entry.label.c_str()));
        }
        int selection=-1;
        for (std::size_t index=0;index<targets_.size();++index) if (targets_[index].id==target_) selection=static_cast<int>(index);
        SendMessageW(targetsBox_,CB_SETCURSEL,selection,0);
        SendMessageW(enabled_,BM_SETCHECK,componentEnabled?BST_CHECKED:BST_UNCHECKED,0);
        EnableWindow(targetsBox_,editable);
        EnableWindow(enabled_,editable && target_ && playback.has_value());
        EnableWindow(binding_,editable && target_);EnableWindow(click_,editable && target_);
        if (!bindingDirty_) {
            bindingIds_.clear();SendMessageW(binding_,CB_RESETCONTENT,0,0);
            bindingIds_.push_back({});SendMessageW(binding_,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"없음"));
            int selected=0;
            for (const auto& entry:presets_) {
                bindingIds_.push_back(entry.first);SendMessageW(binding_,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(entry.second.c_str()));
                if (playback && entry.first==playback->particleId) selected=static_cast<int>(bindingIds_.size())-1;
            }
            if (playback && !playback->particleId.empty() && !selected) {
                bindingIds_.push_back(playback->particleId);selected=static_cast<int>(bindingIds_.size())-1;
                const auto missing=L"대상 없음 · "+std::wstring(playback->particleId.begin(),playback->particleId.end());
                SendMessageW(binding_,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(missing.c_str()));
            }
            SendMessageW(binding_,CB_SETCURSEL,selected,0);
            SendMessageW(click_,BM_SETCHECK,playOnClick?BST_CHECKED:BST_UNCHECKED,0);
        }
        for (auto window:{image_,browse_,apply_}) EnableWindow(window,editable && target_);
        EnableWindow(play_,editable && target_ && playbackAllowed);
        for (auto window:emitter_) EnableWindow(window,editable);
        for (auto window:{image_,browse_,layer_,order_}) EnableWindow(window,editable);
        for (auto window:tuning_) EnableWindow(window,editable);
        EnableWindow(stop_,editable);EnableWindow(reset_,editable);
        if (!dirty_) {
            loadFields(config.value_or(ParticleEmitterComponent{}));
            if (preset_.empty()) { loading_=true;SetWindowTextW(name_,L"새 파티클");loading_=false; }
        }
    }
    bool command(int id,int notification) {
        const bool emitterField=id>=emitterBaseId && id<emitterBaseId+static_cast<int>(emitter_.size());
        const bool tuningField=id>=tuningBaseId && id<tuningBaseId+static_cast<int>(tuning_.size());
        if ((emitterField || tuningField) && notification==EN_SETFOCUS) {
            if (tuningField) {
                const auto& field=particleTuneFields[static_cast<std::size_t>(id-tuningBaseId)];
                recommend(field.label,field.minimum,field.maximum,field.integer);
            } else {
                constexpr std::array<const wchar_t*,6> names{L"입자 수",L"방출 시간",L"최소 수명",L"최대 수명",L"최소 크기",L"최대 크기"};
                constexpr std::array<double,6> minima{1,0,1,1,0,0},maxima{64,3000,3000,3000,256,256};
                const auto index=static_cast<std::size_t>(id-emitterBaseId);
                recommend(names[index],minima[index],maxima[index],index<4);
            }
            return true;
        }
        if ((id==imageId || id==nameId || id==orderId || emitterField || tuningField) && notification==EN_CHANGE) {
            if (!loading_) dirty_=true;
            return true;
        }
        if (id==layerId && notification==CBN_SELCHANGE) { if (!loading_) dirty_=true;return true; }
        if ((id==bindingId && notification==CBN_SELCHANGE) || (id==clickId && notification==BN_CLICKED)) { bindingDirty_=true;return true; }
        if (id==presetId && notification==CBN_SELCHANGE) {
            const auto index=SendMessageW(presetsBox_,CB_GETCURSEL,0,0);
            if (index>=0 && static_cast<std::size_t>(index)<=presets_.size() && handler_) {
                Request request;request.action=Action::SelectPreset;
                if (index>0) request.preset=presets_[static_cast<std::size_t>(index)-1].first;
                handler_(request);
            }
            return true;
        }
        if (id==targetId && notification==CBN_SELCHANGE) {
            const auto index=SendMessageW(targetsBox_,CB_GETCURSEL,0,0);
            if (index>=0 && static_cast<std::size_t>(index)<targets_.size() && handler_) {
                dirty_=false;status(L"");target_=targets_[static_cast<std::size_t>(index)].id;
                Request request;request.action=Action::Select;request.target=target_;handler_(request);
            }
            return true;
        }
        if (notification!=BN_CLICKED ||
            (id!=browseId && id!=enabledId && (id<applyId || id>resetId) && (id<newId || id>deleteId))) return false;
        if (!editable_) return true;
        if (id==browseId) {
            std::wstring file(32768,L'\0');
            OPENFILENAMEW dialog{sizeof(dialog)};dialog.hwndOwner=GetParent(image_);
            dialog.lpstrFilter=L"파티클 이미지 (*.png;*.whasset)\0*.png;*.whasset\0모든 파일\0*.*\0\0";
            dialog.lpstrFile=file.data();dialog.nMaxFile=static_cast<DWORD>(file.size());
            dialog.Flags=OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR;
            if (GetOpenFileNameW(&dialog)) { SetWindowTextW(image_,file.c_str());dirty_=true; }
            return true;
        }
        Request request;request.target=target_;request.preset=preset_;request.name=text(name_);
        if (id==stopId) request.action=Action::Stop;
        else if (id==applyId) {
            const auto selection=SendMessageW(binding_,CB_GETCURSEL,0,0);
            if (selection<0 || static_cast<std::size_t>(selection)>=bindingIds_.size()) return true;
            request.action=Action::Apply;request.bindingParticleId=bindingIds_[static_cast<std::size_t>(selection)];
            request.playOnClick=SendMessageW(click_,BM_GETCHECK,0,0)==BST_CHECKED;
        }
        else if (id==resetId) {
            request.action=Action::ResetTuning;loading_=true;
            loadTuning(request.config.tuning);
            loading_=false;dirty_=true;
        }
        else if (id==deleteId) request.action=Action::DeletePreset;
        else if (id==enabledId) {
            request.action=Action::ToggleEnabled;
            request.enabled=SendMessageW(enabled_,BM_GETCHECK,0,0)==BST_CHECKED;
        } else {
            if (!read(request)) return true;
            request.action=id==applyId?Action::Apply:id==playId?Action::Play:id==saveId?Action::SavePreset:Action::NewPreset;
        }
        if (handler_) handler_(request);
        return true;
    }
private:
    void loadFields(const ParticleEmitterComponent& value) {
        loading_=true;SetWindowTextW(image_,value.imagePath.c_str());
        emitterValues_={double(value.count),double(value.emissionMs),double(value.lifeMinMs),double(value.lifeMaxMs),value.sizeMinDip,value.sizeMaxDip};
        for (std::size_t index=0;index<emitterValues_.size();++index) setNumber(emitter_[index],emitterValues_[index]);
        loadTuning(value.tuning);
        for (std::size_t index=0;index<sortingLayers.size();++index) if (sortingLayers[index]==value.sortingLayer) SendMessageW(layer_,CB_SETCURSEL,index,0);
        SetWindowTextW(order_,std::to_wstring(value.orderInLayer).c_str());loading_=false;
    }
    void loadTuning(const ParticleClipTuning& value) {
        tuningValues_=value.values;
        for (std::size_t index=0;index<tuning_.size();++index) setNumber(tuning_[index],tuningValues_[index]);
    }
    static void setNumber(HWND window,double value) { const auto text=editableNumber(value);SetWindowTextW(window,text.c_str()); }
    static std::wstring text(HWND window) {
        const auto length=GetWindowTextLengthW(window);
        std::wstring value(static_cast<std::size_t>(length)+1,L'\0');
        const auto copied=GetWindowTextW(window,value.data(),length+1);
        value.resize(static_cast<std::size_t>((std::max)(copied,0)));return value;
    }
    void recommend(const wchar_t* label,double minimum,double maximum,bool integer) {
        status(std::wstring(label)+L" · 권장 "+editableNumber(minimum)+L" ~ "+editableNumber(maximum)+
            (integer?L" (정수)":L"")+L" · 권장 범위 밖 값도 입력할 수 있습니다.");
    }
    bool number(HWND window,bool integer,double& value) {
        if (!readEditedNumber(text(window),value) || (integer && std::floor(value)!=value)) {
            SetFocus(window);SendMessageW(window,EM_SETSEL,0,-1);
            status(integer?L"표현 가능한 유한한 정수를 입력하세요.":L"표현 가능한 유한한 숫자를 입력하세요.");
            return false;
        }
        return true;
    }
    bool read(Request& request) {
        request.config.imagePath=text(image_);
        auto values=emitterValues_;
        for (std::size_t index=0;index<values.size();++index) {
            if (!number(emitter_[index],index<4,values[index])) return false;
            if (index<4 && (values[index]<0 || values[index]>double((std::numeric_limits<std::uint32_t>::max)()))) {
                SetFocus(emitter_[index]);SendMessageW(emitter_[index],EM_SETSEL,0,-1);
                status(L"원본 저장 형식은 0 ~ 4294967295의 정수입니다.");return false;
            }
        }
        request.config.count=static_cast<std::uint32_t>(values[0]);request.config.emissionMs=static_cast<std::uint32_t>(values[1]);
        request.config.lifeMinMs=static_cast<std::uint32_t>(values[2]);request.config.lifeMaxMs=static_cast<std::uint32_t>(values[3]);
        request.config.sizeMinDip=values[4];request.config.sizeMaxDip=values[5];
        request.config.tuning.values=tuningValues_;
        for (std::size_t index=0;index<particleTuneFields.size();++index) {
            const auto& field=particleTuneFields[index];
            if (!number(tuning_[index],field.integer,request.config.tuning.values[index])) return false;
        }
        const auto layer=SendMessageW(layer_,CB_GETCURSEL,0,0);
        if (layer<0 || static_cast<std::size_t>(layer)>=sortingLayers.size()) return false;
        request.config.sortingLayer=sortingLayers[static_cast<std::size_t>(layer)];
        const auto order=text(order_);wchar_t* end{};errno=0;
        const auto parsed=std::wcstoll(order.c_str(),&end,10);
        const bool hasNumber=end && end!=order.c_str();while (end && std::iswspace(*end)) ++end;
        if (!hasNumber || !end || *end || errno==ERANGE) { status(L"Order In Layer는 부호 있는 64비트 정수로 입력하세요.");return false; }
        request.config.orderInLayer=parsed;
        if (!request.config.valid()) { status(L"배속은 0보다 크게, 최소값은 최대값 이하로 입력하세요. 크기는 음수 없이 입력하세요.");return false; }
        return true;
    }
    std::function<void(const Request&)> handler_;
    std::vector<Target> targets_;
    std::vector<std::pair<std::string,std::wstring>> presets_;
    std::string preset_;
    ObjectId target_{};
    bool dirty_{},bindingDirty_{},loading_{},editable_{};
    HWND targetLabel_{},targetsBox_{},enabled_{},imageLabel_{},image_{},browse_{},emitterTitle_{},tuningTitle_{};
    HWND apply_{},play_{},stop_{},reset_{},hint_{},status_{};
    HWND presetLabel_{},presetsBox_{},name_{},new_{},save_{},delete_{},layerLabel_{},layer_{},orderLabel_{},order_{};
    HWND bindingLabel_{},binding_{},click_{};
    std::vector<std::string> bindingIds_;
    std::array<HWND,6> emitterLabels_{},emitter_{};
    std::array<HWND,particleTuneFields.size()> tuningLabels_{},tuning_{};
    std::array<double,6> emitterValues_{};
    std::array<double,particleTuneFields.size()> tuningValues_{};
};
}
