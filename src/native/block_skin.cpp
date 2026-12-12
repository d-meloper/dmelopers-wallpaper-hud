#include "block_skin.hpp"
#include "favorites.hpp"
#include <array>
namespace hud {
std::filesystem::path projectResourceRoot() {
    std::vector<wchar_t> executable(32768);
    const auto length=GetModuleFileNameW(nullptr,executable.data(),static_cast<DWORD>(executable.size()));
    auto directory=std::filesystem::path(std::wstring(executable.data(),length)).parent_path();
    while (!directory.empty()) {
        if (std::filesystem::is_directory(directory/L"content/assets/block-hud/authoring/resources")) return directory;
        const auto parent=directory.parent_path(); if (parent==directory) break; directory=parent;
    }
    throw std::wstring(L"Block 템플릿 작성 리소스를 찾을 수 없습니다.");
}
ProbeState minecraftHotbar(const std::filesystem::path& root,const Screen& screen,ObjectId firstId) {
    ProbeState result;
    auto next=firstId;
    auto group=SceneObject::create(reserveObjectId(next));
    group.object={screen.width()/2,90,1,false,false};
    result.objects.push_back(saveObject(group));
    auto background=SceneObject::createImage(reserveObjectId(next));
    background.object=group.object;
    background.basic.image->width=540; background.basic.image->height=60;
    background.basic.image->path=(root/L"content/assets/block-hud/authoring/resources/Defaults/Runtime/images/hotbar9.png").wstring();
    result.links.push_back({group.id,background.id}); result.objects.push_back(saveObject(background));
    constexpr std::array<const wchar_t*,9> images{L"Computer.png",L"Trash.png",L"chrome.png",L"Book-shine.gif",
        L"Bow-enchanted.gif",L"Diamond_Sword.png",L"Grass_Block.png",L"Apple.png",L"Water_Bucket.png"};
    const auto favorites=builtInFavorites();
    std::vector<SceneObject> items;
    for (unsigned index=0;index<9;++index) {
        auto slot=SceneObject::createSlot(reserveObjectId(next));
        slot.object={group.object.x-240+60*index,group.object.y,1,true,true};
        slot.object.loadOrder=1;
        slot.basic.image->width=slot.basic.image->height=60;
        slot.basic.image->path=(root/L"content/assets/block-hud/authoring/resources/Defaults/Runtime/images/slot.png").wstring();
        auto item=SceneObject::createItem(reserveObjectId(next));
        item.object=slot.object; item.object.leftClickAllowed=false;item.object.dragAllowed=false;item.object.rightClickAllowed=false;
        item.object.loadOrder=2;
        item.basic.image->width=item.basic.image->height=48;
        item.basic.image->path=(root/L"content/assets/block-hud/authoring/resources/Customs/Images/Items"/images[index]).wstring();
        if (std::filesystem::path(images[index]).extension()==L".gif") item.basic.image->animation.emplace();
        if (index<2) item.basic.clickAction=favorites[index].action;
        else if (index==2) item.basic.clickAction=LaunchAction{L"https://www.google.com"};
        result.links.push_back({group.id,slot.id}); result.links.push_back({slot.id,item.id});
        if (index==0) result.selectedId=slot.id;
        result.objects.push_back(saveObject(slot)); items.push_back(std::move(item));
    }
    for (const auto& item:items) result.objects.push_back(saveObject(item));
    ObjectGraph graph; TransformMap world;
    for (const auto& object:result.objects) { graph.add(object.id); world.emplace(object.id,object.transform); }
    for (const auto& link:result.links) graph.connect(link.parent,link.child);
    const auto local=rebaseTransforms(graph,world);
    for (auto& object:result.objects) object.transform=local.at(object.id);
    result.nextObjectId=next;
    return result;
}
ProbeState minecraftSlot(const std::filesystem::path& root,const Screen& screen,ObjectId firstId) {
    ProbeState result;
    auto next=firstId; requireObjectIdCapacity(next,1);
    auto slot=SceneObject::createSlot(reserveObjectId(next));
    slot.object.x=screen.width()/2; slot.object.y=screen.height()/2;
    slot.basic.image->width=slot.basic.image->height=60;
    slot.basic.image->path=(root/L"content/assets/block-hud/authoring/resources/Defaults/Runtime/images/slot.png").wstring();
    result.nextObjectId=next;
    result.objects={saveObject(slot)}; result.selectedId=slot.id;
    return result;
}
}
