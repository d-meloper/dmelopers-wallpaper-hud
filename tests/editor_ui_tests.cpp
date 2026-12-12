#include <windows.h>
#include <objbase.h>
#include <shlobj.h>
#include <shldisp.h>
#include <wrl/client.h>
#include <commctrl.h>
#include "native/domains/persistence/probe_state.hpp"
#include "native/desktop_surface.hpp"
#include "native/image.hpp"
#include "native/project_status_panel.hpp"
#include "native/asset_quick_panel.hpp"
#include "native/hud_pack_quick_panel.hpp"
#include "native/domains/assets/preset_package_format.hpp"
#include "native/profile_transaction.hpp"
#include "native_probe_host.hpp"
#include "probe_ui_helpers.hpp"
#include <algorithm>
#include <cstdlib>
#include <cwchar>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <climits>
#include <optional>

namespace {
using namespace hud;
int checks{},failures{};
void check(bool value,const char* name) { ++checks; if (!value) { ++failures; std::cerr<<"FAIL: "<<name<<'\n'; } }
void require(bool value,const char* name) { if (!value) throw std::runtime_error(name); }
template<class F> bool eventually(F test,unsigned timeout=10000) {
    const auto end=GetTickCount64()+timeout;
    do {
        MSG message{};
        while (PeekMessageW(&message,nullptr,0,0,PM_REMOVE)) { TranslateMessage(&message); DispatchMessageW(&message); }
        if (test()) return true;
        Sleep(20);
    } while (GetTickCount64()<end);
    return false;
}
std::wstring text(HWND window) {
    std::wstring result(131073,L'\0');
    result.resize(SendMessageW(window,WM_GETTEXT,result.size(),reinterpret_cast<LPARAM>(result.data()))); return result;
}
std::string bytes(const std::filesystem::path& path) {
    std::ifstream input(path,std::ios::binary); return {std::istreambuf_iterator<char>(input),{}};
}
const SavedObject& object(const ProbeState& scene,ObjectId id) {
    const auto found=std::find_if(scene.objects.begin(),scene.objects.end(),[=](const auto& value){return value.id==id;});
    if (found==scene.objects.end()) throw std::runtime_error("expected isolated object"); return *found;
}
HTREEITEM treeItem(HWND tree,ObjectId id) {
    std::vector<HTREEITEM> pending;
    if (const auto root=TreeView_GetRoot(tree)) pending.push_back(root);
    while (!pending.empty()) {
        const auto item=pending.back();pending.pop_back();
        TVITEMW row{};row.mask=TVIF_PARAM;row.hItem=item;
        if (!TreeView_GetItem(tree,&row)) throw std::runtime_error("isolated tree item");
        if (static_cast<ObjectId>(row.lParam)==id) return item;
        if (const auto next=TreeView_GetNextSibling(tree,item)) pending.push_back(next);
        if (const auto child=TreeView_GetChild(tree,item)) pending.push_back(child);
    }
    throw std::runtime_error("isolated tree ID missing");
}
HWND objectPicker(HWND owner) {
    struct Search { HWND owner;HWND result{}; } search{owner};
    EnumWindows([](HWND window,LPARAM data)->BOOL {
        auto& search=*reinterpret_cast<Search*>(data);
        wchar_t kind[64]{};GetClassNameW(window,kind,64);
        if (GetWindow(window,GW_OWNER)==search.owner &&
            std::wstring_view(kind)==L"WallpaperHUD.ProjectObjectPicker") search.result=window;
        return TRUE;
    },reinterpret_cast<LPARAM>(&search));
    return search.result;
}
HWND threadWindowClass(HWND owner,std::wstring_view name) {
    const auto thread=GetWindowThreadProcessId(owner,nullptr);
    struct Search { std::wstring_view name;HWND result{}; } search{name};
    EnumThreadWindows(thread,[](HWND window,LPARAM data)->BOOL {
        auto& search=*reinterpret_cast<Search*>(data);
        wchar_t kind[96]{};GetClassNameW(window,kind,96);
        if (std::wstring_view(kind)==search.name) search.result=window;
        return TRUE;
    },reinterpret_cast<LPARAM>(&search));
    return search.result;
}
void clickLastMenuItem(HWND owner) {
    const auto popup=threadWindowClass(owner,L"#32768");
    RECT bounds{};
    require(popup && IsWindowVisible(popup) && GetWindowRect(popup,&bounds) &&
        bounds.right-bounds.left>40 && bounds.bottom-bounds.top>40,
        "isolated target menu has visible bounds");
    const POINT point{(bounds.left+bounds.right)/2,bounds.bottom-MulDiv(16,GetDpiForWindow(popup),96)};
    POINT previous{};require(GetCursorPos(&previous),"remember pointer before isolated menu click");
    require(SetCursorPos(point.x,point.y),"point at isolated target menu's last item");
    const bool overMenu=eventually([&]{return WindowFromPoint(point)==popup;},500);
    if (!overMenu) {SetCursorPos(previous.x,previous.y);throw std::runtime_error("last target menu item is not exposed");}
    INPUT input[2]{};
    for (auto& entry:input) entry.type=INPUT_MOUSE;
    input[0].mi.dwFlags=MOUSEEVENTF_LEFTDOWN;input[1].mi.dwFlags=MOUSEEVENTF_LEFTUP;
    const auto sent=SendInput(2,input,sizeof(INPUT));
    if (sent!=2) SendInput(1,&input[1],sizeof(INPUT));
    const bool closed=eventually([&]{return !IsWindow(popup);},1000);
    if (!closed) PostMessageW(owner,WM_CANCELMODE,0,0);
    SetCursorPos(previous.x,previous.y);
    require(sent==2 && closed,"choose the last item in the isolated target menu");
}
ObjectId pickerRowId(HWND list,int row) {
    // NativeProbeHost uses another UI thread in this process, so the LVITEM text pointer is valid.
    wchar_t value[32]{};
    ListView_GetItemText(list,row,1,value,32);
    wchar_t* end{};
    const auto id=std::wcstoull(value,&end,10);
    if (end==value || *end) throw std::runtime_error("object picker row has no stable ID");
    return id;
}
struct HeldModifier {
    probe_test::NativeProbeHost& host;
    int key;
    bool held{};
    HeldModifier(probe_test::NativeProbeHost& owner,int virtualKey,bool enabled):host(owner),key(virtualKey) {
        if (!enabled) return;
        INPUT input{};input.type=INPUT_KEYBOARD;input.ki.wVk=static_cast<WORD>(key);
        if (SendInput(1,&input,sizeof(input))!=1) throw std::runtime_error("isolated modifier key down");
        held=true;
        if (!eventually([&]{return host.keyState(key);})) {
            releaseNoThrow();
            throw std::runtime_error("isolated UI thread did not receive modifier key down");
        }
    }
    ~HeldModifier() { releaseNoThrow(); }
    void release() {
        if (!held) return;
        INPUT input{};input.type=INPUT_KEYBOARD;input.ki.wVk=static_cast<WORD>(key);
        input.ki.dwFlags=KEYEVENTF_KEYUP;
        if (SendInput(1,&input,sizeof(input))!=1) throw std::runtime_error("isolated modifier key up");
        held=false;
        if (!eventually([&]{return !host.keyState(key);}))
            throw std::runtime_error("isolated UI thread did not receive modifier key up");
    }
private:
    void releaseNoThrow() noexcept {
        if (!held) return;
        INPUT input{};input.type=INPUT_KEYBOARD;input.ki.wVk=static_cast<WORD>(key);
        input.ki.dwFlags=KEYEVENTF_KEYUP;
        SendInput(1,&input,sizeof(input));held=false;
    }
};
void clickTree(probe_test::NativeProbeHost& host,HWND tree,ObjectId id,bool control=false,bool shift=false) {
    const auto item=treeItem(tree,id);
    TreeView_EnsureVisible(tree,item);
    RECT label{};
    if (!TreeView_GetItemRect(tree,item,&label,TRUE)) throw std::runtime_error("isolated tree label bounds");
    const auto point=MAKELPARAM(label.left+std::min(8L,label.right-label.left-1),(label.top+label.bottom)/2);
    if (!host.focus(tree) || !eventually([&]{return GetForegroundWindow()==GetParent(tree);}))
        throw std::runtime_error("isolated tree focus for modifier input");
    HeldModifier controlKey(host,VK_CONTROL,control);
    HeldModifier shiftKey(host,VK_SHIFT,shift);
    const auto keys=(control?MK_CONTROL:0)|(shift?MK_SHIFT:0);
    SendMessageW(tree,WM_LBUTTONDOWN,keys,point);
    SendMessageW(tree,WM_LBUTTONUP,keys,point);
    shiftKey.release();
    controlKey.release();
}
bool regionAt(HWND window,POINT screen) {
    if (!window || !ScreenToClient(window,&screen)) return false;
    const auto region=CreateRectRgn(0,0,0,0);
    if (!region) throw std::runtime_error("isolated render region");
    const auto result=GetWindowRgn(window,region);
    const bool contained=result!=ERROR && PtInRegion(region,screen.x,screen.y);
    DeleteObject(region);return contained;
}
void controlZ() {
    INPUT keys[4]{};
    for (auto& key:keys) key.type=INPUT_KEYBOARD;
    keys[0].ki.wVk=VK_CONTROL;keys[1].ki.wVk='Z';
    keys[2].ki.wVk='Z';keys[2].ki.dwFlags=KEYEVENTF_KEYUP;
    keys[3].ki.wVk=VK_CONTROL;keys[3].ki.dwFlags=KEYEVENTF_KEYUP;
    if (SendInput(4,keys,sizeof(INPUT))!=4) throw std::runtime_error("isolated Ctrl+Z input");
}
bool focusOwnedEditor(HWND dialog,HWND input) {
    const auto caller=GetCurrentThreadId();
    const auto editor=GetWindowThreadProcessId(dialog,nullptr);
    if (!dialog || !input || !editor || !AttachThreadInput(caller,editor,TRUE)) return false;
    SetForegroundWindow(dialog);
    SetFocus(input);
    const bool focused=GetFocus()==input;
    AttachThreadInput(caller,editor,FALSE);
    return focused;
}
struct ExposedDesktop {
    Microsoft::WRL::ComPtr<IShellDispatch2> shell; POINT cursor{};
    ExposedDesktop() {
        GetCursorPos(&cursor);
        if (FAILED(CoCreateInstance(CLSID_Shell,nullptr,CLSCTX_INPROC_SERVER|CLSCTX_LOCAL_SERVER,IID_PPV_ARGS(&shell))) ||
            FAILED(shell->MinimizeAll())) throw std::runtime_error("expose isolated desktop fixture");
        Sleep(350);
    }
    ~ExposedDesktop() { if (shell) shell->UndoMinimizeALL(); SetCursorPos(cursor.x,cursor.y); }
};
struct App {
    probe_test::NativeProbeHost host;
    HWND controls{},surface{},overlay{};
    bool buttonHeld{};
    ~App() {
        if (buttonHeld) { INPUT input{}; input.type=INPUT_MOUSE; input.mi.dwFlags=MOUSEEVENTF_LEFTUP; SendInput(1,&input,sizeof(input)); }
    }
    void start(const std::filesystem::path& state) {
        host.start(state,SW_SHOWNOACTIVATE); controls=host.controls();
        surface=host.find(L"DMeloper.WallpaperHUD.ImageProbe.Image"); overlay=host.find(L"DMeloper.WallpaperHUD.ImageProbe.Selection");
        SetWindowPos(controls,nullptr,GetSystemMetrics(SM_CXSCREEN)-MulDiv(740,GetDpiForWindow(controls),96),32,0,0,SWP_NOSIZE|SWP_NOACTIVATE|SWP_NOZORDER);
    }
    template<class T> ProjectEditResult edit(std::set<ObjectId> ids,T value,probe_test::EditEffect expected=probe_test::EditEffect::Changed) {
        FieldTarget before;
        const auto result=host.edit({std::move(ids),std::move(value)},expected,&before);
        require(SUCCEEDED(result.code),"actual native editing API accepts typed fixture request");
        if (expected==probe_test::EditEffect::Changed && (result.receipt.generation>before.generation || result.receipt.operation))
            check(!result.durable,"native generation-changing edit is not immediately durable");
        const auto completed=host.completion(result.receipt);
        check(SUCCEEDED(completed.code) && completed.phase==ProjectEditPhase::Applied && completed.durable &&
            completed.receipt.sameOwner(result.receipt) && completed.receipt.generation==result.receipt.generation &&
            completed.receipt.operation==result.receipt.operation,"accepted native request has its own durable completion");
        return result;
    }
    POINT point(double x,double y) {
        MONITORINFO monitor{sizeof(monitor)}; GetMonitorInfoW(MonitorFromPoint({0,0},MONITOR_DEFAULTTOPRIMARY),&monitor);
        const double factor=GetDpiForWindow(surface)/96.0;
        return {monitor.rcMonitor.left+static_cast<LONG>(x*factor),monitor.rcMonitor.bottom-static_cast<LONG>(y*factor)};
    }
    void mouse(UINT message,POINT point) {
        SetCursorPos(point.x,point.y);
        INPUT input{}; input.type=INPUT_MOUSE;
        input.mi.dwFlags=message==WM_LBUTTONDOWN?MOUSEEVENTF_LEFTDOWN:message==WM_LBUTTONUP?MOUSEEVENTF_LEFTUP:MOUSEEVENTF_MOVE;
        const auto sent=SendInput(1,&input,sizeof(input));
        if (sent!=1) {
            const auto error=GetLastError();
            std::cerr<<"SendInput diagnostic: error="<<error<<' '<<probe_test::inputDesktopState()<<'\n';
        }
        require(sent==1,"owned physical pointer input");
        if (message==WM_LBUTTONDOWN) buttonHeld=true;
        if (message==WM_LBUTTONUP) buttonHeld=false;
        const auto end=GetTickCount64()+80; eventually([&] { return GetTickCount64()>=end; },1000);
    }
    void click(double x,double y) { const auto p=point(x,y); mouse(WM_LBUTTONDOWN,p); mouse(WM_LBUTTONUP,p); }
    unsigned long long commits() {
        probe_test::settingsTab(controls,1);
        const auto measurement=GetDlgItem(controls,130);
        require(measurement && IsWindowVisible(measurement),"isolated Commit counter measurement control is visible");
        if (SendMessageW(measurement,BM_GETCHECK,0,0)!=BST_CHECKED)
            SendMessageW(measurement,BM_CLICK,0,0);
        require(SendMessageW(measurement,BM_GETCHECK,0,0)==BST_CHECKED && text(measurement)==L"계측 ON",
            "isolated Commit counter measurement is enabled");
        if (SendMessageW(GetDlgItem(controls,124),BM_GETCHECK,0,0)==BST_CHECKED)
            SendMessageW(controls,WM_COMMAND,MAKEWPARAM(124,BN_CLICKED),0);
        SendMessageW(controls,WM_COMMAND,MAKEWPARAM(124,BN_CLICKED),0);
        std::wstring label;
        EnumChildWindows(controls,[](HWND window,LPARAM data)->BOOL {
            const auto value=text(window); if (value.find(L"합성 Commit: 호출 ")!=value.npos) *reinterpret_cast<std::wstring*>(data)=value;
            return TRUE;
        },reinterpret_cast<LPARAM>(&label));
        const auto marker=label.find(L"합성 Commit: 호출 ");
        return marker==label.npos?ULLONG_MAX:std::wcstoull(label.c_str()+marker+std::wcslen(L"합성 Commit: 호출 "),nullptr,10);
    }
};
void sceneTreeCase(const std::filesystem::path& root) {
    auto source=SceneObject::create(40),branch=SceneObject::create(41),leaf=SceneObject::create(42);
    auto destination=SceneObject::create(43),sibling=SceneObject::create(44);
    auto independent=SceneObject::create(45),independentChild=SceneObject::create(46);
    source.object={180,180,1};
    destination.object={300,180,1};
    ProbeState scene;
    scene.sceneId=newStateIdentity();
    scene.generation=1;
    scene.nextObjectId=47;
    scene.selectedId=source.id;
    for (auto* object:{&source,&branch,&leaf,&destination,&sibling,&independent,&independentChild}) {
        object->object.position=ObjectPosition::Normal;
        scene.objects.push_back(saveObject(*object));
    }
    scene.links={{source.id,branch.id},{branch.id,leaf.id},{independent.id,destination.id},
        {destination.id,sibling.id},{independent.id,independentChild.id}};
    const auto directory=root/L"scene-tree";
    const auto catalog=directory/L"library/catalog.json";
    const auto path=directory/L"state.bin";
    std::filesystem::create_directories(profile_detail::ioPath(catalog.parent_path()));
    {
        using Json=nlohmann::json;
        const Json workspace={{"kind","asset"},{"id","fixture-scene-tree"},{"name","Isolated scene tree"},
            {"baseDevRevision","r1.dev.40"},{"baselineHash",""}};
        std::ofstream output(profile_detail::ioPath(catalog),std::ios::binary);
        output<<Json{{"version",preset_format::catalogVersion},{"assets",Json::array()},{"presets",Json::array()},
            {"studioWorkspace",workspace}}.dump(2);
        output.close();
        require(output.good(),"write the isolated scene tree asset catalog");
    }
    require(SUCCEEDED(saveProbeState(path,scene)),"prepare isolated scene tree");

    probe_test::NativeProbeHost host;
    host.start(path,SW_HIDE,true);
    const auto controls=host.controls();
    const auto addObject=GetDlgItem(controls,ProjectStatusPanel::objectAddId);
    require(eventually([&] {
        probe_test::settingsTab(controls,0);
        return IsWindowEnabled(addObject)!=FALSE;
    }),"the isolated asset workspace enables its scene tree");
    const auto tree=GetDlgItem(controls,ProjectStatusPanel::treeId);
    const auto expanded=[&](ObjectId id) { return TreeView_GetItemState(tree,treeItem(tree,id),TVIS_EXPANDED)!=0; };
    check(expanded(source.id) && !expanded(branch.id) && expanded(independent.id) && !expanded(destination.id),
        "the first scene tree opens root rows by one level");
    TreeView_Expand(tree,treeItem(tree,branch.id),TVE_EXPAND);
    host.inspect(leaf.id);
    const auto leafDetail=probe_test::detailObject(controls);
    const auto branchExpanded=expanded(branch.id),destinationExpanded=expanded(destination.id);
    if (!branchExpanded || destinationExpanded || leafDetail!=leaf.id)
        std::cerr<<"scene tree setup: branchExpanded="<<branchExpanded<<" destinationExpanded="<<destinationExpanded
            <<" leafCaret="<<(TreeView_GetSelection(tree)==treeItem(tree,leaf.id))<<" detail="<<leafDetail.value_or(0)<<'\n';
    require(branchExpanded && !destinationExpanded && leafDetail==leaf.id,"select a descendant alongside a collapsed destination");

    probe_test::settingsTab(controls,1);
    require(!(GetWindowLongPtrW(tree,GWL_STYLE)&WS_VISIBLE),"the isolated tree tab is hidden before reparenting");
    const auto reparent=host.edit({{branch.id},ProjectPatchProperty{ProjectProperty::Parents,std::vector<ObjectId>{destination.id}}});
    require(SUCCEEDED(reparent.code),"reparent the isolated branch while the scene tab is hidden");
    probe_test::settingsTab(controls,0);
    require(GetWindowLongPtrW(tree,GWL_STYLE)&WS_VISIBLE,"the isolated tree tab is reopened after reparenting");
    const bool correctParent=TreeView_GetParent(tree,treeItem(tree,branch.id))==treeItem(tree,destination.id);
    const bool preservedExpansion=expanded(branch.id) && !expanded(destination.id) && expanded(independent.id);
    const auto rebuiltDetail=probe_test::detailObject(controls);
    const bool hiddenCaret=!TreeView_GetSelection(tree);
    if (!correctParent || !preservedExpansion || !hiddenCaret || rebuiltDetail!=leaf.id)
        std::cerr<<"scene tree rebuild: correctParent="<<correctParent<<" branchExpanded="<<expanded(branch.id)
            <<" destinationExpanded="<<expanded(destination.id)<<" independentExpanded="<<expanded(independent.id)
            <<" hiddenCaret="<<hiddenCaret<<" detail="<<rebuiltDetail.value_or(0)<<'\n';
    check(correctParent && preservedExpansion,
        "a rebuild preserves independent and nested expansion when a branch moves under a collapsed parent");
    check(hiddenCaret && rebuiltDetail==leaf.id,
        "a passive rebuild preserves hidden detail without putting the caret in a collapsed branch");

    host.followSceneSelection(leaf.id);
    check(expanded(destination.id) && TreeView_GetSelection(tree)==treeItem(tree,leaf.id) &&
        probe_test::detailObject(controls)==leaf.id,
        "an explicit scene selection reveals the same logical detail inside its new parent");
    require(host.close(),"isolated scene tree closes normally");
}
void assetScriptsCase(const std::filesystem::path& root) {
    using Json=nlohmann::json;
    const auto writeJson=[](const std::filesystem::path& path,const Json& value) {
        std::filesystem::create_directories(profile_detail::ioPath(path.parent_path()));
        std::ofstream output(profile_detail::ioPath(path),std::ios::binary);output<<value.dump(2);
        require(output.good(),"write isolated script fixture metadata");
    };
    const auto catalog=[&](const std::filesystem::path& directory,const char* kind) {
        writeJson(directory/L"library/catalog.json",{{"version",preset_format::catalogVersion},{"assets",Json::array()},{"presets",Json::array()},
            {"studioWorkspace",{{"kind",kind},{"id",std::string(kind)=="asset"?"fixture-asset":"fixture-preset"},
                {"name","Isolated script fixture"},{"baseDevRevision","r1.dev.1"},{"baselineHash",""}}}});
    };
    const auto instance=[](const char* id,const std::vector<ObjectId>& ids) {
        Json elements=Json::object();for (const auto object:ids) elements[std::to_string(object)]=object;
        return Json{{"id",id},{"assetId","fixture-asset"},{"revision",1u},{"devRevision","r1.dev.1"},
            {"hash",std::string(64,'0')},{"layoutId","default"},{"elements",elements},{"nextStableId",100u},{"tombstones",Json::array()}};
    };
    auto source=SceneObject::createGroup(10),sourceSlot=SceneObject::createSlot(11);
    auto inventory=SceneObject::createGroup(20),inventorySlot=SceneObject::createSlot(21),hidden=SceneObject::create(30);
    for (auto* object:{&source,&sourceSlot,&inventory,&inventorySlot,&hidden}) object->object.position=ObjectPosition::Normal;
    source.custom.objectGroup->templateId=11;source.custom.objectGroup->cells[SlotGridCell{0,0}]=11;
    inventory.custom.objectGroup->templateId=21;inventory.custom.objectGroup->cells[SlotGridCell{0,0}]=21;
    inventory.custom.slotPresentation=SlotPresentationComponent{10,false,1.0};
    source.basic.editExposure.emplace(); sourceSlot.basic.editExposure.emplace();
    inventory.basic.editExposure.emplace(); inventorySlot.basic.editExposure.emplace();
    hidden.object.active=false;hidden.basic.editExposure.emplace();
    hidden.disabledComponents.insert(ComponentType::EditExposure);
    ProbeState fixture;fixture.sceneId=newStateIdentity();fixture.generation=1;fixture.nextObjectId=31;fixture.selectedId=10;
    fixture.objects={saveObject(source),saveObject(sourceSlot),saveObject(inventory),saveObject(inventorySlot),saveObject(hidden)};
    fixture.links={{10,11},{20,21}};
    fixture.libraryMetadata=Json{{"version",2},{"instances",Json::array({instance("instance-a",{10,11,20,21,30})})}}.dump();
    const Json option={{"id","inventory-hotbar-link"},{"label","핫바 연동"},{"target",{{"objectId",20u}}},
        {"field","slotPresentation.sourceEnabled"},{"kind","boolean"}};
    const auto script=[](const char* id,unsigned order,const std::vector<ObjectId>& ids,Json options=Json::array()) {
        return Json{{"id",id},{"path",std::string("scripts/")+id+".ascrt"},{"order",order},{"objectIds",ids},
            {"userControls",std::move(options)}};
    };
    asset_script::writeWorkspace(fixture,{{"version",asset_script::workspaceVersion()},{"assetId","fixture-asset"},{"scripts",Json::array({
        script("hotbar",0,{10,11}),script("inventory",1,{20,21},Json::array({option})),script("common",2,{30})})}});
    const auto findControl=[](HWND owner,int id) {
        struct Search {int id;HWND found{};} search{id};
        EnumChildWindows(owner,[](HWND window,LPARAM value)->BOOL {
            auto& search=*reinterpret_cast<Search*>(value);
            if (GetDlgCtrlID(window)==search.id) search.found=window;
            return search.found?FALSE:TRUE;
        },reinterpret_cast<LPARAM>(&search));return search.found;
    };
    const auto selectRow=[](HWND controls,HWND list,int row,int id) {
        SendMessageW(list,LB_SETCURSEL,row,0);
        SendMessageW(controls,WM_COMMAND,MAKEWPARAM(id,LBN_SELCHANGE),reinterpret_cast<LPARAM>(list));
    };
    const auto rowText=[](HWND list,int row) {
        const auto length=SendMessageW(list,LB_GETTEXTLEN,row,0);
        if (length==LB_ERR) return std::wstring{};
        std::wstring value(static_cast<std::size_t>(length)+1,L'\0');
        const auto count=SendMessageW(list,LB_GETTEXT,row,reinterpret_cast<LPARAM>(value.data()));
        if (count==LB_ERR) return std::wstring{};
        value.resize(static_cast<std::size_t>(count));return value;
    };
    const auto waitDurable=[](probe_test::NativeProbeHost& host) {
        return eventually([&]{return host.completion(host.target()).durable;});
    };
    {
        const auto directory=root/L"asset-authoring",path=directory/L"state.bin";
        std::filesystem::create_directories(directory);catalog(directory,"asset");
        require(SUCCEEDED(saveProbeState(path,fixture)),"save isolated asset authoring fixture");
        probe_test::NativeProbeHost host;host.start(path,SW_HIDE);const auto controls=host.controls();
        probe_test::settingsTab(controls,2);const auto files=GetDlgItem(controls,AssetQuickPanel::scriptListId);
        require(eventually([&]{return files && IsWindowEnabled(files) && SendMessageW(files,LB_GETCOUNT,0,0)==3;}),
            "real asset panel receives three script files");
        check(rowText(files,1)==L"scripts/inventory.ascrt","the file list shows the actual ascrt path");
        selectRow(controls,files,1,AssetQuickPanel::scriptListId);
        HWND toggle{};
        require(eventually([&]{toggle=findControl(controls,AssetQuickPanel::optionId);return toggle && IsWindowEnabled(toggle);}),
            "inventory script exposes inline hotbar-link checkbox");
        require(waitDurable(host),"asset fixture startup state is durable");
        const auto before=host.scene();SendMessageW(toggle,BM_CLICK,0,0);
        check(host.waitScene([&](const ProbeState& scene){return object(scene,20).custom.slotPresentation->sourceEnabled && scene.generation>before.generation;}),
            "actual inline checkbox commits its declared component value");
        require(eventually([&]{return IsWindowEnabled(toggle) && host.completion(host.target()).durable;}),
            "inline checkbox waits for durable completion and becomes reusable");
        auto context=host.target(0);
        auto create=host.edit({{},ProjectCreateObject{},context,FieldEditIntent::Commit,"inventory"});
        require(SUCCEEDED(create.code),"native create accepts explicit script ownership");
        auto created=host.scene();ObjectId createdId{};
        for (const auto& value:created.objects) if (value.id!=10 && value.id!=11 && value.id!=20 && value.id!=21 && value.id!=30) createdId=value.id;
        require(createdId!=0,"new native object has a fresh runtime identity");
        const auto createdMetadata=Json::parse(created.libraryMetadata);
        const auto& createdInstance=createdMetadata.at("instances")[0];
        std::string stableId;
        for (const auto& element:createdInstance.at("elements").items()) if (element.value().get<ObjectId>()==createdId) stableId=element.key();
        check(asset_script::objectOwner(asset_script::readWorkspace(created),createdId)=="inventory" && !stableId.empty(),
            "native creation persists file membership and stable mapping together");
        auto undo=host.edit({{},ProjectUndo{},host.target(0)});require(SUCCEEDED(undo.code),"native Undo accepts authored creation");
        const auto undone=host.scene();
        check(std::none_of(undone.objects.begin(),undone.objects.end(),[&](const auto& value){return value.id==createdId;}) &&
            asset_script::objectOwner(asset_script::readWorkspace(undone),createdId).empty() && object(undone,20).custom.slotPresentation->sourceEnabled,
            "Undo removes created object membership and retains earlier hotbar edit");
        check(Json::parse(undone.libraryMetadata).at("instances")[0].at("nextStableId")>=createdInstance.at("nextStableId"),
            "actual Undo retains the asset stable-ID highwater");
        require(SUCCEEDED(host.edit({{},ProjectRedo{},host.target(0)}).code),"native Redo accepts retained stable allocator fences");
        check(asset_script::objectOwner(asset_script::readWorkspace(host.scene()),createdId)=="inventory",
            "Redo restores the same created object and script membership");
        require(SUCCEEDED(host.edit({{},ProjectUndo{},host.target(0)}).code),"native Undo can remove the redone creation");
        require(SUCCEEDED(host.edit({{},ProjectUndo{},host.target(0)}).code),"earlier native Undo remains reachable after stable-ID allocation");
        check(!object(host.scene(),20).custom.slotPresentation->sourceEnabled,"chained Undo restores the earlier checkbox value");
        require(SUCCEEDED(host.edit({{},ProjectRedo{},host.target(0)}).code),"earlier native Redo remains reachable after stable-ID allocation");
        check(object(host.scene(),20).custom.slotPresentation->sourceEnabled,"chained Redo restores checkbox without allocator regression");
        AssetScriptEdit rename;rename.operation=AssetScriptOperation::Rename;rename.scriptId="inventory";rename.path="scripts/인벤토리 😶.ascrt";
        require(SUCCEEDED(host.edit({{},rename,host.target(0)}).code),"native script rename is accepted");
        check(asset_script::descriptor(asset_script::readWorkspace(host.scene()),"inventory")->at("path")==rename.path,
            "native rename persists the Unicode path without changing script identity");
        check(eventually([&]{return rowText(files,1)==L"scripts/인벤토리 😶.ascrt";}),
            "real panel displays the committed ascrt path");
        require(SUCCEEDED(host.edit({{},ProjectUndo{},host.target(0)}).code),"native Undo accepts script rename");
        check(asset_script::descriptor(asset_script::readWorkspace(host.scene()),"inventory")->at("path")=="scripts/inventory.ascrt",
            "Undo restores the script file declaration");
        check(host.close(),"isolated authoring host closes normally");
    }
    {
        const auto directory=root/L"preset-selection",path=directory/L"state.bin";
        std::filesystem::create_directories(directory);catalog(directory,"preset");
        auto preset=fixture;asset_script::writeWorkspace(preset,nullptr);preset.sceneId=newStateIdentity();
        auto foreign=SceneObject::create(99);foreign.object.position=ObjectPosition::Normal;preset.objects.push_back(saveObject(foreign));preset.nextObjectId=100;
        auto metadata=Json::parse(preset.libraryMetadata);metadata["instances"].push_back(instance("instance-b",{99}));preset.libraryMetadata=metadata.dump();
        require(SUCCEEDED(saveProbeState(path,preset)),"save isolated repeating-instance preset fixture");
        probe_test::NativeProbeHost host;host.start(path,SW_HIDE);const auto controls=host.controls();probe_test::settingsTab(controls,3);
        const auto instances=GetDlgItem(controls,HudPackQuickPanel::instanceListId);
        require(eventually([&]{return instances && IsWindowEnabled(instances) && SendMessageW(instances,LB_GETCOUNT,0,0)==2;}),
            "real preset panel distinguishes repeated asset instances");
        require(waitDurable(host),"preset fixture startup state is durable");const auto initial=host.scene();const auto initialBytes=bytes(path);
        selectRow(controls,instances,0,HudPackQuickPanel::instanceListId);
        check(eventually([&]{
            bool found=false;EnumChildWindows(controls,[](HWND child,LPARAM value)->BOOL {
                if (text(child).find(L"인스턴스 전체 객체 5개를 선택했습니다.")!=std::wstring::npos) *reinterpret_cast<bool*>(value)=true;return TRUE;
            },reinterpret_cast<LPARAM>(&found));return found;
        }),"real row selection includes inactive, ignored and managed Slot objects");
        check(host.scene().generation==initial.generation && bytes(path)==initialBytes,"whole-instance selection creates no save or history entry");
        const auto rejected=host.edit({{10},ProjectSetTransform{300,300,1},host.target(10)});
        check(rejected.code==E_ACCESSDENIED,"explicit instance descriptor blocks partial placement through native API");
        require(SUCCEEDED(host.edit({{10,11,20,21,30},ProjectSetActive{true}}).code),"native preset placement edit can target the complete owned set");
        require(SUCCEEDED(host.edit({{},ProjectUndo{},host.target(0)}).code),"native Undo restores preset placement");
        const auto restored=host.scene();
        check(!object(restored,30).transform.active && object(restored,99).transform.active,"preset Undo restores inactive member and preserves foreign instance");
        const auto afterUndo=host.edit({{10},ProjectSetTransform{300,300,1},host.target(10)});
        check(afterUndo.code==E_ACCESSDENIED,"explicit instance selection survives actual Undo scene installation");
        check(host.close(),"isolated preset selection host closes normally");
    }
}
void gifActivationCase(const std::filesystem::path& root) {
    const auto gif=root/L"source.gif",path=root/L"animation.bin";
    const unsigned char data[]{'G','I','F','8','9','a',1,0,1,0,0x80,0,0,255,0,0,0,255,0,
        0x21,0xff,11,'N','E','T','S','C','A','P','E','2','.','0',3,1,0,0,0,
        0x21,0xf9,4,4,5,0,0,0,0x2c,0,0,0,0,1,0,1,0,0,2,2,0x44,1,0,
        0x21,0xf9,4,4,15,0,0,0,0x2c,0,0,0,0,1,0,1,0,0,2,2,0x4c,1,0,0x3b};
    { std::ofstream out(gif,std::ios::binary); out.write(reinterpret_cast<const char*>(data),sizeof(data)); }
    const auto decoded=decodeImage(gif.wstring());
    require(decoded && decoded->animated() && decoded->frames.size()==2 &&
        decoded->frames[0].delayMs==50 && decoded->frames[1].delayMs==150 &&
        decoded->durationMs==200 && decoded->loopCount==0,
        "isolated GIF decodes as two infinite-loop frames with 50/150 ms timing");
    auto image=SceneObject::createImage(7);
    image.object={300,300,1};image.object.position=ObjectPosition::Normal;
    image.object.updateMs=0;
    image.basic.image->path=gif.wstring();image.basic.image->width=image.basic.image->height=40;
    image.basic.image->animation.emplace();image.basic.image->animation->playback.speed=1;
    ProbeState animation;animation.selectedId=7;animation.objects={saveObject(image)};
    require(SUCCEEDED(saveProbeState(path,animation)),"save isolated GIF fixture");
    const int priorFailures=failures;
    {
        App app; app.start(path); app.edit({7},ProjectSetActive{false});
        const auto before=app.commits(); Sleep(350);
        const auto after=app.commits();
        const bool visible=IsWindowVisible(app.surface)!=FALSE;
        std::cerr<<"GIF inactive observation: measurement=ON diagnostic="<<(before!=ULLONG_MAX)
            <<" surfaceVisible="<<visible<<" commitsStable="<<(after==before)
            <<" before="<<before<<" after="<<after<<'\n';
        check(before!=ULLONG_MAX && after==before && !visible,
            "inactive GIF stops actual composition commits");
        check(app.host.close(),"inactive GIF closes normally");
    }
    const auto dormant=loadProbeState(path);
    check(SUCCEEDED(dormant.code) && dormant.found && !object(dormant.state,7).transform.active,
        "inactive GIF state persists before restart");
    {
        App app; app.start(path);
        check(!IsWindowVisible(app.surface),"inactive GIF stays hidden after restart");
        app.edit({7},ProjectSetActive{true});
        const bool visible=eventually([&]{return IsWindowVisible(app.surface)!=FALSE;});
        const auto before=app.commits();
        const bool advanced=before!=ULLONG_MAX && visible && eventually([&]{return app.commits()>before;},1000);
        const auto after=app.commits();
        std::cerr<<"GIF reactivation observation: measurement=ON diagnostic="<<(before!=ULLONG_MAX)
            <<" surfaceVisible="<<visible<<" commitsAdvanced="<<advanced
            <<" before="<<before<<" after="<<after
            <<" frameDelaysMs="<<decoded->frames[0].delayMs<<','<<decoded->frames[1].delayMs
            <<" loopCount="<<decoded->loopCount<<'\n';
        check(before!=ULLONG_MAX,"reactivated GIF Commit counter is readable with measurement ON");
        check(visible,"reactivated GIF surface becomes visible after restart");
        check(advanced && after>before,"reactivation resumes actual GIF composition after restart");
        check(app.host.close(),"reactivated GIF closes normally");
    }
    if (failures==priorFailures) std::cout<<"PASS: isolated GIF activation resumes measured composition\n";
}
int promptInputCase() {
    WNDCLASSW kind{};
    kind.lpfnWndProc=DefWindowProcW;
    kind.hInstance=GetModuleHandleW(nullptr);
    kind.lpszClassName=L"WallpaperHUD.UpdateMsPromptInputTest";
    const auto registered=RegisterClassW(&kind);
    const auto owner=registered?CreateWindowExW(0,kind.lpszClassName,L"",WS_OVERLAPPED,
        0,0,1,1,nullptr,nullptr,kind.hInstance,nullptr):nullptr;
    const auto input=owner?CreateWindowExW(0,L"EDIT",L"",WS_CHILD|ES_AUTOHSCROLL,
        0,0,1,1,owner,nullptr,kind.hInstance,nullptr):nullptr;
    if (!input) {
        if (owner) DestroyWindow(owner);
        if (registered) UnregisterClassW(kind.lpszClassName,kind.hInstance);
        std::cerr<<"FAIL: isolated hidden UpdateMs input window\n";
        return 1;
    }
    const auto invalid=L"1000"+std::wstring(59,L' ')+L"x";
    SetWindowTextW(input,invalid.c_str());
    check(GetWindowTextLengthW(input)==static_cast<int>(invalid.size()) &&
        !project_update_ms_prompt::readValidInput(input,1),
        "UpdateMs prompt rejects invalid suffix beyond the former 63-character read");
    SetWindowTextW(input,L"1000");
    check(project_update_ms_prompt::readValidInput(input,1)==1000,
        "UpdateMs prompt accepts a valid 1000 ms value");
    DestroyWindow(owner);
    UnregisterClassW(kind.lpszClassName,kind.hInstance);
    std::cout<<"UpdateMs prompt input: "<<checks<<" checks, "<<failures<<" failures\n";
    return failures?1:0;
}
}
int wmain(int count,wchar_t** args) {
    using namespace hud;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (count==2 && std::wcscmp(args[1],L"--prompt-only")==0) return promptInputCase();
    const bool gifOnly=count>=4 && std::wcscmp(args[3],L"--gif-only")==0;
    const bool assetScriptsOnly=count>=4 && std::wcscmp(args[3],L"--asset-scripts-only")==0;
    const bool sceneTreeOnly=count>=4 && std::wcscmp(args[3],L"--scene-tree-only")==0;
    const bool dedicatedCase=gifOnly || assetScriptsOnly || sceneTreeOnly;
    const int evidenceArgument=dedicatedCase?4:3;
    const bool separateEvidence=count==evidenceArgument+2 &&
        std::wcscmp(args[evidenceArgument],L"--evidence-root")==0;
    if ((count!=(dedicatedCase?4:3) && !separateEvidence) ||
        FAILED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED))) return 1;
    try {
        std::optional<ExposedDesktop> desktopFixture;
        if (!assetScriptsOnly && !sceneTreeOnly) desktopFixture.emplace();
        auto project=std::filesystem::absolute(args[1]).parent_path();
        while (!std::filesystem::exists(project/L"CMakeLists.txt")) { const auto parent=project.parent_path(); require(parent!=project,"project root exists"); project=parent; }
        const auto evidenceRoot=separateEvidence?std::filesystem::absolute(args[evidenceArgument+1]):
            project/L"out/dev-live/sessions";
        const auto root=evidenceRoot/(L"editor-test-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64()));
        std::filesystem::create_directories(root);
        const auto bitmap=root/L"shared.bmp",statePath=root/L"state.bin";
        {
            BITMAPFILEHEADER file{}; file.bfType=0x4d42; file.bfOffBits=sizeof(file)+sizeof(BITMAPINFOHEADER); file.bfSize=file.bfOffBits+4;
            BITMAPINFOHEADER info{}; info.biSize=sizeof(info); info.biWidth=info.biHeight=1; info.biPlanes=1; info.biBitCount=32;
            const DWORD pixel=0xff2288cc; std::ofstream out(bitmap,std::ios::binary);
            out.write(reinterpret_cast<const char*>(&file),sizeof(file)); out.write(reinterpret_cast<const char*>(&info),sizeof(info)); out.write(reinterpret_cast<const char*>(&pixel),4);
        }
        if (assetScriptsOnly) assetScriptsCase(root);
        else if (gifOnly) gifActivationCase(root);
        else if (sceneTreeOnly) sceneTreeCase(root);
        else {
        sceneTreeCase(root);
        {
            const auto chooserState=root/L"click-action-ui.bin";
            auto source=SceneObject::create(80),target=SceneObject::create(81);
            target.basic.clickAction=LaunchAction{L"chooser-before"};
            ProbeState fixture;fixture.selectedId=target.id;
            fixture.objects={saveObject(source),saveObject(target)};
            require(SUCCEEDED(saveProbeState(chooserState,fixture)),"prepare isolated click action UI scene");
            App app;app.start(chooserState);probe_test::settingsTab(app.controls,0);app.host.inspect(target.id);
            require(eventually([&]{
                const auto button=GetDlgItem(app.controls,ProjectStatusPanel::clickEditId);
                return button && IsWindowVisible(button) && IsWindowEnabled(button);
            }),"click action component is available for the isolated target");
            {
                probe_test::ObjectProperties actionProperties(app.controls,ProjectStatusPanel::clickEditId);
                actionProperties.select(L"실행 전 확인");
                require(!actionProperties.toggleChecked(),"click action confirmation starts disabled");
                actionProperties.setToggle(true);
                require(actionProperties.toggleChecked() &&
                    !object(app.host.scene(),target.id).basic.clickAction->confirmBeforeRun,
                    "confirmation draft is unapplied before target selection");
                actionProperties.select(L"실행 유형");
                const auto choose=GetDlgItem(actionProperties.window,6106);
                require(choose && IsWindowVisible(choose) &&
                    text(choose)==L"유형/대상 선택…","click action type offers its native target chooser");
                require(focusOwnedEditor(actionProperties.window,actionProperties.list),
                    "focus click action editor before target selection");
                PostMessageW(choose,BM_CLICK,0,0);
                require(eventually([&]{return threadWindowClass(app.controls,L"#32768")!=nullptr;}),
                    "click action target menu opens on the isolated UI thread");
                clickLastMenuItem(actionProperties.window);
                const auto targetWindow=[&]{return threadWindowClass(app.controls,L"DMeloper.WallpaperHUD.ObjectAction");};
                require(eventually([&]{return targetWindow()!=nullptr;}),
                    "object target chooser opens from the real click action menu");
                PostMessageW(targetWindow(),WM_COMMAND,MAKEWPARAM(IDOK,BN_CLICKED),0);
                require(app.host.waitScene([&](const ProbeState& saved) {
                    const auto& action=object(saved,target.id).basic.clickAction;
                    return action && action->type==LaunchType::Object && !action->confirmBeforeRun;
                }),"target chooser commits only the selected action target");
                require(eventually([&]{return IsWindow(actionProperties.window) &&
                    !threadWindowClass(app.controls,L"DMeloper.WallpaperHUD.ObjectAction");}),
                    "click action editor resumes after target selection");
                actionProperties.select(L"실행 전 확인");
                require(actionProperties.toggleChecked(),
                    "unapplied confirmation draft survives the target chooser refresh");
                SendMessageW(GetDlgItem(actionProperties.window,6104),BM_CLICK,0,0);
                require(app.host.waitScene([&](const ProbeState& saved) {
                    const auto& action=object(saved,target.id).basic.clickAction;
                    return action && action->type==LaunchType::Object && action->confirmBeforeRun;
                }),"preserved confirmation draft remains applicable after target selection");
            }
            require(app.host.close(),"isolated click action UI scene closes normally");
            std::cout<<"PASS: isolated Click Action chooser draft persists and applies\n";
        }
        auto group=SceneObject::create(10); group.object={200,200,1}; group.object.position=ObjectPosition::Normal;
        auto a=SceneObject::createImage(11); a.object={0,0,1}; a.object.position=ObjectPosition::Normal;
        a.basic.image->path=bitmap.wstring(); a.basic.image->width=a.basic.image->height=40;
        auto b=a; b.id=12; b.object.x=320; b.object.y=200;
        auto c=b; c.id=13; c.object.x=440;
        ProbeState scene; scene.selectedId=11; scene.objects={saveObject(group),saveObject(a),saveObject(b),saveObject(c)}; scene.links={{10,11}};
        require(SUCCEEDED(saveProbeState(statePath,scene)),"prepare isolated hierarchy");
        {
            App app; app.start(statePath);
            // Establish a real durable edit before checking a byte-identical
            // no-op, independently of any startup image-import save.
            app.edit({11},ProjectSetDragEnabled{false});
            app.edit({11},ProjectSetDragEnabled{true});
            const auto savedNoop=app.edit({11},ProjectSetDragEnabled{true},probe_test::EditEffect::Unchanged);
            check(app.host.completion(savedNoop.receipt).durable,"byte-identical no-op has a matched native durable completion");
            const auto tree=GetDlgItem(app.controls,ProjectStatusPanel::treeId),details=GetDlgItem(app.controls,ProjectStatusPanel::detailsId);
            const auto properties=GetDlgItem(app.controls,ProjectStatusPanel::propertiesEditId);
            wchar_t detailKind[32]{};
            check(tree && TreeView_GetCount(tree)==4 && details &&
                GetClassNameW(details,detailKind,32) && std::wstring_view(detailKind)==L"Static" && properties,
                "project status owns a hierarchical tree, summary and properties button");
            bool removed=true;
            for (const auto id:{101,102,103,104,142,150,172,173,180,182}) removed=removed && !GetDlgItem(app.controls,id);
            check(removed,"removed object editors are absent from status UI");
            const auto before=app.host.scene(); const auto beforeBytes=bytes(statePath);
            app.host.inspect(11);
            check(probe_test::detailObject(app.controls)==11 &&
                probe_test::objectInfo(app.controls).find(L"ID: 11")!=std::wstring::npos,
                "tree inspection shows the actual child in copyable object information");
            app.host.inspect(13);
            check(probe_test::detailObject(app.controls)==13 &&
                probe_test::objectInfo(app.controls).find(L"ID: 13")!=std::wstring::npos,
                "tree inspection switches the copyable object information");
            SendMessageW(details,WM_KEYDOWN,VK_DELETE,0); SendMessageW(details,WM_KEYDOWN,VK_RETURN,0);
            check(app.host.scene().selectedId==before.selectedId && app.host.scene().generation==before.generation && bytes(statePath)==beforeBytes,
                "inspection and readonly keys do not select, edit or save the scene");
            app.edit({11},ProjectSetTransform{5,6,1});
            check(object(app.host.scene(),11).transform.x==5 && object(app.host.scene(),13).transform.x==440,
                "typed edits use explicit target IDs rather than the inspected row");
            app.edit({11},ProjectSetTransform{0,0,1});
            app.edit({11},ProjectSetPosition{ObjectPosition::Topmost});
            check(object(app.host.scene(),10).transform.position==ObjectPosition::Normal &&
                object(app.host.scene(),11).transform.position==ObjectPosition::Topmost,
                "child Position edit preserves the parent's independent host setting");
            check(eventually([&] {
                const auto topmost=app.host.find(L"DMeloper.WallpaperHUD.ImageProbe.Topmost");
                if (!topmost || !IsWindowVisible(topmost)) return false;
                auto center=app.point(200,200);
                if (!ScreenToClient(topmost,&center)) return false;
                const auto region=CreateRectRgn(0,0,0,0);
                if (!region) return false;
                const bool visible=GetWindowRgn(topmost,region)!=ERROR && PtInRegion(region,center.x,center.y);
                DeleteObject(region);
                return visible;
            }),"active child Topmost edit displays its pixels in the Topmost HWND region");
            app.edit({11},ProjectSetPosition{ObjectPosition::Normal});
            app.edit({11,12},ProjectSetDragEnabled{false});
            app.edit({11,12},ProjectSetDragEnabled{true});
            const auto selectionNoop=app.edit({11,12},ProjectSetDragEnabled{true},probe_test::EditEffect::Unchanged);
            check(app.host.completion(selectionNoop.receipt).durable,"multi-target byte-identical no-op has a matched native durable completion");
            clickTree(app.host,tree,10);
            require(eventually([&]{return probe_test::detailObject(app.controls)==10 &&
                text(GetDlgItem(app.controls,ProjectStatusPanel::propertiesEditId))==L"객체 속성 편집";}),
                "root object properties are ready for the object picker");
            {
                probe_test::ObjectProperties properties(app.controls);
                properties.select(L"부모 객체 ID (비우면 부모 없음)");
                require(text(properties.input).empty(),"root starts without a parent ID");
                const auto pick=GetDlgItem(properties.window,6106);
                require(pick && (GetWindowLongPtrW(pick,GWL_STYLE)&WS_VISIBLE) && IsWindowEnabled(pick),
                    "parent field offers the object picker");
                const auto beforePick=app.host.scene();
                require(std::find(beforePick.links.begin(),beforePick.links.end(),ObjectLink{10,11})!=beforePick.links.end(),
                    "object 11 is a descendant excluded from parent candidates");
                SendMessageW(pick,BM_CLICK,0,0);
                auto picker=objectPicker(properties.window);
                require(picker,"parent picker opens from the selected field");
                auto list=GetDlgItem(picker,6202);
                require(list,"parent picker has a candidate list");
                std::vector<ObjectId> candidates;
                for (int row=0;row<ListView_GetItemCount(list);++row) candidates.push_back(pickerRowId(list,row));
                check(std::find(candidates.begin(),candidates.end(),10)==candidates.end() &&
                    std::find(candidates.begin(),candidates.end(),11)==candidates.end() &&
                    std::find(candidates.begin(),candidates.end(),12)!=candidates.end(),
                    "parent picker excludes self and descendant but offers a separate root");
                SendMessageW(GetDlgItem(picker,6204),BM_CLICK,0,0);
                check(!IsWindow(picker) && text(properties.input).empty() &&
                    app.host.scene().generation==beforePick.generation && app.host.scene().links==beforePick.links,
                    "canceling the parent picker preserves the draft and scene");
                SendMessageW(pick,BM_CLICK,0,0);
                picker=objectPicker(properties.window);
                require(picker && (list=GetDlgItem(picker,6202)),"parent picker reopens after cancellation");
                int targetRow=-1;
                for (int row=0;row<ListView_GetItemCount(list);++row)
                    if (pickerRowId(list,row)==12) {targetRow=row;break;}
                require(targetRow>=0,"separate root remains an eligible parent");
                ListView_SetItemState(list,targetRow,LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);
                const auto choose=GetDlgItem(picker,6203);
                require(choose && IsWindowEnabled(choose),"valid parent can be explicitly chosen");
                SendMessageW(choose,BM_CLICK,0,0);
                require(!IsWindow(picker),"choosing a parent closes the picker");
                check(app.host.waitScene([](const ProbeState& saved) {
                    return std::find(saved.links.begin(),saved.links.end(),ObjectLink{12,10})!=saved.links.end();
                }) && text(properties.input)==L"12",
                    "picker applies the chosen parent through the typed edit and updates its field");
            }
            app.edit({10,11,12,13},ProjectRemoveObjects{});
            check(app.host.scene().objects.empty() && TreeView_GetCount(tree)==0,"native batch delete leaves a real empty readonly scene");
            check(app.host.close(),"empty scene closes after ordinary save");
        }
        const auto output=root/L"slot-launch.bin";
        {
            App app; app.start(statePath);
            check(app.host.scene().objects.empty(),"empty scene survives restart");
            probe_test::settingsTab(app.controls,0);
            app.edit({},ProjectCreateObject{ComponentType::Slot});
            const auto created=app.host.scene(); const auto slot=created.selectedId;
            require(created.objects.size()==1 && slot>13 && object(created,slot).custom.slot && created.links.empty(),
                "native slot creation leaves an empty slot");
            app.edit({},ProjectCreateObject{ComponentType::Item,slot});
            const auto item=app.host.scene().selectedId;
            require(item>slot && object(app.host.scene(),item).custom.item,"item creation attaches to an existing slot");
            app.host.inspect(item);
            {
                probe_test::ObjectProperties itemProperties(app.controls,ProjectStatusPanel::itemEditId);
                itemProperties.select(L"실행 객체 이름");
                SetWindowTextW(itemProperties.input,L"검토 😶");
                SendMessageW(GetDlgItem(itemProperties.window,6104),BM_CLICK,0,0);
                require(app.host.waitScene([&](const ProbeState& saved) {
                    return object(saved,item).custom.item && object(saved,item).custom.item->name==L"검토 😶";
                }),"item name editor applies the separate component name");
            }
            app.host.inspect(slot);
            LaunchAction action{L"\""+std::filesystem::absolute(args[2]).wstring()+L"\" --capture \""+output.wstring()+L"\" slot-ui"};
            app.edit({item},ProjectSetClickAction{action});
            check(object(app.host.scene(),item).basic.clickAction &&
                object(app.host.scene(),item).basic.clickAction->path.find(L"slot-ui")!=std::wstring::npos,
                "click action API edits its exact item despite status selection");
            std::vector<RECT> icons; require(desktopIconExclusions(findDesktopSurfaceParent(false),icons),"read icon exclusions for owned fixture");
            MONITORINFO monitor{sizeof(monitor)}; GetMonitorInfoW(MonitorFromPoint({0,0},MONITOR_DEFAULTTOPRIMARY),&monitor);
            RECT controller{}; GetWindowRect(app.controls,&controller);
            DWORD explorerPid{}; GetWindowThreadProcessId(GetShellWindow(),&explorerPid);
            std::optional<POINT> safe;
            for (int y=monitor.rcWork.top+120;y<monitor.rcWork.bottom-120 && !safe;y+=120)
                for (int x=(monitor.rcWork.left+monitor.rcWork.right)/2;x<monitor.rcWork.right-80 && !safe;x+=100) {
                    const RECT cell{x-45,y-45,x+45,y+45}; RECT overlap{};
                    if (IntersectRect(&overlap,&cell,&controller)) continue;
                    DWORD owner{}; GetWindowThreadProcessId(WindowFromPoint({x,y}),&owner);
                    if (owner!=GetCurrentProcessId() && owner!=explorerPid) continue;
                    if (std::none_of(icons.begin(),icons.end(),[&](const auto& icon){RECT overlap{}; return IntersectRect(&overlap,&cell,&icon)!=FALSE;})) safe=POINT{x,y};
                }
            require(safe.has_value(),"clear slot fixture location");
            const double factor=GetDpiForWindow(app.surface)/96.0;
            const double x=(safe->x-monitor.rcMonitor.left)/factor,y=(monitor.rcMonitor.bottom-safe->y)/factor;
            app.edit({slot},ProjectSetTransform{x,y,1});
            require(eventually([&]{return WindowFromPoint(*safe)==app.overlay;}),"normal slot fixture uses its actual desktop input proxy");
            app.click(x,y); check(eventually([&]{return std::filesystem::exists(output);}),"normal slot click launches its configured owned fixture");
            app.edit({slot},ProjectSetOrderInLayer{23}); app.edit({slot},ProjectSetPosition{ObjectPosition::Topmost});
            app.edit({slot},ProjectSetActive{false});
            check(!IsWindowVisible(app.surface) && !IsWindowVisible(app.host.find(L"DMeloper.WallpaperHUD.ImageProbe.Topmost")),"inactive slot hides its image and item across hosts");
            app.edit({slot},ProjectSetActive{true});
            check(IsWindowVisible(app.host.find(L"DMeloper.WallpaperHUD.ImageProbe.Topmost")),"reactivating a slot restores the inherited topmost host");
            check(app.host.close(),"slot properties and child action save normally");
            const auto saved=loadProbeState(statePath);
            check(SUCCEEDED(saved.code) && object(saved.state,slot).transform.active && object(saved.state,slot).transform.position==ObjectPosition::Topmost &&
                object(saved.state,slot).transform.loadOrder==23 && object(saved.state,item).basic.clickAction &&
                object(saved.state,item).basic.clickAction->path==action.path &&
                object(saved.state,item).custom.item && object(saved.state,item).custom.item->name==L"검토 😶",
                "typed slot and item name edits persist together");
        }
        gifActivationCase(root);
        {
            const auto path=root/L"clock-text-ui.bin";
            auto clock=SceneObject::create(83);
            clock.basic.text=TextComponent{};
            clock.custom.clockText=ClockTextComponent{};
            clock.object.updateMs=1000;
            ProbeState fixture;fixture.selectedId=clock.id;fixture.objects={saveObject(clock)};
            require(SUCCEEDED(saveProbeState(path,fixture)),"prepare isolated clock text editor scene");
            App app;app.start(path);probe_test::settingsTab(app.controls,0);app.host.inspect(clock.id);
            const auto edit=GetDlgItem(app.controls,ProjectStatusPanel::clockTextEditId);
            const auto detail=probe_test::objectInfo(app.controls);
            const bool clockAvailable=edit && IsWindowVisible(edit) && IsWindowEnabled(edit) &&
                text(edit)==L"시계 텍스트" &&
                detail.find(L"시계 텍스트\r\n24시 체계: ")!=std::wstring::npos;
            if (!clockAvailable)
                std::cerr<<"Clock editor diagnostic: hwnd="<<edit
                    <<" visible="<<(edit?IsWindowVisible(edit):FALSE)
                    <<" enabled="<<(edit?IsWindowEnabled(edit):FALSE)
                    <<" caption="<<(edit?probe_test::utf8(text(edit)):"unavailable")
                    <<" detail="<<probe_test::utf8(detail)<<'\n';
            require(clockAvailable,"clock text detail and editor are available");
            {
                probe_test::ObjectProperties properties(app.controls,ProjectStatusPanel::clockTextEditId);
                properties.select(L"24시 체계");
                check(!properties.toggleChecked(),"clock text editor shows the saved 12-hour default");
                properties.setToggle(true);
                check(properties.toggleChecked() &&
                    !app.host.scene().objects.front().custom.clockText->use24Hour,
                    "clock text hour-mode checkbox stays a draft until Apply");
            }
            probe_test::editField(app.controls,L"24시 체계: ",L"1");
            require(app.host.waitScene([&](const ProbeState& saved) {
                const auto& value=object(saved,clock.id).custom.clockText;
                return value && value->use24Hour && value->showAmPm;
            }),"clock text hour mode reaches durable scene state before the next UI edit");
            probe_test::editField(app.controls,L"오전·오후 표시: ",L"0");
            require(app.host.waitScene([&](const ProbeState& saved) {
                const auto& value=object(saved,clock.id).custom.clockText;
                return value && value->use24Hour && !value->showAmPm;
            }),"clock text edits reach durable scene state");
            app.edit({},ProjectUndo{});
            check(object(app.host.scene(),clock.id).custom.clockText->use24Hour &&
                object(app.host.scene(),clock.id).custom.clockText->showAmPm,
                "one clock text Undo restores the AM/PM option");
            app.edit({},ProjectRedo{});
            check(app.host.close(),"clock text editor closes normally");
            const auto saved=loadProbeState(path);
            check(SUCCEEDED(saved.code) && saved.found && object(saved.state,clock.id).custom.clockText &&
                object(saved.state,clock.id).custom.clockText->use24Hour &&
                !object(saved.state,clock.id).custom.clockText->showAmPm,
                "clock text options survive the native save and restart boundary");
        }
        {
            const auto path=root/L"batch-ui.bin";
            auto highlight=SceneObject::createImage(60);
            highlight.name=L"A";
            highlight.basic.hoverReceive=HoverReceiveComponent{HoverReceiveKind::HoverDisplay,HoverDisplayMode::FollowHoveredObject};
            highlight.object.x=80;highlight.object.position=ObjectPosition::Normal;
            highlight.object.active=false;highlight.object.leftClickAllowed=highlight.object.dragAllowed=highlight.object.rightClickAllowed=false;
            highlight.basic.image->path=bitmap.wstring();highlight.basic.image->width=highlight.basic.image->height=40;
            auto slot=SceneObject::createSlot(61);
            slot.object.x=450;slot.object.y=300;slot.object.position=ObjectPosition::Normal;
            slot.basic.hoverSend=HoverSendComponent{{60}};
            auto first=SceneObject::create(70);
            first.basic.text=TextComponent{};first.basic.text->sizeMode=TextSizeMode::Fixed;
            first.basic.text->width=64;first.basic.text->height=64;
            first.object={200,250,1};first.object.width=64;first.object.height=64;first.object.sizeExplicit=true;
            first.object.position=ObjectPosition::Normal;
            auto second=SceneObject::create(71);
            second.basic.text=TextComponent{};second.basic.text->sizeMode=TextSizeMode::Fixed;
            second.basic.text->width=96;second.basic.text->height=64;
            second.object={300,250,1};second.object.width=96;second.object.height=64;second.object.sizeExplicit=true;
            second.object.position=ObjectPosition::Normal;
            ProbeState fixture;fixture.selectedId=60;
            for (const auto& value:{highlight,slot,first,second}) fixture.objects.push_back(saveObject(value));
            require(SUCCEEDED(saveProbeState(path,fixture)),"save isolated multi-selection UI scene");
            App app;app.start(path);
            require(app.host.waitScene([&](const ProbeState& saved) {
                return object(saved,70).transform.width==64 && object(saved,71).transform.width==96 &&
                    object(saved,70).basic.text && object(saved,71).basic.text &&
                    object(saved,70).basic.text->sizeMode==TextSizeMode::Fixed &&
                    object(saved,71).basic.text->sizeMode==TextSizeMode::Fixed;
            }),"isolated text widths remain distinct after native preparation");
            app.host.inspect(70);
            require(probe_test::fieldNumber(app.controls,L"너비: ")==64 &&
                probe_test::objectInfo(app.controls).find(L"\r\n너비: 64")!=std::wstring::npos,
                "first object's properties and copyable information retain Fixed width 64");
            app.host.inspect(71);
            require(probe_test::fieldNumber(app.controls,L"너비: ")==96 &&
                probe_test::objectInfo(app.controls).find(L"\r\n너비: 96")!=std::wstring::npos,
                "second object's properties and copyable information retain Fixed width 96");
            const auto tree=GetDlgItem(app.controls,ProjectStatusPanel::treeId);
            app.host.inspect(60);
            require(eventually([&]{return IsWindowVisible(GetDlgItem(app.controls,ProjectStatusPanel::hoverReceiveEditId));}),
                "hover receiver component is available in the isolated project tree");
            {
                probe_test::ObjectProperties receiver(app.controls,ProjectStatusPanel::hoverReceiveEditId);
                receiver.select(L"종류 (수신만/호버 표시/슬롯 아이템 텍스트 표시)");
                check(text(receiver.input)==L"hover-display","hover receiver kind is shown in its own editor");
                receiver.select(L"표시 방식 (호버 객체 따라가기/제자리 표시)");
                check(text(receiver.input)==L"follow-hovered","hover receiver mode is shown in its own editor");
                SetWindowTextW(receiver.input,L"제자리 표시");
                SendMessageW(GetDlgItem(receiver.window,6104),BM_CLICK,0,0);
                require(app.host.waitScene([&](const ProbeState& saved) {
                    return object(saved,60).basic.hoverReceive &&
                        object(saved,60).basic.hoverReceive->mode==HoverDisplayMode::Fixed;
                }),"hover receiver mode editor applies its own component setting");
            }
            clickTree(app.host,tree,70,true);
            check(eventually([&]{return app.host.details().find(L"선택한 객체 2개")!=std::wstring::npos;}),
                "Ctrl multi-selection includes the hover receiver and text object");
            clickTree(app.host,tree,70,true);
            check(eventually([&]{return probe_test::detailObject(app.controls)==60;}),
                "return to single hover receiver restores its component detail");
            app.host.inspect(61);
            {
                probe_test::ObjectProperties sender(app.controls,ProjectStatusPanel::hoverSendEditId);
                sender.select(L"호버 호출 대상 ID (쉼표로 여러 개 입력, 비우면 없음)");
                check(text(sender.input)==L"60","slot sender shows its receiver ID");
            }

            app.host.inspect(70);clickTree(app.host,tree,71,true);
            const auto commonButton=GetDlgItem(app.controls,ProjectStatusPanel::propertiesEditId);
            require(eventually([&]{return app.host.details().find(L"선택한 객체 2개")!=std::wstring::npos &&
                text(commonButton)==L"공통 객체 속성 편집" && IsWindowEnabled(commonButton);}),
                "Ctrl multi-selection refreshes the common properties action");
            auto firstBorder=app.point(200,250),secondBorder=app.point(300,250);
            const auto dpi=static_cast<int>(GetDpiForWindow(app.surface));
            firstBorder.x-=MulDiv(64,dpi,96)/2+2;
            secondBorder.x-=MulDiv(96,dpi,96)/2+2;
            check(eventually([&]{return regionAt(app.surface,firstBorder) && regionAt(app.surface,secondBorder);}),
                "both project tree selections appear as real screen borders");
            {
                probe_test::ObjectProperties common(app.controls);
                require(text(common.window).find(L"공통 객체 속성 편집")!=std::wstring::npos,
                    "Ctrl multi-selection opens common object properties");
                common.select(L"너비");
                check(text(common.input)==L"<혼합 값>","common width input identifies mixed values");
                SendMessageW(common.input,WM_SETTEXT,0,reinterpret_cast<LPARAM>(L"180"));
                const auto apply=GetDlgItem(common.window,6104);
                require(apply && IsWindowEnabled(apply),"common width can be applied");
                SendMessageW(apply,BM_CLICK,0,0);
                require(probe_test::windowText(common.hint).starts_with(L"적용됨"),
                    "common width apply receives native acceptance");
            }
            require(app.host.waitScene([&](const ProbeState& saved) {
                return object(saved,70).transform.width==180 && object(saved,71).transform.width==180 &&
                    object(saved,70).basic.text->sizeMode==TextSizeMode::Fixed &&
                    object(saved,71).basic.text->sizeMode==TextSizeMode::Fixed;
            }),"one common field commit updates both selected text objects");
            app.edit({},ProjectUndo{});
            check(object(app.host.scene(),70).transform.width==64 && object(app.host.scene(),71).transform.width==96,
                "one scene Undo restores both different widths from the batch edit");
            clickTree(app.host,tree,70);
            clickTree(app.host,tree,71,false,true);
            check(eventually([&]{return app.host.details().find(L"선택한 객체 2개")!=std::wstring::npos;}),
                "Shift range selects both visible text rows");
            clickTree(app.host,tree,70);
            require(eventually([&]{return probe_test::detailObject(app.controls)==70 &&
                text(commonButton)==L"객체 속성 편집" && IsWindowEnabled(commonButton);}),
                "returning to one row refreshes its object properties action");
            check(eventually([&]{return !regionAt(app.surface,secondBorder);}),
                "removing a project tree selection clears only that screen border");
            check(probe_test::detailObject(app.controls)==70 &&
                probe_test::objectInfo(app.controls).find(L"ID: 70")!=std::wstring::npos,
                "returning to a single row restores its properties and copyable information");
            clickTree(app.host,tree,71,true);
            const auto fontCombo=GetDlgItem(app.controls,ProjectStatusPanel::systemFontId);
            require(eventually([&]{return IsWindowVisible(fontCombo) && SendMessageW(fontCombo,CB_GETCOUNT,0,0)>1;}),
                "multi-text selection exposes installed-font dropdown");
            check((GetWindowLongPtrW(fontCombo,GWL_STYLE)&CBS_DROPDOWNLIST)==CBS_DROPDOWNLIST,
                "installed font selector is a non-editable dropdown");
            std::wstring chosenFamily;int chosenIndex{};
            for (int index=1;index<SendMessageW(fontCombo,CB_GETCOUNT,0,0);++index) {
                const auto length=SendMessageW(fontCombo,CB_GETLBTEXTLEN,index,0);
                if (length<0) continue;
                std::wstring family(static_cast<std::size_t>(length)+1,L'\0');
                SendMessageW(fontCombo,CB_GETLBTEXT,index,reinterpret_cast<LPARAM>(family.data()));
                family.resize(static_cast<std::size_t>(length));
                if (family!=L"Segoe UI") {chosenFamily=std::move(family);chosenIndex=index;break;}
            }
            require(chosenIndex>0,"isolated installed font differs from default");
            SendMessageW(fontCombo,CB_SETCURSEL,chosenIndex,0);
            SendMessageW(app.controls,WM_COMMAND,MAKEWPARAM(ProjectStatusPanel::systemFontId,CBN_SELENDOK),
                reinterpret_cast<LPARAM>(fontCombo));
            require(app.host.waitScene([&](const ProbeState& saved) {
                return object(saved,70).basic.text && object(saved,71).basic.text &&
                    object(saved,70).basic.text->font.family==chosenFamily && object(saved,71).basic.text->font.family==chosenFamily;
            }),"installed font selection commits both text components");
            const auto fontGeneration=app.host.scene().generation;
            require(app.host.focus(fontCombo),"focus installed-font dropdown on native UI thread");
            controlZ();
            check(app.host.waitScene([&](const ProbeState& saved) {
                return saved.generation>fontGeneration && object(saved,70).basic.text && object(saved,71).basic.text &&
                    object(saved,70).basic.text->font.family==L"Segoe UI" &&
                    object(saved,71).basic.text->font.family==L"Segoe UI";
            }),"Ctrl+Z from dropdown restores both text objects in one scene Undo");

            clickTree(app.host,tree,70);
            require(eventually([&]{return probe_test::detailObject(app.controls)==70 &&
                text(commonButton)==L"객체 속성 편집" && IsWindowEnabled(commonButton);}),
                "single object properties are ready after leaving the batch font selection");
            {
                probe_test::ObjectProperties properties(app.controls);
                properties.select(L"너비");
                const auto input=properties.input;
                const auto original=text(input);
                require(original==L"64","isolated object property retains width after scene Undo");
                const auto beforeInput=app.host.scene().generation;
                SendMessageW(input,EM_SETSEL,original.size(),original.size());
                SendMessageW(input,EM_REPLACESEL,TRUE,reinterpret_cast<LPARAM>(L"추가"));
                require(text(input)!=original,"property EDIT has an undoable local change");
                require(focusOwnedEditor(properties.window,input),"focus the owned property EDIT");
                controlZ();
                check(eventually([&]{return text(input)==original;}) && app.host.scene().generation==beforeInput,
                    "Ctrl+Z inside the property EDIT uses text undo and leaves scene history alone");
                PostMessageW(input,WM_KEYDOWN,VK_ESCAPE,1);
                require(eventually([&]{return !IsWindow(properties.window);}),"Escape closes the restored property draft");
            }
            check(app.host.close(),"isolated multi-selection UI fixture closes normally");
            const auto savedHover=loadProbeState(path);
            check(SUCCEEDED(savedHover.code) && savedHover.found && object(savedHover.state,60).basic.hoverReceive &&
                object(savedHover.state,60).basic.hoverReceive->mode==HoverDisplayMode::Fixed &&
                object(savedHover.state,61).basic.hoverSend &&
                object(savedHover.state,61).basic.hoverSend->targetIds==std::vector<ObjectId>{60},
                "hover send and receive UI settings persist after normal close");
        }
        {
            const auto path=root/L"component-layout.bin";
            auto first=SceneObject::createImage(90);
            first.name=L"Layout first";
            first.object.x=160;first.object.y=260;first.object.position=ObjectPosition::Normal;
            first.basic.image->path=bitmap.wstring();
            first.basic.text=TextComponent{};
            first.basic.rectangle=RectangleComponent{};
            first.basic.clickAction=LaunchAction{L"layout"};
            first.basic.outline=OutlineComponent{};
            first.basic.hoverSend=HoverSendComponent{};
            first.basic.hoverReceive=HoverReceiveComponent{};
            first.basic.animation=AnimationComponent{};
            auto second=first;second.id=91;second.name=L"Layout second";second.object.x=340;
            ProbeState fixture;fixture.selectedId=90;
            fixture.objects={saveObject(first),saveObject(second)};
            require(SUCCEEDED(saveProbeState(path,fixture)),"save isolated dense component layout scene");
            App app;app.start(path);probe_test::settingsTab(app.controls,0);app.host.inspect(90);
            clickTree(app.host,GetDlgItem(app.controls,ProjectStatusPanel::treeId),91,true);
            require(eventually([&]{return app.host.details().find(L"선택한 객체 2개")!=std::wstring::npos;}),
                "dense component rows share a real multi-selection");
            const auto batchImage=GetDlgItem(app.controls,ProjectStatusPanel::batchImageFileId);
            const auto batchFont=GetDlgItem(app.controls,ProjectStatusPanel::fontFileId);
            const auto animation=GetDlgItem(app.controls,ProjectStatusPanel::animationEditId);
            require(batchImage && batchFont && animation && IsWindowVisible(batchImage) &&
                IsWindowVisible(batchFont) && IsWindowVisible(animation),
                "dense multi-selection exposes image, font and animation actions");
            RECT imageBounds{},fontBounds{},overlap{};
            require(GetWindowRect(batchImage,&imageBounds) && GetWindowRect(batchFont,&fontBounds),
                "read dense component action bounds");
            check(!IntersectRect(&overlap,&imageBounds,&fontBounds),
                "batch image and font actions have separate hit areas with eight common basic components");
            app.host.inspect(90);
            {
                probe_test::ObjectProperties animationProperties(app.controls,ProjectStatusPanel::animationEditId);
                animationProperties.select(L"값 변화 지속 (ms, 0 이상)");
                SetWindowTextW(animationProperties.input,L"400");
                SendMessageW(GetDlgItem(animationProperties.window,6104),BM_CLICK,0,0);
                require(app.host.waitScene([&](const ProbeState& saved) {
                    return object(saved,90).basic.animation && object(saved,90).basic.animation->value.durationMs==400;
                }),"animation component editor applies the 400 ms value transition duration");
            }
            check(app.host.close(),"dense component layout fixture closes normally");
            const auto saved=loadProbeState(path);
            check(SUCCEEDED(saved.code) && saved.found && object(saved.state,90).basic.animation &&
                object(saved.state,90).basic.animation->value.durationMs==400,
                "animation editor result is durable after normal close");
        }
        }
    } catch (const std::exception& error) { check(false,error.what()); }
      catch (...) { check(false,"unexpected native editor fixture failure"); }
    CoUninitialize(); std::cout<<(failures?"FAILED":"PASS")<<": "<<checks<<" readonly status/native API/input/activity checks\n"; return failures?1:0;
}
