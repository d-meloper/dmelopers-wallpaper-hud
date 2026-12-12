#include "../src/native/asset_quick_panel.hpp"
#include "../src/native/hud_pack_quick_panel.hpp"
#include <iostream>
#include <stdexcept>

namespace {
using namespace hud;
using Json=nlohmann::json;
int checks=0,failures=0;
void check(bool value,const char* name) { ++checks;if (!value) { ++failures;std::cerr<<"FAIL: "<<name<<'\n'; } }
HWND descendant(HWND root,int id) {
    struct Query { int id;HWND result{}; } query{id};
    EnumChildWindows(root,[](HWND window,LPARAM data)->BOOL {
        auto& value=*reinterpret_cast<Query*>(data);
        if (GetDlgCtrlID(window)==value.id) { value.result=window;return FALSE; }
        return TRUE;
    },reinterpret_cast<LPARAM>(&query));
    return query.result;
}
bool hasText(HWND root,const std::wstring& text) {
    struct Query { const std::wstring& text;bool found{}; } query{text};
    EnumChildWindows(root,[](HWND window,LPARAM data)->BOOL {
        auto& value=*reinterpret_cast<Query*>(data);
        const int length=GetWindowTextLengthW(window);
        std::wstring caption(static_cast<std::size_t>(length)+1,L'\0');
        GetWindowTextW(window,caption.data(),length+1);caption.resize(static_cast<std::size_t>(length));
        if (caption==value.text) { value.found=true;return FALSE; }
        return TRUE;
    },reinterpret_cast<LPARAM>(&query));
    return query.found;
}
struct Host {
    AssetQuickPanel asset;
    HudPackQuickPanel pack;
    HWND window{};
    AssetQuickPanel::Submit submit;
    HudPackQuickPanel::SelectInstance select;
    static LRESULT CALLBACK procedure(HWND window,UINT message,WPARAM wp,LPARAM lp) {
        auto* self=reinterpret_cast<Host*>(GetWindowLongPtrW(window,GWLP_USERDATA));
        if (message==WM_NCCREATE) {
            self=static_cast<Host*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
            SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));
        }
        if (self && message==WM_COMMAND) {
            if (self->asset.command(LOWORD(wp),HIWORD(wp),self->submit)) return 0;
            if (self->pack.command(LOWORD(wp),HIWORD(wp),self->submit,self->select)) return 0;
        }
        return DefWindowProcW(window,message,wp,lp);
    }
    Host() {
        INITCOMMONCONTROLSEX common{sizeof(common),ICC_WIN95_CLASSES};InitCommonControlsEx(&common);
        WNDCLASSW kind{};kind.hInstance=GetModuleHandleW(nullptr);kind.lpszClassName=L"WallpaperHUD.QuickPanelFixture";
        kind.lpfnWndProc=procedure;RegisterClassW(&kind);
        window=CreateWindowExW(0,kind.lpszClassName,L"Hidden quick panel fixture",WS_OVERLAPPED,0,0,800,800,nullptr,nullptr,kind.hInstance,this);
        if (!window) throw std::runtime_error("fixture HWND");
        const auto child=[&](const wchar_t* type,const wchar_t* label,DWORD style,int id) {
            auto control=CreateWindowExW(0,type,label,WS_CHILD|style,0,0,1,1,window,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),kind.hInstance,nullptr);
            if (!control) throw std::runtime_error("fixture child");
            SendMessageW(control,WM_SETFONT,reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)),FALSE);
            return control;
        };
        asset.create(child);pack.create(child);
        const auto move=[](HWND control,int x,int y,int width,int height) { MoveWindow(control,x,y,width,height,FALSE); };
        asset.layout(move);pack.layout(move);
    }
    ~Host() { if (window) DestroyWindow(window); }
    void listChange(int id,int index) {
        const auto list=GetDlgItem(window,id);SendMessageW(list,LB_SETCURSEL,index,0);
        SendMessageW(window,WM_COMMAND,MAKEWPARAM(id,LBN_SELCHANGE),reinterpret_cast<LPARAM>(list));
    }
};
Json option(const std::string& id) {
    return {{"id",id},{"label","핫바 연동"},{"target",{{"objectId",20u}}},
        {"field","slotPresentation.sourceEnabled"},{"kind","boolean"},{"disabled",false},{"value",true}};
}
Json assetModel() {
    return {{"writable",true},{"assets",Json::array({{{"id","asset-a"},{"name","에셋 A"},{"latestRevision",8}},
        {{"id","asset-b"},{"name","에셋 B"},{"latestRevision",1}}})},{"presets",Json::array()},
        {"studioWorkspace",{{"kind","asset"},{"id","asset-a"},{"name","에셋 A"},{"sceneId","scene-a"},
            {"baseDevRevision","r1.dev.8"},{"dirty",true},{"scripts",Json::array({
                {{"id","hotbar"},{"path","scripts/hotbar.ascrt"},{"order",0},{"instanceId","instance-a"},{"controls",Json::array()}},
                {{"id","inventory"},{"path","scripts/inventory.ascrt"},{"order",1},{"instanceId","instance-a"},
                    {"controls",Json::array({option("inventory-hotbar-link")})}},
                {{"id","common"},{"path","scripts/공통 😶.ascrt"},{"order",2},{"instanceId","instance-a"},{"controls",Json::array()}}
            })}}}};
}
void assetCases() {
    Host host;auto model=assetModel();
    std::vector<Json> submissions;
    host.submit=[&](Json command) { submissions.push_back(std::move(command)); };
    host.asset.refresh(model,true,"scene-a",4,2);
    check((GetWindowLongPtrW(GetDlgItem(host.window,AssetQuickPanel::scriptListId),GWL_STYLE)&WS_VISIBLE)==0,
        "refresh does not make an inactive tab's file list visible");
    check(SendMessageW(GetDlgItem(host.window,AssetQuickPanel::scriptListId),LB_GETCOUNT,0,0)==3,"all actual script paths are listed");
    check(host.asset.selectedScriptId()=="hotbar","first file is a browsing default");
    check(hasText(host.window,L"노출된 옵션 없음"),"empty file exposes an inline empty state");
    host.listChange(AssetQuickPanel::scriptListId,1);
    auto checkbox=descendant(host.window,AssetQuickPanel::optionId);
    check(checkbox && IsWindowEnabled(checkbox),"inventory checkbox is directly in the right pane");
    check(submissions.empty(),"file browsing has no mutation or open action");
    SendMessageW(checkbox,BM_CLICK,0,0);
    check(submissions.size()==1,"checkbox submits one public control edit");
    if (submissions.size()!=1) return;
    const auto submitted=submissions.front();
    check(submitted.at("action")=="userEdit.set" && submitted.at("instanceId")=="instance-a" &&
        submitted.at("controlId")=="inventory-hotbar-link" && submitted.at("value")==false,
        "checkbox dispatch freezes the instance, control and inverted value");
    check(submitted.at("sceneId")=="scene-a" && submitted.at("expectedGeneration")==4 && submitted.at("targetEpoch")==2,
        "option command freezes the scene target");
    check(!IsWindowEnabled(checkbox) && hasText(host.window,L"적용 요청 중"),"submitted edit waits for durable completion");
    model["studioWorkspace"]["scripts"][1]["controls"][0]["value"]=false;
    model["operation"]={{"requestId",submitted.at("requestId")},{"terminal",false}};
    host.asset.refresh(model,true,"scene-a",5,2);
    check(descendant(host.window,AssetQuickPanel::optionId)==checkbox && host.asset.selectedScriptId()=="inventory","ordinary snapshots preserve file and checkbox HWND");
    check(SendMessageW(checkbox,BM_GETCHECK,0,0)==BST_UNCHECKED && !IsWindowEnabled(checkbox),"live bool refresh does not finish the receipt");
    model["operation"]={{"requestId",submitted.at("requestId")},{"terminal",true},{"durable",true},{"status","completed"}};
    host.asset.refresh(model,true,"scene-a",5,2);
    check(IsWindowEnabled(checkbox) && hasText(host.window,L"저장됨"),"durable completion settles inline feedback");
    host.listChange(AssetQuickPanel::listId,1);
    check(host.asset.selectedScriptId()=="inventory" && submissions.size()==1,"catalog browsing does not change workspace or script selection");
    host.listChange(AssetQuickPanel::scriptListId,2);
    check(host.asset.selectedScriptId()=="common" && hasText(host.window,L"노출된 옵션 없음"),"Unicode file can be browsed with no invented options");
    host.listChange(AssetQuickPanel::scriptListId,1);
    auto next=model;next["studioWorkspace"]["id"]="asset-b";next["studioWorkspace"]["sceneId"]="scene-b";
    host.asset.refresh(next,true,"scene-b",1,3);
    check(host.asset.selectedScriptId()=="hotbar","scene replacement clears old file browsing identity");
    next["operation"]={{"requestId",submitted.at("requestId")},{"terminal",true},
        {"status","rejected"},{"hresult",static_cast<std::int32_t>(E_FAIL)},{"message","STALE"}};
    host.asset.refresh(next,true,"scene-b",1,3);
    check(!hasText(host.window,L"STALE"),"late option result cannot enter a replacement scene");
    host.listChange(AssetQuickPanel::scriptListId,1);
    checkbox=descendant(host.window,AssetQuickPanel::optionId);SendMessageW(checkbox,BM_CLICK,0,0);
    check(submissions.size()==2,"replacement scene submits one independent edit");
    if (submissions.size()!=2) return;
    next["operation"]={{"requestId",submissions.back().at("requestId")},{"terminal",true},
        {"status","rejected"},{"hresult",static_cast<std::int32_t>(E_ACCESSDENIED)},{"message","정확한 오류"}};
    host.asset.refresh(next,true,"scene-b",1,3);
    check(IsWindowEnabled(checkbox) && hasText(host.window,L"정확한 오류"),"rejected edit displays inline error and allows explicit retry");

    SendMessageW(checkbox,BM_CLICK,0,0);
    check(submissions.size()==3 && !IsWindowEnabled(checkbox),"retry waits on its own request");
    if (submissions.size()!=3) return;
    host.asset.refresh(next,true,"scene-b",1,3);
    check(!IsWindowEnabled(checkbox),"previous terminal receipt leaves the retry pending");
    next["operation"]={{"requestId",submissions.back().at("requestId")},{"terminal",true},
        {"durable",true},{"status","completed"}};
    host.asset.refresh(next,true,"scene-b",2,3);
    check(IsWindowEnabled(checkbox) && hasText(host.window,L"저장됨"),"only the retry's durable receipt settles it");

    auto many=next;auto& options=many["studioWorkspace"]["scripts"][1]["controls"];
    options=Json::array();for (unsigned index=0;index<10;++index) options.push_back(option("option-"+std::to_string(index)));
    host.asset.refresh(many,true,"scene-b",2,3);
    const int lastOption=AssetQuickPanel::optionId+9*AssetQuickPanel::optionStride;
    check(descendant(host.window,lastOption)!=nullptr,"every declared supported bool gets a row");
    SendMessageW(host.window,WM_COMMAND,MAKEWPARAM(lastOption,BN_SETFOCUS),
        reinterpret_cast<LPARAM>(descendant(host.window,lastOption)));
    auto pane=GetParent(descendant(host.window,lastOption));
    check(GetScrollPos(pane,SB_VERT)>0,"keyboard navigation scrolls the focused inline row into view");
    auto bad=many;bad["studioWorkspace"]["scripts"][1]["controls"][0].erase("kind");
    host.asset.refresh(bad,true,"scene-b",2,3);
    check(SendMessageW(GetDlgItem(host.window,AssetQuickPanel::scriptListId),LB_GETCOUNT,0,0)==0 &&
        hasText(host.window,L"에셋 스크립트를 표시하지 못했습니다."),"unsupported declarations fail closed instead of a partially valid editor");
}
void packCases() {
    Host host;
    Json model={{"writable",true},{"assets",Json::array()},{"presets",Json::array({
        {{"id","pack-a"},{"name","팩 A"},{"devRevision","r1.dev.5"}},
        {{"id","pack-b"},{"name","팩 B"},{"devRevision","r1.dev.1"}}})},
        {"studioWorkspace",{{"kind","preset"},{"id","pack-a"},{"name","팩 A"},{"sceneId","pack-scene"},{"dirty",false},
            {"baseDevRevision","r1.dev.5"},{"instances",Json::array({
                {{"instanceId","instance-1"},{"assetId","asset"},{"name","같은 에셋"},{"devRevision","r1.dev.8"},{"hash","h"},{"objectIds",Json::array({20})},{"available",true}},
                {{"instanceId","instance-2"},{"assetId","asset"},{"name","같은 에셋"},{"devRevision","r1.dev.8"},{"hash","h"},{"objectIds",Json::array({30})},{"available",true}},
                {{"instanceId","instance-bad"},{"assetId","asset"},{"name","사용 불가 에셋"},{"devRevision","r1.dev.8"},{"hash","h"},{"objectIds",Json::array()},{"available",false},{"error","소속 오류"}}
            })}}}};
    int selections=0,opens=0;std::string selected;FieldTarget context;
    host.submit=[&](Json) { ++opens; };
    host.select=[&](const std::string& id,const FieldTarget& target) {
        ++selections;selected=id;context=target;
        host.pack.setInstanceSelectionResult(id,target,L"",true);
    };
    host.pack.refresh(model,true,"pack-scene",6,8);
    const auto list=GetDlgItem(host.window,HudPackQuickPanel::instanceListId);
    check((GetWindowLongPtrW(list,GWL_STYLE)&WS_VISIBLE)==0,"refresh does not show an inactive pack tab's list");
    check(SendMessageW(list,LB_GETCOUNT,0,0)==3,"pack shows each instance rather than deduplicating assets");
    host.listChange(HudPackQuickPanel::instanceListId,1);
    check(selections==1 && selected=="instance-2" && opens==0,"instance row selects UUID without reopening pack");
    check(context.sceneId=="pack-scene" && context.generation==6 && context.epoch==8 && context.objectId==0,"instance row freezes exact workspace context");
    check(hasText(host.window,L"인스턴스의 전체 객체를 선택했습니다."),"native selection result is shown inline");
    host.listChange(HudPackQuickPanel::listId,1);
    check(selections==1 && opens==0,"pack catalog browsing does not select or open another workspace");
    host.pack.refresh(model,true,"pack-scene",7,8);
    check(SendMessageW(list,LB_GETCURSEL,0,0)==1,"ordinary pack refresh retains the selected instance key");
    host.listChange(HudPackQuickPanel::instanceListId,2);
    check(selections==1 && hasText(host.window,L"소속 오류"),"unavailable row shows reason without partial selection");
    auto other=model;other["studioWorkspace"]["kind"]="asset";
    host.pack.refresh(other,true,"pack-scene",7,8);
    check(SendMessageW(list,LB_GETCOUNT,0,0)==0 && !IsWindowEnabled(list),"asset workspace cannot retain stale pack instance rows");
    Json blankIntent;
    host.pack.command(HudPackQuickPanel::blankSceneId,BN_CLICKED,
        [&](Json command) { blankIntent=std::move(command); },host.select);
    check(blankIntent==Json{{"action","studio.openBlankScene"},{"sceneId","pack-scene"},{"expectedGeneration",7}},
        "new regular scene binds the active workspace without needing a selected preset");
    other["writable"]=false;
    host.pack.refresh(other,true,"pack-scene",7,8);
    bool openedReadOnly=false;
    host.pack.command(HudPackQuickPanel::blankSceneId,BN_CLICKED,
        [&](Json) { openedReadOnly=true; },host.select);
    check(!openedReadOnly && !IsWindowEnabled(GetDlgItem(host.window,HudPackQuickPanel::blankSceneId)),
        "read-only workspaces cannot request replacement");
    host.pack.setInstanceSelectionResult("instance-2",context,L"STALE",false);
    check(!hasText(host.window,L"STALE"),"late pack selection error cannot enter another workspace");
    auto duplicate=model;duplicate["studioWorkspace"]["instances"][1]["instanceId"]="instance-1";
    host.pack.refresh(duplicate,true,"pack-scene",7,8);
    check(SendMessageW(list,LB_GETCOUNT,0,0)==0 && !IsWindowEnabled(list),"duplicate instance identity rejects the whole projection");
    host.pack.refresh(model,true,"replacement",1,9);
    check(SendMessageW(list,LB_GETCOUNT,0,0)==0,"old scene projection is not shown for a replacement scene");
}
void fontRefreshCases() {
    struct Font {
        HFONT value{CreateFontW(-48,0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,DEFAULT_QUALITY,DEFAULT_PITCH,L"Segoe UI")};
        ~Font() { if (value) DeleteObject(value); }
    } font;
    if (!font.value) throw std::runtime_error("fixture font");
    Host host;
    auto asset=assetModel();
    asset["assets"][0]["name"]=std::string(100,'W');
    asset["studioWorkspace"]["scripts"][0]["path"]="scripts/"+std::string(100,'W')+".ascrt";
    Json pack={{"writable",true},{"presets",Json::array({
        {{"id","pack-a"},{"name",std::string(100,'W')},{"devRevision","r1.dev.1"}}})},
        {"studioWorkspace",{{"kind","preset"},{"id","pack-a"},{"sceneId","pack-scene"},
            {"instances",Json::array({{{"instanceId","instance-a"},{"name",std::string(100,'W')},
                {"devRevision","r1.dev.1"},{"available",true}}})}}}};
    host.asset.refresh(asset,true,"scene-a",4,2);
    host.pack.refresh(pack,true,"pack-scene",4,2);
    // Probe::layout sends the new DPI font before laying out the existing
    // controls. Their labels and model remain unchanged during this transition.
    for (const auto control:host.asset.controls) SendMessageW(control,WM_SETFONT,reinterpret_cast<WPARAM>(font.value),FALSE);
    for (const auto control:host.pack.controls) SendMessageW(control,WM_SETFONT,reinterpret_cast<WPARAM>(font.value),FALSE);
    const auto move=[](HWND control,int x,int y,int width,int height) { MoveWindow(control,x,y,width,height,FALSE); };
    host.asset.layout(move);host.pack.layout(move);
    host.asset.refresh(asset,true,"scene-a",4,2);
    host.pack.refresh(pack,true,"pack-scene",4,2);
    const auto wholeLabelReachable=[](HWND list) {
        const auto length=SendMessageW(list,LB_GETTEXTLEN,0,0);
        if (length==LB_ERR) return false;
        std::wstring label(static_cast<std::size_t>(length)+1,L'\0');
        if (SendMessageW(list,LB_GETTEXT,0,reinterpret_cast<LPARAM>(label.data()))==LB_ERR) return false;
        const auto dc=GetDC(list);if (!dc) return false;
        const auto old=SelectObject(dc,reinterpret_cast<HFONT>(SendMessageW(list,WM_GETFONT,0,0)));
        SIZE size{};const bool measured=GetTextExtentPoint32W(dc,label.data(),static_cast<int>(length),&size)!=FALSE;
        if (old) SelectObject(dc,old);ReleaseDC(list,dc);
        return measured && SendMessageW(list,LB_GETHORIZONTALEXTENT,0,0)>=size.cx+16;
    };
    check(wholeLabelReachable(GetDlgItem(host.window,AssetQuickPanel::listId)),"asset catalog remains horizontally reachable after font change");
    check(wholeLabelReachable(GetDlgItem(host.window,AssetQuickPanel::scriptListId)),"script filename remains horizontally reachable after font change");
    check(wholeLabelReachable(GetDlgItem(host.window,HudPackQuickPanel::listId)),"pack catalog remains horizontally reachable after font change");
    check(wholeLabelReachable(GetDlgItem(host.window,HudPackQuickPanel::instanceListId)),"full instance label remains horizontally reachable after font change");
}
}
int main() {
    try { assetCases();packCases();fontRefreshCases(); }
    catch (const std::exception& error) { std::cerr<<"fixture exception: "<<error.what()<<'\n';return 2; }
    std::cout<<checks<<" checks, "<<failures<<" failures\n";
    return failures?1:0;
}
