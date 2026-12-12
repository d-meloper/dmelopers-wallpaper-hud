#include "native/domains/editor/user_edit_preparation_system.hpp"
#include "native/domains/editor/user_edit_geometry.hpp"
#include "native/domains/scene/image_input_coverage.hpp"
#include "native/domains/rendering/image_visual_transform.hpp"
#include <wincrypt.h>
#include <chrono>
#include <cwctype>
#include <fstream>
#include <iostream>
#include <iterator>
#include <span>
#include <stdexcept>

namespace {
namespace gallery=hud::object_editor_gallery;
using namespace std::chrono_literals;
using Preparation=hud::UserEditPreparationSystem;
using Clock=std::chrono::steady_clock;

void require(bool valid,const char* message) {
    if (!valid) throw std::runtime_error(message);
}

void verifyResizeGeometry() {
    using namespace hud::resize_geometry;
    const Size square{100,100},image{300,200};
    require(scaledSize(square,{3,2},scaleFor({150,150},square,{1,1}))==Size{150,100},
        "bounds scaling constrains the larger fitted dimension");
    require(scaledSize(image,image,scaleFor({201,101},image,{2,1}))==Size{201,134},
        "bounds scaling restores the requested aspect at the same bound");
    require(scaledSize(square,{1.46,1},0)==Size{1,1} && scaledSize(square,{1.46,1},2)==Size{200,137},
        "the same ratio can be restored after the one-pixel minimum");
    require(scaledSize(square,{2,1},12)==Size{1200,600} && scaledSize(square,{2,1},10)==Size{1000,500},
        "only a slider request limits an existing scale above 1000 percent");
    require(sizeForArea({160,90},{300,300})==Size{120,120},"gallery sizing preserves the area and uses the new ratio");
    hud::Object fixed;
    fixed.width=160;fixed.height=90;
    hud::ChildSizeComponent linked;
    linked.widthEnabled=true;
    linked.heightEnabled=false;
    require(hud::imageAspectSize(fixed,300,300,&linked)==Size{160,160},
        "gallery sizing preserves a linked width and derives only the free dimension");
    require(!scaledSize(square,{1,0},1) && !scaledSize(square,{1,1},-1),"the shared sizing function rejects invalid inputs");
    require(scaledSizeForAreaReference({64,64},{1,1},1)==Size{64,64},"100 percent restores the square default dimensions");
    require(scaledSizeForAreaReference({64,64},{4,1},1)==Size{128,32} &&
        std::abs(scaleForAreaReference({128,32},{64,64})-1)<1e-12,
        "100 percent preserves the default area and an edited aspect");
    require(scaledSizeForAreaReference({80,50},{5,2},1)==Size{100,40} &&
        !scaledSizeForAreaReference({80,50},{0,2},1),"a rectangular default contributes its area and invalid ratios are rejected");
}

void verifySlotImageFit() {
    using namespace hud;
    const Point box{80,60};
    DecodedImage image;
    image.width=200;
    image.height=100;
    const auto wide=imageDrawSize(box,&image,ImageFit::Contain);
    require(wide.x==80 && wide.y==40,"a wide Item image fits centered inside the object box");
    image.width=100;
    image.height=200;
    const auto tall=imageDrawSize(box,&image,ImageFit::Contain);
    require(tall.x==30 && tall.y==60,"a tall Item image fits its height");
    const auto ordinary=imageDrawSize(box,&image,ImageFit::Stretch);
    require(ordinary.x==box.x && ordinary.y==box.y,"ordinary geometry uses the full object box");

    auto item=SceneObject::createImage(1);
    item.object.x=160;
    item.object.y=160;
    item.object.width=100;
    item.object.height=80;
    auto decoded=std::make_shared<DecodedImage>();
    decoded->width=4;
    decoded->height=2;
    decoded->stride=16;
    decoded->pixels.assign(32,255);
    item.basic.image->image=decoded;
    const Screen screen{{0,0,400,400},96};
    const auto layout=objectGeometry(item,item.object,screen);
    const auto paint=imageVisualGeometry(item,item.object,screen,1,{},ImageFit::Contain);
    require(layout && paint && layout->window.width()==100 && layout->window.height()==80 &&
        paint->window.width()==100 && paint->window.height()==50 && paint->window.top-layout->window.top==15,
        "the layout box stays fixed and the wide image is centered");
    const auto pixels=imageBodyPixels(*decoded);
    require(pixels && imageBodyCoversPoint(*item.basic.image,*decoded,*pixels,*paint,screen,{160,240},1,0) &&
        !imageBodyCoversPoint(*item.basic.image,*decoded,*pixels,*paint,screen,{160,205},1,0),
        "opaque pixels receive hits inside the fitted image and exclude its padding");

    decoded->atlas.push_back({8,2,32,std::vector<std::uint8_t>(64,255)});
    decoded->frames={{0,0,0,50},{0,4,0,50}};
    decoded->frameEndsMs={50,100};
    decoded->durationMs=100;
    const auto animated=imageVisualGeometry(item,item.object,screen,1,{},ImageFit::Contain);
    require(decoded->animated() && animated && animated->window.width()==100 && animated->window.height()==50 &&
        animated->window.top==paint->window.top,"GIF frames use the same containment and center");
}

struct TemporaryProfile {
    gallery::Path root;
    explicit TemporaryProfile(const gallery::Path& parent) {
        GUID id{};
        wchar_t name[40]{};
        require(SUCCEEDED(CoCreateGuid(&id)) && StringFromGUID2(id,name,40)>0,"temporary profile ID");
        root=parent/(std::wstring(L"hud-gallery-한글-🧪-")+name);
        require(std::filesystem::create_directory(hud::profile_detail::ioPath(root)),"create isolated profile");
    }
    ~TemporaryProfile() {
        std::error_code error;
        std::filesystem::remove_all(hud::profile_detail::ioPath(root),error);
    }
};

std::size_t checkThumbnail(const std::string& source) {
    constexpr std::string_view prefix="data:image/png;base64,";
    require(source.starts_with(prefix),"thumbnail data URI");
    const auto encoded=std::string_view(source).substr(prefix.size());
    DWORD bytes{};
    const auto size=static_cast<DWORD>(encoded.size());
    require(CryptStringToBinaryA(encoded.data(),size,CRYPT_STRING_BASE64,nullptr,&bytes,nullptr,nullptr)!=FALSE &&
        bytes>=24 && bytes<=gallery::thumbnailPngLimit,"thumbnail byte limit");
    std::vector<BYTE> png(bytes);
    require(CryptStringToBinaryA(encoded.data(),size,CRYPT_STRING_BASE64,png.data(),&bytes,nullptr,nullptr)!=FALSE,
        "thumbnail PNG decode");
    constexpr std::array<BYTE,8> signature{137,80,78,71,13,10,26,10};
    require(std::ranges::equal(signature,std::span(png).first<8>()),"PNG signature");
    const auto dimension=[&](std::size_t offset) {
        unsigned length{};
        for (const auto byte:std::span(png).subspan(offset,4)) length=(length<<8)|byte;
        return length;
    };
    require(dimension(16)>0 && dimension(16)<=gallery::thumbnailEdge && dimension(20)>0 &&
        dimension(20)<=gallery::thumbnailEdge,"thumbnail maximum edge");
    return bytes;
}

void verifyLinkedGalleryResources(const gallery::Path& revision,const gallery::Json& manifest,
    const gallery::Path& fixtureParent) {
    using namespace hud;
    namespace repository=asset_resource_repository;
    const auto defaults=std::make_shared<asset_gallery::Defaults>(asset_gallery::readPackage(manifest));
    defaults->packageRoot=profile_detail::normalized(revision).make_preferred();
    const auto install=[&](const auto& root,const auto& package) {
        ProfileTransaction transaction(root,"gallery-resource-install");
        repository::retainInstalled(root,defaults->packageRoot,package);
        transaction.prepare();
        transaction.commit();
    };
    const auto inspect=[&](const auto& root) {
        const auto index=repository::read(root);
        const auto general=gallery::scan(defaults,root,{},{});
        const auto slots=gallery::scan(defaults,root,{},{},true);
        std::size_t ordinaryLinks{},skinLinks{};
        for (const auto& image:defaults->images) {
            const auto item=index.lookup(defaults->assetId,"image",repository::galleryResourceName(image));
            require(item && item->galleryImageId==image.id && item->sha256==image.sha256 &&
                item->path.filename()==image.runtimeFile,"each gallery name resolves to its declared exact member");
            const auto key=gallery_profile::qualify(defaults->assetId,image.id);
            const auto& picker=image.isSlotSkin()?slots:general;
            const auto entry=picker.idForKey(key);
            if (image.isSlotSkin() || image.highlightOnly)
                require(!general.idForKey(key),"a repaired skin or highlight never leaks into the ordinary gallery");
            if (image.highlightOnly) continue;
            require(entry && picker.idForRuntime(item->path)==entry,"the preview resolves the current gallery entry");
            for (const auto& [file,hash]:image.linkedResources) {
                const auto old=repository::managedPath(root,"image",file,hash);
                require(picker.idForRuntime(old)==entry,"an already placed image opens its current gallery entry");
                require(!picker.idForRuntime(root/L"unrelated"/old.parent_path().filename()/old.filename()),
                    "an identical filename outside the managed repository is not a link");
                gallery::Catalog ambiguous;
                ambiguous.defaults=defaults;
                ambiguous.entries.assign(2,*picker.find(*entry));
                auto& other=ambiguous.entries.back();
                other.assetId="00000000-0000-4000-8000-000000000001";
                other.key=gallery_profile::qualify(other.assetId,image.id);
                require(!ambiguous.idForRuntime(old) && ambiguous.idForRuntime(old,defaults->assetId)=="0",
                    "a retained member shared by suppliers needs a unique source");
                other.runtimeFile=file;
                other.sha256=hash;
                other.path=old;
                other.linkedImages.clear();
                require(ambiguous.idForRuntime(old)=="1","an exact current entry wins over an indirect link");
                const auto identified=index.identify("image",old);
                require(std::ranges::any_of(identified,[&](const auto& prior) {
                    return prior.galleryImageId==image.id && prior.path==old && prior.sha256==hash;
                }),"a previously applied resource keeps its verified supplier on export");
                if (image.isSlotSkin()) ++skinLinks; else ++ordinaryLinks;
            }
        }
        require(ordinaryLinks>=2 && skinLinks>=2,"cover both tools and retained slot skins");
    };
    TemporaryProfile fresh(fixtureParent),reversed(fixtureParent),upgrade(fixtureParent);
    install(fresh.root,manifest);
    inspect(fresh.root);
    auto reverse=manifest;
    std::ranges::reverse(reverse.at("resources").get_ref<gallery::Json::array_t&>());
    install(reversed.root,reverse);
    inspect(reversed.root);

    // Simulate the old first-name-wins registry. A filename alone is deliberately
    // insufficient to replace a registered image, even in a gallery package.
    auto unlinked=manifest;
    auto& layout=unlinked.at(asset_gallery::manifestField);
    layout.erase(asset_gallery::linkedObjectImagesField);
    layout.erase(asset_gallery::linkedPrefabImagesField);
    layout.erase(asset_gallery::retainedSlotSkinsField);
    install(upgrade.root,unlinked);
    const auto prior=repository::read(upgrade.root);
    const auto retained=prior.lookup(defaults->assetId,"image","tool_kitchen_spatula_silver_black.png");
    require(retained && retained->galleryImageId.empty(),"an unverified same-name member is preserved");
    install(upgrade.root,manifest);
    inspect(upgrade.root);
    require(profile_detail::hash(retained->path)==retained->sha256,"the original definition bytes remain available");
    const auto stable=profile_detail::hash(repository::indexPath(upgrade.root));
    install(upgrade.root,manifest);
    require(stable==profile_detail::hash(repository::indexPath(upgrade.root)),"the repair is idempotent");
    std::cout<<"Verified "<<defaults->images.size()<<" gallery entries for fresh, reversed and repaired profiles\n"<<std::flush;
}

void verifySpongeGalleryPresentation(const gallery::Path& project,const gallery::Path& fixtureParent) {
    using namespace hud;
    using Json=gallery::Json;
    const auto read=[](const gallery::Path& path) {
        std::ifstream input(profile_detail::ioPath(path),std::ios::binary);
        require(bool(input),"open Sponge gallery declaration");
        return Json::parse(input);
    };
    const auto sourceRoot=project/L"@AssetResources/sponge-hud/default";
    const auto revision=project/L"content/assets/sponge-hud/revisions/r1.dev.40";
    const auto source=read(sourceRoot/L"gallery.json");
    const auto manifest=read(revision/L"manifest.json");
    const auto sourceKo=read(sourceRoot/L"locales/ko-KR.json");
    const auto sourceEn=read(sourceRoot/L"locales/en-US.json");
    const auto sourceDefaults=asset_gallery::readLayout(source);
    const auto packaged=asset_gallery::readPackage(manifest);
    verifyLinkedGalleryResources(revision,manifest,fixtureParent);
    for (const auto* defaults:{&sourceDefaults,&packaged}) {
        const auto droplets=std::ranges::find_if(defaults->folders,&asset_gallery::Folder::slotOnly);
        require(droplets!=defaults->folders.end() && droplets->id=="ui" && !droplets->visibleInDefault(),
            "Sponge keeps its droplet folder exclusive to the slot picker");
    }
    const auto sourceFolder=std::ranges::find(sourceDefaults.folders,std::string("ground"),&asset_gallery::Folder::id);
    require(sourceFolder!=sourceDefaults.folders.end() && sourceFolder->localizedNames && sourceFolder->useDeclaredOrder,
        "Sponge opts the ground folder into localized names and declared order");
    constexpr std::array materials{"boulevard","grass","krusty_green_planks","sand","sandy_wood","science_metal","squidward_mauve_planks"};
    constexpr std::array shapes{"rectangle","rectangle_wide","rounded_rectangle","rounded_rectangle_wide","round","organic_wide","nine_slice"};
    std::vector<std::string> expected;
    for (const auto* material:materials) for (const auto* shape:shapes)
        expected.push_back(std::string("images/environment/ground/ground_")+material+"_"+shape+".png");
    std::vector<std::string> declared,installed;
    for (const auto& image:sourceDefaults.images) if (image.folderId=="ground") declared.push_back(image.id);
    for (const auto& image:packaged.images) if (image.folderId=="ground") {
        installed.push_back(image.id);
        require(image.defaultOrder && image.labels &&
            image.labels->ko==sourceKo.at(image.id).get_ref<const std::string&>() &&
            image.labels->en==sourceEn.at(image.id).get_ref<const std::string&>(),
            "current Sponge package consumes both localized names from the default source");
    }
    require(declared==expected && installed==expected,"both Sponge declarations keep material and adjacent width variants");
    require(sourceKo.at(expected[1])=="직사각형 (넓음) · 대로 바닥" &&
        sourceEn.at(expected[1])=="Rectangle (Wide) · Boulevard Ground","both languages put the shape and width before the material");

    TemporaryProfile profile(fixtureParent);
    const auto package=profile.root/L"sponge-package";
    std::filesystem::create_directories(profile_detail::ioPath(package/L"resources"));
    Json sample=manifest;
    auto& galleryMetadata=sample.at(asset_gallery::manifestField);
    galleryMetadata.erase(asset_gallery::retainedSlotSkinsField);
    galleryMetadata.erase(asset_gallery::linkedObjectImagesField);
    galleryMetadata.erase(asset_gallery::linkedPrefabImagesField);
    std::erase_if(galleryMetadata.at("folders").get_ref<Json::array_t&>(),[](const Json& folder) {
        const auto& id=folder.at("id").get_ref<const std::string&>();
        return id!="favorites" && id!="ui" && id!="ground" && id!="custom";
    });
    auto& members=galleryMetadata.at("images");
    const std::string dropletId="images/bubbles/bubble_round_clear_blue.png";
    const std::string highlightId="images/bubbles/bubble_round_rainbow_blue.png";
    std::erase_if(members.get_ref<Json::array_t&>(),[&](const Json& image) {
        const auto& id=image.at("id").get_ref<const std::string&>();
        return id!=dropletId && id!=highlightId &&
            std::find(expected.begin(),expected.begin()+3,id)==expected.begin()+3;
    });
    Json selectedResources=Json::array();
    for (auto image=members.rbegin();image!=members.rend();++image) {
        const auto& path=image->at("resource").get_ref<const std::string&>();
        const auto descriptor=std::ranges::find_if(manifest.at("resources"),[&](const Json& resource) { return resource.at("path")==path; });
        require(descriptor!=manifest.at("resources").end(),"Sponge gallery reference selects a real packaged resource");
        const auto relative=profile_detail::path(path);
        std::filesystem::copy_file(profile_detail::ioPath(revision/relative),profile_detail::ioPath(package/relative));
        selectedResources.push_back(*descriptor);
    }
    sample["resources"]=std::move(selectedResources);
    const auto defaults=std::make_shared<asset_gallery::Defaults>(asset_gallery::readPackage(sample));
    defaults->packageRoot=package;
    auto legacy=sample;
    for (auto& folder:legacy.at(asset_gallery::manifestField).at("folders")) {
        folder.erase("useDeclaredOrder");
        if (folder.at("id")=="ui") folder["includeInDefault"]=true;
    }
    for (auto& image:legacy.at(asset_gallery::manifestField).at("images")) image.erase("labels");
    {
        ProfileTransaction transaction(profile.root,"test-sponge-gallery-retention");
        asset_resource_repository::retainInstalled(profile.root,package,legacy);
        transaction.prepare();transaction.commit();
    }
    std::vector<std::string> keys;
    for (std::size_t index=0;index<3;++index) keys.push_back(gallery_profile::qualify(defaults->assetId,expected[index]));
    const auto dropletKey=gallery_profile::qualify(defaults->assetId,dropletId);
    {
        ProfileTransaction transaction(profile.root,"test-old-droplet-layout");
        auto personal=gallery_profile::read(profile.root,gallery_profile::currentOwner);
        personal["folderOrder"]={"ui"};
        personal["imageOrder"]["ui"]={dropletKey};
        personal["favorites"]={dropletKey};
        gallery_profile::write(profile.root,gallery_profile::currentOwner,personal);
        transaction.prepare();transaction.commit();
    }
    const auto oldLayoutHash=profile_detail::hash(custom_resources::imageLayoutPath(profile.root));
    const auto general=gallery::scan(defaults,profile.root,{},{});
    const auto slots=gallery::scan(defaults,profile.root,{},{},true);
    require(!general.hasFolder("ui") && !general.idForKey(dropletKey) &&
        slots.entries.size()==1 && slots.idForKey(dropletKey) &&
        profile_detail::hash(custom_resources::imageLayoutPath(profile.root))==oldLayoutHash,
        "an older opt-in cannot expose droplets in general, and exact slot selection and personal bytes are preserved");
    {
        ProfileTransaction transaction(profile.root,"test-personal-droplet-folder-content");
        auto personal=gallery_profile::read(profile.root,gallery_profile::currentOwner);
        personal["folders"][keys.front()]="ui";
        gallery_profile::write(profile.root,gallery_profile::currentOwner,personal);
        transaction.prepare();transaction.commit();
    }
    const auto personal=gallery::scan(defaults,profile.root,{},{});
    require(personal.orderedImageKeys("ui")==std::vector{keys.front()},
        "an explicit placement of another image keeps its existing folder");
    {
        ProfileTransaction transaction(profile.root,"test-restore-personal-placement");
        auto layout=gallery_profile::read(profile.root,gallery_profile::currentOwner);
        layout.at("folders").erase(keys.front());
        gallery_profile::write(profile.root,gallery_profile::currentOwner,layout);
        transaction.prepare();transaction.commit();
    }
    const auto folderOrder=[&]() { return gallery::scan(defaults,profile.root,{},{}).orderedImageKeys("ground"); };
    require(folderOrder()==std::vector{keys[2],keys[1],keys[0]},"older supplier index keeps its retained resource order by default");
    const auto refresh=[&](const asset_gallery::Defaults& declaration) {
        ProfileTransaction transaction(profile.root,"test-sponge-gallery-presentation");
        asset_resource_repository::refreshGalleryVisibility(profile.root,declaration);
        transaction.prepare();transaction.commit();
    };
    refresh(*defaults);
    require(folderOrder()==keys,"the next scan follows declared names and order independently of resource order");
    const auto fresh=gallery::scan(defaults,profile.root,{},{}).projection();
    const auto ground=std::ranges::find_if(fresh,[](const Json& row) { return row.at("id")=="ground"; });
    require(ground!=fresh.end() && ground->at("entries").at(1).at("label").at("ko-KR")==sourceKo.at(expected[1]) &&
        ground->at("entries").at(1).at("label").at("en-US")==sourceEn.at(expected[1]),"catalog projects both languages for the actual floor row");

    const std::vector personalOrder{keys[1],keys[0],keys[2]};
    {
        ProfileTransaction transaction(profile.root,"test-sponge-gallery-personal-order");
        ProbeState scene;bool sceneChanged=false;
        gallery_profile::mutate(profile.root,{{"action","objectEditor.galleryReorderImage"},{"assetId",gallery_profile::currentOwner},
            {"key",keys[1]},{"defaultFolder","ground"},{"folderId","ground"},{"order",personalOrder}},scene,sceneChanged);
        transaction.prepare();transaction.commit();
    }
    const auto layout=profile_detail::hash(custom_resources::imageLayoutPath(profile.root));
    auto rearranged=*defaults;
    std::swap(std::ranges::find(rearranged.images,expected[0],&asset_gallery::Image::id)->defaultOrder,
        std::ranges::find(rearranged.images,expected[2],&asset_gallery::Image::id)->defaultOrder);
    refresh(rearranged);
    require(folderOrder()==personalOrder && profile_detail::hash(custom_resources::imageLayoutPath(profile.root))==layout,
        "supplier presentation refresh preserves the personal order and its saved bytes");
}

void verifyClipboardImagePersistence(const gallery::Path& project,const gallery::Path& fixtureParent) {
    using namespace hud;
    TemporaryProfile profile(fixtureParent);
    const auto original=project/L"@AssetResources/sponge-hud/default/images/environment/ground/ground_sand_organic_wide.png";
    ImageCache cache(profile.root/L"images");
    const auto managed=cache.load(original.wstring());
    require(bool(managed),"create a managed clipboard image");
    const auto managedPath=gallery::Path(managed->storagePath);
    const auto filename=profile_detail::utf8(managedPath.filename().wstring());
    const auto pastedImage=SavedImage{managedPath.wstring(),static_cast<double>(managed->width),static_cast<double>(managed->height)};
    auto pastedSource=resource_layers::deferredImageSource(managedPath);
    const auto persistedSource=resource_layers::retainedImageSource(profile.root,profile.root/L"clipboard-layer",
        pastedSource,pastedImage);
    const auto captured=resource_layers::capturedImagePath(profile.root,persistedSource);
    require(persistedSource.at("managedFile")==filename &&
        audioFileHash(captured)==persistedSource.at("sha256").get<std::string>(),
        "saving a pasted image retains provenance for the exact managed image");
    auto otherFilename=filename;
    otherFilename.front()=otherFilename.front()=='0'?'1':'0';
    pastedSource["managedFile"]=otherFilename;
    bool rejectedMismatchedSource=false;
    try {
        (void)resource_layers::retainedImageSource(profile.root,profile.root/L"clipboard-layer",pastedSource,pastedImage);
    } catch (HRESULT code) {
        rejectedMismatchedSource=code==E_INVALIDARG;
    }
    require(rejectedMismatchedSource,"a clipboard image source must agree with the saved image");
}

void verify(const gallery::Path& project,const gallery::Path& fixtureParent) {
    using namespace hud;
    namespace personal=gallery_profile;
    TemporaryProfile profile(fixtureParent);
    const auto original=project/L"@AssetResources/sponge-hud/default/images/environment/ground/ground_sand_organic_wide.png";
    ImageCache cache(profile.root/L"images");
    const auto managed=cache.load(original.wstring());
    require(bool(managed),"create packaged image fixture");
    auto defaults=std::make_shared<asset_gallery::Defaults>();
    defaults->assetId="gallery-test";
    defaults->hash=std::string(64,'a');
    defaults->packageRoot=profile.root/L"installed-package";
    defaults->folders={{"favorites","Favorites","Favorites"},{"ground","Ground","Ground"},
        {"tools","Tools","Tools"},{"custom","Custom images","Custom images"}};
    const auto managedPath=gallery::Path(managed->storagePath);
    const auto filename=profile_detail::utf8(managedPath.filename().wstring());
    const auto packagePath=defaults->packageRoot/L"resources"/managedPath.filename();
    std::filesystem::create_directories(profile_detail::ioPath(packagePath.parent_path()));
    std::filesystem::copy_file(profile_detail::ioPath(managedPath),profile_detail::ioPath(packagePath));
    const std::string defaultKey="gallery-test:images/ground.png";
    const std::string foreignKey="gallery-foreign:images/ground.png";
    const auto packageHash=audioFileHash(packagePath);
    defaults->images={{"images/ground.png","Ground","ground","resources/"+filename,filename,packageHash}};
    const auto registerPackage=[&](const std::string& id,const std::string& name,bool commit=true,bool materializeFirst=false) {
        gallery::Json manifest={{"assetId",id},{"name",name},{"hash",defaults->hash},
            {"resources",gallery::Json::array({{{"kind","image"},{"path","resources/"+filename},
                {"runtimeFile",filename},{"sha256",packageHash},{"names",gallery::Json::array({"ground.png"})}}})},
            {"imageGallery",{{"version",1},
                {"folders",gallery::Json::array({{{"id","favorites"},{"ko","즐겨찾기"},{"en","Favorites"}},
                    {{"id","ground"},{"ko","모래"},{"en","Sand"}},{{"id","custom"},{"ko","개인"},{"en","Personal"}}})},
                {"images",gallery::Json::array({{{"id","images/ground.png"},{"name","Ground"},{"folderId","ground"},
                    {"resource","resources/"+filename},{"resourceName","ground.png"}}})}}}};
        ProfileTransaction transaction(profile.root,"test-gallery-retain");
        if (materializeFirst) {
            // Match installAssetDirectory reading its package before retaining the rows.
            const auto target=asset_resource_paths::retainedImagePath(profile.root,filename,packageHash);
            const auto actual=profileReadPath(target);
            if (!std::filesystem::is_regular_file(profile_detail::ioPath(actual)) || profile_detail::hash(actual)!=packageHash) {
                const auto staged=profileWritePath(target);
                std::filesystem::create_directories(profile_detail::ioPath(staged.parent_path()));
                std::filesystem::copy_file(profile_detail::ioPath(packagePath),profile_detail::ioPath(staged));
            }
        }
        asset_resource_repository::retainInstalled(profile.root,defaults->packageRoot,manifest);
        transaction.prepare();
        if (commit) transaction.commit(); else transaction.rollback();
    };
    registerPackage(defaults->assetId,"Gallery Test");
    registerPackage("gallery-foreign","Gallery Foreign");
    require(std::filesystem::remove(profile_detail::ioPath(packagePath)),"remove installed package file after retention");
    auto empty=gallery::scan(defaults,profile.root,gallery::Json::array(),{});
    const auto registry=personal::directory(profile.root,personal::currentOwner)/L"image-gallery.json";
    require(empty.entries.size()==2 && empty.idForKey(defaultKey)!=empty.idForKey(foreignKey) &&
        !std::filesystem::exists(profile_detail::ioPath(registry)),
        "equal names and bytes from two assets keep independent gallery entries after package deletion");
    const auto projected=empty.projection();
    require(projected.at(1).at("label").at("ko-KR")=="바닥" && projected.at(1).at("entries").size()==2,
        "the common category owns labels and combines providers");
    auto otherDefaults=std::make_shared<asset_gallery::Defaults>(*defaults);
    otherDefaults->assetId="gallery-foreign";
    const auto* backing=empty.entries.data();
    for (auto i=0;i<12;++i) {
        const auto& next=i%2?defaults:otherDefaults;
        require(empty.reusableFor(*next,false,profile.root),"ordinary selection can reuse the profile gallery");
        empty.defaults=next;
        require(empty.entries.data()==backing && empty.idForRuntime(managedPath)==
            empty.idForKey(i%2?defaultKey:foreignKey),"reuse keeps entry storage and recomputes the selected supplier");
    }
    auto upperFilename=managedPath.filename().wstring();
    std::ranges::transform(upperFilename,upperFilename.begin(),[](wchar_t c){return std::towupper(c);});
    require(empty.idForRuntime(managedPath.parent_path()/upperFilename)==empty.idForKey(defaultKey),
        "runtime filename matching stays case-insensitive");
    auto current=personal::read(profile.root,personal::currentOwner);
    current.at("favorites")={defaultKey};
    current.at("folderOrder")={"ground","tools","legacy-decoration"};
    current.at("folderNames")["legacy-decoration"]="Saved decorations";
    {
        ProfileTransaction transaction(profile.root,"test-gallery-layout");
        personal::write(profile.root,personal::currentOwner,current);
        transaction.prepare();transaction.commit();
    }
    require(!empty.reusableFor(*defaults,false,profile.root),"a changed gallery layout invalidates the old catalog");
    const auto oldStamp=std::filesystem::file_time_type::clock::now()-1h;
    std::filesystem::last_write_time(registry,oldStamp);
    const auto storedStamp=std::filesystem::last_write_time(registry);
    (void)gallery::scan(defaults,profile.root,gallery::Json::array(),{});
    require(std::filesystem::last_write_time(registry)==storedStamp,"opening the shared gallery does not rewrite its layout");

    std::mutex mutex;
    std::condition_variable wake;
    unsigned notifications{};
    Preparation worker(profile.root,[&] {std::lock_guard lock(mutex);++notifications;wake.notify_one();});
    const auto awaitResult=[&] {
        std::unique_lock lock(mutex);
        require(wake.wait_for(lock,10s,[&]{return notifications!=0;}),"worker result time limit");
        --notifications;
        auto result=worker.take();
        require(result.has_value(),"worker result");
        return std::move(*result);
    };
    const gallery::Json open{{"action","objectEditor.galleryOpen"},{"requestId","first"}};
    require(worker.submitGallery(open,defaults,{}, {},gallery::Json::array({defaultKey})),"admit catalog request");
    auto result=awaitResult();
    require(SUCCEEDED(result.code) && result.galleryCatalog,"load default and migrated favorite");
    auto catalog=std::move(*result.galleryCatalog);
    const auto initial=catalog.projection();
    const auto groundId=catalog.idForKey(defaultKey);
    const auto* ground=groundId?catalog.find(*groundId):nullptr;
    require(ground && !ground->imported() && !catalog.find("00") && !catalog.find("../0") &&
        initial.at(0).at("entries").size()==1 && initial.at(2).at("entries").empty() &&
        catalog.canMoveTo("tools") && !catalog.canMoveTo("favorites"),"empty folders are valid move destinations and favorites are projected");
    require(initial.at(0).at("entries").at(0).at("thumbnailKey")==ground->sha256,
        "favorites use the content hash for thumbnail reuse");
    require(catalog.canMoveTo("legacy-decoration") && initial.at(3).at("label").at("en-US")=="Saved decorations",
        "existing personal folder names and order survive a retired asset category");
    require(worker.submitGallery({{"action","objectEditor.galleryThumbnail"}},defaults,*ground),"request packaged thumbnail");
    result=awaitResult();
    require(SUCCEEDED(result.code),"generate thumbnail from package without project access");
    checkThumbnail(result.galleryThumbnail.source);
    require(result.galleryThumbnail.sourceWidth==managed->width && result.galleryThumbnail.sourceHeight==managed->height,
        "preview reports the original source dimensions independently of the thumbnail size");
    require(worker.submitGallery({{"action","objectEditor.galleryThumbnail"}},defaults,*ground),"request a thumbnail before history traversal");
    worker.cancelAll(true);
    require(SUCCEEDED(awaitResult().code),"history keeps thumbnails from the attached catalog available");
    auto stale=*ground;++stale.bytes;
    require(worker.submitGallery({{"action","objectEditor.galleryThumbnail"}},defaults,stale),"admit stale source request");
    require(FAILED(awaitResult().code),"reject stale source before decoding");
    const auto& foreign=*catalog.find(catalog.idForKey(foreignKey).value());
    const gallery::Json choose={{"action","objectEditor.galleryApply"},{"galleryId","foreign-apply"},
        {"clientId","fixture"},{"instanceId","@object-editor"},{"controlId","image.path"},{"value",profile_detail::utf8(foreign.path.wstring())}};
    require(worker.submit(choose,true,{},Preparation::ProjectImageSource{foreign.assetId,foreign.path,foreign,defaults}),
        "admit foreign retained image application");
    result=awaitResult();
    require(SUCCEEDED(result.code) && result.command.at("sourceImage").at("galleryKey")==foreignKey &&
        result.command.at("sourceImage").at("galleryAssetId")=="gallery-foreign" &&
        profile_detail::same(profile_detail::path(result.command.at("value").get<std::string>()),foreign.path),
        "applying a foreign image keeps its supplier identity and retained path");

    auto slotDefaults=std::make_shared<asset_gallery::Defaults>();
    slotDefaults->assetId="gallery-slot";
    slotDefaults->hash=std::string(64,'b');
    slotDefaults->packageRoot=profile.root/L"slot-package";
    slotDefaults->folders={{"ui","물방울","Droplets",true,true}};
    const auto slotSource=project/L"@AssetResources/sponge-hud/default/images/bubbles";
    const auto slotImage=[&](const std::wstring& file) {
        const auto image=cache.load((slotSource/file).wstring());
        const gallery::Path stored=image->storagePath;
        const auto runtimeName=profile_detail::utf8(stored.filename().wstring());
        const auto path=slotDefaults->packageRoot/L"resources"/stored.filename();
        std::filesystem::create_directories(profile_detail::ioPath(path.parent_path()));
        std::filesystem::copy_file(profile_detail::ioPath(stored),profile_detail::ioPath(path));
        return asset_gallery::Image{profile_detail::utf8(file),"Bubble","ui","resources/"+runtimeName,
            runtimeName,audioFileHash(path),ImageNineSlice{true,2,2,2,2}};
    };
    auto body=slotImage(L"bubble_round_clear_blue.png");
    auto highlight=slotImage(L"bubble_round_rainbow_blue.png");
    body.highlightId=highlight.id;
    highlight.highlightOnly=true;
    slotDefaults->images={body,highlight};
    const auto slots=gallery::scan(slotDefaults,profile.root,{}, {},true);
    require(slots.entries.size()==1 && slots.entries.front().source==gallery::Source::ExactPackage &&
        slots.entries.front().runtimeFile==body.runtimeFile && slots.entries.front().nineSlice==body.nineSlice &&
        slots.defaults->byId(body.highlightId)->runtimeFile==highlight.runtimeFile && !slots.find("1"),
        "slot selection uses the exact package body and keeps the paired highlight playback-only");
    auto anotherSlot=*slotDefaults;
    require(slots.reusableFor(anotherSlot,true,profile.root) && !slots.reusableFor(anotherSlot,false,profile.root),
        "slot reuse needs the same gallery scope and exact package");
    anotherSlot.hash.front()='c';
    require(!slots.reusableFor(anotherSlot,true,profile.root),"a different slot package hash cannot reuse entries");
    anotherSlot=*slotDefaults; anotherSlot.packageRoot/=L"another";
    require(!slots.reusableFor(anotherSlot,true,profile.root),"a different slot package path cannot reuse entries");
    const auto& slot=slots.entries.front();
    auto chooseSlot=choose;
    chooseSlot["value"]=profile_detail::utf8(slot.path.wstring());
    require(worker.submit(chooseSlot,true,{},Preparation::ProjectImageSource{slot.assetId,slot.path,slot,slotDefaults,true}),
        "admit exact slot body");
    result=awaitResult();
    const auto exactSlot=asset_resource_paths::retainedImagePath(profile.root,body.runtimeFile,body.sha256);
    require(SUCCEEDED(result.code) &&
        profile_detail::same(profile_detail::path(result.command.at("value").get<std::string>()),exactSlot) &&
        audioFileHash(exactSlot)==body.sha256 && result.projectImageSource->imageDefault(),
        "applying a slot body uses its exact package member and slice");

    const auto input=profile.root/L"가격 이미지.png";
    std::filesystem::copy_file(original,input);
    const gallery::Json pick={{"action","objectEditor.pickFile"},{"galleryId","custom-import"},{"clientId","fixture"},
        {"instanceId","@object-editor"},{"controlId","image.path"},{"value",profile_detail::utf8(input.wstring())}};
    const auto import=[&] {
        require(worker.submit(pick,true,{},Preparation::ProjectImageSource{personal::currentOwner,input,{}}),"prepare file chooser import");
        auto response=awaitResult();
        require(SUCCEEDED(response.code) && response.command.contains("sourceImage"),"register successful file import");
        return response.command.at("sourceImage");
    };
    const auto privateSource=import();
    require(!catalog.reusableFor(*defaults,false,profile.root),"new imported images invalidate the cached profile catalog");
    const auto customKey=privateSource.at("galleryKey").get<std::string>();
    const auto hash=privateSource.at("sha256").get<std::string>();
    const auto saved=personal::directory(profile.root,personal::currentOwner)/L"images"/profile_detail::path(hash+".whasset");
    require(std::filesystem::is_regular_file(profile_detail::ioPath(saved)) && std::filesystem::remove(input),"archive remains after original removal");
    auto local=gallery::scan(defaults,profile.root,{},{});
    const auto customId=local.idForKey(customKey);
    require(customId && local.find(*customId)->imported() && local.projection().back().at("entries").size()==1,
        "custom tile has independent identity despite identical bytes");
    const auto refreshed=local.projection();
    require(refreshed.at(0).at("entries").at(0).at("thumbnailKey")==initial.at(0).at("entries").at(0).at("thumbnailKey") &&
        refreshed.back().at("entries").at(0).at("thumbnailKey")==hash,
        "after importing, the existing image keeps its thumbnail key and the new image uses its own content hash");

    ProbeState scene;
    scene.sceneId=profile_detail::token();scene.libraryMetadata="{\"instances\":[],\"version\":2}";
    SavedObject before;before.id=1;before.basic.image.emplace();before.basic.image->path=packagePath.wstring();
    before.transform.width=100;before.transform.height=50;
    auto applied=before; applied.basic.image->path=managedPath.wstring();
    setObjectSizeFields(applied.transform,applied.basic,125,40,true,false);
    applied.transform.x=12.5;
    auto info=gallery_scene::metadata(scene);
    gallery_scene::record(info,{applied},{1},privateSource,[&](ObjectId){return &before;});
    scene.libraryMetadata=info.dump();scene.objects.push_back(applied);
    scene.objects.front().transform.x+=40;
    const auto authoring=gallery_scene::authoring(scene);
    require(!gallery_scene::hasLayer(authoring) && authoring.objects.front().basic.image->path==before.basic.image->path &&
        authoring.objects.front().transform.width==100 && authoring.objects.front().transform.height==50 &&
        authoring.objects.front().transform.x==40,"save uses authored resources and removes only gallery resize displacement");
    auto rebased=authoring;
    gallery_scene::restoreAfterAuthoringSave(rebased,scene,authoring);
    require(gallery_scene::hasLayer(rebased) && rebased.objects.front().basic.image->path==managedPath.wstring() &&
        rebased.objects.front().transform.width==125,"authoring save preserves the effective personal scene");
    auto adjusted=scene;
    auto adjustmentMetadata=gallery_scene::metadata(adjusted);
    const std::string unusedDigest(64,'b');
    const std::wstring retainedDigest(hash.begin(),hash.end()),unusedKey(unusedDigest.begin(),unusedDigest.end());
    const std::string unusedEntry="gallery-test:images/unused.png";
    const ImageVisualTransform usedVisual{4,-2,0},unusedVisual{1,3,0.5};
    gallery_scene::recordVisualKey(adjustmentMetadata,customKey,hash,true);
    gallery_scene::recordVisualKey(adjustmentMetadata,unusedEntry,unusedDigest,true);
    adjusted.libraryMetadata=adjustmentMetadata.dump();
    adjusted.imageVisuals={{retainedDigest,usedVisual},{unusedKey,unusedVisual}};
    const auto authoredAdjustments=gallery_scene::authoring(adjusted);
    require(!gallery_scene::hasLayer(authoredAdjustments) &&
        authoredAdjustments.objects.front().transform.width==100 &&
        authoredAdjustments.imageVisuals==ImageVisualMap{{retainedDigest,usedVisual}},
        "authoring keeps the referenced adjustment and omits gallery-only keys");
    auto effectiveAdjustments=authoredAdjustments;
    gallery_scene::restoreAfterAuthoringSave(effectiveAdjustments,adjusted,authoredAdjustments);
    require(effectiveAdjustments.imageVisuals==adjusted.imageVisuals &&
        gallery_scene::metadata(effectiveAdjustments).at(gallery_scene::metadataKey).at("visualKeys").contains(unusedEntry),
        "working scene restores unused image settings after authoring");
    require(gallery_scene::deleteImage(effectiveAdjustments,defaults->assetId,unusedEntry) &&
        effectiveAdjustments.imageVisuals==ImageVisualMap{{retainedDigest,usedVisual}},
        "deleting an unused gallery image removes only its adjustment");
    auto copy=scene.objects.front();
    copy.id=2;
    gallery_scene::assignObjectLayer(info,copy,gallery_scene::copyObjectLayer(info,scene.objects.front()));
    scene.objects.push_back(copy);scene.libraryMetadata=info.dump();
    require(gallery_scene::authoring(scene).objects.back().basic.image->path==before.basic.image->path,
        "copying a private image retains the authored underlay");
    auto withoutCopy=scene;
    withoutCopy.objects.pop_back();
    reconcileSceneOwnership(withoutCopy,{2});
    require(!gallery_scene::selection(gallery_scene::metadata(withoutCopy),2),"removing a copy releases its gallery binding");

    const auto mutate=[&](std::string_view action,const gallery::Json& fields,bool commit,ProbeState& candidate) {
        ProfileTransaction transaction(profile.root,"test-gallery-mutation");
        gallery::Json command={{"action",std::string(action)},{"assetId",personal::currentOwner},{"key",customKey}};
        command.update(fields);
        bool sceneChanged=false;
        auto output=personal::mutate(profile.root,command,candidate,sceneChanged);
        if (commit) {transaction.prepare();transaction.commit();}
        return output;
    };
    local.applyPersonal(mutate("objectEditor.galleryFavorite",{{"favorite",true}},true,scene));
    local.applyPersonal(mutate("objectEditor.galleryMove",{{"folderId","tools"},{"defaultFolder","custom"}},true,scene));
    const auto moved=local.projection();
    require(moved.at(0).at("entries").size()==2 && moved.at(2).at("entries").at(0).at("id")==*customId &&
        moved.back().at("entries").empty(),"move changes folder membership, not favorite or entry identity");
    auto canceled=scene;
    (void)mutate("objectEditor.galleryDelete",gallery::Json::object(),false,canceled);
    require(std::filesystem::is_regular_file(profile_detail::ioPath(saved)) && gallery::scan(defaults,profile.root,{},{}).idForKey(customKey).has_value(),
        "abandoned transaction preserves the image and library");
    auto deleted=scene;
    local.applyPersonal(mutate("objectEditor.galleryDelete",gallery::Json::object(),true,deleted),customKey);
    require(!std::filesystem::exists(profile_detail::ioPath(saved)) && !local.find(*customId) && local.projection().at(0).at("entries").size()==1 &&
        deleted.objects.front().basic.image->path.empty() && deleted.objects.front().transform.width==125 &&
        deleted.objects.front().transform.height==40 && deleted.objects.back().basic.image->path.empty() &&
        gallery_scene::missingObjects(deleted.libraryMetadata)==std::set<ObjectId>{1,2},
        "delete retires the archive and favorite and keeps the missing object's geometry");
    require(gallery_scene::authoring(deleted).objects.front().basic.image->path==before.basic.image->path,
        "deletion metadata does not leak into authoring");
    std::filesystem::copy_file(original,input);
    require(import().at("galleryKey")==customKey && gallery_scene::missingObjects(deleted.libraryMetadata)==std::set<ObjectId>{1,2},
        "reimport of the same content preserves identity without reviving deleted bindings");

    const auto firstImport=profile.root/L"가져올 그림 🧪 1.png";
    const auto secondImport=profile.root/L"가져올 그림 2.png";
    const auto invalidImport=profile.root/L"열 수 없는 그림.png";
    const auto unsupportedImport=profile.root/L"이미지 아님.txt";
    std::filesystem::copy_file(slotSource/L"bubble_round_clear_blue.png",firstImport);
    std::filesystem::copy_file(slotSource/L"bubble_round_rainbow_blue.png",secondImport);
    { std::ofstream invalid(invalidImport,std::ios::binary); invalid << "invalid image data"; }
    std::filesystem::copy_file(invalidImport,unsupportedImport);
    const auto originalCatalogState=personal::read(profile.root,personal::currentOwner);
    auto batchPick=pick;batchPick.erase("value");
    require(worker.submitGalleryFiles(batchPick,{firstImport,invalidImport,unsupportedImport,firstImport}),
        "admit mixed Unicode, unreadable, unsupported and duplicate files");
    auto batchResult=awaitResult();
    const auto& mixed=batchResult.galleryImportResults;
    require(batchResult.galleryFileImport && SUCCEEDED(batchResult.code) && mixed.size()==4 &&
        mixed.at(0).at("status")=="added" && mixed.at(1).at("reason")=="unreadable" &&
        mixed.at(2).at("reason")=="unsupported-format" && mixed.at(3).at("status")=="duplicate" &&
        personal::read(profile.root,personal::currentOwner).at("images").size()==originalCatalogState.at("images").size()+1,
        "the valid image is published once and each excluded file has a reason");
    const auto originalsRoot=profile.root/L"asset-resources"/L".imports"/L"images";
    const auto invalidDigest=profile_detail::hash(invalidImport);
    require(!std::filesystem::exists(profile_detail::ioPath(originalsRoot/profile_detail::path(invalidDigest+".png"))),
        "a rejected image does not leave a retained original");
    require(worker.submitGalleryFiles(batchPick,{firstImport,secondImport,firstImport}),"admit selected Unicode file names");
    batchResult=awaitResult();
    require(batchResult.galleryFileImport && SUCCEEDED(batchResult.code) && !batchResult.command.contains("value") &&
        !batchResult.command.contains("sourceImage") && batchResult.images.empty(),"batch registers files without applying one to the editor target");
    const auto& picked=batchResult.galleryImportResults;
    require(picked.size()==3 && picked.at(0).at("status")=="duplicate" && picked.at(1).at("status")=="added" &&
        picked.at(2).at("status")=="duplicate","the picker reports pre-existing and repeated files in order");
    auto importedState=personal::read(profile.root,personal::currentOwner);
    const auto firstDigest=profile_detail::hash(firstImport);
    const auto secondDigest=profile_detail::hash(secondImport);
    const auto importedKey=[&](const std::string& digest) {
        return personal::qualify(personal::currentOwner,importedState.at("images").at(digest).at("id").get<std::string>());
    };
    const auto firstKey=importedKey(firstDigest),secondKey=importedKey(secondDigest);
    require(importedState.at("images").size()==originalCatalogState.at("images").size()+2 && firstKey!=secondKey &&
        importedState.at("images").at(firstDigest).at("name")==profile_detail::utf8(firstImport.filename().wstring()) &&
        importedState.at("images").at(secondDigest).at("name")==profile_detail::utf8(secondImport.filename().wstring()),
        "batch retains both original names and registers duplicate content once");
    const auto retainedFirst=originalsRoot/profile_detail::path(firstDigest+".png");
    const auto retainedSecond=originalsRoot/profile_detail::path(secondDigest+".png");
    require(profile_detail::hash(retainedFirst)==firstDigest && profile_detail::hash(retainedSecond)==secondDigest,
        "successful imports keep their original bytes");

    {
        const auto importedManaged=profile.root/L"images"/profile_detail::path(firstDigest+".whasset");
        const auto managedDigest=profile_detail::hash(importedManaged);
        ImageCache importedCache(profile.root/L"images");
        require(std::filesystem::remove(profile_detail::ioPath(retainedFirst)),"remove the fixture's retained original");
        const auto coldImage=importedCache.load(firstImport.wstring());
        require(coldImage->storagePath==importedManaged.wstring() && profile_detail::hash(retainedFirst)==firstDigest,
            "a valid cached container restores the original from the supplied file");
        require(std::filesystem::remove(profile_detail::ioPath(retainedFirst)),"remove the restored fixture original");
        const auto identicalImport=profile.root/L"같은 그림 🧪.png";
        std::filesystem::copy_file(firstImport,identicalImport);
        require(importedCache.load(importedManaged.wstring())==coldImage &&
            !std::filesystem::exists(profile_detail::ioPath(retainedFirst)),"a managed input needs no external original");
        require(importedCache.load(identicalImport.wstring())==coldImage && profile_detail::hash(retainedFirst)==firstDigest &&
            profile_detail::hash(importedManaged)==managedDigest,"a warm hit shares the decoded image and retains the supplied original");
    }
    auto pendingLayout=personal::layout(originalCatalogState);
    pendingLayout.at("folders")[firstKey]="tools";
    personal::mergeLayout(importedState,pendingLayout);
    require(importedState.at("folders").at(firstKey)=="tools" &&
        importedState.at("imageOrder").at("custom")==gallery::Json::array({customKey,secondKey}),
        "an earlier layout save retains new import order and an approved destination");

    {
        ProfileTransaction transaction(profile.root,"test-gallery-batch-move");
        auto unchanged=scene;
        bool sceneChanged=false;
        const gallery::Json move={{"action","objectEditor.galleryMove"},{"assetId",personal::currentOwner},{"folderId","tools"},
            {"placements",gallery::Json::array({{{"key",firstKey},{"defaultFolder","custom"}},
                {{"key",defaultKey},{"defaultFolder","ground"}}})},{"order",gallery::Json::array({firstKey,defaultKey})}};
        const auto movedState=personal::mutate(profile.root,move,unchanged,sceneChanged);
        require(!sceneChanged && movedState.at("folders").at(firstKey)=="tools" && movedState.at("folders").at(defaultKey)=="tools" &&
            movedState.at("imageOrder").at("tools")==move.at("order"),"move stores the complete shared layout without changing the scene");
        transaction.prepare();transaction.commit();
    }
    auto batchDeleted=scene;
    const auto deleteBatch=[&](const personal::Json& keys) {
        ProfileTransaction transaction(profile.root,"test-gallery-batch-delete");
        bool sceneChanged=false;
        const auto output=personal::mutate(profile.root,{{"action","objectEditor.galleryDelete"},
            {"assetId",personal::currentOwner},{"keys",keys}},batchDeleted,sceneChanged);
        require(sceneChanged,"deletion updates the personal scene overlay");
        transaction.prepare();transaction.commit();
        return output;
    };
    try {
        (void)deleteBatch(gallery::Json::array({firstKey,defaultKey}));
        require(false,"an asset image may not be deleted");
    } catch (HRESULT code) {require(code==E_ACCESSDENIED,"mixed delete rejects with protected asset image");}
    require(personal::read(profile.root,personal::currentOwner).at("images").contains(firstDigest),
        "a rejected mixed delete retains every personal selected image");
    const gallery_scene::ImageKeys removed{customKey,firstKey};
    require(gallery_scene::imageUsers(scene,personal::currentOwner,removed)==gallery_scene::ImageUsers{{customKey,{1,2}}},
        "batch confirmation counts the active bindings of only the selected personal keys");
    auto batchCatalog=gallery::scan(defaults,profile.root,{},{});
    auto partiallyDeleted=deleteBatch(gallery::Json::array({customKey,firstKey}));
    batchCatalog.applyPersonal(std::move(partiallyDeleted),removed);
    require(!batchCatalog.idForKey(customKey) && !batchCatalog.idForKey(firstKey) && batchCatalog.idForKey(secondKey) &&
        batchCatalog.idForKey(defaultKey) && gallery_scene::missingObjects(batchDeleted.libraryMetadata)==std::set<ObjectId>{1,2} &&
        std::filesystem::is_regular_file(firstImport) && std::filesystem::is_regular_file(secondImport),
        "batch delete retires only selected personal archives and leaves originals and unselected entries");

    const auto beforeProvider=gallery::scan(defaults,profile.root,{},{});
    std::filesystem::copy_file(profile_detail::ioPath(managedPath),profile_detail::ioPath(packagePath));
    registerPackage("gallery-added","Gallery Added");
    require(!beforeProvider.reusableFor(*defaults,false,profile.root) &&
        gallery::scan(defaults,profile.root,{},{}).idForKey("gallery-added:images/ground.png"),
        "a new asset image provider invalidates the old catalog and appears on refresh");
    const auto registered=gallery::scan(defaults,profile.root,{},{});
    const auto registeredEntry=registered.idForKey(defaultKey);
    require(registeredEntry.has_value(),"repair fixture starts with a registered gallery image");
    const auto retained=registered.find(*registeredEntry)->path;
    const auto index=asset_resource_repository::indexPath(profile.root);
    const auto indexHash=profile_detail::hash(index);

    require(std::filesystem::remove(profile_detail::ioPath(retained)),"remove one test-owned retained payload");
    auto missing=gallery::scan(defaults,profile.root,{},{});
    require(!missing.idForKey(defaultKey),"a catalog scanned while the payload is missing omits that image");
    registerPackage(defaults->assetId,"Gallery Test",false);
    require(!std::filesystem::exists(profile_detail::ioPath(retained)) &&
        missing.reusableFor(*defaults,false,profile.root),"aborting a repair preserves the prior catalog source and payload absence");
    registerPackage(defaults->assetId,"Gallery Test");
    require(profile_detail::hash(retained)==packageHash && profile_detail::hash(index)==indexHash,
        "same registration restores the exact bytes without changing index content");
    require(!missing.reusableFor(*defaults,false,profile.root),"same-pin repair invalidates a catalog scanned while the payload was missing");
    auto repaired=gallery::scan(defaults,profile.root,{},{});
    require(repaired.idForKey(defaultKey).has_value(),"the rescan exposes the repaired image");
    registerPackage(defaults->assetId,"Gallery Test");
    require(repaired.reusableFor(*defaults,false,profile.root),"an identical, healthy registration retains the catalog backing");

    require(std::filesystem::remove(profile_detail::ioPath(retained)),"remove the retained file before package materialization");
    auto missingAtMaterialization=gallery::scan(defaults,profile.root,{},{});
    require(!missingAtMaterialization.idForKey(defaultKey),"the open catalog omits the missing image before package materialization");
    registerPackage(defaults->assetId,"Gallery Test",false,true);
    require(!std::filesystem::exists(profile_detail::ioPath(retained)) &&
        missingAtMaterialization.reusableFor(*defaults,false,profile.root),"aborted package materialization preserves the existing catalog identity");
    registerPackage(defaults->assetId,"Gallery Test",true,true);
    require(profile_detail::hash(retained)==packageHash && profile_detail::hash(index)==indexHash,
        "the package reader restores the verified payload with identical index content");
    require(!missingAtMaterialization.reusableFor(*defaults,false,profile.root),
        "already staged package materialization invalidates the stale catalog on commit");

    const auto wrong=std::string("damaged fixture image payload");
    profile_detail::write(retained,wrong);
    auto damaged=gallery::scan(defaults,profile.root,{},{});
    const auto damagedEntry=damaged.idForKey(defaultKey);
    require(damagedEntry && damaged.find(*damagedEntry)->bytes==wrong.size(),"record stale file metadata before a same-pin repair");
    registerPackage(defaults->assetId,"Gallery Test",true,true);
    require(!damaged.reusableFor(*defaults,false,profile.root) && profile_detail::hash(index)==indexHash,
        "repair also invalidates cached entries with stale file metadata");
    const auto restored=gallery::scan(defaults,profile.root,{},{});
    const auto restoredEntry=restored.idForKey(defaultKey);
    require(restoredEntry.has_value(),"the verified image remains visible after a repair");
    gallery::verifySource(*restored.find(*restoredEntry));

    auto declared=*defaults;
    declared.images.front().folderId="tools";
    const auto refresh=[&](bool commit=true) {
        ProfileTransaction transaction(profile.root,"test-gallery-declared-category");
        asset_resource_repository::refreshGalleryVisibility(profile.root,declared);
        transaction.prepare();
        if (commit) transaction.commit(); else transaction.rollback();
    };
    const auto readRetained=[&] {
        const auto entry=asset_resource_repository::read(profile.root).lookup(defaults->assetId,"image","ground.png");
        require(entry.has_value(),"the historical payload remains registered through refresh");
        return *entry;
    };
    const auto oldRow=readRetained();
    const auto layoutPath=custom_resources::imageLayoutPath(profile.root);
    const auto originalLayout=profile_detail::hash(layoutPath);
    refresh(false);
    require(readRetained().categoryId=="ground" && restored.reusableFor(*defaults,false,profile.root),
        "failed category refresh leaves registry and open catalog unchanged");
    refresh();
    const auto movedRow=readRetained();
    require(movedRow.galleryVisible && movedRow.categoryId=="tools",
        "verified refresh moves the same stable image to the newly declared category");
    require(movedRow.galleryImageId==oldRow.galleryImageId && movedRow.sha256==oldRow.sha256 &&
        movedRow.path==oldRow.path && profile_detail::hash(retained)==packageHash &&
        profile_detail::hash(layoutPath)==originalLayout,
        "category refresh preserves first verification, stable identity and personal layout");
    const auto galleryMoved=gallery::scan(defaults,profile.root,{},{});
    require(!restored.reusableFor(*defaults,false,profile.root) &&
        galleryMoved.find(*galleryMoved.idForKey(defaultKey))->defaultFolder=="tools" &&
        galleryMoved.find(*galleryMoved.idForKey(foreignKey))->defaultFolder=="ground",
        "next catalog follows the declaration and leaves another asset's category alone");
    refresh();
    require(galleryMoved.reusableFor(*defaults,false,profile.root),"an unchanged category refresh keeps the open catalog");
    std::erase_if(declared.folders,[](const auto& folder){return folder.id=="tools";});
    declared.images.front().folderId="ground";
    refresh();
    require(readRetained().categoryId=="ground","a matching stable image moves even after its previous category is absent");
    auto& folder=*std::ranges::find(declared.folders,std::string("ground"),&asset_gallery::Folder::id);
    folder.slotOnly=true;
    folder.includeInDefault=false;
    refresh();
    require(!readRetained().galleryVisible && readRetained().categoryId=="ground",
        "a matching image follows its new category visibility without retiring its source");

    const auto dropSource=project/L"@AssetResources/sponge-hud/default/images/ui/particle_bubble_round_clear_blue.png";
    std::ifstream dropStream(profile_detail::ioPath(dropSource),std::ios::binary);
    const std::vector<BYTE> dropBytes{std::istreambuf_iterator<char>(dropStream),std::istreambuf_iterator<char>()};
    require(!dropBytes.empty() && dropBytes.size()<StagedWebViewFile::maxChunkBytes,"read the staged drop fixture");
    constexpr DWORD base64Flags=CRYPT_STRING_BASE64|CRYPT_STRING_NOCRLF;
    const auto byteCount=static_cast<DWORD>(dropBytes.size());
    DWORD encodedSize{};
    require(CryptBinaryToStringA(dropBytes.data(),byteCount,base64Flags,nullptr,&encodedSize)!=FALSE,"size the staged drop chunk");
    std::string encoded(encodedSize,'\0');
    require(CryptBinaryToStringA(dropBytes.data(),byteCount,base64Flags,encoded.data(),&encodedSize)!=FALSE,"encode the staged drop chunk");
    encoded.resize(std::char_traits<char>::length(encoded.c_str()));
    const auto dropName=profile_detail::utf8(L"한글 드롭 🧪.png");
    const auto upload=[&](const char* phase,const gallery::Json& fields) {
        gallery::Json command={{"action","objectEditor.galleryUpload"},{"phase",phase},{"galleryId","native-drop"},
            {"batchId","drop-one"},{"clientId","fixture"},{"requestId",phase}};
        command.update(fields);
        return worker.receiveGalleryUpload(std::move(command));
    };
    require(!upload("begin",{{"count",1}}) &&
        !upload("fileBegin",{{"fileIndex",0},{"name",dropName},{"size",dropBytes.size()}}) &&
        !upload("chunk",{{"fileIndex",0},{"offset",0},{"data",encoded}}) &&
        !upload("fileFinish",{{"fileIndex",0}}) && upload("commit",gallery::Json::object()),
        "one file crosses the staged drop bridge and queues the same batch worker");
    const auto drop=awaitResult();
    require(SUCCEEDED(drop.code) && drop.galleryFileImport && drop.galleryImportResults.size()==1 &&
        drop.galleryImportResults.at(0).at("status")=="added" &&
        drop.galleryImportResults.at(0).at("name").get_ref<const std::string&>()==dropName &&
        drop.images.empty() && !drop.command.contains("value"),"a single dropped file is registered without selecting it");

    std::stop_source stop;stop.request_stop();
    try {
        (void)gallery::scan(defaults,profile.root,{},stop.get_token());
        require(false,"stop requested before scan");
    } catch (HRESULT hr) {require(hr==HRESULT_FROM_WIN32(ERROR_CANCELLED),"catalog scan honors cancellation");}
}

}

int wmain(int argc,wchar_t** argv) {
    try {
        require(argc==2 || argc==3,"repository and optional fixture parent or --clipboard-image arguments");
        require(SUCCEEDED(CoInitializeEx(nullptr,COINIT_MULTITHREADED)),"initialize WIC fixtures");
        struct Com { ~Com(){CoUninitialize();} } com;
        const auto project=hud::profile_detail::normalized(argv[1]);
        const bool clipboardOnly=argc==3 && std::wstring_view(argv[2])==L"--clipboard-image";
        const auto fixtureParent=argc==3 && !clipboardOnly?hud::profile_detail::normalized(argv[2]):std::filesystem::temp_directory_path();
        verifyClipboardImagePersistence(project,fixtureParent);
        if (clipboardOnly) return 0;
        verifyResizeGeometry();
        verifySlotImageFit();
        verifySpongeGalleryPresentation(project,fixtureParent);
        verify(project,fixtureParent);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    } catch (HRESULT hr) {
        std::cerr << "HRESULT 0x" << std::hex << hr << '\n';
        return 1;
    }
}
