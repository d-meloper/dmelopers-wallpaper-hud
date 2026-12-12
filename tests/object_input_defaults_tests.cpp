#include "native/clock_scene_setup.hpp"
#include "native/image.hpp"
#include "native/domains/editor/object_component_edit.hpp"
#include "native/domains/editor/object_editor.hpp"
#include "native/profile_transaction.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
using namespace hud;
unsigned checks{},failures{};
void check(bool value,const char* label) {
    ++checks;
    if (!value) {++failures;std::cerr<<"FAIL: "<<label<<'\n';}
}
void require(bool value,const char* label) {
    if (!value) throw std::runtime_error(label);
}
bool denied(const Object& object) {
    return !object.leftClickAllowed && !object.dragAllowed && !object.rightClickAllowed;
}
const SavedObject& saved(const ProbeState& state,ObjectId id) {
    const auto found=std::find_if(state.objects.begin(),state.objects.end(),
        [&](const auto& object){return object.id==id;});
    if (found==state.objects.end()) throw std::runtime_error("expected native object missing");
    return *found;
}
void bitmap(const std::filesystem::path& path,unsigned char shade) {
    std::string bytes(54+64,'\0');bytes[0]='B';bytes[1]='M';
    const auto put16=[&](std::size_t at,std::uint16_t value) {
        for (unsigned n=0;n<2;++n) bytes[at+n]=char(value>>(8*n));
    };
    const auto put32=[&](std::size_t at,std::uint32_t value) {
        for (unsigned n=0;n<4;++n) bytes[at+n]=char(value>>(8*n));
    };
    put32(2,static_cast<std::uint32_t>(bytes.size()));put32(10,54);put32(14,40);
    put32(18,4);put32(22,4);put16(26,1);put16(28,32);put32(34,64);
    for (std::size_t at=54;at<bytes.size();at+=4) {
        bytes[at]=bytes[at+1]=bytes[at+2]=char(shade);bytes[at+3]=char(255);
    }
    std::ofstream output(profile_detail::ioPath(path),std::ios::binary);
    output.write(bytes.data(),static_cast<std::streamsize>(bytes.size()));output.flush();
    require(bool(output),"write isolated clock resource source");
}
void defaultsAndComponents(const std::filesystem::path& root) {
    check(denied(Object{}),"new Object starts with three pointer permissions off");
    const auto editor=ObjectEdit{};
    check(!editor.leftClickAllowed && !editor.dragAllowed && !editor.rightClickAllowed,
        "object edit defaults agree with the native Object defaults");
    const std::array objects{SceneObject::create(1),SceneObject::createImage(2),
        SceneObject::createSlot(3),SceneObject::createItem(4),SceneObject::createGroup(5)};
    const std::array labels{"new ordinary object denies pointer input","new image denies pointer input",
        "new Slot denies pointer input","new Item denies pointer input","new Group denies pointer input"};
    for (std::size_t n=0;n<objects.size();++n) {
        const auto& object=objects[n];
        check(denied(object.object),labels[n]);
        check(object.object.dragEnabled && object.object.hoverEnabled,
            "pointer defaults do not alter movement or hover activation settings");
    }
    auto source=SceneObject::create(20);
    source.object.leftClickAllowed=true;source.object.dragAllowed=false;source.object.rightClickAllowed=true;
    source.object.dragEnabled=false;source.object.hoverEnabled=false;
    ProbeState state;state.objects.push_back(saveObject(source));
    const auto added=editObjectComponent(state,20,ComponentType::ObjectGroup,ComponentOperation::Add);
    require(SUCCEEDED(added.code),"first ObjectGroup attachment prepares its real native candidate");
    check(denied(saved(added.candidate,20).transform),"first Group attachment applies three off defaults");
    check(!saved(added.candidate,20).transform.dragEnabled && !saved(added.candidate,20).transform.hoverEnabled,
        "Group input defaults leave separate movement and hover settings unchanged");

    auto customized=added.candidate;
    customized.objects.front().transform.leftClickAllowed=true;
    customized.objects.front().transform.dragAllowed=false;
    customized.objects.front().transform.rightClickAllowed=true;
    const auto explicitTransform=customized.objects.front().transform;
    const auto disabled=editObjectComponent(customized,20,ComponentType::ObjectGroup,ComponentOperation::SetEnabled,false);
    require(SUCCEEDED(disabled.code),"disable existing Group candidate");
    const auto enabled=editObjectComponent(disabled.candidate,20,ComponentType::ObjectGroup,ComponentOperation::SetEnabled,true);
    require(SUCCEEDED(enabled.code),"re-enable existing Group candidate");
    check(saved(enabled.candidate,20).transform==explicitTransform,
        "re-enabling a Group preserves explicit existing input values");
    const auto removed=editObjectComponent(enabled.candidate,20,ComponentType::ObjectGroup,ComponentOperation::Remove);
    require(SUCCEEDED(removed.code),"remove existing Group candidate");
    check(saved(removed.candidate,20).transform==explicitTransform,
        "removing a Group preserves explicit existing input values");
    const auto restored=restoreObject(saved(removed.candidate,20));
    check(restored.object==explicitTransform,"restoreObject applies saved values over new defaults");
    const auto stateFile=root/L"explicit-input.bin";
    require(SUCCEEDED(saveProbeState(stateFile,removed.candidate)),"save isolated explicit input values");
    const auto reloaded=loadProbeState(stateFile);
    require(SUCCEEDED(reloaded.code) && reloaded.found,"read isolated explicit input values");
    check(saved(reloaded.state,20).transform==explicitTransform,
        "cold scene read preserves the stored permission and activation values");
}
void clockRecipe(const std::filesystem::path& root) {
    const auto faceFile=root/L"face.bmp",panelFile=root/L"panel.bmp";
    bitmap(faceFile,80);bitmap(panelFile,160);
    ImageCache cache(root/L"images");
    const auto faceImage=cache.load(faceFile.wstring()),panelImage=cache.load(panelFile.wstring());
    require(faceImage && panelImage,"clock resources complete real native managed imports");
    ProbeState clock;initializeSceneIdentity(clock);
    const Screen screen{{0,0,1920,1080},96};
    const auto result=setupClockScene(clock,screen,faceImage->storagePath,panelImage->storagePath);
    std::cout<<"clock new result="<<static_cast<std::int32_t>(result.code)
        <<" changed="<<result.changed<<" objects="<<clock.objects.size()<<'\n';
    check(SUCCEEDED(result.code) && result.changed && clock.objects.size()==3,
        "supported new clock recipe commits three valid native objects");
    if (FAILED(result.code)) return;
    for (const auto& object:clock.objects)
        check(denied(object.transform),"every newly assembled clock object keeps pointer permissions off");
    check(saved(clock,result.content).transform.updateMs==1000,
        "new Clock face satisfies its required positive update interval");
    check(saved(clock,result.root).transform.dragEnabled,
        "clock recipe retains its separate movement activation setting");

    for (std::size_t n=0;n<clock.objects.size();++n) {
        auto& transform=clock.objects[n].transform;
        transform.leftClickAllowed=n!=1;transform.dragAllowed=n==1;transform.rightClickAllowed=n==0;
    }
    const auto before=clock;
    const auto existing=setupClockScene(clock,screen,faceImage->storagePath,panelImage->storagePath);
    require(SUCCEEDED(existing.code),"existing clock remains accepted");
    check(!existing.changed,"repeated clock setup leaves an already configured clock unchanged");
    for (std::size_t n=0;n<clock.objects.size();++n)
        check(clock.objects[n].transform==before.objects[n].transform,
            "existing clock setup preserves individually stored input permissions");
}
}

int wmain(int count,wchar_t** arguments) {
    const auto com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    if (FAILED(com)) return 1;
    try {
        if (count!=2 || !std::filesystem::path(arguments[1]).is_absolute())
            throw std::runtime_error("usage: ObjectInputDefaultsTests <absolute isolated evidence parent>");
        const auto root=std::filesystem::path(arguments[1])/
            (L"입력 기본값 😶-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64()));
        if (std::filesystem::exists(root)) throw std::runtime_error("fresh defaults fixture root already exists");
        std::filesystem::create_directories(root);
        defaultsAndComponents(root);clockRecipe(root);
        std::cout<<"fixture="<<profile_detail::utf8(root.wstring())<<'\n';
    } catch (const std::exception& error) {check(false,error.what());}
      catch (const std::wstring& error) {std::cerr<<profile_detail::utf8(error)<<'\n';check(false,"native resource preparation failed");}
      catch (HRESULT code) {std::cerr<<"HRESULT="<<static_cast<std::int32_t>(code)<<'\n';check(false,"unexpected native defaults failure");}
      catch (...) {check(false,"unexpected defaults fixture exception");}
    CoUninitialize();
    std::cout<<(failures?"FAILED":"PASS")<<": "<<checks<<" object input default checks, "<<failures<<" failures\n";
    return failures?1:0;
}
