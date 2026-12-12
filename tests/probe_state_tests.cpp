#include <windows.h>
#include <objbase.h>
#include <commctrl.h>
#include "native/domains/persistence/probe_state.hpp"
#include "native/dev_session.hpp"
#include "native/domains/editor/object_component_edit.hpp"
#include "native/project_status_panel.hpp"
#include "native_probe_host.hpp"
#include "probe_ui_helpers.hpp"
#include "native/favorites.hpp"
#include "native/monitor_environment.hpp"
#include "native/domains/scene/scene_cache.hpp"
#include <fstream>
#include <array>
#include <algorithm>
#include <iterator>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
int failures{},checks{};
void check(bool value,const char* name) {
    ++checks;
    if (!value) { ++failures; std::cerr<<"FAIL: "<<name<<'\n'; }
}
std::vector<unsigned char> readBytes(const std::filesystem::path& path) {
    std::ifstream input(path,std::ios::binary);
    return {std::istreambuf_iterator<char>(input),std::istreambuf_iterator<char>()};
}
struct Child {
    probe_test::NativeProbeHost host;
    HWND window{};
    void start(const std::filesystem::path&,const std::filesystem::path& state) {
        host.start(state); window=host.controls();
        const auto tree=GetDlgItem(window,hud::ProjectStatusPanel::treeId);
        const auto details=GetDlgItem(window,hud::ProjectStatusPanel::detailsId);
        const auto properties=GetDlgItem(window,hud::ProjectStatusPanel::propertiesEditId);
        wchar_t kind[32]{};
        if (!tree || !details || !TreeView_GetCount(tree) ||
            !GetClassNameW(details,kind,32) || std::wstring_view(kind)!=L"Static" || !properties)
            throw std::runtime_error("restored project tree, summary and properties button");
    }
    template<class T> void edit(hud::ObjectId id,T value,probe_test::EditEffect expected=probe_test::EditEffect::Changed) {
        if (FAILED(host.edit({{id},std::move(value)},expected).code)) throw std::runtime_error("native project edit");
    }
    bool close() { return host.close(); }
};
int hoverLayoutCodecOnly(const std::filesystem::path& evidenceRoot) {
    using namespace hud;
    if (!evidenceRoot.is_absolute()) throw std::runtime_error("hover layout evidence root must be absolute");
    const auto root=evidenceRoot/(L"이웃 배치 😶-"+std::to_wstring(GetCurrentProcessId()));
    if (std::filesystem::exists(root)) throw std::runtime_error("hover layout checks require a fresh isolated root");
    std::filesystem::create_directories(root);
    auto runtime=SceneObject::createGroup(4100);
    setObjectSize(runtime,80,80);
    runtime.custom.objectGroup->hoverLayout=SlotHoverLayoutSettings{3,2.5};
    runtime.basic.animation.emplace();
    runtime.basic.animation->showStartScale=0.7;runtime.basic.animation->releaseEndScale=0.4;
    runtime.basic.hoverFeedback.emplace();runtime.basic.hoverFeedback->scale=1.37;
    runtime.basic.hoverFeedback->enter={Ease::Out,4,130};
    runtime.basic.hoverFeedback->exit={Ease::In,5,160};
    runtime.basic.hoverFeedback->pressEnabled=false;runtime.basic.hoverFeedback->outlineEnabled=false;
    ProbeState state;state.objects={saveObject(runtime)};
    const auto path=root/L"hover-layout.bin";
    check(SUCCEEDED(saveProbeState(path,state)),"save the new row layout with independent mouse-emphasis settings");
    const auto bytes=readBytes(path);const auto decoded=loadProbeState(path);
    check(SUCCEEDED(decoded.code) && decoded.state.objects.size()==1,"read the versioned row-layout record");
    if (FAILED(decoded.code) || decoded.state.objects.size()!=1) return 1;
    const auto& value=decoded.state.objects.front();
    check(value.custom.objectGroup->hoverLayout==runtime.custom.objectGroup->hoverLayout &&
        value.basic.hoverFeedback==runtime.basic.hoverFeedback && value.basic.animation==runtime.basic.animation,
        "new codec preserves independent layout, hover, press and Animation settings");
    const auto second=root/L"hover-layout-roundtrip.bin";
    check(SUCCEEDED(saveProbeState(second,decoded.state)) && readBytes(second)==bytes,
        "a cold row-layout round trip preserves the complete scene bytes");
    auto invalid=decoded.state;invalid.objects.front().custom.objectGroup->hoverLayout->extraSpacing=-1;
    check(FAILED(saveProbeState(path,invalid)) && readBytes(path)==bytes,
        "invalid row spacing is rejected without replacing the saved scene");
    const std::array<unsigned char,4> marker{'H','L','Y','T'};
    auto future=bytes;const auto mark=std::search(future.begin(),future.end(),marker.begin(),marker.end());
    check(mark!=future.end(),"new group layout has a distinct versioned record marker");
    if (mark!=future.end()) {
        const auto offset=static_cast<std::size_t>(std::distance(future.begin(),mark))+marker.size();
        if (offset+sizeof(std::uint32_t)<=future.size()) {
            auto grid=decoded.state;
            auto& layout=grid.objects.front().custom.objectGroup->hoverLayout;
            layout->grid=true;
            const auto gridPath=root/L"hover-layout-grid.bin";
            auto gridBytes=bytes;gridBytes[offset]=2;
            check(SUCCEEDED(saveProbeState(gridPath,grid)) && readBytes(gridPath)==gridBytes,
                "grid hover writes the version 2 record with the same radius and spacing");
            const auto decodedGrid=loadProbeState(gridPath);
            check(SUCCEEDED(decodedGrid.code) && decodedGrid.state.objects.size()==1 &&
                decodedGrid.state.objects.front().custom.objectGroup &&
                decodedGrid.state.objects.front().custom.objectGroup->hoverLayout==layout,
                "grid hover reads the supported version 2 record");
            future[offset]=3;future[offset+1]=future[offset+2]=future[offset+3]=0;
            const auto unsupported=root/L"future-layout.bin";
            {std::ofstream output(unsupported,std::ios::binary);output.write(reinterpret_cast<const char*>(future.data()),future.size());}
            check(FAILED(loadProbeState(unsupported).code),"an unsupported row-layout version is rejected");
        }
    }
    std::cout<<(failures?"FAILED":"PASS")<<": hover-layout codec, "<<checks<<" checks\n";
    return failures?1:0;
}
int codecOnly(const std::filesystem::path& evidenceRoot) {
    using namespace hud;
    if (!evidenceRoot.is_absolute()) throw std::runtime_error("codec evidence root must be absolute");
    const auto root=evidenceRoot/(L"입력 형식 😶-"+std::to_wstring(GetCurrentProcessId()));
    if (std::filesystem::exists(root)) throw std::runtime_error("codec checks require a fresh isolated root");
    std::filesystem::create_directories(root);
    ProbeState state;
    for (unsigned bits=0;bits<16;++bits) {
        auto object=SceneObject::create(100+bits);object.basic.rectangle.emplace();
        object.object.x=100+bits*8;object.object.y=250;setObjectSize(object,32,32);
        object.object.leftClickAllowed=(bits&1)!=0;object.object.dragAllowed=(bits&2)!=0;
        object.object.rightClickAllowed=(bits&4)!=0;object.object.dragEnabled=(bits&8)!=0;
        object.object.hoverEnabled=true;object.object.monitorId=L"DISPLAY · 꾆뀮 😶";
        state.objects.push_back(saveObject(object));
    }
    const auto path=root/L"permissions.bin";
    check(SUCCEEDED(saveProbeState(path,state)),"save all sixteen independent input/activation combinations");
    const auto decoded=loadProbeState(path);
    check(SUCCEEDED(decoded.code) && decoded.state.objects.size()==16,"read all current input-schema objects");
    if (FAILED(decoded.code) || decoded.state.objects.size()!=16) return 1;
    for (unsigned bits=0;bits<16;++bits) {
        const auto& saved=decoded.state.objects[bits];const auto& value=saved.transform;
        check(saved.id==100+bits && value.leftClickAllowed==((bits&1)!=0) && value.dragAllowed==((bits&2)!=0) &&
            value.rightClickAllowed==((bits&4)!=0) && value.dragEnabled==((bits&8)!=0) && value.hoverEnabled &&
            value.monitorId==L"DISPLAY · 꾆뀮 😶","current codec independently preserves every flag and Unicode identity");
    }
    auto bytes=readBytes(path);
    check(bytes.size()>=8 && bytes[4]==sceneFormatVersion && bytes[5]==0 && bytes[6]==0 && bytes[7]==0,
        "new scene header identifies the current input schema");
    if (bytes.size()>=8) {
        bytes[4]=61;bytes[5]=bytes[6]=bytes[7]=0;
        const auto oldPath=root/L"old-input-schema.bin";
        {std::ofstream output(oldPath,std::ios::binary);output.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());}
        const auto rejected=loadProbeState(oldPath);
        check(rejected.code==HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED) && !rejected.writable &&
            rejected.status==StateDomainStatus::Incompatible,"normal reader rejects the prior input schema before payload interpretation");
    }
    std::cout<<(failures?"FAILED":"PASS")<<": input codec, "<<checks<<" checks\n";
    return failures?1:0;
}
int editExposureCodecOnly(const std::filesystem::path& evidenceRoot) {
    using namespace hud;
    if (!evidenceRoot.is_absolute()) throw std::runtime_error("edit exposure evidence root must be absolute");
    const auto root=evidenceRoot/(L"노출 객체 😶-"+std::to_wstring(GetCurrentProcessId()));
    if (std::filesystem::exists(root)) throw std::runtime_error("edit exposure checks require a fresh isolated root");
    std::filesystem::create_directories(root);
    constexpr ObjectId id=91;
    constexpr auto type=ComponentType::EditExposure;
    ProbeState before;
    before.objects.push_back(saveObject(SceneObject::create(id)));
    initializeSceneIdentity(before);
    const auto add=editObjectComponent(before,id,type,ComponentOperation::Add);
    check(SUCCEEDED(add.code) && add.changed && add.candidate.objects.size()==1,"typed edit attaches one component");
    if (FAILED(add.code) || !add.changed || add.candidate.objects.size()!=1) return 1;
    const auto& exposed=add.candidate.objects.front();
    check(exposed.basic.editExposure==EditExposureComponent{} && exposed.componentEnabled(type) &&
        !before.objects.front().basic.editExposure,"new exposure defaults to enabled and does not change the input scene");
    const auto duplicate=editObjectComponent(add.candidate,id,type,ComponentOperation::Add);
    check(duplicate.code==HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS) && !duplicate.changed,"repeated attachment is rejected");

    const auto disable=editObjectComponent(add.candidate,id,type,ComponentOperation::SetEnabled,false);
    check(SUCCEEDED(disable.code) && disable.changed,"typed edit disables the attached component");
    if (FAILED(disable.code) || !disable.changed) return 1;
    const auto& disabled=disable.candidate.objects.front();
    check(disabled.basic.editExposure.has_value() && !disabled.componentEnabled(type),
        "disabling keeps the exposure marker attached");
    const auto enable=editObjectComponent(disable.candidate,id,type,ComponentOperation::SetEnabled,true);
    check(SUCCEEDED(enable.code) && enable.changed,"typed edit re-enables the component");
    if (FAILED(enable.code) || !enable.changed) return 1;
    const auto remove=editObjectComponent(disable.candidate,id,type,ComponentOperation::Remove);
    check(SUCCEEDED(remove.code) && remove.changed && remove.candidate.objects.size()==1 &&
        !remove.candidate.objects.front().basic.editExposure &&
        !remove.candidate.objects.front().disabledComponents.contains(type),"removal clears the marker and its disabled bit");

    auto scene=enable.candidate;
    auto copy=restoreObject(disabled);
    copy.id=id+1;
    scene.objects.push_back(saveObject(copy));
    auto plain=before.objects.front();plain.id=id+2;
    scene.objects.push_back(plain);
    initializeSceneIdentity(scene);
    const auto path=root/L"편집 대상.bin";
    check(SUCCEEDED(saveProbeState(path,scene)),"save a scene with enabled, disabled and absent exposure markers");
    const auto loaded=loadProbeState(path);
    check(SUCCEEDED(loaded.code) && loaded.state.objects.size()==3,"reload scene v62");
    if (FAILED(loaded.code) || loaded.state.objects.size()!=3) return 1;
    for (std::size_t index=0;index<scene.objects.size();++index)
        check(sameSavedObject(scene.objects[index],loaded.state.objects[index]),"reloaded object keeps the exact marker and object identity");
    auto malformed=scene;
    malformed.objects.back().disabledComponents.insert(type);
    const auto bytes=readBytes(path);
    check(FAILED(saveProbeState(path,malformed)) && readBytes(path)==bytes,
        "a disabled key without its component is rejected without replacing the scene");
    std::cout<<(failures?"FAILED":"PASS")<<": edit exposure codec and typed candidate, "<<checks<<" checks\n";
    return failures?1:0;
}
}
int wmain(int count,wchar_t** args) {
    using namespace hud;
    if (count==3 && std::wstring_view(args[1])==L"--hover-layout-codec-only") {
        try {return hoverLayoutCodecOnly(std::filesystem::path(args[2]));}
        catch (const std::exception& error) {std::cerr<<error.what()<<'\n';return 1;}
    }
    if (count==3 && std::wstring_view(args[1])==L"--codec-only") {
        try {return codecOnly(std::filesystem::path(args[2]));}
        catch (const std::exception& error) {std::cerr<<error.what()<<'\n';return 1;}
    }
    if (count==3 && std::wstring_view(args[1])==L"--edit-exposure-codec-only") {
        try {return editExposureCodecOnly(std::filesystem::path(args[2]));}
        catch (const std::exception& error) {std::cerr<<error.what()<<'\n';return 1;}
    }
    if (count!=2) return 1;
    const auto com=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    if (FAILED(com)) return 1;
    try {
        const auto executable=std::filesystem::absolute(args[1]);
        const auto root=executable.parent_path().parent_path()/L"state-tests"/std::to_wstring(GetCurrentProcessId());
        std::filesystem::create_directories(root);
        const auto image=root/L"이미지 😶.bmp", path=root/L"probe-state.bin";
        {
            BITMAPFILEHEADER file{}; file.bfType=0x4D42; file.bfOffBits=sizeof(file)+sizeof(BITMAPINFOHEADER);
            file.bfSize=file.bfOffBits+4;
            BITMAPINFOHEADER info{}; info.biSize=sizeof(info); info.biWidth=info.biHeight=1;
            info.biPlanes=1; info.biBitCount=32; info.biCompression=BI_RGB;
            const DWORD pixel=0xFF3388CC;
            std::ofstream output(image,std::ios::binary);
            output.write(reinterpret_cast<const char*>(&file),sizeof(file));
            output.write(reinterpret_cast<const char*>(&info),sizeof(info));
            output.write(reinterpret_cast<const char*>(&pixel),sizeof(pixel));
        }
        ProbeState state;
        state.selectedId=9;
        state.objects={{1,{60.25,90.5,1.25},image.wstring(),builtInFavorites().front().action},
                       {4,{140,110,1},(root/L"missing.png").wstring(),LaunchAction{L"missing target"}},
                       {9,{180,130,2},image.wstring(),LaunchAction{L"https://example.invalid/initial"}}};
        state.objects[0].transform.active=false;
        state.objects[0].transform.leftClickAllowed=false;
        state.objects[0].transform.dragAllowed=true;
        state.objects[0].transform.rightClickAllowed=false;
        state.objects[0].transform.dragEnabled=false;
        state.objects[1].transform.leftClickAllowed=true;
        state.objects[1].transform.dragAllowed=false;
        state.objects[1].transform.rightClickAllowed=true;
        state.objects[0].transform.position=ObjectPosition::Desktop;
        state.objects[0].transform.loadOrder=-9223372036854775807LL;
        state.objects[0].transform.monitorId=L"\\\\.\\DISPLAY2 · 꾆뀮 😶";
        state.objects[0].basic.image->filterMode=ImageFilterMode::Nearest;
        state.objects[2].transform.loadOrder=9223372036854775807LL;
        check(SUCCEEDED(saveProbeState(path,state)),"scene save");
        auto restored=loadProbeState(path);
        check(SUCCEEDED(restored.code)&&restored.found&&restored.state.objects.size()==3&&
              restored.state.objects[0].basic.image->path==image.wstring()&&restored.state.selectedId==9&&
              restored.state.objects[0].transform.x==60.25&&
              restored.state.objects[0].basic.image->filterMode==ImageFilterMode::Nearest&&
              restored.state.objects[2].basic.image->filterMode==ImageFilterMode::Smooth,
              "multiple objects, Unicode image path, exact DIP values round-trip");
        check(!restored.state.objects[0].transform.leftClickAllowed && restored.state.objects[0].transform.dragAllowed &&
              !restored.state.objects[0].transform.rightClickAllowed && !restored.state.objects[0].transform.dragEnabled &&
              restored.state.objects[1].transform.leftClickAllowed && !restored.state.objects[1].transform.dragAllowed &&
              restored.state.objects[1].transform.rightClickAllowed,
              "independent pointer permissions and movement activation survive the scene round trip");
        const auto previousFormat=root/L"previous-input-format.bin";
        {
            auto bytes=readBytes(path);
            const std::uint32_t unsupported=61;
            for (unsigned i=0;i<sizeof(unsupported);++i) bytes[4+i]=static_cast<unsigned char>(unsupported>>(i*8));
            std::ofstream output(previousFormat,std::ios::binary);
            output.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());
        }
        const auto unsupported=loadProbeState(previousFormat);
        check(unsupported.code==HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED) && !unsupported.writable &&
              unsupported.status==StateDomainStatus::Incompatible,
              "normal input-schema reader rejects older formats before decoding a transform");
        check(!restored.state.objects[0].transform.active && restored.state.objects[0].transform.position==ObjectPosition::Desktop &&
              restored.state.objects[0].transform.loadOrder==-9223372036854775807LL && restored.state.objects[2].transform.loadOrder==9223372036854775807LL,
              "active state, individual placement and full signed load order persist exactly");
        check(restored.state.objects[0].basic.clickAction && state.objects[0].basic.clickAction &&
              restored.state.objects[0].basic.clickAction->shellId==state.objects[0].basic.clickAction->shellId,
              "native launch identity round-trip");
        check(restored.state.objects[0].transform.monitorId==state.objects[0].transform.monitorId &&
              restored.state.objects[2].transform.monitorId.empty(),"scene state preserves Unicode monitor identity");
        auto combined=state.objects[2];
        combined.id=11;
        combined.basic.childSize=ChildSizeComponent{}; // Incomplete relationship remains editable.
        combined.basic.text.emplace();
        combined.basic.text->sizeMode=TextSizeMode::Fixed;
        combined.basic.text->content=L"아이템 이름 대기 😶";
        combined.custom.slot.emplace();
        combined.custom.objectGroup.emplace();
        combined.basic.hoverReceive=HoverReceiveComponent{HoverReceiveKind::SlotItemTextDisplay,HoverDisplayMode::Fixed};
        combined.basic.animation.emplace();
        combined.basic.animation->show={Ease::InOut,0,350};
        combined.transform.updateMs=1000;
        combined.custom.indicatorBar.emplace();
        combined.custom.clock.emplace();
        combined.custom.clockText=ClockTextComponent{true,false};
        ProbeState composition; composition.objects={combined};
        const auto compositionPath=root/L"components-v55.bin";
        check(SUCCEEDED(saveProbeState(compositionPath,composition)),
              "v55 saves combined basic and custom components with incomplete relationships");
        const auto loadedComposition=loadProbeState(compositionPath);
        check(SUCCEEDED(loadedComposition.code) && loadedComposition.state.objects.size()==1 &&
              !loadedComposition.state.objects[0].transform.active &&
              loadedComposition.state.objects[0].basic.image && loadedComposition.state.objects[0].basic.clickAction &&
              loadedComposition.state.objects[0].basic.childSize && loadedComposition.state.objects[0].custom.slot &&
              loadedComposition.state.objects[0].custom.item && loadedComposition.state.objects[0].custom.objectGroup &&
              loadedComposition.state.objects[0].basic.hoverReceive &&
              loadedComposition.state.objects[0].basic.hoverReceive->kind==HoverReceiveKind::SlotItemTextDisplay &&
              loadedComposition.state.objects[0].basic.hoverReceive->mode==HoverDisplayMode::Fixed &&
              loadedComposition.state.objects[0].basic.text &&
              loadedComposition.state.objects[0].basic.text->content==L"아이템 이름 대기 😶" &&
              loadedComposition.state.objects[0].basic.animation &&
              loadedComposition.state.objects[0].basic.animation->show.ease==Ease::InOut &&
              loadedComposition.state.objects[0].custom.indicatorBar && loadedComposition.state.objects[0].custom.clock &&
              loadedComposition.state.objects[0].custom.clockText &&
              loadedComposition.state.objects[0].custom.clockText->use24Hour &&
              !loadedComposition.state.objects[0].custom.clockText->showAmPm &&
              loadedComposition.state.objects[0].transform.updateMs==1000 &&
              loadedComposition.state.objects[0].basic.childSize->childId==0,
              "v55 restores every attached component without inventing missing references");
        auto invalid=state; invalid.objects[0].transform.scale=std::numeric_limits<double>::quiet_NaN();
        check(FAILED(saveProbeState(path,invalid))&&loadProbeState(path).state.objects.size()==3,
              "invalid transform cannot replace valid saved scene");
        invalid=state; invalid.framesPerSecond=0;
        check(FAILED(saveProbeState(path,invalid)),"invalid project FPS cannot replace a saved scene");
        invalid=state; invalid.objects[0].basic.image->animationSpeed=std::numeric_limits<double>::infinity();
        check(FAILED(saveProbeState(path,invalid)),"invalid object speed cannot replace a saved scene");
        invalid=state; invalid.objects[0].transform.monitorId=std::wstring(1,L'\0');
        check(FAILED(saveProbeState(path,invalid)),"invalid monitor identity cannot replace a saved scene");
        invalid=state; invalid.objects[0].basic.image->filterMode=static_cast<ImageFilterMode>(99);
        check(FAILED(saveProbeState(path,invalid))&&loadProbeState(path).state.objects[0].basic.image->filterMode==ImageFilterMode::Nearest,
              "invalid image filter cannot replace a saved scene");
        const auto legacy=root/L"version-1.bin";
        {
            // Independent fixture for the scene format shipped before playback settings.
            std::ofstream output(legacy,std::ios::binary);
            auto pod=[&]<class T>(T value) { output.write(reinterpret_cast<const char*>(&value),sizeof(value)); };
            pod(std::uint32_t{0x53504857}); pod(std::uint32_t{1}); pod(std::uint64_t{7});
            pod(std::uint32_t{1}); pod(std::uint32_t{1}); pod(std::uint32_t{1});
            pod(std::uint64_t{7}); pod(10.0); pod(20.0); pod(1.0);
            for (unsigned field=0;field<5;++field) pod(std::uint32_t{0}); // empty paths, Text action, no confirmation/identity
        }
        const auto legacyBytes=readBytes(legacy);
        const auto old=loadProbeState(legacy);
        check(old.found && old.status==StateDomainStatus::Incompatible &&
              old.code==HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED) && !old.writable &&
              readBytes(legacy)==legacyBytes,
              "unsupported old scene requires explicit migration and remains untouched");
        const auto corrupt=root/L"corrupt.bin";
        { std::ofstream output(corrupt,std::ios::binary); output<<"bad"; }
        check(FAILED(loadProbeState(corrupt).code)&&std::filesystem::file_size(corrupt)==3,
              "malformed scene is rejected without rewriting source");
        {
            Child first; first.start(executable,path);
            first.host.inspect(9);
            const auto firstInfo=probe_test::objectInfo(first.window);
            check(probe_test::detailObject(first.window)==9 &&
                  firstInfo.find(L"좌표: X 180, Y 130")!=std::wstring::npos &&
                  firstInfo.find(L"배율: 2")!=std::wstring::npos &&
                  firstInfo.find(L"https://example.invalid/initial")!=std::wstring::npos,
                  "copyable object information restores the selected object past a missing image");
            first.edit(9,ProjectSetTransform{77.25,44.5,1.75});
            first.edit(9,ProjectSetImageFilterMode{ImageFilterMode::Nearest});
            LaunchAction action{L"https://example.invalid/restored"}; action.confirmBeforeRun=true;
            first.edit(9,ProjectSetClickAction{action});
            check(first.close(),"normal close waits for latest autosave");
        }
        restored=loadProbeState(path);
        check(SUCCEEDED(restored.code)&&restored.state.objects.size()==3&&
              restored.state.objects[2].transform.x==77.25&&restored.state.objects[2].transform.y==44.5&&
              restored.state.objects[2].transform.scale==1.75&&restored.state.objects[2].basic.clickAction&&restored.state.objects[2].basic.clickAction->confirmBeforeRun&&
              restored.state.objects[2].basic.image->filterMode==ImageFilterMode::Nearest&&
              restored.state.objects[2].basic.clickAction->path==L"https://example.invalid/restored"&&
              restored.state.objects[1].basic.image->path==(root/L"missing.png").wstring(),
              "native API edits persist transforms, launch target and missing-image metadata");
        {
            Child second; second.start(executable,path);
            second.host.inspect(9);
            const auto secondInfo=probe_test::objectInfo(second.window);
            check(probe_test::detailObject(second.window)==9 &&
                  secondInfo.find(L"좌표: X 77.25, Y 44.5")!=std::wstring::npos &&
                  secondInfo.find(L"배율: 1.75")!=std::wstring::npos &&
                  secondInfo.find(L"https://example.invalid/restored")!=std::wstring::npos &&
                  secondInfo.find(L"실행 전 확인: 켜짐")!=std::wstring::npos,
                  "actual restart restores native edits and confirmation in copyable properties");
            second.edit(9,ProjectRemoveObjects{});
            check(second.close()&&loadProbeState(path).state.objects.size()==2,
                  "object deletion persists on immediate close");
        }
        const auto empty=root/L"empty.bin";
        check(SUCCEEDED(saveProbeState(empty,{}))&&loadProbeState(empty).found&&
              loadProbeState(empty).state.objects.empty(),"saved empty scene differs from absent state");
    } catch (const std::exception& error) { check(false,error.what()); }
      catch (...) { check(false,"unexpected state test failure"); }
    CoUninitialize();
    std::cout<<(failures?"FAILED":"PASS")<<": "<<checks<<" state/restart checks\n";
    return failures?1:0;
}
