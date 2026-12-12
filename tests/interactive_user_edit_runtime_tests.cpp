#include "native_probe_host.hpp"
#include "native/domains/assets/asset_library.hpp"
#include "native/image.hpp"
#include "native/domains/assets/library_service.hpp"
#include "native/gallery_profile.hpp"
#include "native/profile_transaction.hpp"
#include "native/domains/persistence/state_core.hpp"
#include "native/domains/persistence/scene_snapshot.hpp"
#include "native/domains/rendering/text_scene.hpp"
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace {
using namespace hud;
using Json=nlohmann::json;
using namespace std::chrono_literals;
unsigned checks{};
Json evidence=Json::array();
void require(bool value,const char* message) {
    ++checks;
    evidence.push_back({{"passed",value},{"message",message}});
    if (!value) throw std::runtime_error(message);
}
template<class F> bool until(F predicate,unsigned milliseconds=10000) {
    const auto deadline=GetTickCount64()+milliseconds;
    do {if (predicate()) return true;std::this_thread::sleep_for(10ms);} while (GetTickCount64()<deadline);
    return false;
}
const SavedObject& object(const ProbeState& state,ObjectId id) {
    const auto found=std::find_if(state.objects.begin(),state.objects.end(),[&](const auto& value){return value.id==id;});
    if (found==state.objects.end()) throw std::runtime_error("isolated runtime object missing");
    return *found;
}
void bitmap(const std::filesystem::path& path,unsigned shade) {
    std::string data(54+64,'\0');data[0]='B';data[1]='M';
    const auto put16=[&](std::size_t at,std::uint16_t value){for(unsigned n=0;n<2;++n)data[at+n]=char(value>>(8*n));};
    const auto put32=[&](std::size_t at,std::uint32_t value){for(unsigned n=0;n<4;++n)data[at+n]=char(value>>(8*n));};
    put32(2,static_cast<std::uint32_t>(data.size()));put32(10,54);put32(14,40);put32(18,4);put32(22,4);
    put16(26,1);put16(28,32);put32(34,64);
    for(std::size_t at=54;at<data.size();at+=4){data[at]=char(shade);data[at+1]=char(shade);data[at+2]=char(shade);data[at+3]=char(255);}
    std::ofstream output(profile_detail::ioPath(path),std::ios::binary);output.write(data.data(),static_cast<std::streamsize>(data.size()));
    if(!output)throw std::runtime_error("write isolated resource bitmap");
}
ProbeState fixture(const std::filesystem::path& root) {
    ProbeState state; initializeSceneIdentity(state);
    for (ObjectId id=1;id<=3;++id) {
        auto value=SceneObject::create(id);value.name=L"Isolated "+std::to_wstring(id);
        value.basic.rectangle.emplace();value.object.x=100*double(id);value.object.y=100;
        if (id==1) {value.basic.text.emplace();value.basic.text->sizeMode=TextSizeMode::Fixed;}
        if (id==3) {
            value.basic.outline.emplace();
            value.basic.outline->options.value={0x00ff00,2};
            value.basic.outline->resolved=value.basic.outline->options.value;
        }
        state.objects.push_back(saveObject(value));
    }
    bitmap(root/L"first.bmp",80);bitmap(root/L"second.bmp",160);
    ImageCache cache(root/L"images");const auto image=cache.load((root/L"first.bmp").wstring());
    auto visual=SceneObject::create(4);visual.object.x=400;visual.object.y=100;visual.basic.image.emplace();
    visual.basic.image->path=image->storagePath;visual.basic.image->width=image->width;visual.basic.image->height=image->height;
    state.objects.push_back(saveObject(visual));
    auto automatic=SceneObject::create(5);automatic.object.x=20;automatic.object.y=20;automatic.object.scale=1.25;
    automatic.object.rotation=15;automatic.object.resizePivotX=ResizePivotX::Left;automatic.object.resizePivotY=ResizePivotY::Top;
    automatic.basic.text.emplace();automatic.basic.text->content=L"A";
    automatic.basic.rectangle.emplace();automatic.basic.image.emplace();automatic.basic.image->path=image->storagePath;
    automatic.basic.image->image=image;automatic.basic.image->width=image->width;automatic.basic.image->height=image->height;
    std::wstring error;require(SUCCEEDED(prepareObjectText(automatic,error)),"prepare isolated automatic text baseline");
    auto parent=SceneObject::create(6);parent.object.x=50;parent.object.y=50;
    parent.object.resizePivotX=ResizePivotX::Right;parent.object.resizePivotY=ResizePivotY::Bottom;
    parent.basic.rectangle.emplace();parent.basic.text.emplace();parent.basic.text->sizeMode=TextSizeMode::Fixed;
    parent.basic.childSize=ChildSizeComponent{5,true,true,10,8};
    setObjectSize(parent,automatic.object.width+10,automatic.object.height+8,true);
    auto grandparent=SceneObject::create(7);grandparent.object.x=500;grandparent.object.y=200;
    grandparent.basic.rectangle.emplace();grandparent.basic.childSize=ChildSizeComponent{6,true,false,12,0};
    setObjectSize(grandparent,parent.object.width+12,100,true);
    state.objects.push_back(saveObject(automatic));state.objects.push_back(saveObject(parent));state.objects.push_back(saveObject(grandparent));
    const auto otherImage=cache.load((root/L"second.bmp").wstring());
    auto other=SceneObject::create(8);other.object.x=600;other.object.y=100;other.basic.image.emplace();
    other.basic.image->path=otherImage->storagePath;other.basic.image->width=otherImage->width;other.basic.image->height=otherImage->height;
    state.objects.push_back(saveObject(other));
    state.links={{6,5},{7,6}};state.nextObjectId=9;state.selectedId=1;
    const Json emptyBaseline={{"objects",Json::array()},{"links",Json::array()}};
    state.libraryMetadata=Json{{"version",2},{"instances",Json::array({
        {{"id","first"},{"assetId","isolated-a"},{"revision",40},{"devRevision","r1.dev.40"},{"hash",std::string(64,'0')},
            {"baseline",emptyBaseline},{"elements",{{"1",1u},{"3",3u},{"4",4u},{"5",5u},{"6",6u},{"7",7u},{"8",8u}}}},
        {{"id","second"},{"assetId","isolated-b"},{"revision",40},{"devRevision","r1.dev.40"},{"hash",std::string(64,'1')},
            {"baseline",emptyBaseline},{"elements",{{"2",2u}}}}
    })}}.dump();
    return state;
}
std::shared_ptr<const UserEditBindingPlan> bindings(const ProbeState& state) {
    auto result=std::make_shared<UserEditBindingPlan>();result->sceneId=state.sceneId;result->token="isolated-runtime-bindings-v1";
    result->model={{"instances",Json::array({
        {{"instanceId","first"},{"assetId","isolated-a"},{"displayName","first"},{"controls",Json::array()}},
        {{"instanceId","second"},{"assetId","isolated-b"},{"displayName","second"},{"controls",Json::array()}}
    })},{"diagnostics",Json::array()}};
    const auto snapshot=SceneSnapshot::fromState(state);
    const auto add=[&](const char* instance,const char* id,const char* field,const char* kind,ObjectId target) {
        Json declaration={{"id",id},{"field",field},{"kind",kind},{"label",id},
            {"target",{{"objectId",target}}}};
        declaration=LibraryManager::canonicalUserControls(state,Json::array({declaration})).at(0);
        UserEditBinding binding;binding.instanceId=instance;binding.controlId=id;binding.field=field;
        binding.declaration=declaration;binding.objectId=target;
        const auto key=std::make_pair(binding.instanceId,binding.controlId);
        result->objectControls[{target,field}].push_back(key);
        auto shown=declaration;shown.erase("field");shown.erase("target");shown["value"]=userEditBindingValue(binding,*snapshot);
        result->model["instances"][std::string_view(instance)=="first"?0:1]["controls"].push_back(std::move(shown));
        result->controls.emplace(key,std::move(binding));
    };
    add("first","enabled","active","boolean",1);add("second","enabled","active","boolean",2);
    add("first","scale","scale","number",1);add("first","drag","dragEnabled","boolean",1);
    add("first","snap","dragSnapAlways","boolean",1);add("first","width","outline.width","number",3);
    add("first","color","outline.color","color",3);add("first","caption","text.content","text",1);
    add("first","ink","text.color","color",1);add("first","alpha","text.opacity","number",1);
    add("first","image","image.path","imageFile",4);
    add("first","image-offset","image.offsetX","number",4);
    add("first","shared-image-offset","image.offsetX","number",5);
    add("first","other-image-offset","image.offsetX","number",8);
    add("first","auto-caption","text.content","text",5);
    return result;
}
Json input(const char* instance,const char* control,Json value,std::uint64_t sequence,const char* client="runtime") {
    return {{"clientId",client},{"instanceId",instance},{"controlId",control},{"value",std::move(value)},
        {"sequence",std::to_string(sequence)}};
}
void allApplied(const probe_test::InteractiveBatchResult& result) {
    const auto rejected=std::find_if(result.acknowledgements.begin(),result.acknowledgements.end(),
        [](const auto& value){return !value.is_object() || value.value("status",std::string{})!="applied";});
    if (rejected!=result.acknowledgements.end()) evidence.push_back({{"unexpectedAcknowledgement",*rejected}});
    require(!result.acknowledgements.empty() && rejected==result.acknowledgements.end(),
        "actual settings command acknowledges every ready native input before storage");
}
void run(const std::filesystem::path& root) {
    const auto stateFile=root/L"scene.bin";
    auto initial=fixture(root);require(SUCCEEDED(saveProbeState(stateFile,initial)),"write isolated native fixture with existing codec");
    std::atomic<bool> delay{},entered{},failNext{};
    std::atomic<unsigned> writes{};
    probe_test::NativeProbeHost host;
    host.start(stateFile,SW_HIDE,true,{},[&](const ProbeState&) {
        ++writes;
        if (failNext.exchange(false)) return HRESULT_FROM_WIN32(ERROR_WRITE_FAULT);
        if (delay.load()) {entered=true;std::this_thread::sleep_for(1500ms);}
        return S_OK;
    });
    host.seedInteractiveBindings(bindings(initial));
    const auto baseline=host.interactiveStatus().at("durableGeneration").get<std::uint64_t>();
    delay=true;
    allApplied(host.interactiveInputs({input("first","enabled",false,1)}));host.flushInteractive();
    require(until([&]{return entered.load();}),"injected 1500ms write delay starts on the persistence worker");
    require(!object(host.liveScene(),1).transform.active && host.interactiveStatus().at("durableGeneration")==baseline,
        "actual HUD object changes while its save is still delayed");
    std::vector<Json> commands;commands.reserve(1000);
    for (unsigned i=0;i<1000;++i) {
        const auto sequence=std::uint64_t(i)+2;
        if (i%5==0) commands.push_back(input("first","enabled",bool(i%2),sequence));
        else if (i%5==1) commands.push_back(input("second","enabled",bool(i%2),sequence));
        else if (i%5==2) commands.push_back(input("first","scale",1.0+double(i)/1000,sequence));
        else if (i%5==3) commands.push_back(input("first","drag",bool(i%2),sequence));
        else commands.push_back(input("first","width",2.0+double(i%10),sequence));
    }
    const auto batch=host.interactiveInputs(std::move(commands));allApplied(batch);
    auto live=host.liveScene();
    require(object(live,1).transform.active && !object(live,2).transform.active &&
        std::abs(object(live,1).transform.scale-1.997)<1e-12 && !object(live,1).transform.dragEnabled &&
        object(live,3).basic.outline->resolved.width==11,
        "1000 concurrent option/instance changes preserve all final live values and the resolved Outline width");
    require(batch.metrics.wholeSceneEncodes==0 && batch.metrics.packageReads==0 && batch.metrics.fullSceneRestores==0 &&
        batch.metrics.workspaceSnapshots==0 && batch.metrics.bindingCompiles==0,
        "native input path performs zero full encoding package reads scene restores snapshots or binding recompiles");
    auto samples=batch.milliseconds;std::sort(samples.begin(),samples.end());
    const auto p95=samples[samples.size()*95/100];
    evidence.push_back({{"kind","native-performance"},{"count",samples.size()},{"p95Ms",p95},{"targetMs",16},
        {"targetMet",p95<=16},{"webViewDisplayExecuted",false},{"wholeSceneEncodes",batch.metrics.wholeSceneEncodes},
        {"packageReads",batch.metrics.packageReads},{"fullSceneRestores",batch.metrics.fullSceneRestores}});
    const auto beforeUndo=host.interactiveStatus().at("acceptedGeneration").get<std::uint64_t>();
    auto undone=host.interactiveHistory(false);
    require(SUCCEEDED(undone.code) && !undone.durable && object(host.liveScene(),3).basic.outline->resolved.width==6,
        "Undo applies native values while the save queue is active");
    auto redone=host.interactiveHistory(true);
    require(SUCCEEDED(redone.code) && !redone.durable && object(host.liveScene(),3).basic.outline->resolved.width==11 &&
        host.interactiveStatus().at("acceptedGeneration").get<std::uint64_t>()==beforeUndo+2,
        "Redo creates a new monotonic accepted generation without waiting for durability");
    require(host.interactiveStatus().at("undoCount").get<unsigned>()<=20 &&
        host.interactiveStatus().at("streamCount").get<unsigned>()<=8,
        "history and latest field stream owners stay bounded after 1000 inputs");
    const auto beforeStale=host.interactiveStatus().at("acceptedGeneration");
    host.interactiveInputs({input("first","scale",9,2)});
    require(host.interactiveStatus().at("acceptedGeneration")==beforeStale &&
        std::abs(object(host.liveScene(),1).transform.scale-1.997)<1e-12,
        "an older same-stream request cannot overwrite a newer accepted value");
    allApplied(host.interactiveInputs({input("first","drag",true,1002)}));
    const auto original=object(host.acceptedScene(),1).transform;
    require(host.beginObjectDrag(1) && host.moveObjectDrag(40,20),"begin and move an isolated native gesture through its real input owner");
    allApplied(host.interactiveInputs({input("first","scale",2.25,1003)}));
    require(host.moveObjectDrag(60,30) && object(host.liveScene(),1).transform.scale==2.25,
        "a later gesture move keeps the newly accepted scale");
    allApplied(host.interactiveInputs({input("first","snap",true,1004),input("first","drag",false,1005)}));
    host.cancelObjectDrag();live=host.liveScene();
    require(object(live,1).transform.x==original.x && object(live,1).transform.y==original.y &&
        object(live,1).transform.scale==2.25 && !object(live,1).transform.dragEnabled && object(live,1).transform.dragSnapAlways,
        "gesture cancellation restores only temporary position and retains scale drag and snap edits");
    delay=false;host.flushInteractive();
    require(until([&]{const auto value=host.interactiveStatus();return !value.at("dirty").get<bool>() && !value.at("inFlight").get<bool>();},15000),
        "latest cumulative accepted generation becomes durable after old saves finish");
    failNext=true;
    allApplied(host.interactiveInputs({input("first","scale",2.4,1006)}));host.flushInteractive();
    require(until([&]{return host.interactiveStatus().at("error").get<std::int32_t>()<0;}) &&
        object(host.liveScene(),1).transform.scale==2.4 && host.interactiveStatus().at("dirty").get<bool>(),
        "a write failure retains the newest visible state and marks it unsaved");
    failNext=true;
    host.nativeCommand({{"action","asset.removeInstance"},{"instanceId","first"},{"requestId","isolated-barrier-failure"}});
    require(until([&]{const auto status=host.interactiveStatus();const auto& operation=status.at("lastOperation");
        return operation.value("requestId",std::string{})=="isolated-barrier-failure" && operation.value("terminal",false) &&
            operation.value("errorCode",std::string{})=="SCENE_SAVE_BARRIER_FAILED";}) &&
        host.liveScene().objects.size()==initial.objects.size() && object(host.liveScene(),1).transform.scale==2.4,
        "a failed save barrier aborts structural instance removal and preserves the unsaved native scene");
    failNext=false;
    host.interactiveInputs({{{"action","userEdit.retrySave"}}});
    require(until([&]{const auto value=host.interactiveStatus();return !value.at("dirty").get<bool>() && value.at("error")==0;}),
        "manual retry persists the retained latest state");
    host.interactiveInputs({input("first","caption","이전 텍스트",1,"text-prep"),
        input("first","caption","최신 텍스트 😶",2,"text-prep"),input("first","ink","#123456",1,"text-prep"),
        input("first","alpha",0.25,1,"text-prep")});
    require(until([&]{const auto state=host.liveScene();const auto& text=*object(state,1).basic.text;
        return text.content==L"최신 텍스트 😶" && text.color==0x123456 && text.opacity==0.25;}),
        "superseded text preparation and concurrent paint fields converge on the latest native text");
    require(host.interactiveStatus().at("unpreparedText")==0,"prepared renderer text matches every accepted text component");
    const auto beforeGeometry=host.acceptedScene();
    host.interactiveInputs({input("first","auto-caption","Wide automatic text grows with a pivot 😶",1,"geometry-prep")});
    require(until([&]{return object(host.liveScene(),5).basic.text->content==L"Wide automatic text grows with a pivot 😶";}),
        "automatic text waits for the complete prepared geometry patch");
    const auto geometry=host.liveScene();const auto acceptedGeometry=host.acceptedScene();
    const auto& child=object(geometry,5);const auto& sizedParent=object(geometry,6);const auto& grandparent=object(geometry,7);
    auto expectedPivot=object(beforeGeometry,5).transform;
    const auto pivotValid=adjustCentreForResize(expectedPivot,expectedPivot.width,expectedPivot.height,
        child.transform.width,child.transform.height);
    evidence.push_back({{"kind","automatic-text-pivot"},{"unroundedX",expectedPivot.x},{"unroundedY",expectedPivot.y},
        {"actualX",child.transform.x},{"actualY",child.transform.y},{"liveWidth",child.transform.width},
        {"liveHeight",child.transform.height},{"acceptedWidth",object(acceptedGeometry,5).transform.width},
        {"acceptedHeight",object(acceptedGeometry,5).transform.height}});
    require(pivotValid && child.transform.width>object(beforeGeometry,5).transform.width &&
        child.transform.x==std::round(expectedPivot.x) && child.transform.y==std::round(expectedPivot.y) &&
        child.basic.rectangle->width==child.transform.width && child.basic.image->width==child.transform.width &&
        child.basic.image->height==child.transform.height,
        "automatic text updates image and rectangle mirrors and rounds the rotated resize pivot to whole DIP");
    require(sizedParent.transform.width==child.transform.width+10 && sizedParent.transform.height==child.transform.height+8 &&
        sizedParent.basic.rectangle->width==sizedParent.transform.width && sizedParent.basic.text->width==sizedParent.transform.width &&
        grandparent.transform.width==sizedParent.transform.width+12 && grandparent.basic.rectangle->width==grandparent.transform.width &&
        object(acceptedGeometry,5).transform.width==child.transform.width &&
        object(acceptedGeometry,6).transform.width==sizedParent.transform.width && host.interactiveStatus().at("unpreparedText")==0,
        "ChildSize ancestors and fixed-text layouts settle together before native acceptance");
    const auto visuals=host.interactiveInputs({input("first","image-offset",12,1,"shared-visual")});
    allApplied(visuals);
    const auto visualScene=host.liveScene();
    const auto firstOffset=object(visualScene,4).basic.image->offsetX;
    const auto sharedOffset=object(visualScene,5).basic.image->offsetX;
    const auto unrelatedOffset=object(visualScene,8).basic.image->offsetX;
    evidence.push_back({{"kind","image-visual-projection"},{"imageBindings",3},
        {"changedImageBindingComparisons",visuals.metrics.imageVisualProjectionComparisons},
        {"offsets",{firstOffset,sharedOffset,unrelatedOffset}}});
    require(firstOffset==12 && sharedOffset==12 && unrelatedOffset==0 && visuals.metrics.imageVisualProjectionComparisons==2,
        "compare image-adjustment bindings only for objects sharing the changed image hash");
    ImageCache expectedImages(root/L"images");const auto expectedImage=expectedImages.load((root/L"second.bmp").wstring());
    host.interactiveInputs({input("first","image",profile_detail::utf8((root/L"first.bmp").wstring()),1,"image-prep"),
        input("first","image",profile_detail::utf8((root/L"second.bmp").wstring()),2,"image-prep")});
    require(until([&]{return object(host.liveScene(),4).basic.image->path==expectedImage->storagePath;}),
        "only the latest image preparation updates the native managed resource reference");
    delay=true;
    allApplied(host.interactiveInputs({input("first","scale",2.6,1007)}));
    require(host.interactiveStatus().at("dirty").get<bool>(),"structural success case starts with an unsaved accepted option");
    host.nativeCommand({{"action","asset.removeInstance"},{"instanceId","second"},{"requestId","isolated-barrier-success"}});
    const bool terminal=until([&]{const auto status=host.interactiveStatus();const auto& operation=status.at("lastOperation");
        return operation.value("requestId",std::string{})=="isolated-barrier-success" && operation.value("terminal",false);},15000);
    const auto operation=host.interactiveStatus().at("lastOperation");
    if (!terminal || !operation.value("durable",false))
        evidence.push_back({{"structuralOperation",operation}});
    require(terminal && operation.value("durable",false) && operation.value("hresult",std::int32_t(-1))>=0,
        "successful save barrier flushes the latest option before committing structural instance removal");
    delay=false;
    const auto transitioned=host.liveScene();
    require(std::none_of(transitioned.objects.begin(),transitioned.objects.end(),[](const auto& value){return value.id==2;}) &&
        transitioned.objects.size()+1==initial.objects.size() && object(transitioned,1).transform.scale==2.6 &&
        object(transitioned,1).basic.text->content==L"최신 텍스트 😶" && object(transitioned,4).basic.image->path==expectedImage->storagePath &&
        object(transitioned,5).transform.width==child.transform.width && !host.interactiveStatus().at("barrier").get<bool>(),
        "structural transition removes only the selected instance and retains accepted options resources and settled geometry");
    require(host.close(),"normal native close finishes after the durable structural transition");
    const auto cold=loadProbeState(stateFile);
    require(SUCCEEDED(cold.code) && cold.found && object(cold.state,1).transform.scale==2.6 &&
        object(cold.state,1).transform.dragSnapAlways && !object(cold.state,1).transform.dragEnabled &&
        object(cold.state,1).basic.text->content==L"최신 텍스트 😶" && object(cold.state,4).basic.image->path==expectedImage->storagePath &&
        std::none_of(cold.state.objects.begin(),cold.state.objects.end(),[](const auto& value){return value.id==2;}),
        "cold native reload restores the final saved values including edits accepted during a gesture");
}

void verifyGalleryLayoutQuietPeriod(const std::filesystem::path& owner) {
    const auto root=owner/L"gallery-저장";
    std::filesystem::create_directories(profile_detail::ioPath(root));
    struct MessageWindow {
        HWND handle=CreateWindowExW(0,L"STATIC",L"",0,0,0,0,0,HWND_MESSAGE,nullptr,nullptr,nullptr);
        ~MessageWindow() { if (handle) DestroyWindow(handle); }
    } window;
    require(window.handle!=nullptr,"create the isolated gallery notification window");
    LibraryService service(window.handle,WM_APP+43,root,root/L"scene.bin");
    const auto receive=[&](const std::string& id) {
        std::optional<LibraryWorkResult> matched;
        require(until([&] {
            while (auto next=service.take()) {
                if (next->terminal) service.consume(next->requestId,next->internal);
                if (next->requestId==id) {matched=std::move(*next);return true;}
            }
            return false;
        }),"observe the gallery worker's terminal response");
        return std::move(*matched);
    };
    const auto ownerId=gallery_profile::currentOwner;
    const auto rename=[&](const char* folder,const char* name) {
        const auto id=profile_detail::token();
        require(service.submit({{"action","objectEditor.galleryRenameFolder"},{"requestId",id},
            {"assetId",ownerId},{"folderId",folder},{"name",name}}),"submit accepted gallery layout edit");
        const auto reply=receive(id);
        require(SUCCEEDED(reply.result.code) && reply.terminal && !reply.durable && reply.phase=="applied" &&
            reply.galleryState.at("folderNames").at(folder)==name,"publish gallery layout before disk durability");
    };
    const auto index=custom_resources::imageLayoutPath(root);
    rename("food","First");
    const auto firstAccepted=std::chrono::steady_clock::now();
    std::this_thread::sleep_for(750ms);
    rename("food","Latest");
    const auto finalAccepted=std::chrono::steady_clock::now();
    std::this_thread::sleep_until(firstAccepted+5100ms);
    require(!std::filesystem::exists(profile_detail::ioPath(index)) && service.gallerySaveStatus()==S_FALSE,
        "an obsolete five-second deadline cannot save a newer gallery edit early");
    require(until([&]{return service.gallerySaveStatus()==S_OK;},8500) &&
        gallery_profile::read(root,ownerId).at("folderNames").at("food")=="Latest",
        "the gallery worker saves only the latest accepted layout after its quiet period");
    evidence.push_back({{"kind","gallery-save-quiet-period"},
        {"observedDurableMs",std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now()-finalAccepted).count()}});

    rename("food","Retry");
    const auto original=profile_detail::hash(index);
    struct FileLock {
        HANDLE handle{};
        ~FileLock() { if (handle!=INVALID_HANDLE_VALUE && handle) CloseHandle(handle); }
    };
    {
        FileLock locked{CreateFileW(profile_detail::ioPath(index).c_str(),GENERIC_READ,FILE_SHARE_READ,
            nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr)};
        require(locked.handle!=INVALID_HANDLE_VALUE && service.flushGalleryLayouts(),
            "force the pending gallery layout while the old index is locked");
        require(until([&]{return FAILED(service.gallerySaveStatus());}) && profile_detail::hash(index)==original &&
            service.galleryLayout(ownerId)->at("folderNames").at("food")=="Retry",
            "a failed flush preserves the old file and the latest accepted unsaved layout");
    }
    // Both folders belong to the same profile-owned gallery layout.
    rename("tools","Also pending");
    const auto pending=service.galleryLayout(ownerId);
    require(pending && pending->at("folderNames").at("food")=="Retry" &&
        pending->at("folderNames").at("tools")=="Also pending" && profile_detail::hash(index)==original,
        "a second folder edit preserves the pending retry and leaves the prior file intact");
    require(service.flushGalleryLayouts() && until([&]{return service.gallerySaveStatus()==S_OK;}),
        "one retry settles the shared gallery layout");
    const auto saved=gallery_profile::read(root,ownerId);
    require(saved.at("folderNames").at("food")=="Retry" && saved.at("folderNames").at("tools")=="Also pending",
        "a fresh read restores both folder changes from the retried layout");
}
}
int wmain(int argc,wchar_t** argv) {
    const auto com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    std::filesystem::path root;bool passed=false;
    try {
        if (FAILED(com)) throw com;
        if (argc!=2) throw std::runtime_error("usage: InteractiveUserEditRuntimeTests <isolated out/ns/interactive-user-edit-runtime-* parent>");
        const auto project=std::filesystem::absolute(profile_detail::path(__FILE__)).parent_path().parent_path();
        const auto allowed=profile_detail::normalized(project/L"out"/L"ns");
        const auto parent=profile_detail::normalized(std::filesystem::path(argv[1]));
        if (!std::filesystem::path(argv[1]).is_absolute() || !profile_detail::within(allowed,parent) || parent==allowed ||
            parent.filename().wstring().rfind(L"interactive-user-edit-runtime-",0)!=0) throw std::runtime_error("runtime fixture parent must stay under out/ns");
        root=parent/(std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64()));
        profile_detail::ordinaryPath(allowed,root);
        if (std::filesystem::exists(profile_detail::ioPath(root))) throw std::runtime_error("runtime fixture never overwrites an existing root");
        std::filesystem::create_directories(profile_detail::ioPath(root));
        run(root);
        verifyGalleryLayoutQuietPeriod(root);
        passed=true;
    } catch (const std::exception& error) {evidence.push_back({{"passed",false},{"error",error.what()}});std::cerr<<error.what()<<'\n';}
      catch (HRESULT error) {evidence.push_back({{"passed",false},{"hresult",static_cast<std::int32_t>(error)}});}
      catch (...) {evidence.push_back({{"passed",false},{"error","unknown native exception"}});}
    Json report={{"passed",passed},{"checks",checks},{"evidence",evidence},{"webViewDisplayExecuted",false}};
    if (!root.empty()) {std::ofstream output(profile_detail::ioPath(root/L"report.json"),std::ios::binary);output<<report.dump(2);}
    std::cout<<report.dump()<<'\n';if(SUCCEEDED(com))CoUninitialize();return passed?0:1;
}
