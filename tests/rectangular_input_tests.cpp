#include <windows.h>
#include <windowsx.h>
#include <shlobj.h>
#include <shldisp.h>
#include <wrl/client.h>
#include "native/domains/persistence/probe_state.hpp"
#include "native/dev_session.hpp"
#include "native/domains/rendering/image_regions.hpp"
#include "native/domains/rendering/scene_presentation.hpp"
#include "native/domains/scene/input_system.hpp"
#include "native_probe_host.hpp"
#include "third_party/nlohmann/json.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <new>
#include <numeric>
#include <stdexcept>
#include <utility>

namespace {
using namespace hud;
using Json=nlohmann::json;
unsigned checks{};
void require(bool value,const char* reason) { ++checks; if (!value) throw std::runtime_error(reason); }
template<class F> bool eventually(F condition,unsigned timeout=5000) {
    const auto until=GetTickCount64()+timeout;
    do { if (condition()) return true; Sleep(20); } while (GetTickCount64()<until);
    return false;
}
HWND findWindow(DWORD pid,const wchar_t* kind) {
    struct Search { DWORD pid; const wchar_t* kind; HWND result{}; } search{pid,kind};
    EnumWindows([](HWND window,LPARAM data)->BOOL {
        auto& search=*reinterpret_cast<Search*>(data); DWORD owner{}; wchar_t kind[128]{};
        GetWindowThreadProcessId(window,&owner); GetClassNameW(window,kind,128);
        if (owner==search.pid && std::wstring_view(kind)==search.kind) search.result=window;
        return TRUE;
    },reinterpret_cast<LPARAM>(&search));
    return search.result;
}
bool ownedInput(HWND window,DWORD pid,const wchar_t* expected) {
    DWORD owner{}; wchar_t kind[128]{}; GetWindowThreadProcessId(window,&owner); GetClassNameW(window,kind,128);
    return owner==pid && std::wstring_view(kind)==expected;
}
bool pointInRegion(HWND window,POINT point) {
    const auto region=CreateRectRgn(0,0,0,0); if (!region) return false;
    RECT bounds{}; const auto code=GetWindowRgn(window,region); GetWindowRect(window,&bounds);
    const bool included=code!=ERROR && PtInRegion(region,point.x-bounds.left,point.y-bounds.top);
    DeleteObject(region); return included;
}
struct ExposedDesktop {
    Microsoft::WRL::ComPtr<IShellDispatch2> shell;
    ExposedDesktop() {
        if (FAILED(CoCreateInstance(CLSID_Shell,nullptr,CLSCTX_INPROC_SERVER|CLSCTX_LOCAL_SERVER,IID_PPV_ARGS(&shell))) ||
            FAILED(shell->MinimizeAll())) throw std::runtime_error("expose isolated desktop input fixture");
    }
    ~ExposedDesktop() { if (shell) shell->UndoMinimizeALL(); }
};
std::string utf8(std::wstring_view value) {
    if (value.empty()) return {};
    const auto count=WideCharToMultiByte(CP_UTF8,0,value.data(),int(value.size()),nullptr,0,nullptr,nullptr);
    std::string result(count,'\0'); WideCharToMultiByte(CP_UTF8,0,value.data(),int(value.size()),result.data(),count,nullptr,nullptr);
    return result;
}
struct App {
    probe_test::NativeProbeHost host;
    DWORD pid{GetCurrentProcessId()}; HWND controls{};
    void start(const std::filesystem::path&,const std::filesystem::path& state) {
        host.start(state); controls=host.controls();
    }
    void ready() { require(eventually([&] { return SendMessageW(controls,devReadyQuery,0,0)==1; }),"native command completes"); }
    void move(Point point) {
        ready();
        const auto result=host.edit({{101},ProjectSetTransform{point.x,point.y,1}});
        require(SUCCEEDED(result.code),"native API positions front image");
        const auto background=host.edit({{102},ProjectSetTransform{point.x,point.y,1}});
        require(SUCCEEDED(background.code),"native API positions the rear rectangle"); ready();
    }
    bool close() { return host.close(); }
};
constexpr unsigned char holePng[]={
    0x89,0x50,0x4e,0x47,0x0d,0x0a,0x1a,0x0a,0x00,0x00,0x00,0x0d,0x49,0x48,0x44,0x52,0x00,0x00,0x00,0x03,0x00,0x00,0x00,0x03,0x08,0x06,0x00,0x00,0x00,0x56,0x28,0xb5,0xbf,0x00,0x00,0x00,0x16,0x49,0x44,0x41,0x54,0x78,0x9c,0x63,0x50,0xea,0x38,0xf3,0x1f,0x86,0x19,0xa0,0x0c,0x06,0x64,0x0e,0x18,0x03,0x00,0x90,0xa4,0x15,0x1f,0xee,0xd2,0x6d,0x67,0x00,0x00,0x00,0x00,0x49,0x45,0x4e,0x44,0xae,0x42,0x60,0x82};
constexpr unsigned char transparentPng[]={
    0x89,0x50,0x4e,0x47,0x0d,0x0a,0x1a,0x0a,0x00,0x00,0x00,0x0d,0x49,0x48,0x44,0x52,0x00,0x00,0x00,0x03,0x00,0x00,0x00,0x03,0x08,0x06,0x00,0x00,0x00,0x56,0x28,0xb5,0xbf,0x00,0x00,0x00,0x11,0x49,0x44,0x41,0x54,0x78,0x9c,0x63,0x50,0xea,0x38,0xc3,0x00,0xc3,0x0c,0x38,0x39,0x00,0x01,0x34,0x0d,0x27,0xc1,0x6e,0x5e,0xe2,0x00,0x00,0x00,0x00,0x49,0x45,0x4e,0x44,0xae,0x42,0x60,0x82};

void pointerPolicies() {
    const Screen screen{{0,0,1280,720},96};
    auto parent=SceneObject::create(7001);parent.basic.rectangle.emplace();
    parent.object={480,360,1};setObjectSize(parent,160,120);
    parent.object.loadOrder=10;
    parent.object.leftClickAllowed=parent.object.dragAllowed=parent.object.rightClickAllowed=true;
    auto child=SceneObject::create(7002);child.basic.rectangle.emplace();
    child.object={0,0,1};setObjectSize(child,64,64);
    child.object.leftClickAllowed=child.object.dragAllowed=child.object.rightClickAllowed=true;
    std::vector<SceneObject> objects{parent,child};
    ObjectGraph graph;graph.add(7001);graph.add(7002);graph.connect(7001,7002);
    SceneCache cache;ScenePresentation presentation;
    std::shared_ptr<const TransformMap> world;
    const auto refresh=[&] {
        cache.invalidateObjects();world=cache.activeWorld(objects,graph);
        require(bool(world),"pointer policy fixture has valid hierarchy transforms");
        cache.renderOrder(objects,graph,screen);
        presentation.synchronize(objects,graph,cache,*world,{},ScenePresentation::Clock::time_point{});
    };
    const auto point=screen.toPixels({480,360});
    const auto hit=[&](PointerTarget purpose) {
        return InputSystem::hitPresentedTarget(objects,graph,cache,presentation,screen,world.get(),point,purpose);
    };
    refresh();
    auto resolved=hit(PointerTarget::LeftClick);
    require(resolved && objects[resolved->target].id==7001,"an allowed covering ancestor wins over its child");
    objects[0].object.leftClickAllowed=false;refresh();
    resolved=hit(PointerTarget::LeftClick);
    require(resolved && objects[resolved->target].id==7002,"denied ancestor left click passes to its allowed child");
    resolved=hit(PointerTarget::RightClick);
    require(resolved && objects[resolved->target].id==7001,"right click independently selects the allowed covering parent");
    resolved=hit(PointerTarget::Drag);
    require(resolved && objects[resolved->target].id==7002,"left-click denial passes the child its own drag input");
    objects[0].object.leftClickAllowed=true;refresh();
    const auto& indices=cache.hierarchy(objects,graph).indices;
    const auto normalDrag=resolveDragTarget(objects,graph,indices,7001,{InteractionMode::Normal});
    require(normalDrag.kind==DragKind::None && objects[0].object.dragEnabled,
        "normal mode prevents movement without changing the saved flag");
    const auto drag=resolveDragTarget(objects,graph,indices,7001,{InteractionMode::Edit});
    require(drag.kind==DragKind::Object && drag.object==7001,"edit mode honors the saved movement flag and drag permission");
    const auto filtered=InputSystem::hitPresentedTarget(objects,graph,cache,presentation,screen,world.get(),point,
        PointerTarget::RightClick,nullptr,{},false,false,[&](const InputSystem::PresentedHit& candidate) {
            return objects[candidate.target].id!=7001;
        });
    require(!filtered,"rejecting the selected foreground parent consumes input without selecting its child");
    objects[0].object.dragEnabled=false;refresh();
    for (auto mode:{InteractionMode::Normal,InteractionMode::Edit})
        require(resolveDragTarget(objects,graph,cache.hierarchy(objects,graph).indices,7001,{mode}).kind==DragKind::None,
            "permitted drag input does not activate an independently disabled object's movement");
    objects[0].object.dragEnabled=true;
    objects[0].object.dragAllowed=false;refresh();
    for (auto mode:{InteractionMode::Normal,InteractionMode::Edit})
        require(resolveDragTarget(objects,graph,cache.hierarchy(objects,graph).indices,7001,{mode}).kind==DragKind::None,
            "both modes reject a denied drag gesture even when movement is activated");
    resolved=hit(PointerTarget::Drag);
    require(!resolved,"a left-click receiver that denies dragging still blocks the underlying drag");

    auto rectangle=SceneObject::create(8001);rectangle.basic.rectangle.emplace();
    rectangle.object={760,360,1};setObjectSize(rectangle,80,80);
    std::vector<SceneObject> solo{rectangle};ObjectGraph soloGraph;soloGraph.add(8001);
    SceneCache soloCache;ScenePresentation soloPresentation;
    for (unsigned mask=0;mask<8;++mask) {
        auto& value=solo.front().object;
        value.leftClickAllowed=(mask&1)!=0;value.dragAllowed=(mask&2)!=0;value.rightClickAllowed=(mask&4)!=0;
        value.hoverEnabled=true;soloCache.invalidateObject(8001);
        const auto soloWorld=soloCache.activeWorld(solo,soloGraph);
        require(bool(soloWorld),"permission truth-table fixture has valid transforms");
        soloCache.renderOrder(solo,soloGraph,screen);
        soloPresentation.synchronize(solo,soloGraph,soloCache,*soloWorld,{},ScenePresentation::Clock::time_point{});
        const std::array expected{
            std::pair{PointerTarget::LeftClick,(mask&1)!=0},std::pair{PointerTarget::Drag,(mask&3)==3},
            std::pair{PointerTarget::RightClick,(mask&4)!=0},std::pair{PointerTarget::Any,(mask&5)!=0},
            std::pair{PointerTarget::Hover,(mask&5)!=0}};
        for (const auto& [purpose,allowed]:expected) {
            const auto found=InputSystem::hitPresentedTarget(solo,soloGraph,soloCache,soloPresentation,screen,
                soloWorld.get(),screen.toPixels({760,360}),purpose);
            require(found.has_value()==allowed,"native hit selection follows the independent permission truth table");
            require(objectAcceptsPointer(value,purpose)==allowed,"object policy follows independently specified permission bits");
        }
    }
    solo.front().object.hoverEnabled=false;soloCache.invalidateObject(8001);
    const auto soloWorld=soloCache.activeWorld(solo,soloGraph);
    soloCache.renderOrder(solo,soloGraph,screen);
    soloPresentation.synchronize(solo,soloGraph,soloCache,*soloWorld,{},ScenePresentation::Clock::time_point{});
    require(!InputSystem::hitPresentedTarget(solo,soloGraph,soloCache,soloPresentation,screen,soloWorld.get(),
        screen.toPixels({760,360}),PointerTarget::Hover),"hoverEnabled remains independent of the three permitted input gestures");

    auto empty=SceneObject::create(9001);empty.object={1000,200,1};setObjectSize(empty,90,50);
    empty.object.leftClickAllowed=empty.object.dragAllowed=empty.object.rightClickAllowed=false;
    std::vector<SceneObject> nonvisual{empty};ObjectGraph nonvisualGraph;nonvisualGraph.add(9001);
    SceneCache nonvisualCache;ScenePresentation nonvisualPresentation;
    require(!nonvisualCache.physicalBounds(nonvisual,nonvisualGraph,9001,screen) &&
        nonvisualCache.inputOrder(nonvisual,nonvisualGraph,screen,PointerTarget::RightClick).empty(),
        "an all-off nonvisual object has no physical input extent");
    nonvisual.front().object.rightClickAllowed=true;nonvisualCache.invalidateObject(9001);
    const auto enabledBounds=nonvisualCache.physicalBounds(nonvisual,nonvisualGraph,9001,screen);
    require(enabledBounds && std::abs(enabledBounds->right-enabledBounds->left-90)<1e-8 &&
        std::abs(enabledBounds->bottom-enabledBounds->top-50)<1e-8 &&
        nonvisualCache.inputOrder(nonvisual,nonvisualGraph,screen,PointerTarget::RightClick)==std::vector<std::size_t>{0} &&
        nonvisualCache.inputOrder(nonvisual,nonvisualGraph,screen,PointerTarget::LeftClick).empty() &&
        nonvisualCache.inputOrder(nonvisual,nonvisualGraph,screen,PointerTarget::Drag).empty(),
        "right-only permission preserves the structural object's cached extent and admission list");
    const auto nonvisualWorld=nonvisualCache.activeWorld(nonvisual,nonvisualGraph);
    nonvisualCache.renderOrder(nonvisual,nonvisualGraph,screen);
    nonvisualPresentation.synchronize(nonvisual,nonvisualGraph,nonvisualCache,*nonvisualWorld,{},ScenePresentation::Clock::time_point{});
    const auto rightOnly=InputSystem::hitPresentedTarget(nonvisual,nonvisualGraph,nonvisualCache,nonvisualPresentation,screen,
        nonvisualWorld.get(),screen.toPixels({1000,200}),PointerTarget::RightClick);
    require(!rightOnly,"newly allowed right click still needs a visible input surface");
    nonvisual.front().object.rightClickAllowed=false;nonvisualCache.invalidateObject(9001);
    require(!nonvisualCache.physicalBounds(nonvisual,nonvisualGraph,9001,screen) &&
        nonvisualCache.inputOrder(nonvisual,nonvisualGraph,screen,PointerTarget::RightClick).empty() &&
        !InputSystem::hitPresentedTarget(nonvisual,nonvisualGraph,nonvisualCache,nonvisualPresentation,screen,
            nonvisualWorld.get(),screen.toPixels({1000,200}),PointerTarget::RightClick),
        "disabling the last permission removes the nonvisual physical extent and cached input entry");
}

void nativeRectangles(const std::filesystem::path& executable,const std::filesystem::path& root,Json& report) {
    ExposedDesktop desktopFixture;
    MONITORINFO monitor{sizeof(monitor)};
    require(GetMonitorInfoW(MonitorFromPoint({0,0},MONITOR_DEFAULTTOPRIMARY),&monitor)!=FALSE,"read primary work area");
    const auto dpi=GetDpiForSystem();
    const Screen screen{{monitor.rcMonitor.left,monitor.rcMonitor.top,monitor.rcMonitor.right,monitor.rcMonitor.bottom},double(dpi)};
    const std::array<const wchar_t*,3> inputKinds{L"DMeloper.WallpaperHUD.ImageProbe.Selection",
        L"DMeloper.WallpaperHUD.ImageProbe.NormalInput",L"DMeloper.WallpaperHUD.ImageProbe.TopmostInput"};
    for (unsigned variant=0;variant<2;++variant) {
        const auto png=root/(variant?L"완전 투명 😶.png":L"가운데 투명 😶.png");
        { std::ofstream out(png,std::ios::binary); if (variant) out.write(reinterpret_cast<const char*>(transparentPng),sizeof(transparentPng));
          else out.write(reinterpret_cast<const char*>(holePng),sizeof(holePng)); require(bool(out),"write immutable PNG fixture"); }
        for (unsigned layer=0;layer<3;++layer) {
            ProbeState state; state.selectedId=101; state.responsiveLayout=ResponsiveLayout::capture(screen);
            for (ObjectId id:{101,102,103}) {
                auto object=id==101?SceneObject::createImage(id):SceneObject::create(id);
                object.object.position=static_cast<ObjectPosition>(layer);
                object.object.x=id==103?20:screen.width()/2; object.object.y=id==103?20:screen.height()/2;
                object.object.loadOrder=id==101?10:0;
                object.object.leftClickAllowed=object.object.dragAllowed=object.object.rightClickAllowed=id!=103;
                if (object.basic.image) object.basic.image->path=png.wstring();
                else object.basic.rectangle.emplace();
                setObjectSize(object,96,96);
                state.objects.push_back(saveObject(object));
            }
            const auto statePath=root/(L"scene-"+std::to_wstring(variant)+L"-"+std::to_wstring(layer)+L".bin");
            const auto saveCode=saveProbeState(statePath,state);
            if (FAILED(saveCode))
                std::cerr<<"saveProbeState HRESULT=0x"<<std::hex<<static_cast<unsigned>(saveCode)<<std::dec
                    <<" variant="<<variant<<" layer="<<layer<<'\n';
            require(SUCCEEDED(saveCode),"save only isolated scene");
            App app; app.start(executable,statePath);
            HWND input{}; POINT center{}; Json candidates=Json::array();
            // Finite owned-fixture placements avoid real icon cells and tool
            // windows. The proxy remains rectangular while HUD routing can
            // reach the filled object beneath the image.
            for (const auto ratio:std::array<Point,9>{{{.5,.5},{.35,.5},{.65,.5},{.5,.35},{.5,.65},{.35,.35},{.65,.35},{.35,.65},{.65,.65}}}) {
                center={LONG(monitor.rcWork.left+(monitor.rcWork.right-monitor.rcWork.left)*ratio.x),
                    LONG(monitor.rcWork.top+(monitor.rcWork.bottom-monitor.rcWork.top)*ratio.y)};
                app.move(screen.toLogical({double(center.x),double(center.y)}));
                if (layer) {
                    const auto display=findWindow(app.pid,layer==1?L"DMeloper.WallpaperHUD.ImageProbe.Image":L"DMeloper.WallpaperHUD.ImageProbe.Topmost");
                    SetWindowPos(display,layer==2?HWND_TOPMOST:HWND_TOP,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE);
                }
                const auto expectedInput=app.host.find(inputKinds[layer]);
                // MinimizeAll completes asynchronously. Wait for the actual
                // owned input hit at an eligible point, not a fixed delay.
                if (expectedInput && IsWindowVisible(expectedInput) && pointInRegion(expectedInput,center))
                    eventually([&] { return WindowFromPoint(center)==expectedInput; });
                const auto hit=WindowFromPoint(center);
                const bool own=ownedInput(hit,app.pid,inputKinds[layer]);
                DWORD hitOwner{}; wchar_t hitClass[128]{};
                GetWindowThreadProcessId(hit,&hitOwner); GetClassNameW(hit,hitClass,std::size(hitClass));
                candidates.push_back({{"center",{center.x,center.y}},{"ownedInput",own},
                    {"hitClass",utf8(hitClass)},{"hitProcess",hitOwner},
                    {"expectedInputVisible",IsWindowVisible(expectedInput)!=FALSE},
                    {"expectedInputContainsPoint",expectedInput && pointInRegion(expectedInput,center)}});
                if (own && pointInRegion(hit,center)) { input=hit; break; }
            }
            report["native"].push_back({{"variant",variant},{"position",layer},{"candidates",candidates}});
            require(input!=nullptr,"transparent centre belongs to actual input proxy in every Position");
            require(SendMessageW(input,WM_NCHITTEST,0,MAKELPARAM(center.x,center.y))==HTCLIENT,"transparent centre remains inside the native input region");
            POINT local=center; require(ScreenToClient(input,&local)!=FALSE,"convert owned input coordinates");
            require(ownedInput(input,app.pid,inputKinds[layer]),"send mouse messages only to the owned fixture");
            require(SetCursorPos(center.x,center.y) && WindowFromPoint(center)==input,"physical click targets the owned input proxy");
            INPUT click[2]{}; click[0].type=click[1].type=INPUT_MOUSE;
            click[0].mi.dwFlags=MOUSEEVENTF_LEFTDOWN; click[1].mi.dwFlags=MOUSEEVENTF_LEFTUP;
            report["physicalButtonsOrKeysInjected"]=true;
            require(SendInput(2,click,sizeof(INPUT))==2,"owned physical click is accepted");
            const bool clicked=app.host.waitScene([](const auto& saved) { return saved.selectedId==102; });
            const auto afterClick=app.host.scene();
            report["native"].back()["click"]={{"passed",clicked},{"savedSelectedId",afterClick.selectedId},{"savedGeneration",afterClick.generation}};
            require(clicked,"transparent-centre click selects the correct object");
            require(WindowFromPoint(center)==input && SetCursorPos(center.x,center.y),"hover pointer remains on the owned fixture");
            Json hoverObservations=Json::array(),lastHover;
            const auto hoverStarted=GetTickCount64();
            unsigned hoverCycles{};
            auto hoverCycle=[&] { return eventually([&] {
                // Exercise coordinate transitions. Forcing WM_MOUSELEAVE while
                // the physical cursor remains inside contradicts OS tracking
                // and can interleave an unrelated leave with the next enter.
                SendMessageW(input,WM_MOUSEMOVE,0,MAKELPARAM(-2,-2));
                const auto outside=app.host.hoveredObject();
                SendMessageW(input,WM_MOUSEMOVE,0,MAKELPARAM(local.x,local.y));
                const auto hovered=app.host.hoveredObject();
                POINT cursor{}; GetCursorPos(&cursor);
                Json observation{{"inputValid",IsWindow(input)!=FALSE},{"pointStillOwned",WindowFromPoint(center)==input},
                    {"cursor",{cursor.x,cursor.y}},{"nativeReady",SendMessageW(app.controls,devReadyQuery,0,0)},
                    {"hitTest",SendMessageW(input,WM_NCHITTEST,0,MAKELPARAM(center.x,center.y))},
                    {"outsideHover",outside?Json(*outside):Json(nullptr)},{"hoveredObject",hovered?Json(*hovered):Json(nullptr)}};
                const bool entered=outside!=102 && hovered==102;
                if (observation!=lastHover) {
                    lastHover=observation;
                    if (hoverObservations.size()<16) { observation["elapsedMs"]=GetTickCount64()-hoverStarted; hoverObservations.push_back(std::move(observation)); }
                }
                return entered;
            }); };
            while (hoverCycles<20 && hoverCycle()) ++hoverCycles;
            const bool hovered=hoverCycles==20;
            report["native"].back()["hover"]={{"passed",hovered},{"cyclesPassed",hoverCycles},{"last",lastHover},{"transitions",hoverObservations}};
            require(hovered,"transparent-centre hover reaches the correct object");
            require(app.close(),"fixture saves and exits normally");
            const auto saved=loadProbeState(statePath);
            const auto disabled=std::find_if(saved.state.objects.begin(),saved.state.objects.end(),[](const auto& object) { return object.id==103; });
            require(SUCCEEDED(saved.code) && saved.state.objects.size()==3 && disabled!=saved.state.objects.end() &&
                !disabled->transform.leftClickAllowed && !disabled->transform.dragAllowed && !disabled->transform.rightClickAllowed,
                "IDs and each disabled input permission survive normal save");
        }
    }
}

void nineSlicePaintFollowsSettledHover() {
    auto image=std::make_shared<DecodedImage>();
    image->width=242;image->height=240;image->stride=image->width*4;
    image->pixels.assign(std::size_t(image->stride)*image->height,255);
    RenderItem item{1,image,{{0,0,120,120},0,0,242*0.37*1.25,240*0.37*1.25},0,0};
    item.outlineRasterScale={0.37,0.37};
    item.shadowRasterScale=0.37;
    item.nineSlice={true,120,119,120,119,1,ImageNineSliceBorderMode::FitShorterAxis};
    ImageRegions regions;
    for (const auto part:{0u,slotHoverImagePart}) {
        item.part=part;
        std::vector<PixelRect> paint;
        regions.append(item,{0,0,120,120},96,paint);
        const auto covered=[&](int x,int y) {
            return std::ranges::any_of(paint,[&](const PixelRect& rect) {
                return rect.left<=x && x<rect.right && rect.top<=y && y<rect.bottom;
            });
        };
        require(covered(108,50),"settled hover keeps the enlarged right edge");
        require(covered(50,108),"settled hover keeps the enlarged bottom edge");
    }
}

void filteredAlphaRegions() {
    auto image=std::make_shared<DecodedImage>();
    image->width=image->height=4;image->stride=16;
    image->atlas.push_back({8,4,32,std::vector<std::uint8_t>(8*4*4)});
    image->frames.push_back({0,0,0,100});image->frames.push_back({0,4,0,100});
    // Two GIF cells use opposite alpha corners. A reduced silhouette must
    // follow the displayed frame and the same premultiplied filtered pixels.
    auto& source=image->atlas.front().pixels;
    source[3]=255;source[2]=255;
    source[(3*8+7)*4+3]=255;source[(3*8+7)*4+2]=255;
    ImageRegions regions;
    RenderItem item{1,image,{{0,0,2,2},0,0,2,2},0,0};
    item.filterMode=ImageFilterMode::Smooth;
    for (const double cropLeft:{0.0,0.25}) for (std::size_t frame=0;frame<2;++frame) {
        item.frame=frame;item.cropLeft=cropLeft;
        std::vector<std::uint8_t> raster;
        require(SUCCEEDED(imageRasterPixels(*image,frame,2,2,0.5f,0.5f,item.filterMode,raster,&item.image,
            item.cropTop,item.cropBottom,item.cropLeft,item.cropRight)),
            "GIF frame filtering succeeds");
        std::vector<PixelRect> paint;
        regions.append(item,{0,0,2,2},96,paint);
        for (int y=0;y<2;++y) for (int x=0;x<2;++x) {
            const bool alpha=raster[(y*2+x)*4+3]!=0;
            const bool covered=std::any_of(paint.begin(),paint.end(),[&](const PixelRect& rect) {
                return x>=rect.left && x<rect.right && y>=rect.top && y<rect.bottom;
            });
            require(alpha==covered,"filtered display alpha equals GIF frame region");
            const auto at=(y*2+x)*4;
            require(raster[at]<=raster[at+3] && raster[at+1]<=raster[at+3] &&
                raster[at+2]<=raster[at+3],"filtered colour remains premultiplied");
        }
    }
    item.frame=0;item.filterMode=ImageFilterMode::Nearest;
    std::vector<std::uint8_t> nearest;
    require(SUCCEEDED(imageRasterPixels(*image,0,2,2,0.5f,0.5f,item.filterMode,nearest,&item.image)),
        "nearest mode remains available");
    require(nearest.size()==16,"nearest raster keeps its original target dimensions");
}

void croppedShadowAndLargeOutlineRegions() {
    auto image=std::make_shared<DecodedImage>();
    image->width=image->height=4;image->stride=16;image->pixels.assign(64,0);
    image->pixels[3]=255;
    RenderItem item{1,image,{{0,0,2,2},0,0,2,2},0,0};
    item.filterMode=ImageFilterMode::Smooth;item.cropLeft=0.25;
    item.shadow={true,0,1,0,0,3,0};item.shadowRasterScale=1;
    ImageRegions regions;
    const PixelRect bounds{-10,-10,10,10};
    std::vector<std::uint8_t> raster;
    require(SUCCEEDED(imageRasterPixels(*image,0,2,2,0.5f,0.5f,item.filterMode,raster,&item.image,
        item.cropTop,item.cropBottom,item.cropLeft,item.cropRight)) && raster[3]==0,
        "cropped source pixel cannot blend into a surviving output pixel");
    std::vector<PixelRect> paint;
    regions.append(item,bounds,96,paint);
    require(paint.empty(),"cropped source pixel has no primary display region");
    item.part=imageShadowPart;regions.append(item,bounds,96,paint);
    require(paint.empty(),"cropped source pixel has no shadow display region");

    image->pixels[3]=0;image->pixels[7]=255;
    // A fresh image identity avoids treating a mutated decoded fixture as a
    // valid immutable cache entry.
    auto kept=std::make_shared<DecodedImage>(*image);item.image=kept;
    raster.clear();
    require(SUCCEEDED(imageRasterPixels(*kept,0,2,2,0.5f,0.5f,item.filterMode,raster,&item.image,
        item.cropTop,item.cropBottom,item.cropLeft,item.cropRight)) && raster[3]>0,
        "uncropped source pixel survives smooth filtering");
    regions.append(item,bounds,96,paint);
    require(std::any_of(paint.begin(),paint.end(),[](const PixelRect& r) {
        return r.left<=13 && r.right>13 && r.top<=10 && r.bottom>10;
    }),"shadow region contains the shifted filtered alpha");

    auto large=std::make_shared<DecodedImage>();
    large->width=2049;large->height=2;large->stride=large->width*4;
    large->pixels.assign(std::size_t(large->stride)*large->height,0);large->pixels[3]=255;
    RenderItem outline{2,large,{{0,0,2049,1},0,0,2049,1},0,0};
    outline.filterMode=ImageFilterMode::Smooth;outline.outline=OutlineStyle{0,1};
    std::vector<PixelRect> thin;
    regions.append(outline,{0,0,2049,1},96,thin);
    require(!thin.empty(),"2049-pixel smooth outline keeps its filtered alpha region");

    auto huge=std::make_shared<DecodedImage>();
    huge->width=3000;huge->height=1401;huge->stride=huge->width*4;
    huge->pixels.assign(std::size_t(huge->stride)*huge->height,0);huge->pixels[3]=255;
    RenderItem bounded{3,huge,{{0,0,3000,1400},0,0,3000,1400},0,0};
    bounded.filterMode=ImageFilterMode::Smooth;bounded.outline=OutlineStyle{0,1};
    std::vector<PixelRect> sparse;
    regions.append(bounded,{0,0,3000,1400},96,sparse);
    const auto sparseArea=std::accumulate(sparse.begin(),sparse.end(),std::int64_t{},
        [](std::int64_t area,const PixelRect& r) { return area+std::int64_t(r.width())*r.height(); });
    require(!sparse.empty() && sparseArea<3000*1400/100,
        "oversized sparse Smooth alpha keeps a small input region");

    auto transparent=std::make_shared<DecodedImage>();
    transparent->width=transparent->height=4098;transparent->stride=transparent->width*4;
    transparent->pixels.assign(std::size_t(transparent->stride)*transparent->height,0);
    RenderItem empty{4,transparent,{{0,0,2049,2049},0,0,2049,2049},0,0};
    empty.filterMode=ImageFilterMode::Smooth;empty.outline=OutlineStyle{0,1};
    std::vector<PixelRect> emptyRegion;
    regions.append(empty,{0,0,2049,2049},96,emptyRegion);
    require(emptyRegion.empty(),"oversized fully transparent Smooth alpha produces no display region");
}

void filteredRegionCacheAndBudget() {
    ImageRegions regions;
    auto transparent=std::make_shared<DecodedImage>();
    transparent->width=transparent->height=8;transparent->stride=32;
    transparent->pixels.assign(8*8*4,0);
    RenderItem item{5,transparent,{{0,0,4,4},0,0,4,4},0,0};
    item.filterMode=ImageFilterMode::Smooth;item.outline=OutlineStyle{0,1};
    const PixelRect smallBounds{0,0,4,4};
    bool allEmpty=true;
    for (unsigned index=0;index<600;++index) {
        item.cropLeft=double(index)/1000;
        std::vector<PixelRect> paint;
        regions.append(item,smallBounds,96,paint);
        allEmpty=allEmpty && paint.empty();
    }
    require(allEmpty,"transparent Crop variants keep no display alpha");
    item.cropLeft=0.01;
    std::vector<PixelRect> repeated;
    regions.append(item,smallBounds,96,repeated);
    require(repeated.empty(),"repeated Crop still has its original alpha after cache eviction");

    // Reconstruct an image at the identical raw address without calling
    // collect. A new shared owner must not reuse the expired owner's mask.
    alignas(DecodedImage) std::array<std::byte,sizeof(DecodedImage)> storage{};
    const auto makeAtSameAddress=[&](bool opaque) {
        auto* image=new(storage.data()) DecodedImage();
        image->width=image->height=4;image->stride=16;
        image->pixels.assign(64,0);
        if (opaque) for (std::size_t at=3;at<image->pixels.size();at+=4) image->pixels[at]=255;
        return std::shared_ptr<DecodedImage>(image,[](DecodedImage* value) {value->~DecodedImage();});
    };
    auto first=makeAtSameAddress(false);
    RenderItem reused{6,first,{{0,0,2,2},0,0,2,2},0,0};
    reused.filterMode=ImageFilterMode::Smooth;reused.outline=OutlineStyle{0,1};
    std::vector<PixelRect> before;
    regions.append(reused,{0,0,2,2},96,before);
    require(before.empty(),"first image at reused address is transparent");
    first.reset();reused.image.reset();
    auto second=makeAtSameAddress(true);reused.image=second;
    std::vector<PixelRect> after;
    regions.append(reused,{0,0,2,2},96,after);
    require(!after.empty(),"new owner at reused address discards expired alpha mask");

    auto oversized=std::make_shared<DecodedImage>();
    oversized->width=2;oversized->height=8194;oversized->stride=8;
    oversized->pixels.assign(8*8194,255);
    RenderItem huge{7,oversized,{{0,0,8193,8193},0,0,8193,8193},0,0};
    huge.filterMode=ImageFilterMode::Smooth;huge.outline=OutlineStyle{0,1};huge.cropLeft=0.25;
    std::vector<PixelRect> hugeRegion;
    regions.append(huge,{0,0,8193,8193},96,hugeRegion);
    require(hugeRegion.size()==1,"over-64M filtered output uses conservative bounds");

    auto wide=std::make_shared<DecodedImage>();
    wide->width=1048578;wide->height=4;wide->stride=wide->width*4;
    wide->atlas.push_back({wide->width,wide->height,wide->stride,
        std::vector<std::uint8_t>(std::size_t(wide->stride)*wide->height,255)});
    wide->frames.push_back({0,0,0,100});
    RenderItem gif{8,wide,{{0,0,1048577,4},0,0,1048577,4},0,0};
    gif.filterMode=ImageFilterMode::Smooth;gif.outline=OutlineStyle{0,1};gif.cropLeft=0.1;
    std::vector<PixelRect> wideRegion;
    regions.append(gif,{0,0,1048577,4},96,wideRegion);
    require(wideRegion.size()==1,"over-4MiB GIF row uses conservative bounds before source copy");
}
}

int wmain(int count,wchar_t** arguments) {
    if (count==2 && std::wstring_view(arguments[1])==L"--policy-only") {
        try { pointerPolicies();nineSlicePaintFollowsSettledHover();std::cout<<"PASS: pointer policies and paint, "<<checks<<" checks\n";return 0; }
        catch (const std::exception& error) {std::cerr<<"FAIL: "<<error.what()<<'\n';return 1;}
    }
    if (count!=3) { std::cerr<<"Usage: RectangularInputTests <WallpaperHUD.exe> <isolated-evidence-root>\n"; return 2; }
    const auto initialized=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED); if (FAILED(initialized)) return 2;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const auto root=std::filesystem::absolute(arguments[2])/(L"사각형 입력 😶-"+std::to_wstring(GetCurrentProcessId()));
    POINT originalCursor{}; GetCursorPos(&originalCursor);
    Json report{{"native",Json::array()},{"normalUserProfileUsed",false},{"physicalButtonsOrKeysInjected",false}};
    int result{};
    try {
        std::filesystem::create_directories(root);
        nineSlicePaintFollowsSettledHover();
        filteredAlphaRegions();
        croppedShadowAndLargeOutlineRegions();
        filteredRegionCacheAndBudget();
        nativeRectangles(std::filesystem::absolute(arguments[1]),root,report);
    } catch (const std::exception& error) { result=1; report["failure"]=error.what(); std::cerr<<error.what()<<'\n'; }
    report["cursorRestored"]=SetCursorPos(originalCursor.x,originalCursor.y)!=FALSE;
    report["checks"]=checks; report["exitCode"]=result;
    std::ofstream(root/L"report.json",std::ios::binary)<<report.dump(2);
    CoUninitialize(); std::cout<<(result?"FAIL":"PASS")<<": rectangular input, "<<checks<<" checks\n";
    return result;
}
