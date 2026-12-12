#include "native/domains/editor/edit_mode_prefab.hpp"
#include "native/domains/editor/edit_mode_prefab_conversion.hpp"
#include "native/domains/scene/detail_scene.hpp"
#include "native/domains/scene/item_manager.hpp"
#include "native/domains/scene/hover_call_runtime.hpp"
#include "native/domains/persistence/scene_snapshot.hpp"
#include "native/domains/editor/user_edit_bindings.hpp"
#include <array>
#include <iostream>
#include <stdexcept>

namespace {
using namespace hud;
using namespace hud::edit_mode;

void require(bool condition,const char* message) {
    if (!condition) throw std::runtime_error(message);
}
template<class Action>
void requireRejected(Action action,const char* message) {
    try { action(); }
    catch (HRESULT) { return; }
    catch (const Json::exception&) { return; }
    throw std::runtime_error(message);
}

const std::string digest(64,'a');
const std::wstring imageKey(64,L'a');
const std::wstring managedImage=L"C:\\fixture\\images\\"+imageKey+L".whasset";

void namedDetailSceneLaunch() {
    static_assert(static_cast<unsigned>(LaunchType::DetailScene)==5);
    const auto name=std::wstring(L"도구 (2) / 🚀");
    const auto action=detail_scene::makeLaunch(name);
    require(action.path==name && action.shellId.empty() && validClickAction(action) && !isObjectAction(action),
        "a detail scene launch stores its exact name as a typed internal target");
    auto withShellId=action;
    withShellId.shellId={0,0};
    require(!validClickAction(withShellId),"a detail scene launch cannot carry a Shell PIDL");
    const auto value=detail_scene::launchValue(name);
    PublicFields fields;
    restorePublicLaunch(fields,value);
    require(fields.detailSceneLaunch==name && publicLaunchJson(fields)==value,
        "the named target round-trips through the public preset launch value");
    PublicFields cleared;
    restorePublicLaunch(cleared,nullptr);
    require(cleared.clearLaunch && publicLaunchJson(cleared).is_null() && !PublicFields{}.clearLaunch,
        "an explicit cleared target differs from an omitted launch override");
    requireRejected([&]{(void)detail_scene::makeLaunch(L" 도구 ");},"launch names must already be canonical");
    requireRejected([&]{(void)detail_scene::readLaunchName({{"type","detailScene"},{"path","도구"}});},
        "a scene launch expects a name field instead of an external path field");
}

Json declaration() {
    return {
        {"version",1},
        {"emptyMenu",Json::array({"add","paste","separator","edit-mode"})},
        {"objectMenu",Json::array({"add","copy","paste","duplicate","delete","separator","order","lock",
            "separator","edit-mode"})},
        {"anchors",Json::array({44})},
        {"prefabs",Json::array({
            {{"id","slot"},{"name",{{"ko-KR","버블 슬롯"},{"en-US","Bubble slot"}}},
                {"components",Json::array({"image","edit-exposure","slot"})},
                {"image",{{"path","resources/"+digest+".whasset"},{"width",80},{"height",72},{"scale",0.37}}}}
        })}
    };
}

void refreshedSlotImageUsesVerifiedGalleryDefault() {
    auto recipe=parseDeclaration(declaration()).prefabs.front();
    recipe.slotAppearance.emplace().hoverReceiver=44;
    const auto originalFile=digest+".whasset";
    const auto currentFile=std::string(64,'b')+".whasset";
    const auto resourceDigest=std::string(64,'c');
    asset_gallery::Defaults gallery;
    ImageNineSlice originalSlice;
    originalSlice.enabled=true;
    originalSlice.left=10;
    auto currentSlice=originalSlice;
    currentSlice.left=12;
    asset_gallery::Image skin;
    skin.id="images/slot.png";
    skin.runtimeFile=currentFile;
    skin.sha256=resourceDigest;
    skin.nineSlice=currentSlice;
    skin.highlightId="images/highlight.png";
    gallery.images.push_back(skin);
    gallery.retainedSlotSkins.emplace(originalFile,asset_gallery::Defaults::RetainedSlotSkin{skin.id,originalSlice});
    const auto currentPath=(std::filesystem::path(L"C:\\fixture\\repository\\images")/resourceDigest/currentFile).wstring();

    const auto created=instantiatePrefab(recipe,1,currentPath,false,&gallery);
    require(created.basic.image && created.basic.image->path==currentPath &&
        created.basic.image->nineSlice==currentSlice && savedObjectSize(created)==std::pair{80.0,72.0},
        "slot creation uses the approved refreshed image and its slice without changing the declared size");
    const auto retained=instantiatePrefab(recipe,1,managedImage,false,&gallery);
    require(retained.basic.image && retained.basic.image->path==managedImage && retained.basic.image->nineSlice==originalSlice,
        "exact prefab construction still reads the declared image and its original slice");

    ClipboardNode copy;
    copy.source={"asset",40,recipe.id};
    copy.components=recipe.components;
    const auto pasted=instantiateClipboardNode(copy,2,&recipe,currentPath,false,&gallery);
    require(pasted.basic.image && pasted.basic.image->path==currentPath && pasted.basic.image->nineSlice==currentSlice,
        "pasting without an image override uses the approved current slot default");
    requireRejected([&] { instantiatePrefab(recipe,1,L"C:\\fixture\\"+
        std::filesystem::path(currentFile).wstring(),false,&gallery); },
        "matching the new filename outside its verified package digest does not admit a replacement");
    recipe.slotAppearance.reset();
    requireRejected([&] { instantiatePrefab(recipe,1,currentPath,false,&gallery); },
        "a prefab without a slot appearance cannot use the slot's refreshed image association");

    recipe.id="image-object";
    gallery.linkedPrefabImages.emplace(recipe.id,asset_gallery::Defaults::LinkedImage{originalFile,skin.id});
    auto defaults=std::make_shared<const asset_gallery::Defaults>(std::move(gallery));
    InstancePolicy policy;
    policy.galleryDefaults=defaults;
    policy.refreshedImagePaths.emplace(recipe.id,currentPath);
    const auto converted=preparePrefabConversionContent(policy,recipe,false);
    require(converted.root.basic.image && converted.root.basic.image->path==currentPath &&
        recipe.image->path=="resources/"+originalFile,
        "conversion uses the current image associated with this prefab and preserves its exact declaration");
    recipe.id="another-image";
    requireRejected([&] { instantiatePrefab(recipe,1,currentPath,false,defaults.get()); },
        "one recipe's verified image association cannot authorize a different recipe");
}

void defaultSlotItemRecipeMerge() {
    auto installed=declaration();
    installed["slotItemPrefab"]="empty-slot-item";
    auto& recipes=installed.at("prefabs");
    recipes.front()["editAttachedItemThroughSlot"]=true;
    recipes.push_back({{"id","empty-slot-item"},{"name",{{"ko-KR","빈 아이템"},{"en-US","Empty item"}}},
        {"components",{"edit-exposure","item"}}});
    auto prepared=recipes;
    prepared.front()["defaultSlotItemPrefab"]="burger-slot-item";
    prepared.push_back({{"id","burger-slot-item"},{"name",{{"ko-KR","버거"},{"en-US","Burger"}}},
        {"itemName",{{"ko-KR","버거"},{"en-US","Burger"}}},{"components",{"image","edit-exposure","item"}},
        {"image",{{"path","resources/"+digest+".whasset"},{"width",179},{"height",134}}}});
    require(mergeDefaultSlotItemRecipes(recipes,prepared) && !mergeDefaultSlotItemRecipes(recipes,prepared),
        "resource refresh adds the default item relation and child recipe exactly once");
    const auto parsed=parseDeclaration(installed);
    require(parsed.prefabs.front().defaultSlotItemPrefab=="burger-slot-item" &&
        parsed.slotItemPrefabId=="empty-slot-item" && parsed.isCreationItemPrefab("burger-slot-item"),
        "resource refresh retains explicit blank Item creation and hides the default child from the Add menu");

    auto migration=installed;
    auto& migrated=migration.at("prefabs");
    migrated.erase(migrated.begin());
    migrated.erase(std::prev(migrated.end()));
    require(!mergeDefaultSlotItemRecipes(migrated,prepared),
        "an absent Slot does not gain an orphan creation recipe during resource refresh");
    migrated.push_back(prepared.front());
    require(mergeDefaultSlotItemRecipes(migrated,prepared) &&
        parseDeclaration(migration).isCreationItemPrefab("burger-slot-item"),
        "legacy Slot migration installs the prepared parent before resolving the child recipe");
}

void declarationParsing() {
    const auto parsed=parseDeclaration(declaration());
    require(parsed.emptyMenu.front()==MenuAction::Add && parsed.objectMenu.at(7)==MenuAction::DragEnabled &&
        parsed.objectMenu.at(8)==MenuAction::Separator,"asset controls the ordered menu");
    auto withSlotItem=declaration();
    withSlotItem["slotItemPrefab"]="empty-slot-item";
    withSlotItem["prefabs"].push_back({{"id","empty-slot-item"},{"name",{{"ko-KR","빈 아이템"},{"en-US","Empty item"}}},
        {"components",{"edit-exposure","item"}}});
    require(parseDeclaration(withSlotItem).slotItemPrefabId=="empty-slot-item","the explicit blank Item recipe is validated");
    withSlotItem["slotItemPrefab"]="slot";
    requireRejected([&]{parseDeclaration(withSlotItem);},"a regular Slot cannot act as a blank Item recipe");
    require(parsed.anchors==std::vector<ObjectId>{44},"asset owns stable context anchor IDs");
    const auto slot=instantiatePrefab(parsed.prefabs.at(0),0,managedImage,false);
    require(slot.id==0 && slot.name==L"버블 슬롯" && slot.transform.width==80 && slot.transform.height==72 &&
        slot.transform.scale==0.37 && slot.basic.image && slot.basic.image->path==managedImage &&
        slot.custom.slot && !slot.custom.slot->cell && !slot.custom.item && directEditExposure(slot),
        "slot is a fresh exposed empty slot with its declared image and size");
    require(slot.basic.inputGroup && slot.componentEnabled(ComponentType::InputGroup),
        "a slot recipe owns descendant input without a separate prefab component declaration");
    const auto assigned=instantiatePrefab(parsed.prefabs.at(0),64,managedImage,true);
    require(assigned.id==64 && assigned.name==L"Bubble slot",
        "a prefab can also be created with an assigned ID and an asset-owned localized label");
    requireRejected([&]{instantiatePrefab(parsed.prefabs.at(0),64,L"C:\\fixture\\other.whasset",false);},
        "a caller cannot resolve a prefab to a different managed resource");

    auto invalid=declaration();
    invalid["emptyMenu"][0]="copy";
    requireRejected([&]{parseDeclaration(invalid);},"empty menu rejects object commands");
    invalid=declaration(); invalid["objectMenu"][1]="custom-execute";
    requireRejected([&]{parseDeclaration(invalid);},"assets cannot declare arbitrary native commands");
    invalid=declaration(); invalid["objectMenu"][2]="copy";
    requireRejected([&]{parseDeclaration(invalid);},"duplicate actions are rejected");
    invalid=declaration(); invalid["anchors"].push_back(44);
    requireRejected([&]{parseDeclaration(invalid);},"duplicate anchors are rejected");
    invalid=declaration(); invalid["anchors"][0]=0;
    requireRejected([&]{parseDeclaration(invalid);},"anchors are positive stable object IDs");
    invalid=declaration(); invalid["prefabs"][0]["image"]["path"]="resources/../injected.whasset";
    requireRejected([&]{parseDeclaration(invalid);},"prefab images are restricted to packaged hash names");
    invalid=declaration(); invalid["prefabs"][0]["image"]["scale"]=0;
    requireRejected([&]{parseDeclaration(invalid);},"prefab scale must be positive");
    invalid=declaration(); invalid["prefabs"][0]["components"].push_back("child-size");
    requireRejected([&]{parseDeclaration(invalid);},"prefabs cannot request development references");
}

void specialActionDeclarations() {
    auto menu=declaration();
    menu["specialActions"]=Json::array({
        {{"id","more.open"},{"name",{{"ko-KR","더보기 열기"},{"en-US","Open more"}}},
            {"targetObjectId",3},{"mode","enable"},{"menuObjects",{52}},{"launchTarget",true}},
        {{"id","more.close"},{"name",{{"ko-KR","더보기 닫기"},{"en-US","Close more"}}},
            {"targetObjectId",3},{"mode","disable"},{"menuObjects",{4}},{"launchTarget",false}}
    });
    InstancePolicy first;
    first.declaration=parseDeclaration(menu);
    first.runtimeObjects={{3,103},{4,104},{52,152}};
    auto second=first;
    second.runtimeObjects={{3,203},{4,204},{52,252}};

    const auto* open=findSpecialLaunchAction(first,"more.open");
    require(open && open->name.text(false)==L"더보기 열기","enabled launch action keeps its stable ID and label");
    require(!findSpecialLaunchAction(first,"more.close") && !findSpecialLaunchAction(first,"arbitrary"),
        "context-only and unknown actions are rejected by the launch field");
    const auto firstTarget=resolveSpecialAction(first,*open);
    const auto& secondOpen=second.declaration.specialActions.front();
    const auto secondTarget=resolveSpecialAction(second,secondOpen);
    require(firstTarget && firstTarget->id==103 && firstTarget->mode==ObjectActionMode::Enable &&
        secondTarget && secondTarget->id==203 && secondTarget->mode==ObjectActionMode::Enable,
        "one declared stable target resolves independently in both instances");
    require(specialActionMenuSource(first,*open,152) && !specialActionMenuSource(first,*open,252) &&
        !specialActionMenuSource(first,*open,104),"only the registered physical button of this instance opens more");
    const auto& close=second.declaration.specialActions.back();
    const auto closeTarget=resolveSpecialAction(second,close);
    require(specialActionMenuSource(second,close,204) && !specialActionMenuSource(second,close,104) &&
        !specialActionMenuSource(second,close,252) && closeTarget && closeTarget->id==203 &&
        closeTarget->mode==ObjectActionMode::Disable,"only the registered physical background closes its own group");
    second.runtimeObjects.erase(3);
    require(!resolveSpecialAction(second,close),"a stale target mapping cannot execute");

    auto invalid=menu;
    invalid["specialActions"][1]["id"]="more.open";
    requireRejected([&]{parseDeclaration(invalid);},"special action IDs must be unique");
    invalid=menu;
    invalid["specialActions"][0]["mode"]="toggle";
    requireRejected([&]{parseDeclaration(invalid);},"declarations admit only the supported idempotent operations");
    invalid=menu;
    invalid["specialActions"][0]["menuObjects"]={52,52};
    requireRejected([&]{parseDeclaration(invalid);},"duplicate menu sources are rejected");
}

void objectGroupPrefabDeclaration() {
    auto menu=declaration();
    auto slot=menu.at("prefabs").at(0);
    slot["id"]="bubble-slot";
    slot["editAttachedItemThroughSlot"]=true;
    auto image=slot;
    image["id"]="image-object";
    image["components"]={"image","edit-exposure"};
    image.erase("editAttachedItemThroughSlot");
    auto launch=image;
    launch["id"]="general-object";
    launch["components"].push_back("item");
    const Json group={{"id","object-group"},{"name",{{"ko-KR","Group"},{"en-US","Group"}}},
        {"components",{"object-group","edit-exposure"}},
        {"objectGroup",{{"prefabs",{"image-object","general-object","bubble-slot"}},{"defaultPrefab","image-object"}}}};
    menu["prefabs"]=Json::array({slot,image,launch,group});
    const auto parsed=parseDeclaration(menu);
    const auto& recipe=parsed.prefabs.back();
    require(recipe.objectGroup && recipe.objectGroup->prefabs.size()==3 && recipe.objectGroup->defaultPrefab=="image-object",
        "the public group recipe retains the available member types and selected default");
    const auto root=instantiatePrefab(recipe,0,{},true);
    require(root.custom.objectGroup && !root.custom.objectGroup->publicPrefab && directEditExposure(root),
        "instantiating the recipe prepares an exposed root without generating persisted members");

    auto invalid=menu;
    invalid["prefabs"][3]["objectGroup"]["defaultPrefab"]="absent";
    requireRejected([&]{parseDeclaration(invalid);},"default member must be in the list");
    invalid=menu;
    invalid["prefabs"][3]["objectGroup"]["prefabs"][0]="bubble-slot";
    requireRejected([&]{parseDeclaration(invalid);},"member recipe IDs must be unique");
    invalid=menu;
    invalid["prefabs"][2]["components"]=Json::array({"image","edit-exposure"});
    requireRejected([&]{parseDeclaration(invalid);},"launch member requires its existing Item component");
    invalid=menu;
    invalid["prefabs"][0]["id"]="other-slot";
    requireRejected([&]{parseDeclaration(invalid);},"every group member definition must exist in the same declaration");
}

InstancePolicy conversionPolicy(bool defaultItem=false) {
    auto menu=declaration();
    menu["slotItemPrefab"]="empty-slot-item";
    auto& slot=menu.at("prefabs").front();
    slot["id"]="bubble-slot";
    slot["editAttachedItemThroughSlot"]=true;
    auto image=slot;
    image["id"]="image-object";
    image.erase("editAttachedItemThroughSlot");
    image["components"]={"image","outline","edit-exposure"};
    image["image"]={{"path","resources/"+std::string(64,'b')+".whasset"},{"width",130},{"height",95}};
    auto launch=image;
    launch["id"]="general-object";
    launch["components"].push_back("item");
    launch["components"].push_back("hover-feedback");
    if (defaultItem) slot["defaultSlotItemPrefab"]="default-slot-item";
    auto& prefabs=menu.at("prefabs");
    prefabs.push_back(std::move(image));
    prefabs.push_back(std::move(launch));
    prefabs.push_back({{"id","empty-slot-item"},{"name",{{"ko-KR","빈 아이템"},{"en-US","Empty item"}}},
        {"components",{"edit-exposure","item"}}});
    if (defaultItem) prefabs.push_back({{"id","default-slot-item"},{"name",{{"ko-KR","아이템"},{"en-US","Item"}}},
        {"components",{"image","edit-exposure","item"}},{"itemName",{{"ko-KR","기본"},{"en-US","Default"}}},
        {"image",{{"path","resources/"+std::string(64,'b')+".whasset"},{"width",53},{"height",59}}}});
    InstancePolicy policy;
    policy.declaration=parseDeclaration(menu);
    policy.slotItemPrefabId=policy.declaration.slotItemPrefabId;
    policy.managedImagePaths={{"resources/"+digest+".whasset",managedImage},
        {"resources/"+std::string(64,'b')+".whasset",L"C:\\fixture\\images\\"+std::wstring(64,L'b')+L".whasset"}};
    return policy;
}

void plainPrefabConversion() {
    const auto policy=conversionPolicy();
    const auto& recipes=policy.declaration.prefabs;
    auto source=preparePrefabConversionContent(policy,recipes[1],true);
    source.root.transform.x=145;
    source.root.transform.y=89;
    source.root.transform.rotation=37;
    source.root.transform.scale=0.8;
    source.root.transform.width=source.root.basic.image->width=189;
    source.root.basic.image->path.clear();
    source.root.basic.image->flipX=true;
    source.root.basic.outline->enabled=true;
    source.root.disabledComponents.insert(ComponentType::Outline);

    const auto launch=convertPrefabContent(source,preparePrefabConversionContent(policy,recipes[2],true));
    require(launch.root.custom.item && launch.root.basic.hoverFeedback && !launch.root.basic.clickAction,
        "new launch components retain recipe defaults");
    require(launch.root.transform==source.root.transform && launch.root.basic.image->path.empty() &&
        launch.root.basic.image->flipX && launch.root.basic.outline->enabled &&
        !launch.root.componentEnabled(ComponentType::Outline),"plain conversion preserves common geometry and a deliberately blank image");

    auto edited=launch;
    edited.root.basic.clickAction=makeObjectAction({35,ObjectActionMode::Enable});
    const auto image=convertPrefabContent(edited,preparePrefabConversionContent(policy,recipes[1],true));
    require(!image.root.basic.clickAction && !image.root.custom.item && !image.root.basic.hoverFeedback &&
        image.root.transform==source.root.transform,"properties specific to Launch are dropped when converting to Image");
}

bool convertedItemFits(const Object& slot,const Object& item,ImageVisualTransform visual={},double surfaceScale=1) {
    const auto inside=[&](Point corner) {
        const auto rotated=rotateScenePoint(corner,item.rotation);
        return std::abs(item.x+rotated.x*item.scale)<=0.45*slot.width+1e-9 &&
            std::abs(item.y+rotated.y*item.scale)<=0.45*slot.height+1e-9;
    };
    // Compare corners with the slot's local boundary, including the image's own
    // scale and offsets rather than duplicating the conversion's extent formula.
    for (const auto x:{-0.5,0.5}) for (const auto y:{-0.5,0.5}) {
        const Point corner{x*item.width*surfaceScale,y*item.height*surfaceScale};
        if (!inside(corner)) return false;
        if (visual.scale>0 && !inside({corner.x*visual.scale+visual.offsetX,
            corner.y*visual.scale+visual.offsetY})) return false;
    }
    return true;
}

void slotPrefabConversion() {
    const auto policy=conversionPolicy();
    const auto& recipes=policy.declaration.prefabs;
    auto source=preparePrefabConversionContent(policy,recipes[2],true);
    source.root.transform.x=213;
    source.root.transform.y=-62;
    source.root.transform.scale=0.74;
    source.root.transform.rotation=37;
    source.root.transform.width=source.root.basic.image->width=160;
    source.root.custom.item->name=L"Custom launcher";
    source.root.basic.clickAction=makeObjectAction({47,ObjectActionMode::Enable});
    source.root.basic.clickAction->confirmBeforeRun=true;
    source.root.basic.image->path=managedImage;
    source.root.basic.image->flipY=true;
    source.root.basic.outline->enabled=true;
    source.root.basic.hoverFeedback->outlineEnabled=true;
    source.root.basic.hoverFeedback->scale=1.7;
    source.root.transform.sortingLayer=SortingLayer::DesktopHighlight;
    source.rootLayer={{"image",{{"assetId","fixture"},{"key","example"},{"base","original"},
        {"applied",gallery_scene::imagePath(source.root)},{"missing",false}}},
        {"geometry",{{"base",{{"width",130},{"height",95},{"explicit",true}}},
            {"applied",gallery_scene::shape(source.root)},{"dx",0},{"dy",0}}}};

    auto slotDefaults=preparePrefabConversionContent(policy,recipes[0],true);
    slotDefaults.root.basic.hoverFeedback.emplace().outlineEnabled=false;
    slotDefaults.root.basic.hoverFeedback->scale=1.25;
    require(slotDefaults.itemIsFallback && slotDefaults.item->prefabId=="empty-slot-item",
        "a slot without a default Item can use the policy's verified blank Item recipe");
    auto slot=convertPrefabContent(source,slotDefaults);
    require(slot.root.transform.x==source.root.transform.x && slot.root.transform.y==source.root.transform.y &&
        slot.root.transform.width==80 && slot.root.transform.scale==0.37 && slot.root.transform.rotation==0 &&
        slot.root.basic.image->path==managedImage && !slot.root.basic.image->flipY && slot.rootLayer.empty(),
        "the Slot body remains at the original anchor with its default visual");
    const auto& item=slot.item->object;
    require(slot.root.basic.outline==slotDefaults.root.basic.outline &&
        slot.root.basic.hoverFeedback==slotDefaults.root.basic.hoverFeedback &&
        item.basic.outline==source.root.basic.outline && item.basic.hoverFeedback==source.root.basic.hoverFeedback &&
        item.transform.sortingLayer==source.root.transform.sortingLayer,
        "only the carried Item keeps the launcher outlines, hover settings, and independent layer");
    const auto onScreen=composeTransform(slot.root.transform,item.transform);
    require(onScreen.x==source.root.transform.x && onScreen.y==source.root.transform.y &&
        onScreen.rotation==source.root.transform.rotation && onScreen.width==160 &&
        onScreen.height==source.root.transform.height && item.basic.image->flipY && item.custom.item->name==L"Custom launcher" &&
        item.basic.clickAction->path==source.root.basic.clickAction->path && item.basic.clickAction->confirmBeforeRun,
        "the Slot Item keeps the original image, centre, aspect, rotation and launch settings");
    auto enlarged=item.transform;
    enlarged.scale*=1.01;
    require(onScreen.scale<source.root.transform.scale && convertedItemFits(slot.root.transform,item.transform) &&
        !convertedItemFits(slot.root.transform,enlarged),
        "conversion saves one uniform scale that just fits the rotated image into the Slot");
    const auto retained=convertPrefabContent(slot,slotDefaults);
    require(retained.item && retained.item->object.transform==item.transform,
        "the converted Item's saved local transform does not get refitted across Slot types");
    require(slot.itemLayer.at("image").at("baseHasImage")==false &&
        slot.itemLayer.at("geometry").at("base")==gallery_scene::shape(slotDefaults.item->object),
        "the transferred gallery choice resets to the blank Item recipe's underlay");

    auto compactSource=source;
    compactSource.root.transform.width=compactSource.root.basic.image->width=16;
    compactSource.root.transform.height=compactSource.root.basic.image->height=11;
    compactSource.root.transform.scale=0.25;
    compactSource.rootLayer.clear();
    const auto smallSlot=convertPrefabContent(compactSource,slotDefaults);
    require(smallSlot.item && smallSlot.item->object.transform.scale==compactSource.root.transform.scale/smallSlot.root.transform.scale,
        "a carried image already inside the Slot keeps its original displayed size");
    const ImageVisualTransform adjustment{44,-73,2.35};
    const ImageVisualMap visuals{{imageVisualIdentity(managedImage),adjustment}};
    const auto adjusted=convertPrefabContent(compactSource,slotDefaults,visuals);
    require(adjusted.item && adjusted.item->object.transform.scale<smallSlot.item->object.transform.scale &&
        adjusted.item->object.transform.x==0 && adjusted.item->object.transform.y==0 &&
        adjusted.item->object.basic.image->path==managedImage && convertedItemFits(adjusted.root.transform,
            adjusted.item->object.transform,adjustment) && imageVisualFor(visuals,managedImage)==adjustment,
        "conversion fits the adjusted frame and keeps the adjustment, path and centre");
    const auto grouped=convertPrefabContent(compactSource,slotDefaults,visuals,2.0);
    require(grouped.item && grouped.item->object.transform.scale<adjusted.item->object.transform.scale &&
        convertedItemFits(grouped.root.transform,grouped.item->object.transform,adjustment,2.0),
        "conversion accounts for a group's existing display multiplier as part of the committed fit");

    slot.root.transform.rotation=90;
    slot.item->object.transform.x=19;
    slot.item->object.transform.y=-11;
    const auto displaced=composeTransform(slot.root.transform,slot.item->object.transform);
    const auto launchDefaults=preparePrefabConversionContent(policy,recipes[2],true);
    const auto launch=convertPrefabContent(slot,launchDefaults);
    require(launch.root.transform.x==displaced.x && launch.root.transform.y==displaced.y &&
        launch.root.transform.rotation==displaced.rotation && launch.root.transform.scale==displaced.scale &&
        launch.root.basic.image->flipY && launch.root.basic.clickAction->confirmBeforeRun &&
        launch.root.custom.item->name==L"Custom launcher" &&
        launch.root.basic.outline==item.basic.outline && launch.root.basic.hoverFeedback==item.basic.hoverFeedback &&
        launch.rootLayer.at("image").at("base")==gallery_scene::imagePath(launchDefaults.root),
        "converting out uses the Item's composed pose and rebases its gallery choice to the new recipe");

    slot.item->object.basic.image->path.clear();
    const auto blank=convertPrefabContent(slot,launchDefaults);
    require(blank.root.basic.image->path==launchDefaults.root.basic.image->path &&
        blank.root.transform.x==slot.root.transform.x && blank.root.transform.y==slot.root.transform.y &&
        blank.root.transform.rotation==slot.root.transform.rotation && blank.root.basic.clickAction->confirmBeforeRun &&
        blank.rootLayer.empty(),"an empty Item image uses the new default without losing its compatible launch settings");
}

void sameSlotConversion() {
    const auto policy=conversionPolicy(true);
    const auto& recipes=policy.declaration.prefabs;
    const auto defaults=preparePrefabConversionContent(policy,recipes[0],true);
    require(defaults.item && defaults.itemIsFallback && defaults.item->prefabId=="empty-slot-item",
        "a Slot uses the blank recipe when converting source content");
    auto source=defaults;
    source.item=prepareDefaultSlotItem(policy,recipes[0],true);
    require(source.item && source.item->prefabId=="default-slot-item",
        "the original filled recipe still resolves for a saved Slot");
    source.root.basic.image->flipY=true;
    source.root.transform.rotation=51;
    source.root.transform.width=source.root.basic.image->width=200;
    source.item->object.id=71;
    source.item->object.custom.item->name=L"Kept Item";
    source.item->object.transform.x=31;
    source.item->object.transform.y=-12;
    source.item->object.transform.scale=5;
    source.root.custom.slot->itemSizeLink=SlotItemSizeLink{71,1.2,0.9};
    const auto retained=convertPrefabContent(source,defaults);
    require(retained.root.basic.image->flipY && retained.root.transform.rotation==51 &&
        retained.root.transform.width==200 && retained.root.custom.slot->itemSizeLink==source.root.custom.slot->itemSizeLink &&
        retained.item && retained.item->object.id==71 && retained.item->object.custom.item->name==L"Kept Item" &&
        retained.item->object.transform==source.item->object.transform,
        "wrapping or unwrapping the Slot type preserves both surfaces and the existing link for topology remapping");
    source.item.reset();
    source.root.custom.slot->itemSizeLink.reset();
    require(!convertPrefabContent(source,defaults).item,
        "an intentionally unoccupied Slot remains unoccupied across a same-type conversion");
}

void slotPrefabTransfers() {
    const auto recipe=parseDeclaration(declaration()).prefabs.front();
    std::array objects{restoreObject(instantiatePrefab(recipe,1,managedImage,true)),
        restoreObject(instantiatePrefab(recipe,2,managedImage,true)),SceneObject::create(3),SceneObject::create(4)};
    objects[2].custom.item.emplace();
    objects[3].custom.item.emplace();
    ObjectGraph graph;
    TransformMap local;
    std::map<ObjectId,std::size_t> indices;
    for (std::size_t i=0;i<objects.size();++i) {
        const auto& object=objects[i];
        graph.add(object.id);
        indices.emplace(object.id,i);
        local.emplace(object.id,sceneLocalTransform(object));
    }
    require(graph.connect(1,3) && graph.connect(2,4),"new slot prefabs admit independent item attachments");
    const auto world=resolveTransforms(graph,local);
    require(world.has_value(),"the new slot hierarchy resolves to valid world transforms");
    ItemDragState origin;
    origin.item=3; origin.parent=1; origin.slot=1;
    origin.local=objects[2].object; origin.world=world->at(3);
    const auto swap=ItemManager::planItemTransfer(objects,graph,indices,*world,origin,2,origin.world);
    require(swap && swap->graph.parent(3)==2 && swap->graph.parent(4)==1 && swap->displaced==4,
        "the native item transfer exchanges the contents of two new slot prefabs");
}

void publicResources() {
    PublicFields saved,loaded;
    require(publicLaunchJson(saved).is_null(),"a missing launch has no target record");
    const std::wstring url=L"HTTPS://example.invalid/자료 경로  ";
    saved.launch=UrlTarget{url};
    saved.confirmLaunch=true;
    const auto urlRecord=publicLaunchJson(saved);
    require(urlRecord.size()==2 && !urlRecord.contains("confirmLaunch"),
        "launch confirmation is a separate editable value");
    restorePublicLaunch(loaded,urlRecord);
    require(std::get<UrlTarget>(*loaded.launch).path==url && !loaded.confirmLaunch && publicLaunchJson(loaded)==urlRecord,
        "HTTP scheme classification keeps case, Unicode, and spaces verbatim");

    const std::wstring file=L".\\문서 이름.txt";
    saved.launch=FileTarget{file};
    restorePublicLaunch(loaded,publicLaunchJson(saved));
    require(std::get<FileTarget>(*loaded.launch).path==file,"file launch text is not resolved against a working directory");
    const std::vector<unsigned char> shellId{4,0,21,33,0,0};
    saved.launch=ApplicationTarget{L"앱 이름",shellId};
    auto record=publicLaunchJson(saved);
    restorePublicLaunch(loaded,record);
    require(std::get<ApplicationTarget>(*loaded.launch).shellId==shellId,"a bounded terminated PIDL round-trips intact");
    record["shellId"].erase(record["shellId"].end()-1);
    requireRejected([&]{restorePublicLaunch(loaded,record);},"unterminated PIDLs are rejected");
    record=publicLaunchJson(saved); record["shellId"][2]=256;
    requireRejected([&]{restorePublicLaunch(loaded,record);},"PIDLs reject values outside a byte");
    saved.launch=ApplicationTarget{L"앱 이름",{4,0,21,33}};
    requireRejected([&]{publicLaunchJson(saved);},"serialization also rejects unsafe PIDL structure");
    requireRejected([&]{restorePublicLaunch(loaded,Json{{"type","url"},{"path","arbitrary text"}});},
        "public URL records accept only an HTTP(S) scheme");
    requireRejected([&]{restorePublicLaunch(loaded,Json{{"type","file"},{"path","hud-object://on/44"}});},
        "a scene action cannot enter an external path record");
    requireRejected([&]{restorePublicLaunch(loaded,Json{{"type","folder"},{"path",std::string("bad\0name",8)}});},
        "embedded NUL bytes cannot become a shell path");

    const auto image=restorePublicImage(digest,std::filesystem::path(managedImage));
    require(image.path==managedImage && image.key==imageKey,"portable image IDs resolve to the exact managed filename");
    requireRejected([&]{restorePublicImage(std::string(64,'b'),std::filesystem::path(managedImage));},
        "a resource cannot be restored under another image digest");
    requireRejected([&]{restorePublicImage(digest,std::filesystem::path(imageKey+L".whasset"));},
        "the resolved image path must be absolute");
}

SavedObject exposed(ObjectId id) {
    SavedObject object;
    object.id=id;
    object.basic.editExposure.emplace();
    object.transform.leftClickAllowed=object.transform.dragAllowed=object.transform.rightClickAllowed=true;
    return object;
}

void bind(UserEditBindingPlan& plan,ObjectId id,std::string owner,std::string field,std::string kind,bool editable=true) {
    UserEditBinding binding;
    binding.instanceId=std::move(owner);
    binding.controlId="object-"+std::to_string(id)+"-"+field;
    binding.field=std::move(field);
    binding.objectId=id;
    binding.editable=editable;
    binding.declaration={{"kind",std::move(kind)},{"field",binding.field}};
    const auto key=std::pair(binding.instanceId,binding.controlId);
    plan.objectControls[{id,binding.field}].push_back(key);
    require(plan.controls.emplace(key,std::move(binding)).second,"fixture controls have distinct IDs");
}

void groupCommonFields() {
    ProbeState state;
    state.sceneId="group-common-fixture";
    state.nextObjectId=20;
    state.libraryMetadata=R"({"version":2,"instances":[{"id":"fixture-owner"}]})";
    UserEditBindingPlan plan;
    plan.sceneId=state.sceneId;
    for (ObjectId id=1;id<=3;++id) {
        auto object=exposed(id);
        object.transform.leftClickAllowed=true;
        object.basic.image=SavedImage{managedImage,64,64};
        object.basic.rectangle.emplace();
        state.objects.push_back(std::move(object));
        plan.editWorkspaceMembers.insert(id);
        bind(plan,id,"fixture-owner","image.offsetX","number");
        bind(plan,id,"fixture-owner","rectangle.opacity","number");
    }
    plan.editorBindings=plan.controls;
    writeSceneEdits(state,SceneEdits{{},{{"fixture-group",{{ObjectId{1},ObjectId{2}},true}}}});
    const auto snapshot=SceneSnapshot::fromState(state);
    const auto model=objectEditorModel(plan,*snapshot,{1,2});
    const auto& rows=model.at("rows");
    require(rows.size()==1 && rows.front().at("field")=="rectangle.opacity" && rows.front().at("targets").size()==2,
        "a common public field targets both members while their shared image adjustment cannot change a third object");
    const auto resolved=objectEditorField(plan,*snapshot,{1,2},"rectangle.opacity",{});
    require(resolved==rows.front() && objectEditorField(plan,*snapshot,{1,2},"image.offsetX",{}).is_null(),
        "a focused command resolves the same visible field and excludes the same shared adjustment as the full model");
    const auto focused=evaluateObjectEditorField(plan,*snapshot,resolved,0.4);
    require(SUCCEEDED(focused.code) && focused.objects.size()==2 &&
        std::ranges::all_of(focused.objects,[](const auto& object){return object.basic.rectangle->opacity==0.4;}),
        "the direct command applies the already-resolved native row without rebuilding the full model");
    const auto patch=evaluateUserEditBatch(plan,*snapshot,rows.front().at("targets"),0.4,{1,2});
    require(SUCCEEDED(patch.code) && patch.objects.size()==2 &&
        std::ranges::all_of(patch.objects,[](const auto& object){return object.basic.rectangle->opacity==0.4;}),
        "the same native row membership applies one common value to both objects");
    auto staleTargets=resolved.at("targets");
    staleTargets.erase(staleTargets.begin());
    require(FAILED(evaluateUserEditBatch(plan,*snapshot,staleTargets,0.4,{1,2}).code),
        "a resource continuation must still cover exactly the originally admitted field targets");
    const auto attempts=Json::array({{{"instanceId","fixture-owner"},{"controlId","object-1-image.offsetX"}},
        {{"instanceId","fixture-owner"},{"controlId","object-2-image.offsetX"}}});
    require(evaluateUserEditBatch(plan,*snapshot,attempts,15.0,{1,2}).code==E_ACCESSDENIED,
        "a stale request cannot bypass the current common-field projection");
}

void groupMemberEditorSelection() {
    ProbeState state;
    state.sceneId="group-member-editor-fixture";
    state.nextObjectId=20;
    state.libraryMetadata=R"({"version":2,"instances":[{"id":"fixture-owner"}]})";
    UserEditBindingPlan plan;
    plan.sceneId=state.sceneId;
    const auto add=[&](SavedObject object,std::string prefab) {
        plan.editWorkspaceMembers.insert(object.id);
        plan.editModeSources.emplace(object.id,ObjectOrigin{"fixture-owner",{"fixture-asset",40,std::move(prefab)}});
        state.objects.push_back(std::move(object));
    };
    auto policy=std::make_shared<InstancePolicy>();
    policy->assetId="fixture-asset";
    policy->revision=40;
    for (const auto* id:{"fixture-slot","empty-fixture-slot"}) {
        PrefabDefinition prefab;
        prefab.id=id;
        prefab.editAttachedItemThroughSlot=true;
        policy->declaration.prefabs.push_back(std::move(prefab));
    }
    PrefabDefinition groupPrefab;
    groupPrefab.id="fixture-group";
    groupPrefab.objectGroup=ObjectGroupPrefab{{"fixture-slot"},"fixture-slot"};
    policy->declaration.prefabs.push_back(std::move(groupPrefab));
    plan.editModePolicies.emplace("fixture-owner",std::move(policy));
    auto verified=std::make_shared<UserEditVerifiedInstance>();
    verified->assetId="fixture-asset";
    verified->revision=40;
    const auto hidden=Json{{"editor",Json::array({{{"items",Json::array({
        {{"row",Json::array({{{"field","item.name"},{"target","item"}}})},{"hidden",true}}
    })}}})}};
    verified->prefabEditorLayouts["empty-fixture-slot"]=hidden;
    plan.verifiedInstances.emplace("fixture-owner",verified);

    for (const ObjectId id:{1,2,3,12,13}) {
        auto object=exposed(id);
        object.custom.slot.emplace();
        object.transform.active=id<10;
        add(std::move(object),id==2?"empty-fixture-slot":"fixture-slot");
    }
    for (const ObjectId id:{4,5}) {
        auto item=exposed(id);
        item.custom.item.emplace();
        item.basic.clickAction.emplace();
        item.basic.editExposure->selectInSlot=true;
        add(std::move(item),"fixture-item");
        bind(plan,id,"fixture-owner","item.name","text");
        bind(plan,id,"fixture-owner","click.target","launchTarget");
    }
    for (const ObjectId id:{10,11}) {
        auto root=exposed(id);
        auto& group=root.custom.objectGroup.emplace();
        group.templateId=id+2;
        group.publicPrefab=PublicObjectGroupSettings{"fixture-slot"};
        group.hoverLayout=ObjectGroupComponent::publicHoverLayout;
        group.cells[{}]=id==10?1:3;
        if (id==10) {group.countX=2;group.cells[{1,0}]=2;}
        add(std::move(root),"fixture-group");
    }
    state.links={{1,4},{3,5},{10,1},{10,2},{10,12},{11,3},{11,13}};
    plan.editorBindings=plan.controls;
    const auto snapshot=SceneSnapshot::fromState(state);
    const auto roots=resolveObjectEditorSelection(plan,*snapshot,{10,11});
    require(roots.valid && roots.allGroups && roots.displayIds==std::set<ObjectId>{10,11},
        "editing several bundle bodies does not implicitly select their cells");
    const auto members=resolveObjectEditorSelection(plan,*snapshot,{10,11},true);
    require(members.valid && members.scopedSlots && members.itemsEditable &&
        members.slotIds==std::set<ObjectId>{1,2,3} && members.itemSlotIds==std::set<ObjectId>{1,3} &&
        members.itemIds==std::set<ObjectId>{4,5},"the explicit contents scope resolves current cells and skips absent Items");
    auto partiallyExposed=plan;
    partiallyExposed.editWorkspaceMembers.erase(2);
    const auto exposedMembers=resolveObjectEditorSelection(partiallyExposed,*snapshot,{10,11},true);
    require(exposedMembers.valid && exposedMembers.slotIds==std::set<ObjectId>{1,3},
        "the explicit contents scope includes only eligible current cells");
    auto invalidParent=state;
    std::ranges::find(invalidParent.links,ObjectId{2},&ObjectLink::child)->parent=11;
    require(!resolveObjectEditorSelection(plan,*SceneSnapshot::fromState(invalidParent),{10,11},true).valid,
        "an invalid authored cell link cannot admit a partial contents scope");
    const auto direct=resolveObjectEditorSelection(plan,*snapshot,{4,5});
    require(direct.scopedSlots && direct.displayIds==std::set<ObjectId>{1,3} &&
        direct.itemIds==std::set<ObjectId>{4,5},"direct managed Item picks still expose their Slot editing roles");
    const auto row=objectEditorField(plan,*snapshot,{10,11},"item.name","item",true);
    require(row.at("targets").size()==2 && objectEditorField(plan,*snapshot,{10,11},"item.name","item").is_null(),
        "an empty Slot layout cannot hide a field that belongs only to the populated Slots in the active contents scope");
    const auto patch=evaluateUserEditBatch(plan,*snapshot,row.at("targets"),"Shared name",{10,11},"item",true);
    require(SUCCEEDED(patch.code) && patch.objects.size()==2 &&
        std::ranges::all_of(patch.objects,[](const auto& item){return item.custom.item->name==L"Shared name";}),
        "a single verified batch writes the supplied name to both current Items");
    const auto launch=objectEditorField(plan,*snapshot,{1,2,5},"click.target","item");
    const Json destination={{"type","url"},{"path","https://example.invalid/shared"}};
    const auto launchPatch=evaluateUserEditBatch(plan,*snapshot,launch.at("targets"),destination,{1,2,5},"item");
    require(SUCCEEDED(launchPatch.code) && launchPatch.objects.size()==2 &&
        std::ranges::all_of(launchPatch.objects,[](const auto& item) {
            return item.basic.clickAction && item.basic.clickAction->path==L"https://example.invalid/shared";
        }),"mixed Slot and managed Item selections write the submitted launch destination to both existing Items");
    require(FAILED(evaluateUserEditBatch(plan,*snapshot,row.at("targets"),"Hidden",{10,11},"item").code),
        "the same batch cannot write through the bundle body scope");

    verified->prefabEditorLayouts["fixture-slot"]=hidden;
    require(objectEditorField(plan,*snapshot,{10,11},"item.name","item",true).is_null(),
        "an explicitly hidden nested field on a contributing Slot is unavailable even when all Items support it");
    verified->prefabEditorLayouts["fixture-slot"]=Json::parse(
        R"({"imageAdjustment":[{"items":[{"field":"image.scale","hidden":true}]}]})");
    require(objectEditorFieldHidden(plan,*snapshot,1,"image.scale","item"),
        "a standalone image adjustment layout can explicitly suppress a common field");
    verified->prefabEditorLayouts.erase("fixture-slot");
    auto disabled=state;
    auto disabledItem=std::ranges::find(disabled.objects,ObjectId{5},&SavedObject::id);
    disabledItem->disabledComponents.insert(ComponentType::Item);
    const auto blocked=SceneSnapshot::fromState(disabled);
    require(!resolveObjectEditorSelection(plan,*blocked,{10,11},true).itemsEditable &&
        objectEditorField(plan,*blocked,{10,11},"item.name","item",true).is_null(),
        "an existing disabled Item blocks the Item role instead of being treated as an empty Slot");

    auto alias=state;
    std::ranges::find(alias.objects,ObjectId{11},&SavedObject::id)->custom.slotPresentation=SlotPresentationComponent{10,true,1};
    const auto linked=SceneSnapshot::fromState(alias);
    const auto linkedRow=objectEditorField(plan,*linked,{1,3},"item.name","item");
    require(linkedRow.at("targets").size()==1 &&
        resolveObjectEditorSelection(plan,*linked,{1,3}).itemIds==std::set<ObjectId>{4},
        "displayed Slots sharing the same approved Item emit only one write target");

    ProbeState detailBase;
    detailBase.sceneId=state.sceneId;
    detailBase.nextObjectId=state.nextObjectId;
    auto detail=detail_scene::create(detailBase,L"연결 장면");
    require(SUCCEEDED(detail.code) && detail.candidate.has_value(),"create a valid launchable detail scene");
    auto withDetail=std::move(*detail.candidate);
    auto metadata=Json::parse(withDetail.libraryMetadata);
    metadata["instances"]=Json::parse(state.libraryMetadata).at("instances");
    withDetail.libraryMetadata=metadata.dump();
    withDetail.objects.insert(withDetail.objects.end(),state.objects.begin(),state.objects.end());
    withDetail.links.insert(withDetail.links.end(),state.links.begin(),state.links.end());
    auto slot=std::ranges::find(withDetail.objects,ObjectId{1},&SavedObject::id);
    const LaunchAction opening{L"연결 장면",false,LaunchType::DetailScene,{}};
    slot->basic.clickAction=opening;
    auto standalone=exposed(6);
    standalone.custom.item.emplace();
    standalone.basic.clickAction=opening;
    withDetail.objects.push_back(std::move(standalone));
    plan.editWorkspaceMembers.insert(6);
    bind(plan,1,"fixture-owner","click.target","launchTarget");
    bind(plan,6,"fixture-owner","click.target","launchTarget");
    plan.editorBindings=plan.controls;
    const auto detailSnapshot=SceneSnapshot::fromState(withDetail);
    require(detail_scene::readRegistry(*detailSnapshot).contents.size()==1 &&
        detailSnapshot->object(1)->basic.clickAction==opening &&
        objectEditorField(plan,*detailSnapshot,{1},"click.target","slot").is_null() &&
        objectEditorField(plan,*detailSnapshot,{1,6},"click.target",{}).is_null(),
        "a Slot retains its detail-scene action without exposing the launch field for single or mixed selections");
    require(!objectEditorField(plan,*detailSnapshot,{1},"click.target","item").is_null() &&
        !objectEditorField(plan,*detailSnapshot,{6},"click.target",{}).is_null(),
        "attached Items and standalone launch objects retain their launch fields");
}

void clipboardProjection() {
    ProbeState state;
    state.sceneId="fixture";
    state.nextObjectId=100;
    for (ObjectId id=1;id<=11;++id) state.objects.push_back(exposed(id));
    auto& root=state.objects.at(0);
    root.name=L"Private name";
    root.basic.text.emplace();
    root.basic.text->content=L"공개 텍스트";
    root.basic.outline.emplace();
    root.basic.outline->options.value.color=0x123456;
    root.basic.hoverSend=HoverSendComponent{{7}};
    root.basic.clickAction=makeObjectAction({7,ObjectActionMode::Toggle});
    root.transform.rotation=52;
    root.transform.updateMs=1003;
    auto& child=state.objects.at(1);
    child.transform.x=14;
    child.transform.y=-12;
    child.transform.width=273;
    child.transform.height=185;
    child.transform.scale=0.85;
    child.transform.sizeExplicit=true;
    child.basic.image.emplace();
    child.basic.image->path=managedImage;
    child.basic.clickAction=LaunchAction{L"C:\\fixture\\한글.exe",true,LaunchType::File,{}};
    child.custom.item=ItemComponent{L"Public name",ItemTooltipOptions{true,4,6}};
    state.imageVisuals[imageKey]=ImageVisualTransform{7,19,1.5};
    state.objects.at(2).basic.editExposure.reset();
    state.objects.at(4).disabledComponents.insert(ComponentType::EditExposure);
    state.objects.at(7).custom.objectGroup.emplace();
    state.objects.at(10).disabledComponents.insert(ComponentType::EditExposure);
    state.links={{1,2},{1,3},{3,4},{1,5},{5,6},{1,7},{1,8},{8,9},{1,10},{1,11}};

    UserEditBindingPlan bindings;
    bindings.sceneId=state.sceneId;
    bindings.editWorkspaceMembers={1,2,3,4,5,6,7,8,9,11};
    bindings.editModeOwners[7]="foreign-instance";
    bind(bindings,1,"source-instance","text.content","text");
    bind(bindings,1,"source-instance","name","text",false);
    bind(bindings,1,"foreign-instance","updateMs","number");
    bind(bindings,1,"source-instance","unknown.debug.option","number");
    bind(bindings,1,"source-instance","click.target","launchTarget");
    bind(bindings,2,"source-instance","item.name","text");
    bind(bindings,2,"source-instance","item.tooltip.enabled","boolean");
    bind(bindings,2,"source-instance","image.path","imageFile");
    bind(bindings,2,"source-instance","image.offsetX","number");
    bind(bindings,2,"source-instance","image.scale","number");
    bind(bindings,2,"source-instance","click.target","launchTarget");
    bind(bindings,2,"source-instance","click.confirm","boolean");
    const auto snapshot=SceneSnapshot::fromState(state);

    const auto owner=[](ObjectId id)->std::optional<ObjectOrigin> {
        return ObjectOrigin{id==7?"foreign-instance":"source-instance",
            PrefabSource{"fixture-asset",2,"object-"+std::to_string(id)}};
    };
    const auto copied=captureClipboard(bindings,*snapshot,std::array{ObjectId{1}},owner);
    require(copied.size()==2 && copied[1].parent==0 && copied[0].source.prefabId=="object-1" &&
        copied[1].source.prefabId=="object-2","copy retains authorized nodes and prunes unauthorized branches");
    require(copied[0].fields.scalars.size()==1 && copied[0].fields.scalars[0].field=="text.content" &&
        !copied[0].fields.launch,"private settings and internal click targets never enter the clipboard");
    for (const auto id:{ObjectId{5},ObjectId{8}}) try {
        (void)captureClipboard(bindings,*snapshot,std::array{id},owner);
        require(false,"private and managed roots cannot be copied directly");
    } catch (const ClipboardObjectError& error) { require(error.object==id,"a refused root identifies the exact object"); }

    const auto recreated=instantiateClipboardNode(copied[0],70);
    require(recreated.id==70 && recreated.basic.text && recreated.basic.text->content==L"공개 텍스트" &&
        recreated.name.empty() && recreated.transform.rotation==0 && recreated.transform.updateMs==-1 &&
        !recreated.basic.hoverSend && !recreated.basic.clickAction && recreated.basic.outline &&
        recreated.basic.outline->options.value.color==OutlineOptions{}.value.color,
        "construction starts from safe defaults and uses the native public setter");

    const auto recreatedChild=instantiateClipboardNode(copied[1],0);
    require(recreatedChild.id==0 && recreatedChild.transform.x==14 && recreatedChild.transform.y==-12,
        "the unplaced public descendant retains its local placement while awaiting a runtime ID");
    require(recreatedChild.basic.image && recreatedChild.basic.image->path==managedImage,
        "the approved managed image is retained on the copied descendant");
    require(recreatedChild.custom.item && recreatedChild.custom.item->name==L"Public name",
        "the public item name is retained on the copied descendant");
    require(recreatedChild.custom.item->tooltip && recreatedChild.custom.item->tooltip->enabled &&
        !recreatedChild.custom.item->tooltip->displayObjectId && !recreatedChild.custom.item->tooltip->textObjectId,
        "the public tooltip toggle is retained without private tooltip references");
    require(copied[1].fields.launch && std::holds_alternative<FileTarget>(*copied[1].fields.launch),
        "the clipboard projects the authorized file target");
    require(copied[1].fields.confirmLaunch==true,"the clipboard projects the authorized confirmation flag");
    require(recreatedChild.basic.clickAction && recreatedChild.basic.clickAction->type==LaunchType::File &&
        recreatedChild.basic.clickAction->path==child.basic.clickAction->path,
        "the copied descendant receives the approved file target");
    require(recreatedChild.basic.clickAction->confirmBeforeRun,
        "the copied descendant receives the approved confirmation flag");
    const auto visual=clipboardImageVisuals(copied[1],managedImage);
    require(visual && visual->first==imageKey && visual->second==ImageVisualTransform{7,0,1.5},
        "only authorized shared image values are keyed to the bound image");
    require(!clipboardImageVisuals(copied[1],L"C:\\fixture\\images\\"+std::wstring(64,L'b')+L".whasset"),
        "image adjustments cannot move to another resource identity");

    auto verifiedDefinition=child;
    verifiedDefinition.custom.item->tooltip->displayObjectId=41;
    verifiedDefinition.custom.item->tooltip->textObjectId=42;
    verifiedDefinition.custom.item->tooltip->offsetY=24;
    verifiedDefinition.basic.image->shadow.enabled=true;
    verifiedDefinition.basic.image->shadow.type=ImageShadowType::Floor;
    verifiedDefinition.basic.outline.emplace();
    verifiedDefinition.basic.outline->enabled=true;
    verifiedDefinition.basic.outline->options.value.width=3;
    verifiedDefinition.basic.hoverFeedback.emplace();
    verifiedDefinition.basic.hoverFeedback->scale=1.25;
    const auto authored=publicObjectCopy(verifiedDefinition);
    require(authored && authored->tooltip,"the installed definition expects an item name presentation");
    auto withoutOverrides=copied[1];
    withoutOverrides.fields={};
    const auto defaults=instantiatePublicObjectCopy(withoutOverrides,79,*authored);
    require(scene_detail::publicPreparedObject(defaults) && defaults.custom.item->tooltip->enabled &&
        defaults.custom.item->tooltip->offsetY==24 && defaults.basic.image->shadow==verifiedDefinition.basic.image->shadow &&
        defaults.basic.outline==verifiedDefinition.basic.outline &&
        defaults.basic.hoverFeedback==verifiedDefinition.basic.hoverFeedback,
        "a portable copy keeps verified visual and tooltip defaults without importing stable IDs as runtime links");
    auto authoredCopy=instantiatePublicObjectCopy(copied[1],80,*authored);
    require(scene_detail::publicPreparedObject(authoredCopy) && authoredCopy.custom.item->tooltip->enabled,
        "the public copy has no source-side native presentation links");
    require(!resolveItemTooltipTargets(*authored->tooltip,[](ObjectId id)->ObjectId {return id==41?90:0;}),
        "a missing helper cannot be inferred from another instance");
    const auto targets=resolveItemTooltipTargets(*authored->tooltip,[](ObjectId id)->ObjectId {
        return id==41?90:id==42?91:0;
    });
    require(targets.has_value(),"the verified destination instance resolves both stable targets");
    ProbeState placed;
    SavedObject display,text;
    display.id=90;
    text.id=91;
    text.basic.text.emplace();
    placed.objects={authoredCopy,display,text};
    bindAuthoredItemTooltips(placed,{{80,*targets}});
    require(!placed.objects.front().custom.item->tooltip->displayObjectId,
        "the binder rejects a text object outside the asset's display hierarchy");
    placed.links={{90,91}};
    bindAuthoredItemTooltips(placed,{{80,*targets}});
    std::vector<SceneObject> live;
    ObjectGraph graph;
    std::map<ObjectId,std::size_t> indices;
    std::vector<std::size_t> starts;
    TransformMap world;
    for (const auto& saved:placed.objects) {
        graph.add(saved.id);
        indices.emplace(saved.id,live.size());
        starts.push_back(live.size());
        live.push_back(restoreObject(saved));
        world.emplace(saved.id,saved.transform);
    }
    require(graph.connect(90,91),"recreate the verified hover display tree");
    struct Adapter {
        HoverReleaseResult release(ObjectId,TransitionProfile) {return {};}
        void activate(ObjectId) {}
        void reenter(ObjectId,bool) {}
    } adapter;
    HoverCallRuntime runtime;
    require(runtime.dispatch({80,ObjectEventType::HoverEnter},live,graph,indices,starts,&world,true,adapter) &&
        runtime.received().contains(90) && runtime.received().contains(91) &&
        runtime.received().at(91).slotItemName==L"Public name",
        "normal hover presents the copied public name using only the destination helpers");

    auto defaultRecipe=parseDeclaration(declaration()).prefabs.front();
    defaultRecipe.id=copied[1].source.prefabId;
    defaultRecipe.image->path="resources/"+std::string(64,'b')+".whasset";
    defaultRecipe.image->width=211;
    defaultRecipe.image->height=288;
    const auto defaultImage=L"C:\\fixture\\images\\"+std::wstring(64,L'b')+L".whasset";
    const auto pasted=instantiateClipboardNode(copied[1],71,&defaultRecipe,defaultImage);
    require(pasted.basic.image && pasted.basic.image->path==managedImage &&
        pasted.basic.image->width==273 && pasted.basic.image->height==185 &&
        savedObjectSize(pasted)==std::pair{273.0,185.0} && pasted.transform.sizeExplicit && pasted.transform.scale==0.85,
        "pasting the approved image uses its source geometry instead of the recipe default image geometry");

    child.basic.image->path.clear();
    const auto clearedSnapshot=SceneSnapshot::fromState(state);
    const auto cleared=captureClipboard(bindings,*clearedSnapshot,std::array{ObjectId{1}},owner);
    require(cleared.size()==2 && cleared[1].fields.clearImage && !cleared[1].fields.image && !cleared[1].imageGeometry,
        "an intentionally cleared public image is saved as a distinct value");
    const auto recreatedCleared=instantiateClipboardNode(cleared[1],72,&defaultRecipe,defaultImage);
    require(recreatedCleared.basic.image && recreatedCleared.basic.image->path.empty(),
        "pasting an intentionally cleared image keeps the prefab image blank");
    auto omitted=copied[1];
    omitted.fields=readPublicFields(bindings,*clearedSnapshot,2,"foreign-instance");
    const auto recreatedOmitted=instantiateClipboardNode(omitted,73,&defaultRecipe,defaultImage);
    require(!omitted.fields.clearImage && recreatedOmitted.basic.image && recreatedOmitted.basic.image->path==defaultImage &&
        savedObjectSize(recreatedOmitted)==std::pair{211.0,288.0} && recreatedOmitted.transform.scale==0.37,
        "without an approved image value the prefab image and its geometry remain unchanged");

    const auto portable=publicFieldsJson(copied[1].fields.scalars);
    require(parsePublicFields(portable)==copied[1].fields.scalars,
        "portable scalar records round-trip without runtime resources");
    requireRejected([&]{parsePublicFields(Json::array({{{"field","click.path"},{"value","hud-object://on/1"}}}));},
        "the scalar format has no record for a launch reference");
}
}

int main() {
    try {
        declarationParsing();
        refreshedSlotImageUsesVerifiedGalleryDefault();
        defaultSlotItemRecipeMerge();
        specialActionDeclarations();
        namedDetailSceneLaunch();
        objectGroupPrefabDeclaration();
        plainPrefabConversion();
        slotPrefabConversion();
        sameSlotConversion();
        slotPrefabTransfers();
        publicResources();
        groupCommonFields();
        groupMemberEditorSelection();
        clipboardProjection();
        return 0;
    } catch (const std::exception& error) {
        std::cerr<<error.what()<<'\n';
    } catch (HRESULT code) {
        std::cerr<<"Unexpected HRESULT "<<std::hex<<static_cast<unsigned long>(code)<<'\n';
    }
    return 1;
}
