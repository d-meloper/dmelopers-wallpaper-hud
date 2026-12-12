#include <windows.h>
#include <objbase.h>
#include <commctrl.h>
#include "native/domains/assets/asset_library.hpp"
#include "native/domains/assets/asset_script_state.hpp"
#include "native/dev_session.hpp"
#include "native/domains/persistence/probe_state.hpp"
#include "native/image.hpp"
#include "native/image_assets.hpp"
#include "native/domains/editor/object_menu.hpp"
#include "native/studio_profile_boundary.hpp"
#include "native_probe_host.hpp"
#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

// API-only regression fixture: no desktop discovery, UI helper, focus, keyboard
// or pointer injection. NativeProbeHost owns a hidden HWND/message-loop thread.
// The required root is restricted to this checkout's out/ns directory.
namespace {
using namespace hud;
using Json=nlohmann::json;
namespace fs=std::filesystem;
unsigned checks{};
bool surfaceCleanupFailure{};
void require(bool value,const char* name) {
    ++checks;
    if (!value) throw std::runtime_error(name);
}
std::vector<char> bytes(const fs::path& path) {
    std::ifstream input(path,std::ios::binary);
    if (!input) throw std::runtime_error("read isolated fixture file");
    return {std::istreambuf_iterator<char>(input),std::istreambuf_iterator<char>()};
}
std::vector<char> optionalBytes(const fs::path& path) {
    return fs::exists(path)?bytes(path):std::vector<char>{};
}
const SavedObject& object(const ProbeState& scene,ObjectId id) {
    const auto found=std::find_if(scene.objects.begin(),scene.objects.end(),[id](const auto& value){return value.id==id;});
    if (found==scene.objects.end()) throw std::runtime_error("fixture object missing");
    return *found;
}
bool contains(const ProbeState& scene,ObjectId id) {
    return std::any_of(scene.objects.begin(),scene.objects.end(),[id](const auto& value){return value.id==id;});
}
fs::path modulePath() {
    std::wstring value(512,L'\0');
    for (;;) {
        const auto size=GetModuleFileNameW(nullptr,value.data(),static_cast<DWORD>(value.size()));
        if (!size) throw std::runtime_error("read fixture executable path");
        if (size<value.size()) {value.resize(size);return fs::path(value);}
        if (value.size()>=32768) throw std::runtime_error("fixture executable path too long");
        value.resize(value.size()*2);
    }
}
fs::path checkoutRoot() {
    auto project=modulePath().parent_path();
    while (!fs::exists(project/L"CMakeLists.txt")) {
        const auto parent=project.parent_path();
        require(parent!=project,"fixture executable must be under this checkout");
        project=parent;
    }
    return fs::weakly_canonical(project);
}
bool strictlyWithin(const fs::path& parent,const fs::path& child) {
    const auto base=parent.wstring(),candidate=child.wstring();
    const bool same=candidate.size()>=base.size() &&
        CompareStringOrdinal(candidate.data(),static_cast<int>(base.size()),base.data(),static_cast<int>(base.size()),TRUE)==CSTR_EQUAL;
    return same && candidate.size()>base.size() && (candidate[base.size()]==L'\\' || candidate[base.size()]==L'/');
}
void rejectReparsePoints(const fs::path& path) {
    auto current=path.root_path();
    for (const auto& part:path.relative_path()) {
        current/=part;
        const auto attributes=GetFileAttributesW(current.c_str());
        if (attributes==INVALID_FILE_ATTRIBUTES) {
            const auto error=GetLastError();
            if (error==ERROR_FILE_NOT_FOUND || error==ERROR_PATH_NOT_FOUND) return;
            throw std::runtime_error("cannot verify fixture path attributes");
        }
        require(!(attributes&FILE_ATTRIBUTE_REPARSE_POINT),"fixture paths cannot traverse reparse points");
    }
}
fs::path admittedBaseRoot(const fs::path& supplied) {
    require(supplied.is_absolute(),"an explicit absolute isolation root is required");
    const auto project=checkoutRoot();
    rejectReparsePoints((project/L"out"/L"ns").lexically_normal());
    rejectReparsePoints(supplied.lexically_normal());
    const auto allowed=fs::weakly_canonical(project/L"out"/L"ns");
    const auto selected=fs::weakly_canonical(supplied);
    require(strictlyWithin(project,allowed),"isolated out/ns base must remain within the canonical checkout");
    require(strictlyWithin(allowed,selected),
        "isolation root must be a dedicated child of this checkout's out/ns");
    return selected;
}
fs::path admittedRoot(const fs::path& supplied) {
    const auto selected=admittedBaseRoot(supplied);
    const auto run=selected/(L"native-api-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64()));
    require(!fs::exists(run),"fixture run directory must be fresh");
    fs::create_directories(run);return run;
}
fs::path freshDevSessionDirectory() {
    const auto project=checkoutRoot();
    rejectReparsePoints((project/L"out"/L"dev-live"/L"sessions").lexically_normal());
    const auto allowed=fs::weakly_canonical(project/L"out"/L"dev-live"/L"sessions");
    require(strictlyWithin(project,allowed),"dev-session output base must remain within the canonical checkout");
    const auto selected=fs::weakly_canonical(allowed/
        (L"native-ns-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64())));
    require(strictlyWithin(allowed,selected) && !fs::exists(selected),"dev-session output must be a fresh dedicated child");
    fs::create_directories(selected);return selected;
}
int smokeCase(const fs::path& supplied,const fs::path& image,const fs::path& report,bool noGpu) {
    const auto root=admittedBaseRoot(supplied);
    require(image.is_absolute() && report.is_absolute(),"smoke input and report paths must be absolute");
    rejectReparsePoints(image.lexically_normal());rejectReparsePoints(report.lexically_normal());
    const auto input=fs::weakly_canonical(image),output=fs::weakly_canonical(report);
    require(strictlyWithin(root,input) && strictlyWithin(root,output),"all smoke input/output must stay below the explicit isolation root");
    require(!fs::exists(input) || fs::is_regular_file(input),"existing smoke input must be a regular fixture image");
    require(!fs::exists(output),"smoke report must not overwrite an existing file");
    fs::create_directories(output.parent_path());
    const bool missing=!fs::exists(input);
    const auto result=probe_test::NativeProbeHost::runSmoke(input,output,noGpu);
    std::ifstream reportFile(output,std::ios::binary);Json actual;reportFile>>actual;
    require(actual.is_object() && actual.contains("ok") && actual["ok"].is_boolean(),"actual Probe emits its own smoke outcome report");
    if (result==0) {
        require(actual["ok"].get<bool>() && actual.at("imageWidth").get<unsigned>()>0 && actual.at("imageHeight").get<unsigned>()>0 &&
            actual.at("submissions").get<std::uint64_t>()>0 && actual.at("bitmapDrawCalls").get<std::uint64_t>()>0,
            "successful actual smoke reports decoded geometry and real renderer submissions/draw calls");
    } else require(!actual["ok"].get<bool>(),"actual smoke failure exit agrees with its own failed report");
    if (missing) require(result==1 && !actual["ok"].get<bool>() && !actual.at("detail").get<std::string>().empty(),
        "missing admitted image reaches the actual failed smoke body and report");
    require(!actual.at("physicalInputVerified").get<bool>() && !actual.at("visualEquivalenceVerified").get<bool>(),
        "actual smoke report retains its unverified physical input and visual equivalence flags");
    return result;
}
void bitmap(const fs::path& path,DWORD pixel=0xff2288cc,unsigned width=1,unsigned height=1) {
    BITMAPFILEHEADER file{};file.bfType=0x4d42;file.bfOffBits=sizeof(file)+sizeof(BITMAPINFOHEADER);file.bfSize=file.bfOffBits+width*height*4;
    BITMAPINFOHEADER info{};info.biSize=sizeof(info);info.biWidth=static_cast<LONG>(width);info.biHeight=static_cast<LONG>(height);info.biPlanes=1;info.biBitCount=32;info.biCompression=BI_RGB;
    std::ofstream output(path,std::ios::binary);
    output.write(reinterpret_cast<const char*>(&file),sizeof(file));
    output.write(reinterpret_cast<const char*>(&info),sizeof(info));
    const std::vector<DWORD> pixels(width*height,pixel);
    output.write(reinterpret_cast<const char*>(pixels.data()),static_cast<std::streamsize>(pixels.size()*sizeof(DWORD)));
    require(output.good(),"write isolated bitmap");
}
void staggeredShowCase(const fs::path& root) {
    constexpr ObjectId parent=2,item=3,child=4;
    const auto source=root/L"staggered-show.bmp",path=root/L"state.bin";
    bitmap(source,0xff2288cc,8,8);
    ImageCache cache(root/L"images");
    const auto image=cache.load(source.wstring());
    require(image && !image->storagePath.empty(),"prepare the shared managed image for the isolated Show scene");
    const std::array positions{Point{80,80},Point{220,160},Point{60,0},Point{24,30}};
    ProbeState state;
    state.nextObjectId=5;
    state.links={{parent,item},{item,child}};
    for (ObjectId id=1;id<=child;++id) {
        auto object=id>=item?SceneObject::createItem(id):SceneObject::createImage(id);
        const auto point=positions.at(static_cast<std::size_t>(id-1));
        object.object.x=point.x;
        object.object.y=point.y;
        object.object.position=ObjectPosition::Normal;
        object.object.active=id!=parent;
        object.object.leftClickAllowed=true;
        object.basic.image->path=image->storagePath;
        setObjectSize(object,40,40);
        if (id==parent || id==item) {
            object.basic.animation.emplace();
            object.basic.animation->clips[AnimationTrigger::Show].effects={
                {AnimationEffectKind::Scale,true,0,1,0,0,{Ease::OutBack,id==parent?50.0:100.0,0}},
                {AnimationEffectKind::Opacity,true,0,1,0,0,{Ease::Out,0,40}}};
        }
        state.objects.push_back(saveObject(object));
    }
    require(SUCCEEDED(saveProbeState(path,state)),"save the isolated staggered Show fixture");
    probe_test::NativeProbeHost host;
    host.start(path,SW_HIDE,true);
    host.checkStaggeredShow(parent,item,child);
    require(host.close(),"close the isolated staggered Show host");
    std::cout<<"PASS: staggered Show used two retained batches, then admitted parent and Item subtree at first positive scale\n";
}
void queuedImageCases(probe_test::NativeProbeHost& host,const fs::path& state,const fs::path& root,ObjectId parent,ObjectId child) {
    // Establish real managed resources before claiming loader/save coverage.
    const auto firstSource=root/L"queued-first.bmp",retrySource=root/L"queued-retry.bmp";
    bitmap(firstSource,0xff336699);bitmap(retrySource,0xff773355,2,2);
    ImageCache imported(root/L"images");
    const auto first=imported.load(firstSource.wstring()),retry=imported.load(retrySource.wstring());
    require(first && retry && first->pixels!=retry->pixels && first->width==1 && first->height==1 &&
        retry->width==2 && retry->height==2 && !first->storagePath.empty() && !retry->storagePath.empty() &&
        first->storagePath!=retry->storagePath && managedImageKey(root/L"images",first->storagePath).has_value() &&
        managedImageKey(root/L"images",retry->storagePath).has_value(),
        "native import prepares two distinct canonical managed images inside the isolated fixture");
    const auto firstCold=readImageAsset(first->storagePath,{}),retryCold=readImageAsset(retry->storagePath,{});
    require(firstCold && retryCold && firstCold->pixels==first->pixels && retryCold->pixels==retry->pixels,
        "canonical native image containers cold-read before typed queued work");
    const ChildSizeComponent childSize{child,true,true,3,5};
    ProjectEditRequest bindSize{{parent},ProjectSetChildSize{childSize},host.target(parent)};
    require(SUCCEEDED(host.edit(bindSize).code),"typed child-size binding accepts the existing direct child");
    const auto bound=host.scene();
    require(object(bound,parent).transform.width==object(bound,child).transform.width+3 &&
        object(bound,parent).transform.height==object(bound,child).transform.height+5,
        "current child-size dimensions establish a valid shared resolver prerequisite");
    ProjectEditRequest firstRequest{{child},ProjectSetImage{first->storagePath},host.target(child)};
    const auto queued=host.edit(firstRequest);
    require(SUCCEEDED(queued.code) && queued.phase==ProjectEditPhase::Queued && !queued.durable && queued.receipt.operation,
        "actual typed image admission returns its own non-durable queued receipt");
    const auto completed=host.completion(queued.receipt);
    require(SUCCEEDED(completed.code) && completed.phase==ProjectEditPhase::Applied && completed.durable &&
        completed.receipt.sameOwner(queued.receipt) && completed.receipt.operation==queued.receipt.operation &&
        object(host.scene(),child).basic.image && object(host.scene(),child).basic.image->path==first->storagePath,
        "real loader and durable save settle the original image operation and canonical resource");
    const auto firstStable=bytes(state);
    auto wrongGeneration=queued.receipt;++wrongGeneration.generation;
    const auto wrong=host.completion(wrongGeneration);
    require(FAILED(wrong.code) && wrong.phase==ProjectEditPhase::Rejected && !wrong.durable && bytes(state)==firstStable &&
        host.completion(queued.receipt).durable,
        "wrong-generation completion cannot alias or consume the actual queued operation");
    // Same-path property patch proves a current durable baseline and drains the
    // positive receipt before a real sharing-denial fault is introduced.
    ProjectEditRequest noChange{{child},ProjectPatchProperty{ProjectProperty::ImagePath,first->storagePath},host.target(child)};
    require(SUCCEEDED(host.edit(noChange,probe_test::EditEffect::Unchanged).code),
        "valid unchanged image property establishes a settled current workspace before I/O fault");
    const auto baseline=host.scene();const auto baselineBytes=bytes(state);
    struct StateReadLock {
        HANDLE value{INVALID_HANDLE_VALUE};
        explicit StateReadLock(const fs::path& path) {
            value=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
        }
        void close() { if (value!=INVALID_HANDLE_VALUE) {CloseHandle(value);value=INVALID_HANDLE_VALUE;} }
        ~StateReadLock() {close();}
    } blocked(state);
    require(blocked.value!=INVALID_HANDLE_VALUE,"own state-file read lock establishes actual atomic-replacement sharing denial");
    ProjectEditRequest failedRequest{{child},ProjectSetImage{retry->storagePath},host.target(child)};
    const auto failedQueued=host.edit(failedRequest,probe_test::EditEffect::SaveFailure);
    const auto failed=host.completion(failedQueued.receipt);
    const auto onDisk=host.scene(),live=host.liveScene();
    const auto failedBytes=bytes(state);
    blocked.close();
    host.interactiveInputs({{{"action","userEdit.retrySave"}}});
    if (failed.code!=HRESULT_FROM_WIN32(ERROR_SHARING_VIOLATION))
        std::cerr<<"Locked scene save HRESULT="<<static_cast<std::int32_t>(failed.code)<<'\n';
    require(failed.code==HRESULT_FROM_WIN32(ERROR_SHARING_VIOLATION),"locked scene replacement reports a retryable sharing denial");
    require(failed.phase==ProjectEditPhase::Rejected && !failed.durable && failed.receipt.sameOwner(failedQueued.receipt) &&
        failed.receipt.operation==failedQueued.receipt.operation && failed.receipt.generation==failedQueued.receipt.generation &&
        failedBytes==baselineBytes && onDisk.sceneId==baseline.sceneId && onDisk.generation==baseline.generation,
        "accepted image operation reports real save failure and preserves the original saved scene");
    require(live.sceneId==baseline.sceneId && live.generation>baseline.generation && live.generation>failedQueued.receipt.generation,
        "failed disk save retains the accepted live generation after queued admission");
    require(object(live,child).basic.image && object(live,child).basic.image->path==retry->storagePath &&
        object(live,parent).transform.width==object(live,child).transform.width+3 &&
        object(live,parent).transform.height==object(live,child).transform.height+5,
        "failed disk save retains the accepted live resource and derived dimensions");
    require(host.waitScene([&](const ProbeState& saved) {
        const auto& image=object(saved,child).basic.image;
        return saved.sceneId==live.sceneId && saved.generation==live.generation && image && image->path==retry->storagePath;
    }),"retry persists the retained accepted generation after the actual state-file lock is released");
    const auto durable=host.scene();
    const auto retryDurableImage=readImageAsset(retry->storagePath,{});
    require(retryDurableImage && retryDurableImage->pixels==retry->pixels &&
        object(durable,parent).transform.width==object(durable,child).transform.width+3 &&
        object(durable,parent).transform.height==object(durable,child).transform.height+5,
        "retry preserves the managed image and dimensions confirmed on the accepted screen");
    const auto retryStable=bytes(state);const auto late=host.completion(queued.receipt),rejected=host.completion(failedQueued.receipt);
    require(FAILED(late.code) && late.phase==ProjectEditPhase::Rejected && !late.durable &&
        rejected.code==failed.code && rejected.phase==ProjectEditPhase::Rejected && !rejected.durable && bytes(state)==retryStable,
        "retry leaves the earlier and failed image receipts rejected and preserves the durable image");
    std::cout<<"NATIVE_IMAGE_RECEIPT "<<Json{{"schemaVersion",1},{"initialOperation",queued.receipt.operation},
        {"failedOperation",failedQueued.receipt.operation},{"saveFailureHresult",static_cast<std::int32_t>(failed.code)},
        {"retainedGeneration",live.generation},{"baselineGeneration",baseline.generation},
        {"durableGeneration",durable.generation},{"declaredChildWidth",object(durable,child).transform.width},
        {"declaredChildHeight",object(durable,child).transform.height},{"sourcePixelWidth",retry->width},
        {"sourcePixelHeight",retry->height},{"boundParentWidth",object(durable,parent).transform.width},
        {"boundParentHeight",object(durable,parent).transform.height},{"lateReceiptRejected",true},{"staleLoaderResultInjected",false}}
        .dump()<<'\n';
}
struct FixtureObjects {ObjectId parent,child,peer;};
FixtureObjects seed(const fs::path& root,const fs::path& state) {
    const auto imagePath=root/L"source.bmp";bitmap(imagePath);
    ImageCache images(root/L"images");
    const auto image=images.load(imagePath.wstring());
    require(image && !image->storagePath.empty(),"import the fixture image as a managed resource");
    auto parent=SceneObject::create(10);parent.object={100,100,1};
    auto child=SceneObject::createImage(11);child.object={20,30,1};child.basic.image->path=image->storagePath;setObjectSize(child,32,32);
    auto peer=SceneObject::create(20);peer.object={300,250,1};
    parent.name=L"Fixture parent";child.name=L"Fixture child";peer.name=L"Fixture peer";
    for (auto* value:{&parent,&child,&peer}) {value->object.position=ObjectPosition::Normal;}
    ProbeState scene;scene.sceneId=newStateIdentity();scene.generation=1;scene.nextObjectId=21;scene.selectedId=10;
    scene.settingsTab=1; // Stored Environment tab, displayed fourth in the current order.
    scene.objects={saveObject(parent),saveObject(child),saveObject(peer)};scene.links={{10,11}};
    LibraryManager library(root);
    const auto saved=library.execute({{"action","asset.saveSelection"},{"name","API-only fixture"}},scene,{10,11,20});
    require(SUCCEEDED(saved.code) && saved.scene.has_value(),"save the fixture through the Studio asset library");
    const auto assetId=library.model().at("assets").at(0).at("id").get<std::string>();
    const auto opened=library.execute({{"action","asset.openForEditing"},{"id",assetId},{"decision","discard"}},*saved.scene,{});
    require(SUCCEEDED(opened.code) && opened.scene.has_value(),"open the saved asset as an isolated Studio workspace");
    const auto idFor=[&](const std::wstring& name) {
        const auto found=std::find_if(opened.scene->objects.begin(),opened.scene->objects.end(),
            [&](const SavedObject& object){return object.name==name;});
        require(found!=opened.scene->objects.end(),"the opened workspace contains the named fixture object");
        return found->id;
    };
    const FixtureObjects objects{idFor(parent.name),idFor(child.name),idFor(peer.name)};
    require(SUCCEEDED(saveProbeState(state,*opened.scene)),"save isolated typed scene");
    return objects;
}
template<class T> ProjectEditResult edit(probe_test::NativeProbeHost& host,std::set<ObjectId> ids,T value,
    probe_test::EditEffect effect=probe_test::EditEffect::Changed,const std::string& script={},ObjectId contextId=0) {
    const auto context=host.target(contextId?contextId:(ids.size()==1?*ids.begin():0));
    const auto result=host.edit({std::move(ids),std::move(value),context,FieldEditIntent::Commit,script},effect);
    require(SUCCEEDED(result.code),"typed native edit accepted");
    const auto completed=host.completion(result.receipt);
    require(SUCCEEDED(completed.code) && completed.phase==ProjectEditPhase::Applied && completed.durable &&
        completed.receipt.sameOwner(result.receipt) && completed.receipt.operation==result.receipt.operation &&
        completed.receipt.generation==result.receipt.generation,"exact native receipt becomes durable");
    return result;
}
struct SurfaceCheckpoint {
    probe_test::NativeProbeHost& host;
    HWND image{},parent{};
    DWORD thread{};
    bool observed{},verified{},finished{};
    explicit SurfaceCheckpoint(probe_test::NativeProbeHost& value):host(value) {
        DWORD process{};
        thread=GetWindowThreadProcessId(host.controls(),&process);
        if (!thread || process!=GetCurrentProcessId()) return;
        image=host.find(L"DMeloper.WallpaperHUD.ImageProbe.Image");
        const auto owner=image?GetParent(image):nullptr;
        DWORD imageProcess{},parentProcess{};
        if (!image || GetWindowThreadProcessId(image,&imageProcess)!=thread || imageProcess!=GetCurrentProcessId() ||
            !owner || GetWindowThreadProcessId(owner,&parentProcess)!=thread || parentProcess!=GetCurrentProcessId()) return;
        parent=owner;observed=true;
    }
    void verify() {
        require(observed && image==host.find(L"DMeloper.WallpaperHUD.ImageProbe.Image") && GetParent(image)==parent,
            "actual image child and isolated parent retain their observed own handles");
        DWORD imageProcess{},parentProcess{};
        require(GetWindowThreadProcessId(image,&imageProcess)==thread && GetWindowThreadProcessId(parent,&parentProcess)==thread &&
            imageProcess==GetCurrentProcessId() && parentProcess==GetCurrentProcessId(),
            "observed image and parent belong to the controller's own thread and current process");
        wchar_t name[32]{};
        require(GetClassNameW(parent,name,32) && CompareStringOrdinal(name,-1,L"STATIC",-1,TRUE)==CSTR_EQUAL &&
            !(GetWindowLongPtrW(parent,GWL_STYLE)&WS_CHILD) && GetAncestor(image,GA_ROOT)==parent &&
            (GetWindowLongPtrW(image,GWL_STYLE)&WS_CHILD) && IsChild(parent,image),
            "actual isolated surface is a STATIC parent with the Normal image HWND as its child");
        require(!IsWindowVisible(parent) && !IsWindowVisible(image),"isolated parent and Normal image child remain invisible");
        RECT parentRect{},imageRect{},bounds{};
        require(GetClientRect(parent,&parentRect) && GetClientRect(image,&imageRect) && GetWindowRect(image,&bounds) &&
            parentRect.right>0 && parentRect.bottom>0 && imageRect.right>0 && imageRect.bottom>0 &&
            bounds.right>bounds.left && bounds.bottom>bounds.top,"actual own parent and image child have nonempty native geometry");
        verified=true;
    }
    bool close() {
        const bool closed=host.close();
        const bool stopped=host.waitStopped(1);
        const bool reclaimed=observed && !IsWindow(image) && !IsWindow(parent);
        finished=closed && stopped && reclaimed;
        std::cout<<"NATIVE_SURFACE_OBSERVER {\"schemaVersion\":1,\"scope\":\"api\",\"observed\":"<<(observed?"true":"false")
            <<",\"ownershipHiddenGeometry\":\""<<(verified?"pass":"not_checked")<<"\",\"workerStopped\":"<<(stopped?"true":"false")
            <<",\"hostCloseSucceeded\":"<<(closed?"true":"false")
            <<",\"cleanup\":\""<<(observed?(reclaimed?"pass":"fail"):"not_observed")<<"\"}\n";
        return finished;
    }
    ~SurfaceCheckpoint() {
        if (!finished) try {if (!close()) surfaceCleanupFailure=true;} catch (...) {surfaceCleanupFailure=true;}
    }
};
void unchanged(probe_test::NativeProbeHost& host,const fs::path& state,const ProjectEditRequest& request,const char* name) {
    const auto before=host.scene();const auto original=bytes(state);
    const auto result=host.edit(request,probe_test::EditEffect::Unchanged);
    const auto after=host.scene();
    require(FAILED(result.code) && result.phase==ProjectEditPhase::Rejected &&
        before.sceneId==after.sceneId && before.generation==after.generation && bytes(state)==original,name);
}
void controlsCases(probe_test::NativeProbeHost& host) {
    const auto controls=host.controls();const auto tabs=GetDlgItem(controls,187);
    require(controls && tabs && IsWindowEnabled(controls) && IsWindowEnabled(tabs),
        "own controller and settings tabs are created and enabled after readiness");
    const std::array expected{L"에셋 장면",L"에셋",L"프리셋",L"환경 설정",L"파티클"};
    require(TabCtrl_GetItemCount(tabs)==static_cast<int>(expected.size()),"native controls expose all current tabs");
    require(TabCtrl_GetCurSel(tabs)==3,"initial native controls restore Environment at its current position");
    for (std::size_t index=0;index<expected.size();++index) {
        wchar_t label[64]{};TCITEMW item{};item.mask=TCIF_TEXT;item.pszText=label;item.cchTextMax=64;
        require(TabCtrl_GetItem(tabs,static_cast<int>(index),&item) && std::wstring(label)==expected[index],
            "own native tab metadata retains its expected label");
    }
    RECT controllerRect{},tabRect{};
    require(GetClientRect(controls,&controllerRect) && GetClientRect(tabs,&tabRect) &&
        controllerRect.right>0 && controllerRect.bottom>0 && tabRect.right>0 && tabRect.bottom>0,
        "own native controller and tab controls receive nonempty layout rectangles");
}
void previewCases(probe_test::NativeProbeHost& host,const fs::path& state,ObjectId peer) {
    const auto before=host.scene();const auto original=bytes(state);const auto context=host.target(peer);
    ProjectEditRequest request{{peer},ProjectPatchProperty{ProjectProperty::X,333.5},context,FieldEditIntent::Preview};
    const auto preview=host.edit(request);
    require(SUCCEEDED(preview.code) && preview.phase==ProjectEditPhase::Preview && !preview.durable &&
        preview.receipt.preview && !preview.receipt.operation,"preview returns a non-durable preview receipt");
    const auto observation=host.completion(preview.receipt);
    require(observation.phase==ProjectEditPhase::Preview && !observation.durable,"preview cannot masquerade as durable completion");
    require(host.target(peer).generation==context.generation && host.scene().generation==before.generation &&
        bytes(state)==original && object(host.scene(),peer).transform.x==object(before,peer).transform.x,
        "preview leaves committed scene generation and bytes unchanged");
    request.intent=FieldEditIntent::CancelPreview;
    const auto canceled=host.edit(request);
    require(SUCCEEDED(canceled.code) && canceled.phase==ProjectEditPhase::Preview && !canceled.durable &&
        bytes(state)==original,"cancel preview preserves durable scene bytes");
    request.intent=FieldEditIntent::Preview;
    require(SUCCEEDED(host.edit(request).code),"same preview can be requested again");
    request.intent=FieldEditIntent::Commit;
    const auto committed=host.edit(request);
    require(SUCCEEDED(committed.code) && host.completion(committed.receipt).durable &&
        object(host.scene(),peer).transform.x==333.5,"commit persists a value already present in a preview");
    edit(host,{},ProjectUndo{});
    require(object(host.scene(),peer).transform.x==object(before,peer).transform.x,"Undo restores the committed preview's original value");
    edit(host,{},ProjectRedo{});
    require(object(host.scene(),peer).transform.x==333.5,"Redo restores the committed preview value");
}
void fpsCases(probe_test::NativeProbeHost& host,const fs::path& state) {
    const auto baseline=host.committedFps();const auto alternate=baseline==30?60:30;
    const auto original=bytes(state),environment=optionalBytes(state.parent_path()/L"environment.json");
    const auto context=host.target(0);const std::string owner="native-api-fps";
    require(host.previewFps(alternate,owner)==S_OK,"actual common FPS API accepts a temporary value");
    require(host.committedFps()==baseline && host.target(0).generation==context.generation && bytes(state)==original &&
        optionalBytes(state.parent_path()/L"environment.json")==environment,"FPS preview changes neither committed FPS nor saved files");
    host.cancelFpsPreview("another-owner");
    require(host.previewFps(baseline,owner)==S_OK,"wrong-owner cancellation leaves an active FPS preview");
    host.cancelFpsPreview(owner);
    require(host.previewFps(baseline,owner)==S_FALSE,"correct-owner cancellation clears the preview");
    require(FAILED(host.previewFps(0,owner)) && FAILED(host.previewFps(241,owner)) && FAILED(host.previewFps(alternate,"")),
        "FPS preview rejects invalid range and request owner");
    require(host.previewFps(baseline,owner)==S_FALSE && host.committedFps()==baseline && bytes(state)==original &&
        optionalBytes(state.parent_path()/L"environment.json")==environment,"rejected FPS requests leave preview and durable state unchanged");
}
struct DevTransportResult {
    bool transportSucceeded{};
    std::optional<LRESULT> receiverResult;
};
DevTransportResult sendDevMessage(HWND controls,DWORD expectedThread,UINT message,
    const COPYDATASTRUCT* packet,const char* testCase) {
    const auto callerProcess=GetCurrentProcessId(),callerThread=GetCurrentThreadId();
    require(controls && controls!=HWND_BROADCAST && IsWindow(controls) && expectedThread,
        "development transport requires a live explicit fixture HWND");
    DWORD targetProcess{};
    const auto targetThread=GetWindowThreadProcessId(controls,&targetProcess);
    require(targetProcess==callerProcess && targetThread==expectedThread && targetThread!=callerThread,
        "development transport targets only the observed fixture process and UI thread");
    DWORD_PTR receiverBits{};
    SetLastError(ERROR_SUCCESS);
    const auto sent=SendMessageTimeoutW(controls,message,0,reinterpret_cast<LPARAM>(packet),
        SMTO_BLOCK|SMTO_ABORTIFHUNG,1000,&receiverBits);
    const auto lastError=GetLastError();
    DevTransportResult result{sent!=0,std::nullopt};
    if (result.transportSucceeded) result.receiverResult=static_cast<LRESULT>(receiverBits);
    Json record={{"schemaVersion",1},{"case",testCase},{"message",message},
        {"phase",message==WM_COPYDATA?"copyData":"readyQuery"},
        {"target",static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(controls))},
        {"targetProcessId",targetProcess},{"targetThreadId",targetThread},
        {"callerProcessId",callerProcess},{"callerThreadId",callerThread},
        {"transportSucceeded",result.transportSucceeded},{"apiReturn",sent},{"lastError",lastError},
        {"receiverResult",result.receiverResult?Json(*result.receiverResult):Json(nullptr)},
        {"transportFailure",result.transportSucceeded?Json(nullptr):Json(lastError==ERROR_SUCCESS?"generic_failure":"win32_error")}};
    if (message==WM_COPYDATA) record["packet"]=packet?Json{{"protocol",static_cast<std::uint64_t>(packet->dwData)},
        {"bytes",packet->cbData},{"dataPointerNonNull",packet->lpData!=nullptr}}:Json(nullptr);
    std::cerr<<"NATIVE_DEV_TRANSPORT "<<record.dump()<<'\n';
    return result;
}
DevTransportResult reloadResult(HWND controls,DWORD expectedThread,const COPYDATASTRUCT* packet,
    const char* testCase,bool transportNegative=false) {
    const auto deadline=GetTickCount64()+10000;
    do {
        const auto ready=sendDevMessage(controls,expectedThread,devReadyQuery,nullptr,testCase);
        require(ready.transportSucceeded,"own native readiness transport failed; see NATIVE_DEV_TRANSPORT");
        require(ready.receiverResult==LRESULT{0} || ready.receiverResult==LRESULT{1},
            "actual readiness receiver returns a known status");
        if (ready.receiverResult==LRESULT{1}) {
            const auto result=sendDevMessage(controls,expectedThread,WM_COPYDATA,packet,testCase);
            if (!result.transportSucceeded) {
                if (transportNegative) return result;
                throw std::runtime_error("own native COPYDATA transport failed; see NATIVE_DEV_TRANSPORT");
            }
            if (result.receiverResult!=LRESULT{0}) return result;
        }
        Sleep(10);
    } while (GetTickCount64()<deadline);
    throw std::runtime_error("own native dev-session dispatcher remained busy");
}
void devSessionCases(const fs::path& root,const fs::path& state,ObjectId selected,ObjectId peer,unsigned expectedFps) {
    const auto resume=root/L"resume-seed.bin",handoff=root/L"handoff-rejected.bin";
    DevSession session;session.position={100,100};session.measurement=false;session.detail=-1;
    session.selected=selected;session.selection={selected,peer};session.settingsTab=2;
    session.drafts[5]=expectedFps==72?L"73":L"72";
    require(saveDevSession(resume,session),"generate development resume seed within the isolated run root");
    const auto encoded=bytes(resume);const auto decoded=loadDevSession(resume);
    require(decoded && decoded->selected==selected && decoded->selection==session.selection &&
        decoded->settingsTab==session.settingsTab && decoded->drafts[5]==session.drafts[5],
        "generated resume seed round-trips its selection, tab and FPS draft");
    probe_test::NativeProbeHost resumed;resumed.start(state,SW_HIDE,true,resume);
    SurfaceCheckpoint resumedSurface(resumed);resumedSurface.verify();
    const auto controls=resumed.controls(),tabs=GetDlgItem(controls,187),fps=GetDlgItem(controls,162);
    require(SendMessageW(controls,devProtocolQuery,0,0)==static_cast<LRESULT>(devControlProtocol),
        "actual own native message loop publishes the development protocol");
    require(tabs && TabCtrl_GetCurSel(tabs)==1 && resumed.liveScene().selectedId==selected,
        "actual resume restores the primary selection and shows the asset tab at its current position");
    wchar_t draft[64]{};
    require(fps && GetWindowTextW(fps,draft,64)>0 && std::wstring(draft)==session.drafts[5] &&
        resumed.committedFps()==expectedFps,"resume restores an FPS draft without committing its value");
    const auto original=bytes(state);const auto generation=resumed.scene().generation;
    const auto preserved=[&] {
        return bytes(state)==original && resumed.scene().generation==generation && !fs::exists(handoff);
    };
    const auto rejectTransport=[&](const COPYDATASTRUCT* packet,const char* name) {
        const auto result=reloadResult(controls,resumedSurface.thread,packet,name,true);
        require(preserved(),"transport rejection preserves durable scene generation and rejected handoff absence");
        require(!result.transportSucceeded && !result.receiverResult.has_value(),name);
    };
    const auto rejectNative=[&](const COPYDATASTRUCT* packet,const char* name) {
        const auto result=reloadResult(controls,resumedSurface.thread,packet,name);
        require(preserved(),"native packet rejection preserves durable scene generation and rejected handoff absence");
        require(result.transportSucceeded && result.receiverResult==LRESULT{-1},name);
    };
    rejectTransport(nullptr,"null COPYDATASTRUCT is rejected by transport without native-result claims");
    const wchar_t empty[]=L"";
    COPYDATASTRUCT packet{devProtocol+1,static_cast<DWORD>(sizeof(empty)),const_cast<wchar_t*>(empty)};
    rejectNative(&packet,"different development protocol reaches native rejection");
    packet={devProtocol,static_cast<DWORD>(sizeof(wchar_t)),nullptr};
    // A valid struct with a null data field can reach native header validation.
    const auto nullDataResult=reloadResult(controls,resumedSurface.thread,&packet,"nonempty null payload rejection",true);
    require(preserved(),"null data rejection preserves durable scene generation and rejected handoff absence");
    require(nullDataResult.transportSucceeded?
        nullDataResult.receiverResult==LRESULT{-1}:!nullDataResult.receiverResult.has_value(),
        "null data field must be rejected by the observed transport or native layer");
    std::array<char,1> misaligned{};
    packet={devProtocol,static_cast<DWORD>(misaligned.size()),misaligned.data()};
    rejectNative(&packet,"owned misaligned development payload reaches native byte-count rejection");
    std::vector<char> oversized(65538,'\0');
    packet={devProtocol,static_cast<DWORD>(oversized.size()),oversized.data()};
    rejectNative(&packet,"fully owned oversized development payload reaches native size rejection");
    wchar_t unterminated[]{L'x',L'y'};
    packet={devProtocol,static_cast<DWORD>(sizeof(unterminated)),unterminated};
    rejectNative(&packet,"development packet without a final terminator is rejected");
    wchar_t embedded[]{L'x',L'\0',L'y',L'\0'};
    packet={devProtocol,static_cast<DWORD>(sizeof(embedded)),embedded};
    rejectNative(&packet,"development packet with an embedded terminator is rejected");
    auto path=handoff.wstring();packet={devProtocol,static_cast<DWORD>((path.size()+1)*sizeof(wchar_t)),path.data()};
    rejectNative(&packet,"out/ns handoff path is rejected by the unchanged out/dev-live/sessions admission policy");
    // Production accepts a handoff only below its dev-session root. This fresh
    // fixture directory never copies, enumerates, opens or deletes older sessions.
    const auto output=freshDevSessionDirectory();
    const auto accepted=output/L"handoff-native.bin",second=output/L"handoff-second.bin";
    require(!fs::exists(accepted) && !fs::exists(second),"accepted fixture handoff paths start absent");
    resumedSurface.verify();
    path=accepted.wstring();packet={devProtocol,static_cast<DWORD>((path.size()+1)*sizeof(wchar_t)),path.data()};
    const auto acceptedResult=reloadResult(controls,resumedSurface.thread,&packet,"accepted handoff");
    require(acceptedResult.transportSucceeded && acceptedResult.receiverResult==LRESULT{1},
        "dedicated production-admitted handoff saves and requests normal close");
    require(resumed.waitStopped(20000),"accepted reload reaches the host's own stopped acknowledgement");
    require(resumedSurface.close(),"accepted reload host joins and reclaims its observed own parent/image after stopped acknowledgement");
    require(resumed.scene().selectedId==selected,"the accepted handoff saves the restored primary selection to the scene");
    const auto saved=loadDevSession(accepted);
    const auto expectedSelection=std::set<ObjectId>{selected,peer};
    require(saved && saved->selected==selected && saved->settingsTab==session.settingsTab && !saved->measurement &&
        saved->drafts[5]==session.drafts[5] && std::set<ObjectId>(saved->selection.begin(),saved->selection.end())==expectedSelection,
        "actual accepted handoff captures primary and multi-selection, tab, measurement and FPS draft");
    probe_test::NativeProbeHost replacement;replacement.start(state,SW_HIDE,true,accepted);
    SurfaceCheckpoint replacementSurface(replacement);replacementSurface.verify();
    const auto replacementControls=replacement.controls();wchar_t restoredDraft[64]{};
    require(TabCtrl_GetCurSel(GetDlgItem(replacementControls,187))==1 && replacement.liveScene().selectedId==selected &&
        GetWindowTextW(GetDlgItem(replacementControls,162),restoredDraft,64)>0 && std::wstring(restoredDraft)==session.drafts[5] &&
        replacement.committedFps()==expectedFps,"explicit state+saved resume restarts through the actual native restore path");
    path=second.wstring();packet={devProtocol,static_cast<DWORD>((path.size()+1)*sizeof(wchar_t)),path.data()};
    const auto repeatedResult=reloadResult(replacementControls,replacementSurface.thread,&packet,"replacement accepted handoff");
    require(repeatedResult.transportSucceeded && repeatedResult.receiverResult==LRESULT{1} &&
        replacement.waitStopped(20000) && replacementSurface.close(),
        "replacement saves another accepted handoff, stops and reclaims its observed own parent/image");
    const auto repeated=loadDevSession(second);
    require(repeated && repeated->selected==selected && repeated->settingsTab==saved->settingsTab &&
        repeated->drafts[5]==saved->drafts[5] && std::set<ObjectId>(repeated->selection.begin(),repeated->selection.end())==expectedSelection,
        "saved resume restores the actual selection captured by the replacement's second handoff");
    require(bytes(resume)==encoded && !fs::exists(handoff),"resume seed remains unchanged and rejected handoff is never written");
}
}

int wmain(int count,wchar_t** arguments) {
    if (!SetEnvironmentVariableW(L"DMH_SETTINGS_DEV_URL",L"")) return 2;
    // The real smoke monitor relaunches this exact executable with inherited
    // handles. This is its private helper entry, not the product CLI parser.
    if (count>1 && std::wstring_view(arguments[1])==L"--drag-monitor") {
        if (count!=9) return 2;
        return probe_test::runIsolatedDragMonitor(count,arguments);
    }
    const bool smoke=count>1 && std::wstring_view(arguments[1])==L"--smoke";
    const bool staggeredShow=count>1 && std::wstring_view(arguments[1])==L"--staggered-show";
    const bool verificationLifecycle=count>1 && std::wstring_view(arguments[1])==L"--verification-lifecycle";
    const bool smokeArguments=smoke && (count==5 || (count==6 && std::wstring_view(arguments[5])==L"--no-gpu"));
    if (!(smokeArguments || ((staggeredShow || verificationLifecycle) && count==3) ||
        (!smoke && !staggeredShow && !verificationLifecycle && count==2))) {
        std::cerr<<"usage: NativeStudioSeparationTests <absolute-checkout/out/ns/isolation-root>\n"
            <<"or: NativeStudioSeparationTests --smoke <absolute-out/ns-root> <image> <report> [--no-gpu]\n"
            <<"or: NativeStudioSeparationTests --staggered-show <absolute-out/ns-root>\n"
            <<"or: NativeStudioSeparationTests --verification-lifecycle <absolute-out/ns-root>\n";
        return 2;
    }
    const auto com=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    if (FAILED(com)) return 2;
    try {
        if (smoke) {
            const auto result=smokeCase(fs::path(arguments[2]),fs::path(arguments[3]),fs::path(arguments[4]),count==6);
            CoUninitialize();return result;
        }
        if (staggeredShow) {
            staggeredShowCase(admittedRoot(fs::path(arguments[2])));
            CoUninitialize();return 0;
        }
        if (verificationLifecycle) {
            const auto root=admittedRoot(fs::path(arguments[2])),state=root/L"state.bin";
            const auto edit=std::ranges::find(objectMenuDefinitions,ObjectMenuCommand::EditMode,&ObjectMenuDefinition::command);
            require(edit!=objectMenuDefinitions.end() && edit->visibility==ObjectMenuVisibility::Always &&
                std::ranges::none_of(objectMenuDefinitions,[](const auto& item) {
                    return std::wstring_view(item.label)==settingsActionLabel(false);
                }),"object menus keep the edit-mode toggle and reserve app settings for blank space");
            const auto userRoot=favoritesPath().parent_path();
            const auto deniesUserProfile=[](const fs::path& path) {
                try { (void)checkedStudioStatePath(path); }
                catch (HRESULT code) { return code==E_ACCESSDENIED; }
                return false;
            };
            require(deniesUserProfile(userRoot/L"other-name.bin") && deniesUserProfile(userRoot/L"library"/L"other-name.bin"),
                "Studio state-path guard rejects the USER root and its library independently of the scene filename");
            require(checkedStudioStatePath(state)==state &&
                checkedStudioStatePath(userRoot/L"studio"/L"probe-state.bin")==userRoot/L"studio"/L"probe-state.bin",
                "Studio state-path guard admits a separate fixture and the canonical Studio root");
            seed(root,state);
            probe_test::NativeProbeHost host;
            host.start(state,SW_HIDE,true,{},{},false);
            host.checkStudioValidationLifecycle();
            require(host.close(),"the distinct development shutdown request exits after the verifier has closed");
            std::cout<<"Studio verification lifecycle passed\n";
            CoUninitialize();return 0;
        }
        const auto root=admittedRoot(fs::path(arguments[1])),state=root/L"state.bin";
        const auto [parent,child,peer]=seed(root,state);
        probe_test::NativeProbeHost host;host.start(state,SW_HIDE,true);
        SurfaceCheckpoint surface(host);surface.verify();
        edit(host,{parent},ProjectSetActive{true},probe_test::EditEffect::Unchanged);
        controlsCases(host);previewCases(host,state,peer);fpsCases(host,state);queuedImageCases(host,state,root,parent,child);
        surface.verify();
        const auto initial=host.scene();
        ProjectCreateObject create;create.initialComponent=ComponentType::Rectangle;create.parent=peer;
        edit(host,{},create,probe_test::EditEffect::Changed,"main",peer);
        auto created=host.scene();std::set<ObjectId> initialIds;for (const auto& value:initial.objects) initialIds.insert(value.id);
        ObjectId createdId{};for (const auto& value:created.objects) if (!initialIds.contains(value.id)) createdId=value.id;
        require(created.objects.size()==initial.objects.size()+1 && createdId && object(created,createdId).basic.rectangle &&
            object(created,createdId).transform.position==ObjectPosition::Normal &&
            std::any_of(created.links.begin(),created.links.end(),[&](const auto& link){return link.parent==peer && link.child==createdId;}) &&
            asset_script::objectOwner(asset_script::readWorkspace(created),createdId)=="main",
            "typed child creation persists Normal position, parent link, fresh identity and declared script ownership");
        edit(host,{parent},ProjectDuplicateObject{});
        const auto copied=host.scene();std::set<ObjectId> oldIds;for (const auto& value:created.objects) oldIds.insert(value.id);
        std::set<ObjectId> cloneIds;for (const auto& value:copied.objects) if (!oldIds.contains(value.id)) cloneIds.insert(value.id);
        require(cloneIds.size()==2 && copied.objects.size()==created.objects.size()+2,"typed duplicate copies the exact subtree with fresh IDs");
        require(std::any_of(copied.links.begin(),copied.links.end(),[&](const auto& link){return cloneIds.contains(link.parent)&&cloneIds.contains(link.child);}),
            "duplicate remaps the cloned parent-child link internally");
        for (const auto id:cloneIds) require(asset_script::objectOwner(asset_script::readWorkspace(copied),id)=="main","clone retains script ownership");
        auto stale=host.target(peer);++stale.epoch;
        unchanged(host,state,{{peer},ProjectSetActive{false},stale},"stale epoch cannot change a different scene owner");
        auto future=host.target(peer);++future.generation;
        unchanged(host,state,{{peer},ProjectSetActive{false},future},"future generation cannot mutate durable state");
        unchanged(host,state,{{peer},ProjectSetTransform{100,100,-1},host.target(peer)},"invalid transform preserves exact scene bytes");
        ProjectBatchComponentEdit invalid{BatchPatchFields{{
            BatchPatchField{ProjectPatchProperty{ProjectProperty::Name,std::wstring(L"must not survive failed batch")}},
            BatchPatchField{ProjectPatchProperty{ProjectProperty::UpdateMs,std::int64_t(maxObjectUpdateMs)+1}}}}};
        unchanged(host,state,{{peer,createdId},invalid,host.target(0)},"invalid atomic batch rolls back all candidate fields");
        edit(host,{parent},ProjectRemoveObjects{});
        const auto removed=host.scene();
        require(!contains(removed,parent) && !contains(removed,child) && contains(removed,peer) && contains(removed,createdId),
            "typed removal deletes only the selected subtree");
        for (const auto id:cloneIds) require(contains(removed,id),"removal preserves independent clones");
        edit(host,{},ProjectUndo{});
        require(contains(host.scene(),parent) && contains(host.scene(),child),"Undo restores removed subtree and relationships");
        edit(host,{},ProjectRedo{});
        require(!contains(host.scene(),parent) && !contains(host.scene(),child),"Redo removes the same subtree");
        surface.verify();
        const auto durable=host.scene();const auto closeBaseline=bytes(state);
        ProjectEditRequest finalPreview{{peer},ProjectPatchProperty{ProjectProperty::X,777.0},host.target(peer),FieldEditIntent::Preview};
        require(SUCCEEDED(host.edit(finalPreview).code),"preview can remain active at normal close");
        require(surface.close(),"normal close consumes completions, joins workers and reclaims the observed own parent/image");
        require(bytes(state)==closeBaseline,"closing an uncommitted preview preserves durable scene bytes");
        probe_test::NativeProbeHost restarted;restarted.start(state,SW_HIDE,true);
        SurfaceCheckpoint restartedSurface(restarted);restartedSurface.verify();
        edit(restarted,{peer},ProjectSetActive{object(durable,peer).transform.active},probe_test::EditEffect::Unchanged);
        const auto restored=restarted.scene();
        require(restored.sceneId==durable.sceneId && restored.generation==durable.generation &&
            object(restored,peer).transform.x==333.5 && !contains(restored,parent) && !contains(restored,child),
            "restart restores committed edits without an unfinished preview");
        const auto resumedFps=restarted.committedFps();
        restartedSurface.verify();
        require(restartedSurface.close(),"restarted isolated host closes and reclaims the observed own parent/image");
        devSessionCases(root,state,createdId,peer,resumedFps);
        require(!surfaceCleanupFailure,"all observed own surfaces are reclaimed, including exception cleanup guards");
        std::cout<<"PASS: "<<checks<<" API-only native separation checks; hidden HWND/message loop; no visual/input claim\n";
        CoUninitialize();return 0;
    } catch (const std::exception& error) {std::cerr<<"FAIL after "<<checks<<" checks: "<<error.what()<<'\n';}
      catch (...) {std::cerr<<"FAIL after "<<checks<<" checks: native fixture exception\n";}
    CoUninitialize();return 1;
}
