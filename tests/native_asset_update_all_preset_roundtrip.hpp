constexpr const char* presetRoundtripRevision="r1.dev.40";
constexpr wchar_t presetRoundtripName[]=L"Preset roundtrip rectangle";
constexpr ObjectId presetRoundtripStable=2041, presetRoundtripSentinel=71237;
constexpr double presetRoundtripX=183, presetRoundtripY=71;
constexpr double presetRoundtripWidth=96, presetRoundtripHeight=58, presetRoundtripOpacity=0.625;
constexpr unsigned presetRoundtripColor=0x2255AA;

bool exactRoundtripPin(const Json& value,const Json& expected,const char* identity) {
    return value.at(identity)==expected.at(identity) && value.at("devRevision")==expected.at("devRevision") &&
        value.at("hash")==expected.at("hash");
}

std::string roundtripFileDigest(const fs::path& file) {
    profile_detail::Digest digest;
    digest.file(file);
    return digest.finish();
}

#if !HUD_USER_BUILD

void preparePresetRoundtrip(const fs::path& root) {
    check(!fs::exists(profile_detail::ioPath(root)),"preset setup requires an unused isolated root");
    fs::create_directories(profile_detail::ioPath(root));
    reportReady=true;
    LibraryManager library(root/L"preset-authoring");
    ProbeState scene;
    auto rectangle=SceneObject::create(presetRoundtripStable);
    rectangle.name=presetRoundtripName;
    auto& shape=rectangle.basic.rectangle.emplace();
    shape.color=presetRoundtripColor;
    shape.opacity=presetRoundtripOpacity;
    rectangle.basic.editExposure.emplace();
    setObjectSize(rectangle,presetRoundtripWidth,presetRoundtripHeight);
    scene.objects.push_back(saveObject(rectangle));
    scene.selectedId=rectangle.id;
    initializeSceneIdentity(scene);
    check(SUCCEEDED(prepareSceneCandidate(scene)),"prepare a native scene with one exposed rectangle");
    const auto execute=[&](const char* stage,const Json& command,const std::vector<ObjectId>& selection={}) {
        activeOperation={{"stage",stage},{"command",command}};
        auto result=library.execute(command,scene,selection);
        recordResult(stage,command,result);
        check(SUCCEEDED(result.code),"native preset authoring command succeeds");
        return result;
    };
    auto saved=execute("save exposed rectangle",{{"action","asset.saveSelection"},{"name","Preset roundtrip asset"}},
        {presetRoundtripStable});
    check(saved.scene.has_value(),"saving the selection binds the object to its exact installed asset");
    scene=std::move(*saved.scene);
    const auto info=metadata(scene);
    check(info.at("instances").size()==1,"authoring scene contains one asset instance");
    const auto& instance=info.at("instances").at(0);
    const Json assetPin={{"assetId",instance.at("assetId")},{"devRevision",instance.at("devRevision")},{"hash",instance.at("hash")}};
    check(assetPin.at("devRevision")==presetRoundtripRevision && assetPin.at("hash").get_ref<const std::string&>().size()==64 &&
        runtime(scene,instance.at("id").get<std::string>(),presetRoundtripStable)==presetRoundtripStable,
        "native asset save retains the stable source ID and the fixed development pin");

    // The preset must supply a placement different from the asset's default layout.
    scene.objects.at(0).transform.x=presetRoundtripX;
    scene.objects.at(0).transform.y=presetRoundtripY;
    execute("save preset placement",{{"action","preset.save"},{"name","Preset roundtrip"}});
    const auto model=library.model();
    check(model.at("presets").size()==1,"authoring catalog contains the saved preset");
    const auto& preset=model.at("presets").at(0);
    const auto bundle=root/L"preset-bundle";
    const auto exported=execute("export exact asset and preset",{{"action","preset.exportBundle"},{"id",preset.at("id")},
        {"devRevision",presetRoundtripRevision},{"path",profile_detail::utf8(bundle.wstring())}});
    auto descriptor=exported.diagnostics.at(0);
    const auto presetPin=descriptor.at("preset");
    check(descriptor.at("kind")=="bundle" && presetPin.at("id")==preset.at("id") &&
        presetPin.at("devRevision")==presetRoundtripRevision && presetPin.at("hash").get_ref<const std::string&>().size()==64 &&
        descriptor.at("assets").size()==1 && exactRoundtripPin(descriptor.at("assets").at(0),assetPin,"assetId"),
        "bundle descriptor exports one exact asset pin and the saved preset pin");
    descriptor.erase("kind");
    descriptor["format"]="WallpaperHUD.Bundle";
    descriptor["version"]=2;
    descriptor["buildId"]="preset-roundtrip-"+newStateIdentity();
    const auto bundleManifest=bundle/L"bundle.json";
    write(bundleManifest,descriptor);
    write(root/L"preset-roundtrip-fixture.json",{{"asset",assetPin},{"preset",presetPin},{"buildId",descriptor.at("buildId")},
        {"bundleDigest",roundtripFileDigest(bundleManifest)},
        {"presetArchiveDigest",roundtripFileDigest(bundle/profile_detail::path(presetPin.at("file").get<std::string>()))}});
}
#else
const wchar_t presetRoundtripProfile[]=L"preset-consumer";

fs::path roundtripAssetDirectory(const fs::path& profile,const Json& fixture) {
    return profile/L"library"/L"assets"/profile_detail::path(fixture.at("asset").at("assetId").get<std::string>())/
        L"versions"/L"40";
}

fs::path roundtripPresetArchive(const fs::path& profile,const Json& fixture) {
    return profile/L"hud-presets"/profile_detail::path(fixture.at("preset").at("id").get<std::string>())/
        L"revisions"/L"r1.dev.40.hudpreset";
}

std::optional<std::string> roundtripCatalogBytes(const fs::path& profile) {
    const auto catalog=profile/L"library"/L"catalog.json";
    if (!fs::exists(profile_detail::ioPath(catalog))) return std::nullopt;
    return bytes(catalog);
}

ObjectId checkRoundtripScene(const ProbeState& scene,const Json& fixture,const fs::path& profile) {
    const auto info=metadata(scene);
    const auto& binding=info.at("presetBinding");
    const auto& instances=info.at("instances");
    check(exactRoundtripPin(binding,fixture.at("preset"),"id") && binding.at("members").size()==1 && instances.size()==1,
        "scene has the exact preset binding and one asset member");
    const auto& instance=instances.at(0);
    const auto instanceId=instance.at("id").get<std::string>();
    const auto& member=binding.at("members").at(0);
    check(member.at("instanceId")==instanceId && member.at("assetId")==fixture.at("asset").at("assetId") &&
        exactRoundtripPin(instance,fixture.at("asset"),"assetId") && instance.at("elements").size()==1 &&
        profile_detail::same(profile_detail::path(instance.at("packagePath").get<std::string>()),roundtripAssetDirectory(profile,fixture)),
        "the bound instance uses the exact asset pin at its canonical location");
    const auto id=runtime(scene,instanceId,presetRoundtripStable);
    check(id==presetRoundtripSentinel+1 && scene.objects.size()==1 && scene.nextObjectId>id,
        "the stable source ID maps to the next fresh USER runtime ID");
    const auto& rectangle=object(scene,id);
    check(rectangle.name==presetRoundtripName && rectangle.basic.rectangle &&
        rectangle.basic.rectangle->color==presetRoundtripColor && rectangle.basic.rectangle->opacity==presetRoundtripOpacity &&
        rectangle.transform.width==presetRoundtripWidth && rectangle.transform.height==presetRoundtripHeight &&
        rectangle.transform.x==presetRoundtripX && rectangle.transform.y==presetRoundtripY,
        "the object preserves the asset's rectangle values and the preset's distinct placement");
    return id;
}

void checkRoundtripInstalled(const fs::path& profile,const Json& fixture) {
    const auto catalog=Json::parse(bytes(profile/L"library"/L"catalog.json"));
    check(catalog.at("appliedBundleBuildId")==fixture.at("buildId") && catalog.at("appliedBundleHash")==fixture.at("bundleDigest"),
        "catalog durably records the identity of the applied bundle");
    const auto manifest=Json::parse(bytes(roundtripAssetDirectory(profile,fixture)/L"manifest.json"));
    check(manifest.at("format")=="WallpaperHUD.Asset" && manifest.at("version")==12 &&
        exactRoundtripPin(manifest,fixture.at("asset"),"assetId"),"canonical asset manifest matches the exact authored pin");
    check(fixture.at("presetArchiveDigest")==roundtripFileDigest(roundtripPresetArchive(profile,fixture)),
        "canonical preset archive matches the author's exported bytes");
}

void runPresetRoundtrip(const fs::path& root) {
    const auto fixture=Json::parse(bytes(root/L"preset-roundtrip-fixture.json"));
    const auto profile=root/presetRoundtripProfile,state=profile/L"scene.bin";
    check(!fs::exists(profile_detail::ioPath(profile)),"preset apply requires an unused consumer profile");
    fs::create_directories(profile_detail::ioPath(profile));
    reportReady=true;
    ProbeState current;
    auto sentinel=SceneObject::create(presetRoundtripSentinel);
    sentinel.basic.rectangle.emplace();
    current.objects.push_back(saveObject(sentinel));
    initializeSceneIdentity(current);
    check(SUCCEEDED(saveProbeState(state,current)),"seed the isolated USER scene and allocator using the native codec");
    LibraryService service(nullptr,0,profile,state);
    initialize(service);
    const auto sceneBefore=bytes(state);
    const auto catalogBefore=roundtripCatalogBytes(profile);
    const auto packagesAbsent=[&] {
        return !fs::exists(profile_detail::ioPath(roundtripAssetDirectory(profile,fixture))) &&
            !fs::exists(profile_detail::ioPath(roundtripPresetArchive(profile,fixture)));
    };
    check(packagesAbsent(),"exact asset and preset are absent before submission");
    const std::string request="preset-roundtrip-apply";
    const Json command={{"action","app.applyBundledPreset"},{"requestId",request},{"sceneId",current.sceneId},
        {"expectedGeneration",current.generation},{"path",profile_detail::utf8((root/L"preset-bundle"/L"bundle.json").wstring())}};
    activeOperation={{"stage","submit exact bundle"},{"command",command}};
    check(service.submit(command,current),"USER service admits the bundled preset request");
    const auto prepared=next(service);
    recordWorkResult("preset bundle prepared",prepared);
    check(prepared.requestId==request && prepared.phase=="prepared" && !prepared.terminal && !prepared.durable &&
        SUCCEEDED(prepared.result.code) && prepared.result.scene.has_value(),"matching prepared result carries the real candidate");
    const auto& candidate=*prepared.result.scene;
    const auto preparedId=checkRoundtripScene(candidate,fixture,profile);
    check(candidate.sceneId!=current.sceneId && !candidate.sceneId.empty() && candidate.generation==current.generation+1,
        "prepared replacement has a fresh scene identity and the next generation");
    check(bytes(state)==sceneBefore && roundtripCatalogBytes(profile)==catalogBefore && packagesAbsent(),
        "prepared apply leaves canonical scene and catalog bytes and both package destinations unchanged");
    check(!service.consume(request) && !service.ack("preset-roundtrip-unrelated",S_OK) && service.ack(request,S_OK),
        "the matching request alone can acknowledge the still-unconsumable prepared result");
    const auto terminal=next(service);
    recordWorkResult("preset bundle durable",terminal);
    check(terminal.requestId==request && terminal.phase=="durable" && terminal.terminal && terminal.durable &&
        SUCCEEDED(terminal.result.code) && terminal.result.scene && terminal.committedRevision==candidate.generation &&
        terminal.result.scene->sceneId==candidate.sceneId,"matching acknowledgement leads to the durable prepared generation");
    const auto disk=loadProbeState(state);
    check(disk.found && SUCCEEDED(disk.code) && disk.state.generation==terminal.committedRevision &&
        disk.state.sceneId==candidate.sceneId,"native scene is already readable at the terminal's committed generation");
    check(checkRoundtripScene(disk.state,fixture,profile)==preparedId,"durable scene retains the prepared runtime object ID");
    checkRoundtripInstalled(profile,fixture);
    check(service.consume(request),"consume the matching durable result");
    const auto pid=GetCurrentProcessId();
    const Json commit={{"processId",pid},{"sceneId",disk.state.sceneId},
        {"generation",stateWireUnsigned(disk.state.generation)},{"runtimeId",stateWireUnsigned(preparedId)},
        {"sceneDigest",roundtripFileDigest(state)},{"catalogDigest",roundtripFileDigest(profile/L"library"/L"catalog.json")},
        {"assetManifestDigest",roundtripFileDigest(roundtripAssetDirectory(profile,fixture)/L"manifest.json")}};
    write(root/L"preset-roundtrip-commit.json",commit);
    operationResults.push_back({{"stage","verified durable preset"},{"commit",commit},
        {"asset",fixture.at("asset")},{"preset",fixture.at("preset")}});
}

void reopenPresetRoundtrip(const fs::path& root) {
    reportReady=fs::is_directory(profile_detail::ioPath(root));
    const auto fixture=Json::parse(bytes(root/L"preset-roundtrip-fixture.json"));
    const auto commit=Json::parse(bytes(root/L"preset-roundtrip-commit.json"));
    const auto profile=root/presetRoundtripProfile,state=profile/L"scene.bin";
    const auto catalog=profile/L"library"/L"catalog.json";
    const auto pid=GetCurrentProcessId();
    operationResults.push_back({{"stage","start cold USER process"},{"processId",pid},{"applyProcessId",commit.at("processId")}});
    check(pid!=commit.at("processId").get<DWORD>(),"cold run reopens the same profile in a separate process");
    const auto disk=loadProbeState(state);
    check(disk.found && SUCCEEDED(disk.code) && disk.state.sceneId==commit.at("sceneId").get<std::string>() &&
        disk.state.generation==stateUnsigned(commit.at("generation")),"cold native load reopens the committed scene and generation");
    const auto& current=disk.state;
    check(checkRoundtripScene(current,fixture,profile)==stateUnsigned(commit.at("runtimeId")),
        "cold scene preserves the committed object ID and values");
    checkRoundtripInstalled(profile,fixture);
    const auto manifest=roundtripAssetDirectory(profile,fixture)/L"manifest.json";

    LibraryService service(nullptr,0,profile,state);
    initialize(service);
    const std::string request="preset-roundtrip-cold-plan";
    const Json command={{"action","preset.planApply"},{"requestId",request},{"sceneId",current.sceneId},
        {"expectedGeneration",current.generation},{"id",fixture.at("preset").at("id")},{"devRevision",presetRoundtripRevision}};
    activeOperation={{"stage","plan exact installed preset after cold reopen"},{"command",command}};
    check(service.submit(command,current),"cold USER service admits the exact installed preset plan");
    const auto plan=next(service);
    recordWorkResult("cold exact preset plan",plan);
    check(plan.requestId==request && plan.terminal && !plan.durable && plan.committedRevision==0 &&
        SUCCEEDED(plan.result.code) && !plan.result.scene,
        "cold plan returns a read-only terminal result without an acknowledgement");
    const auto& summary=plan.result.diagnostics.at(0);
    const auto& placement=plan.result.diagnostics.at(1);
    check(summary.at("kind")=="preset-plan" && summary.at("applicablePlacements")==1 && summary.at("skippedPlacements")==0 &&
        !summary.at("requiresConfirmation").get<bool>() && summary.at("planToken").get_ref<const std::string&>().size()==64 &&
        placement.at("kind")=="preset-placement" && placement.at("assetId")==fixture.at("asset").at("assetId") &&
        placement.at("selectedRevision")==presetRoundtripRevision && placement.at("status")=="applicable",
        "the exact installed asset supplies the one applicable preset placement with zero skips");
    check(service.consume(request),"consume the cold read-only plan");
    check(commit.at("sceneDigest")==roundtripFileDigest(state) && commit.at("catalogDigest")==roundtripFileDigest(catalog) &&
        commit.at("assetManifestDigest")==roundtripFileDigest(manifest) &&
        fixture.at("presetArchiveDigest")==roundtripFileDigest(roundtripPresetArchive(profile,fixture)),
        "cold startup and planning leave committed scene, catalog and packages unchanged");
}
#endif
