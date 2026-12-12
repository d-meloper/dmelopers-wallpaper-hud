#include "content/public_catalog_service.hpp"
#include "native/audio_assets.hpp"
#include "native/domains/assets/library_service.hpp"
#include "native/domains/assets/object_library_item.hpp"
#include "native/domains/persistence/state_core.hpp"
#include "native/domains/persistence/state_identity.hpp"
#include "native/domains/persistence/state_resources.hpp"
#include "native/domains/scene/detail_scene_state.hpp"
#include "native/json_wire_unsigned.hpp"
#include "native/package_zip.hpp"
#include "native/profile_transaction.hpp"
#include "native/resource_data_codec.hpp"
#include "native/runtime_lock.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <set>
#include <stdexcept>

namespace {
using namespace hud;
using Json=nlohmann::json;
using Path=std::filesystem::path;
using Staged=std::shared_ptr<const content::StagedPublicPackage>;
using namespace std::chrono_literals;

void require(bool result, const std::string& message) {
    if (!result) throw std::runtime_error(message);
}

std::string readFixture(const Path& path) {
    require(std::filesystem::file_size(profile_detail::ioPath(path))<=8*1024*1024,"Unexpected fixture size.");
    std::ifstream input(profile_detail::ioPath(path),std::ios::binary);
    require(bool(input),"Cannot read the signed public-library fixture.");
    return {std::istreambuf_iterator<char>(input),std::istreambuf_iterator<char>()};
}

Path fixtureFile(const Path& root, const std::string& name) {
    const auto relative=profile_detail::path(name);
    require(relative==relative.filename() && !relative.is_absolute(),"Fixture filename must be a single relative component.");
    const auto path=profile_detail::normalized(root/relative);
    profile_detail::ordinaryPath(root,path);
    return path;
}

LibraryWorkResult nextResult(LibraryService& service) {
    const auto deadline=std::chrono::steady_clock::now()+60s;
    for (;;) {
        if (auto result=service.take()) return std::move(*result);
        require(std::chrono::steady_clock::now()<deadline,"Native library operation timed out.");
        service.waitForResult(100ms);
    }
}

struct Profile {
    Path root,sceneFile;
    RuntimeLock lock;
    LibraryService service;
    ProbeState state;
    Json model;

    explicit Profile(const Path& path) : root(path),sceneFile(path/L"probe-state.bin"),lock(root),service(nullptr,0,root,sceneFile,false) {
        auto result=nextResult(service);
        require(result.terminal && SUCCEEDED(result.result.code) && result.model.value("writable",false),"Profile initialization failed.");
        model=std::move(result.model);
        require(service.consume(result.requestId,result.internal),"Profile initialization receipt was not released.");
        const auto saved=loadProbeState(sceneFile);
        require(SUCCEEDED(saved.code),"Cannot reload the exact profile scene.");
        if (saved.found) state=saved.state;
        else state.sceneId="public-install-"+profile_detail::token();
    }

    LibraryWorkResult invoke(Json command, Staged staging={}) {
        const auto request="public-install-"+profile_detail::token();
        command["requestId"]=request;
        const auto action=command.at("action").get<std::string>();
        require(service.submit(std::move(command),state,{},{},{},{},{},std::move(staging)),"Native request was not admitted: "+action);
        for (;;) {
            auto result=nextResult(service);
            require(result.requestId==request,"Another request owns the native response.");
            if (!result.terminal) {
                require(result.phase=="prepared" && result.result.scene.has_value() &&
                    SUCCEEDED(validateSceneContent(*result.result.scene)) && service.ack(request,S_OK),"Invalid prepared scene candidate.");
                continue;
            }
            require(service.consume(result.requestId,result.internal),"Terminal native result was not consumed.");
            if (result.model.is_object()) model=result.model;
            if (SUCCEEDED(result.result.code) && result.result.scene) {
                require(result.durable,"A scene operation returned before durable save.");
                const auto saved=loadProbeState(sceneFile);
                require(SUCCEEDED(saved.code) && saved.found,"The durable scene is missing.");
                state=saved.state;
            }
            return result;
        }
    }
};

void succeeded(const LibraryWorkResult& result, bool durable) {
    if (FAILED(result.result.code) && !result.result.diagnostics.empty()) std::cerr<<result.result.diagnostics.dump()<<'\n';
    require(SUCCEEDED(result.result.code) && result.durable==durable,
        result.command.at("action").get<std::string>()+" failed or had the wrong durability: "+result.result.errorCode+
        " (HRESULT "+std::to_string(static_cast<std::uint32_t>(result.result.code))+")");
}

std::string install(Profile& profile,const Staged& package) {
    const auto& id=package->identity();
    const auto generation=profile.state.generation;
    const auto result=profile.invoke({{"action",package->kind()==content::ArtifactKind::Asset?"asset.installPublished":"preset.installPublished"},
        {"publisherId",id.publisherId},{"packageId",id.packageId},{"packageVersion",id.packageVersion},
        {"packageRevision",package->pin().revision}},package);
    succeeded(result,true);
    require(!result.result.scene && profile.state.generation==generation,"Published installation altered the working scene.");
    return result.result.diagnostics.at(0).at("state").get<std::string>();
}

void place(Profile& profile,const content::PublicPackagePin& pin) {
    succeeded(profile.invoke({{"action","asset.add"},{"id",pin.id},{"revision",pin.revision},{"expectedHash",pin.hash},
        {"layoutId","default"}}),true);
}

void requireActivePin(const Profile& profile,const content::PublicPackagePin& pin) {
    const auto instances=Json::parse(profile.state.libraryMetadata).at("instances");
    require(instances.size()==1 && instances.front().at("assetId")==pin.id &&
        instances.front().at("devRevision")==pin.devRevision && instances.front().at("hash")==pin.hash,
        "The active scene did not keep the exact package pin.");
}

void applyPublishedPreset(Profile& profile,const Staged& preset) {
    Json request{{"action","preset.planApply"},{"id",preset->pin().id},{"devRevision",preset->pin().devRevision},
        {"hash",preset->pin().hash},{"requirePublishedPreset",true}};
    const auto plan=profile.invoke(request);
    succeeded(plan,false);
    request["action"]="preset.apply";
    request["planToken"]=plan.result.diagnostics.at(0).at("planToken");
    succeeded(profile.invoke(std::move(request)),true);
}

std::map<std::string,std::string> libraryEntries(const Profile& profile) {
    std::map<std::string,std::string> entries;
    for (const auto& row:profile.model.at("objectLibrary").at("rows")) {
        require(entries.emplace(row.at("name").get<std::string>(),row.at("id").get<std::string>()).second,
            "The applied preset has duplicate object library names.");
    }
    return entries;
}

std::multiset<std::string> fragmentEffects(const ProbeState& source) {
    std::multiset<std::string> effects;
    for (const auto& object:source.objects) {
        if (object.componentEnabled(ComponentType::Image) && object.basic.image && object.basic.image->shadow.enabled)
            effects.insert(Json{{"shadow",resource_data::shadow(object.basic.image->shadow)}}.dump());
        if (object.componentEnabled(ComponentType::Outline) && object.basic.outline && object.basic.outline->enabled) {
            const auto& options=object.basic.outline->options;
            effects.insert(Json{{"outline",{{"color",options.value.color},
                {"width",options.value.width},{"explicit",options.explicitOptions}}}}.dump());
        }
    }
    return effects;
}

std::set<ObjectId> passiveDisplayReceivers(const ProbeState& state) {
    std::set<ObjectId> receivers;
    for (const auto& object:state.objects)
        if (object.basic.hoverReceive && hoverReceiveDisplays(object.basic.hoverReceive->kind)) receivers.insert(object.id);
    return receivers;
}

void requireAuthoredVisuals(const Profile& profile,const Json& expected) {
    const auto metadata=Json::parse(profile.state.libraryMetadata);
    const auto& mapping=metadata.at("instances").at(0).at("elements");
    const auto findObject=[&](ObjectId id)->const SavedObject& {
        const auto found=std::ranges::find(profile.state.objects,id,&SavedObject::id);
        require(found!=profile.state.objects.end(),"Missing authored runtime object for ID "+std::to_string(id));
        return *found;
    };
    const auto object=[&](ObjectId stable)->const SavedObject& {
        return findObject(mapping.at(std::to_string(stable)).get<ObjectId>());
    };
    const auto placement=[&](const Json& prefab,const auto& matches)->const SavedObject& {
        for (const auto& [id,origin]:metadata.at("editMode").at("objects").items()) {
            if (origin.at("prefabId")!=prefab) continue;
            const auto& saved=findObject(stateUnsigned(id));
            if (matches(saved)) return saved;
        }
        throw std::runtime_error("Missing authored placement: "+prefab.get<std::string>());
    };
    if (const auto receivers=expected.find("declaredReceivers");receivers!=expected.end()) {
        std::set<ObjectId> declared;
        for (const auto stable:receivers->get<std::vector<ObjectId>>()) declared.insert(object(stable).id);
        require(passiveDisplayReceivers(profile.state)==declared,"The preset has a copied or missing passive display receiver.");
    }
    if (const auto hotbar=expected.find("hotbar");hotbar!=expected.end()) {
        const auto& highlight=object(hotbar->at("highlight"));
        const auto& bubble=object(hotbar->at("tooltipDisplay"));
        const auto& caption=object(hotbar->at("tooltipText"));
        require(highlight.componentEnabled(ComponentType::Image) && highlight.basic.image &&
            !highlight.basic.image->path.empty() && highlight.transform.rotation==0 &&
            highlight.componentEnabled(ComponentType::HoverReceive) && highlight.basic.hoverReceive &&
            highlight.basic.hoverReceive->kind==HoverReceiveKind::HoverDisplay,
            "The shared unrotated hotbar highlight is missing.");
        require(bubble.componentEnabled(ComponentType::Image) && bubble.basic.image && !bubble.basic.image->path.empty() &&
            caption.componentEnabled(ComponentType::Text) && caption.basic.text,
            "The shared tooltip bubble or text is missing.");
        const auto slotPathPrefix=hotbar->value("slotPathPrefix",std::string{});
        const auto slotLinksHighlight=[&](const SavedObject& slot) {
            require(slot.componentEnabled(ComponentType::Slot) && slot.custom.slot &&
                slot.componentEnabled(ComponentType::HoverSend) && slot.basic.hoverSend &&
                std::ranges::find(slot.basic.hoverSend->targetIds,highlight.id)!=slot.basic.hoverSend->targetIds.end(),
                "A hotbar slot lost its shared hover highlight: "+std::to_string(slot.id));
            if (!slotPathPrefix.empty())
                require(slot.basic.image &&
                    profile_detail::utf8(Path(slot.basic.image->path).filename().wstring()).starts_with(slotPathPrefix),
                    "A hotbar slot did not use the authored default image: "+std::to_string(slot.id));
        };
        const auto itemLinksBubble=[&](const SavedObject& item) {
            require(item.componentEnabled(ComponentType::Item) && item.item() && item.item()->tooltip &&
                item.item()->tooltip->enabled && item.item()->tooltip->displayObjectId==bubble.id &&
                item.item()->tooltip->textObjectId==caption.id,
                "A hotbar item lost its shared bubble/caption links: "+std::to_string(item.id));
        };
        if (const auto prefab=hotbar->find("groupPrefab");prefab!=hotbar->end()) {
            const auto count=hotbar->at("slotCount").get<std::size_t>();
            const auto& group=placement(*prefab,[&](const auto& saved){
                return saved.custom.objectGroup && saved.custom.objectGroup->cells.size()==count;
            });
            const auto& cells=group.custom.objectGroup->cells;
            std::set<ObjectId> slots;
            for (const auto& [_,id]:cells) {
                slotLinksHighlight(findObject(id));
                slots.insert(id);
            }
            unsigned items{};
            for (const auto& link:profile.state.links) if (slots.contains(link.parent)) {
                const auto& item=findObject(link.child);
                if (!item.item()) continue;
                itemLinksBubble(item);
                ++items;
            }
            require(items==hotbar->at("itemCount").get<unsigned>(),"The authored hotbar has the wrong number of items.");
        } else {
            for (const auto stable:hotbar->at("slots").get<std::vector<ObjectId>>()) slotLinksHighlight(object(stable));
            for (const auto stable:hotbar->at("items").get<std::vector<ObjectId>>()) itemLinksBubble(object(stable));
        }
    }
    if (expected.contains("detailSceneCount")) {
        const auto registry=detail_scene::readRegistry(metadata);
        require(registry.contents.size()==expected.at("detailSceneCount").get<std::size_t>(),"Wrong number of applied detail scenes.");
        std::map<ObjectId,ObjectId> parents;
        for (const auto& link:profile.state.links) parents.emplace(link.child,link.parent);
        const auto parentOf=[&](ObjectId id)->std::optional<ObjectId> {
            const auto found=parents.find(id);
            return found==parents.end()?std::nullopt:std::optional(found->second);
        };
        const auto hasDetailShadow=[&](const SavedObject& saved) {
            return detail_scene::contentAncestor(registry,saved.id,parentOf).has_value() &&
                saved.componentEnabled(ComponentType::Image) && saved.basic.image && saved.basic.image->shadow.enabled &&
                saved.basic.image->shadow.opacity>0;
        };
        if (const auto shadows=expected.find("detailImageShadows");shadows!=expected.end())
            for (const auto stable:shadows->get<std::vector<ObjectId>>())
                require(hasDetailShadow(object(stable)),"Missing detail-scene image shadow on stable ID "+std::to_string(stable));
        if (const auto shadows=expected.find("placedDetailImageShadows");shadows!=expected.end())
            for (const auto& prefab:*shadows) (void)placement(prefab,hasDetailShadow);
    }
}

void requireSharedShelfPlacement(Profile& profile,const std::string& entry,const Json& targets) {
    const auto receivers=passiveDisplayReceivers(profile.state);
    const auto metadata=Json::parse(profile.state.libraryMetadata);
    const auto& mapping=metadata.at("instances").at(0).at("elements");
    const auto runtime=[&](const Json& stable) {return mapping.at(std::to_string(stable.get<ObjectId>())).get<ObjectId>();};
    const auto registry=detail_scene::readRegistry(metadata);
    require(registry.contents.size()==1,"The shelf placement fixture expects one detail scene.");
    for (const auto* location:{"desktop","detail"}) {
        std::set<ObjectId> prior;
        for (const auto& object:profile.state.objects) prior.insert(object.id);
        const auto& expected=targets.at(location);
        const auto display=runtime(expected.at("display")),text=runtime(expected.at("text"));
        Json placement{{"x",120},{"y",160},{"monitor",""}};
        if (std::string_view(location)=="detail") placement["detail"]=stateWireUnsigned(registry.contents.front());
        succeeded(profile.invoke({{"action","objectLibrary.add"},{"id",entry},{"placement",std::move(placement)}}),true);
        require(passiveDisplayReceivers(profile.state)==receivers,"Placing a saved object copied a passive display receiver.");
        unsigned verified{};
        for (const auto& object:profile.state.objects) {
            if (prior.contains(object.id) || !object.item() || !object.item()->tooltip || !object.item()->tooltip->enabled) continue;
            const auto& tooltip=*object.item()->tooltip;
            require(tooltip.displayObjectId==display && tooltip.textObjectId==text,
                std::string("Placed shelf item did not bind to the shared asset tooltip in ")+location);
            if (object.basic.hoverSend) {
                const auto highlight=runtime(targets.at("highlight"));
                for (const auto id:object.basic.hoverSend->targetIds) if (receivers.contains(id))
                    require(id==highlight,"Placed shelf item has an unexpected passive highlight target.");
            }
            ++verified;
        }
        require(verified>0,std::string("No authored tooltip was placed in ")+location);
    }
}

void requireBothReceipts(const Profile& profile,const Staged& oldAsset,const Staged& newAsset,bool retained=false) {
    const auto& rows=profile.model.at("publishedAssetInstalls");
    for (const auto& package:{oldAsset,newAsset}) {
        require(std::ranges::any_of(rows,[&](const auto& row) {
            return row.at("devRevision")==package->pin().devRevision && row.at("hash")==package->pin().hash &&
                row.at("archiveSha256")==package->archiveSha256() && row.at("retained")==retained;
        }),"Both independently verified asset revisions must remain registered.");
    }
}

void requireOrphanAudioCollection(const Path& work,const Profile& profile) {
    // One silent 16-bit PCM sample. The source and an unmanaged copy must survive.
    constexpr std::array<unsigned char,46> wave{
        'R','I','F','F',38,0,0,0,'W','A','V','E','f','m','t',' ',16,0,0,0,
        1,0,1,0,64,31,0,0,128,62,0,0,2,0,16,0,'d','a','t','a',2,0,0,0,0,0};
    const auto source=work/L"fixture-source.wav";
    std::ofstream output(profile_detail::ioPath(source),std::ios::binary);
    output.write(reinterpret_cast<const char*>(wave.data()),wave.size());
    output.close();
    require(bool(output),"Could not write the synthetic resource fixture.");
    const auto hash=audioFileHash(source);
    const auto directory=profile.root/L"audio";
    std::filesystem::create_directories(profile_detail::ioPath(directory));
    const auto managed=directory/profile_detail::path(hash+".wav");
    const auto unmanaged=directory/L"unmanaged.wav";
    for (const auto& target:{managed,unmanaged})
        require(std::filesystem::copy_file(profile_detail::ioPath(source),profile_detail::ioPath(target)),"Could not create resource fixture.");
    require(verifyAudioAsset(managed,hash),"The unreferenced fixture was not valid app-managed audio.");
    registerProfileResources(profile.root,"scene",{},profile.state.generation);
    collectAudioAssets(profile.root,{});
    require(!std::filesystem::exists(profile_detail::ioPath(managed)) &&
        audioFileHash(source)==hash && audioFileHash(unmanaged)==hash,"The collector failed to preserve unmanaged files or reclaim managed audio.");
}

void requireMissingDependency(Profile& profile,const Staged& preset) {
    const auto generation=profile.state.generation;
    const auto sceneHash=profile_detail::hash(profile.sceneFile);
    for (const auto* action:{"preset.planApply","preset.apply"}) {
        const auto result=profile.invoke({{"action",action},{"id",preset->pin().id},{"devRevision",preset->pin().devRevision}});
        require(FAILED(result.result.code) && !result.durable && result.result.errorCode=="PRESET_PUBLIC_DEPENDENCY_MISSING",
            "An installed substitute satisfied a signed exact prerequisite.");
    }
    require(profile.state.generation==generation && profile_detail::hash(profile.sceneFile)==sceneHash,
        "A denied preset changed the existing scene.");
}

Path localDevelopmentArchive(const Path& original,const Path& work) {
    const auto destination=work/L"fixture-local.hudasset";
    library_detail::ZipReader reader(profile_detail::ioPath(original));
    library_detail::ZipWriter writer(profile_detail::ioPath(destination));
    const auto members=work/L"local-members";
    for (const auto& [name,entry]:reader.entries()) {
        const auto path=members/profile_detail::path(name);
        reader.extract(name,profile_detail::ioPath(path));
        if (name=="manifest.json") {
            auto manifest=Json::parse(readFixture(path));
            manifest["contentContract"]["origin"]={{"kind","local"}};
            manifest["revision"]=40;
            manifest["devRevision"]="r1.dev.40";
            std::ofstream out(profile_detail::ioPath(path),std::ios::binary|std::ios::trunc);
            out<<manifest.dump(2); out.close();
            require(bool(out),"Could not create the local, development-only starting package.");
        }
        writer.addFile(entry.name,profile_detail::ioPath(path));
    }
    writer.finish();
    return destination;
}

void runPublished(const Path& root,bool network) {
    const auto descriptor=Json::parse(readFixture(fixtureFile(root,"fixture.json")));
    const auto envelope=readFixture(fixtureFile(root,"catalog.signed.json"));
    const auto publicKey=readFixture(fixtureFile(root,"catalog.fixture.pub"));
    const auto work=root/L"native-acceptance"/profile_detail::path(profile_detail::token());
    require(std::filesystem::create_directories(profile_detail::ioPath(work)),"Need a fresh published fixture directory.");
    content::PublicCatalogService service({work/L"cache",work/L"trust"},publicKey);
    if (network) {
        const auto snapshot=service.refresh();
        require(snapshot.at("status")=="ready","The public catalog did not refresh: "+snapshot.at("error").get<std::string>());
    }
    const auto prepare=[&](const char* kind) {
        const auto& item=descriptor.at(kind);
        const auto& version=item.at("version");
        const content::PublicationIdentity identity{item.at("publisherId"),item.at("packageId"),version.at("packageVersion")};
        if (network) return service.prepare(identity,{},{},version.at("packagePin").at("revision"));
        return content::PublicCatalogService::prepareFixture(envelope,publicKey,identity,
            fixtureFile(root,item.at("filename")),work/L"staging",{},version.at("packagePin").at("revision"));
    };
    const auto asset=prepare("asset");
    const auto preset=prepare("preset");
    const auto profilePath=work/L"profile";
    const auto expectedLibrary=descriptor.find("expectedObjectLibrary");
    const auto expectedVisuals=descriptor.find("expectedVisuals");
    std::map<std::string,std::string> expectedLibraryEntries;
    {
        Profile profile(profilePath);
        const auto& identity=preset->identity();
        auto preparation=Json{{"action","preset.planStagedDependencies"},{"publisherId",identity.publisherId},
            {"packageId",identity.packageId},{"packageVersion",identity.packageVersion},{"packageRevision",preset->pin().revision}};
        const auto generation=profile.state.generation;
        const auto missing=profile.invoke(preparation,preset);
        require(FAILED(missing.result.code) && !missing.durable && missing.result.errorCode=="PRESET_PUBLIC_DEPENDENCY_MISSING" &&
            missing.result.diagnostics.at(0).at("devRevision")==asset->pin().devRevision &&
            missing.result.diagnostics.at(0).at("hash")==asset->pin().hash && profile.model.at("publishedPresetInstalls").empty(),
            "The staged preset did not report its exact missing asset before registration.");
        auto registration=preparation;
        registration["action"]="preset.installPublished";
        registration["requireReadyDependencies"]=true;
        const auto premature=profile.invoke(registration,preset);
        require(FAILED(premature.result.code) && !premature.durable && premature.result.errorCode=="PRESET_PUBLIC_DEPENDENCY_MISSING" &&
            profile.model.at("publishedPresetInstalls").empty(),"The signed preset registered before its prerequisites were installed.");
        install(profile,asset);
        succeeded(profile.invoke(preparation,preset),false);
        succeeded(profile.invoke(std::move(registration),preset),true);
        require(profile.state.generation==generation,"Preparing and registering the public preset altered the current scene.");
        std::cout<<"PASS staged dependency denial, exact asset installation and preset registration without a scene change.\n";
        applyPublishedPreset(profile,preset);
        requireActivePin(profile,asset->pin());
        if (expectedVisuals!=descriptor.end()) requireAuthoredVisuals(profile,*expectedVisuals);
        if (expectedLibrary!=descriptor.end()) {
            expectedLibraryEntries=libraryEntries(profile);
            require(expectedLibraryEntries.size()==expectedLibrary->size() &&
                std::ranges::all_of(*expectedLibrary,[&](const auto& name){
                    return expectedLibraryEntries.contains(name.template get<std::string>());
                }),"The exact authored object library entries were not restored.");
        }
    }
    {
        Profile reopened(profilePath);
        requireActivePin(reopened,asset->pin());
        if (expectedVisuals!=descriptor.end()) requireAuthoredVisuals(reopened,*expectedVisuals);
        if (expectedLibrary!=descriptor.end()) {
            require(libraryEntries(reopened)==expectedLibraryEntries,"The object library changed across cold reopen.");
            applyPublishedPreset(reopened,preset);
            require(libraryEntries(reopened)==expectedLibraryEntries,"Reapplying the preset did not reuse its object library entries.");
        }
    }
    if (expectedLibrary!=descriptor.end()) {
        Profile reapplied(profilePath);
        requireActivePin(reapplied,asset->pin());
        require(libraryEntries(reapplied)==expectedLibraryEntries,"The reused object library entries did not survive cold reopen.");
        if (expectedVisuals!=descriptor.end()) requireAuthoredVisuals(reapplied,*expectedVisuals);
        if (const auto sources=descriptor.find("referenceObjectLibraryScenes");sources!=descriptor.end()) {
            require(sources->size()==expectedLibraryEntries.size(),"The object library references are incomplete.");
            for (const auto& [name,filename]:sources->items()) {
                const auto entriesRoot=profilePath/L"library"/L"object-library-v2"/L"items";
                const auto stored=fixtureFile(entriesRoot,expectedLibraryEntries.at(name))/L"item.json";
                const auto original=fixtureFile(root,filename.get<std::string>());
                const auto reference=loadProbeState(original);
                require(SUCCEEDED(reference.code) && reference.found,"Cannot open the reference scene.");
                const auto originalEffects=fragmentEffects(reference.state);
                const auto restoredEffects=fragmentEffects(object_library::decodeItem(Json::parse(readFixture(stored))).scene);
                if (restoredEffects!=originalEffects)
                    std::cerr<<Json{{"entry",name},{"original",originalEffects},{"restored",restoredEffects}}.dump()<<'\n';
                require(restoredEffects==originalEffects,"The object library's stored shadow or outline changed: "+name);
                std::cout<<"PASS original shadow/outline values in "<<name<<": "<<originalEffects.size()<<" enabled effects.\n";
            }
        }
        std::cout<<"PASS the exact authored object library, deduplication and cold reapply.\n";
        if (const auto placement=descriptor.find("sharedShelfPlacement");placement!=descriptor.end()) {
            requireSharedShelfPlacement(reapplied,expectedLibraryEntries.at(placement->at("name").get<std::string>()),*placement);
            std::cout<<"PASS shelf placement reuses the desktop and detail tooltip receivers without extra copies.\n";
        }
    }
    if (const auto expectedAssetVisuals=descriptor.find("expectedAssetVisuals");expectedAssetVisuals!=descriptor.end()) {
        Profile assetOnly(work/L"placed-asset-profile");
        install(assetOnly,asset);
        place(assetOnly,asset->pin());
        requireAuthoredVisuals(assetOnly,*expectedAssetVisuals);
        std::cout<<"PASS the authored visual links and shadows after standalone asset placement.\n";
    }
    if (expectedVisuals!=descriptor.end()) std::cout<<"PASS authored hotbar and detail visuals after preset apply and cold reopen.\n";
    std::cout<<"PASS the announced asset and preset install, apply and cold reload at their signed exact pins.\n";
}

void run(const Path& root) {
    const auto descriptor=Json::parse(readFixture(fixtureFile(root,"fixture.json")));
    require(descriptor.at("schemaVersion")==1,"Unexpected fixture schema.");
    const auto signedInitial=readFixture(fixtureFile(root,"catalog-initial.signed.json"));
    const auto signedFinal=readFixture(fixtureFile(root,"catalog.signed.json"));
    const auto publicKey=readFixture(fixtureFile(root,"catalog.fixture.pub"));
    const auto work=root/L"native-acceptance"/profile_detail::path(profile_detail::token());
    profile_detail::ordinaryPath(root,work);
    require(std::filesystem::create_directories(profile_detail::ioPath(work)),"Native acceptance needs a fresh fixture work directory.");
    const auto staging=work/L"staging";
    const auto prepare=[&](const char* entry,const char* package,std::string_view envelope) {
        const auto& item=descriptor.at(entry);
        const content::PublicationIdentity identity{descriptor.at("publisherId").get<std::string>(),
            descriptor.at(package).get<std::string>(),item.at("version").at("packageVersion").get<std::string>()};
        return content::PublicCatalogService::prepareFixture(envelope,publicKey,identity,
            fixtureFile(root,item.at("filename").get<std::string>()),staging,{},
            item.at("version").at("packagePin").at("revision").get<unsigned>());
    };
    const auto oldAsset=prepare("original","assetPackageId",signedInitial);
    const auto newAsset=prepare("updated","assetPackageId",signedFinal);
    const auto preset=prepare("preset","presetPackageId",signedFinal);
    if (descriptor.contains("updatedPreset")) {
        const auto updated=prepare("updatedPreset","presetPackageId",signedFinal);
        require(updated->pin().revision<preset->pin().revision,"Need a newer preset with a lower internal revision.");
        const auto profilePath=work/L"updated-preset";
        {
            Profile profile(profilePath);
            install(profile,oldAsset);
            install(profile,preset);
            install(profile,updated);
            install(profile,preset);
        }
        Profile reopened(profilePath);
        const auto& card=reopened.model.at("presets").at(0);
        require(card.at("latestRevision")==updated->pin().revision, "The preset card kept the earlier published version.");
        succeeded(reopened.invoke({{"action","preset.planApply"},{"id",updated->pin().id}}),false);
        succeeded(reopened.invoke({{"action","preset.planApply"},{"id",preset->pin().id},
            {"devRevision",preset->pin().devRevision}}),false);
        std::cout<<"PASS the newer published preset owns the card after reload and its older exact pin remains usable.\n";
    }
    {
        Profile profile(work/L"archive-lifetime");
        auto package=prepare("original","assetPackageId",signedInitial);
        const auto archive=profile_detail::ioPath(package->path());
        const auto& id=package->identity();
        const auto requestId="public-install-"+profile_detail::token();
        Json command{{"action","asset.installPublished"},{"requestId",requestId},{"publisherId",id.publisherId},
            {"packageId",id.packageId},{"packageVersion",id.packageVersion},{"packageRevision",package->pin().revision}};
        require(profile.service.submit(std::move(command),profile.state,{},{},{},{},{},std::move(package)),
            "Public install was not admitted for the archive lifetime check.");
        const auto result=nextResult(profile.service);
        require(result.requestId==requestId && result.terminal,"Unexpected archive lifetime result.");
        succeeded(result,true);
        require(!std::filesystem::exists(archive),"The terminal receipt retained the temporary download.");
        require(profile.service.consume(result.requestId,result.internal),"Archive lifetime receipt was not consumed.");
    }
    const bool sameVersion=oldAsset->identity().packageVersion==newAsset->identity().packageVersion;
    if (sameVersion) {
        require(prepare("original","assetPackageId",signedFinal)->pin()==oldAsset->pin(),
            "The older exact Sponge revision cannot be downloaded from the updated signed catalog.");
        content::PublicCatalogService service({work/L"cache",work/L"trust"},publicKey);
        service.acceptFixture(signedInitial);
        service.acceptFixture(signedFinal);
        const auto item=service.snapshot().at("items").at(0);
        require(item.at("latestCompatibleVersion")==oldAsset->identity().packageVersion &&
            item.at("latestCompatibleRevision")==newAsset->pin().revision,
            "The signed catalog did not advance the recommended exact Sponge revision.");
    }
    const auto originalArchive=fixtureFile(root,descriptor.at("original").at("filename").get<std::string>());

    const auto ascending=work/L"ascending";
    {
        Profile profile(ascending);
        install(profile,oldAsset);
        place(profile,oldAsset->pin());
        const auto hash=profile_detail::hash(profile.sceneFile);
        install(profile,newAsset);
        install(profile,newAsset);
        require(profile_detail::hash(profile.sceneFile)==hash,"A later or repeated install rewrote the existing scene.");
        requireBothReceipts(profile,oldAsset,newAsset);
        const auto instance=Json::parse(profile.state.libraryMetadata).at("instances").at(0).at("id");
        for (const auto* action:{"asset.applyLayout","asset.update","asset.add"}) {
            const auto rejected=profile.invoke({{"action",action},{"id",newAsset->pin().id},{"instanceId",instance},
                {"revision",newAsset->pin().revision},{"expectedHash",newAsset->pin().hash},{"layoutId","default"}});
            require(FAILED(rejected.result.code) && rejected.result.errorCode=="PUBLIC_ASSET_UPDATE_REQUIRED" &&
                profile_detail::hash(profile.sceneFile)==hash,"A direct action bypassed the public update plan.");
        }
    }
    {
        Profile reopened(ascending);
        requireActivePin(reopened,oldAsset->pin());
        requireBothReceipts(reopened,oldAsset,newAsset);
    }
    std::cout<<"PASS signed 500001 and 500002 coexist; the active retired definition survives cold reload.\n";

    const auto exactPreset=work/L"exact-preset";
    {
        Profile profile(exactPreset);
        install(profile,newAsset);
        place(profile,newAsset->pin());
        const auto activeBefore=profile_detail::hash(profile.sceneFile);
        install(profile,preset);
        require(profile_detail::hash(profile.sceneFile)==activeBefore,"Preset registration applied it to the scene.");
        requireMissingDependency(profile,preset);
        succeeded(profile.invoke({{"action","asset.importLocal"},{"catalogOnly",true},
            {"path",profile_detail::utf8(originalArchive.wstring())}}),true);
        requireMissingDependency(profile,preset);
        install(profile,oldAsset);
        require(profile_detail::hash(profile.sceneFile)==activeBefore,"Installing dependencies implicitly applied the preset.");
        const auto plan=profile.invoke({{"action","preset.planApply"},{"id",preset->pin().id},{"devRevision",preset->pin().devRevision}});
        succeeded(plan,false);
        const auto& summary=plan.result.diagnostics.at(0);
        require(summary.at("publishedDependencies").at(0).at("hash")==oldAsset->pin().hash,
            "The public preset plan did not bind the original signed dependency.");
        const auto denied=profile.invoke({{"action","preset.apply"},{"id",preset->pin().id},{"devRevision",preset->pin().devRevision},
            {"planToken",std::string(64,'0')}});
        require(FAILED(denied.result.code) && denied.result.errorCode=="PRESET_PLAN_CHANGED" &&
            profile_detail::hash(profile.sceneFile)==activeBefore,"A stale public preset plan altered the existing scene.");
        succeeded(profile.invoke({{"action","preset.apply"},{"id",preset->pin().id},{"devRevision",preset->pin().devRevision},
            {"planToken",summary.at("planToken")}}),true);
        requireActivePin(profile,oldAsset->pin());
        const auto appliedHash=profile_detail::hash(profile.sceneFile);
        succeeded(profile.invoke({{"action","asset.delete"},{"id",oldAsset->pin().id}}),true);
        require(profile.model.at("assets").empty() && profile_detail::hash(profile.sceneFile)==appliedHash,
            "Hiding the asset changed the scene or kept its card visible.");
        requireBothReceipts(profile,oldAsset,newAsset,true);
    }
    {
        Profile reopened(exactPreset);
        requireActivePin(reopened,oldAsset->pin());
        requireBothReceipts(reopened,oldAsset,newAsset,true);
        const auto instance=Json::parse(reopened.state.libraryMetadata).at("instances").at(0).at("id");
        succeeded(reopened.invoke({{"action","asset.removeInstance"},{"id",oldAsset->pin().id},{"instanceId",instance}}),true);
        require(Json::parse(reopened.state.libraryMetadata).at("instances").empty(),"Removing the instance left its scene placement active.");
        requireOrphanAudioCollection(work,reopened);
        const auto plan=reopened.invoke({{"action","preset.planApply"},{"id",preset->pin().id},{"devRevision",preset->pin().devRevision}});
        succeeded(plan,false);
        const auto& summary=plan.result.diagnostics.at(0);
        require(summary.at("publishedDependencies").at(0).at("hash")==oldAsset->pin().hash,
            "Hidden exact content no longer satisfied the installed preset.");
        const auto removedHash=profile_detail::hash(reopened.sceneFile);
        require(install(reopened,oldAsset)=="restored","A verified reinstall did not restore the hidden card.");
        requireBothReceipts(reopened,oldAsset,newAsset);
        require(profile_detail::hash(reopened.sceneFile)==removedHash,"Restoring the card reapplied an asset to the scene.");
    }
    std::cout<<"PASS a newer verified or an unverified exact archive cannot replace the signed preset dependency; explicit apply is durable.\n";
    std::cout<<"PASS hiding and restoring retain exact dependencies; removing a scene instance and collecting orphan audio preserve installed packages.\n";

    Profile selected(work/L"selected-update");
    const auto local=localDevelopmentArchive(originalArchive,work);
    succeeded(selected.invoke({{"action","asset.importLocal"},{"path",profile_detail::utf8(local.wstring())},{"catalogOnly",true}}),true);
    place(selected,{oldAsset->pin().id,40,"r1.dev.40",oldAsset->pin().hash});
    install(selected,oldAsset);
    install(selected,newAsset);
    Json command{{"action","asset.planUpdateAll"},{"id",oldAsset->pin().id},{"sceneId",selected.state.sceneId},
        {"expectedGeneration",stateWireUnsigned(selected.state.generation)},
        {"targetPin",{{"assetId",oldAsset->pin().id},{"devRevision",oldAsset->pin().devRevision},{"hash",oldAsset->pin().hash}}}};
    const auto plan=selected.invoke(command);
    succeeded(plan,false);
    const auto& summary=plan.result.diagnostics.at(0);
    require(summary.at("targetPin").at("hash")==oldAsset->pin().hash,"The selected public update was replaced by the highest local revision.");
    command["action"]="asset.updateAll";
    command["planToken"]=summary.at("planToken");
    succeeded(selected.invoke(command),true);
    requireActivePin(selected,oldAsset->pin());
    std::cout<<"PASS selected verified upgrade 500001 is applied while locally registered 500002 remains available.\n";
    if (sameVersion) {
        command["action"]="asset.planUpdateAll";
        command.erase("planToken");
        command["expectedGeneration"]=stateWireUnsigned(selected.state.generation);
        command["targetPin"]={{"assetId",newAsset->pin().id},{"devRevision",newAsset->pin().devRevision},
            {"hash",newAsset->pin().hash}};
        const auto revisionPlan=selected.invoke(command);
        succeeded(revisionPlan,false);
        command["action"]="asset.updateAll";
        command["planToken"]=revisionPlan.result.diagnostics.at(0).at("planToken");
        succeeded(selected.invoke(command),true);
        requireActivePin(selected,newAsset->pin());
        requireBothReceipts(selected,oldAsset,newAsset);
        std::cout<<"PASS explicit 500001 to 500002 update keeps the displayed 1.0.0 version and both exact receipts.\n";
    }
}
} // namespace

int wmain(int argc,wchar_t** argv) {
    const auto mode=argc==3?std::wstring_view(argv[1]):std::wstring_view{};
    const bool network=mode==L"--published-network";
    const bool published=network || mode==L"--published";
    if (argc!=2 && !published) { std::cerr<<"Usage: NativePublicInstallTests [--published|--published-network] <signed fixture directory>\n"; return 2; }
    const auto initialized=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    if (FAILED(initialized)) return 2;
    int result=1;
    try {
        const auto root=hud::profile_detail::normalized(argv[published?2:1]);
        if (published) runPublished(root,network);
        else run(root);
        result=0;
    }
    catch (const std::exception& error) { std::cerr<<error.what()<<'\n'; }
    catch (HRESULT error) { std::cerr<<"Native error "<<std::hex<<static_cast<unsigned>(error)<<'\n'; }
    catch (...) { std::cerr<<"Unhandled native fixture error.\n"; }
    CoUninitialize();
    return result;
}
