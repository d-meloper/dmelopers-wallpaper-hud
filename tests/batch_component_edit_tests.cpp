#define HUD_NATIVE_EDIT_METRICS 1
#include <windows.h>
#include "native/domains/assets/asset_library.hpp"
#include "native/domains/assets/asset_script_state.hpp"
#include "native/domains/editor/batch_component_edit.hpp"
#include "native/domains/editor/object_component_edit.hpp"
#include "native/domains/scene/object_action.hpp"
#include "native/domains/persistence/probe_state.hpp"
#include "native_probe_host.hpp"
#include "probe_ui_helpers.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace {
using namespace hud;
int checks{},failures{};
void check(bool passed,const char* name) {
    ++checks;
    if (!passed) {++failures;std::cerr<<"FAIL: "<<name<<'\n';}
}
void require(bool passed,const char* name) {if (!passed) throw std::runtime_error(name);}
const SavedObject& object(const ProbeState& state,ObjectId id) {
    const auto found=std::find_if(state.objects.begin(),state.objects.end(),
        [id](const SavedObject& item){return item.id==id;});
    if (found==state.objects.end()) throw std::runtime_error("isolated object missing");
    return *found;
}
std::vector<char> bytes(const std::filesystem::path& path) {
    std::ifstream input(path,std::ios::binary);
    if (!input) throw std::runtime_error("isolated scene unavailable");
    return {std::istreambuf_iterator<char>(input),std::istreambuf_iterator<char>()};
}
BatchFieldPatch property(ProjectProperty field,ProjectPropertyValue value) {
    return BatchPatchField{ProjectPatchProperty{field,std::move(value)}};
}
struct Fixture {
    std::filesystem::path path;
    probe_test::NativeProbeHost host;
    explicit Fixture(std::filesystem::path scenePath,bool nativeApiOnly=false):path(std::move(scenePath)) {
        auto oldRoot=SceneObject::create(10);
        oldRoot.name=L"같은 이름 #42";oldRoot.object={100,100,1};oldRoot.object.position=ObjectPosition::Normal;
        oldRoot.basic.childSize=ChildSizeComponent{11,true,true,7,9};
        oldRoot.disabledComponents.insert(ComponentType::ChildSize);
        auto child=SceneObject::create(11);
        child.object={20,30,1.25};child.object.rotation=15;
        child.object.position=ObjectPosition::Normal;
        auto peer=SceneObject::create(12);
        peer.object={500,450,1};peer.object.position=ObjectPosition::Normal;
        auto newRoot=SceneObject::create(20);
        newRoot.name=L"같은 이름 #42";newRoot.object={300,250,1};
        newRoot.object.position=ObjectPosition::Topmost;
        newRoot.object.sortingLayer=SortingLayer::Inventory;
        auto firstText=SceneObject::create(40);firstText.basic.text=TextComponent{};
        firstText.object.position=ObjectPosition::Normal;
        auto secondText=SceneObject::create(41);secondText.basic.text=TextComponent{};
        secondText.object.position=ObjectPosition::Normal;
        auto item=SceneObject::createItem(50);
        item.object.position=ObjectPosition::Normal;
        item.basic.clickAction=makeObjectAction({20,ObjectActionMode::Toggle});
        auto clicker=SceneObject::create(70);
        clicker.basic.clickAction=makeObjectAction({10,ObjectActionMode::Toggle});
        clicker.object.position=ObjectPosition::Normal;
        auto plain=SceneObject::create(80);
        plain.object.position=ObjectPosition::Normal;
        plain.basic.childSize=ChildSizeComponent{0,true,false,7,0};
        ProbeState state;state.sceneId=newStateIdentity();state.generation=1;state.selectedId=10;
        std::vector<ObjectId> selected;
        for (const auto& value:{oldRoot,child,peer,newRoot,firstText,secondText,item,clicker,plain}) {
            state.objects.push_back(saveObject(value));
            selected.push_back(value.id);
            state.nextObjectId=std::max(state.nextObjectId,value.id+1);
        }
        state.links={{10,11}};
        require(SUCCEEDED(prepareSceneCandidate(state)),"prepare the current native batch fixture before asset registration");
        AssetLibrary library(path.parent_path());
        const auto saved=library.execute({{"action","asset.saveSelection"},{"name","Batch component API fixture"}},state,selected);
        if (FAILED(saved.code) || !saved.scene) std::cerr<<"NATIVE_BATCH_ASSET_SEED_FAILURE "<<
            static_cast<std::int32_t>(saved.code)<<' '<<saved.errorCode<<' '<<probe_test::utf8(saved.message)<<'\n';
        require(SUCCEEDED(saved.code) && saved.scene.has_value(),"create the isolated authoring asset before saving its workspace");
        state=*saved.scene;
        const auto asset=library.model().at("assets").back();
        const auto assetId=asset.at("id").get<std::string>();
        const auto& version=asset.at("revisions").back();
        asset_script::writeWorkspace(state,{{"version",asset_script::workspaceVersion()},{"assetId",assetId},
            {"scripts",asset_script::defaultDescriptors(state)}});
        asset_script::validateWorkspace(state,asset_script::readWorkspace(state));
        const auto catalogPath=path.parent_path()/L"library/catalog.json";
        {
            std::ifstream input(catalogPath,std::ios::binary);
            auto catalog=nlohmann::json::parse(input);
            input.close();
            catalog["studioWorkspace"]={{"kind","asset"},{"id",assetId},{"name","Batch component API fixture"},
                {"baseDevRevision",version.at("devRevision")},{"baselineHash",version.at("hash")}};
            std::ofstream output(catalogPath,std::ios::binary);
            output<<catalog.dump(2);output.flush();
            require(output.good(),"save isolated asset authoring catalog");
        }
        const auto seedCode=saveProbeState(path,state);
        if (FAILED(seedCode)) std::cerr<<"NATIVE_BATCH_SEED_FAILURE "<<static_cast<std::int32_t>(seedCode)<<'\n';
        require(SUCCEEDED(seedCode),"save isolated component scene");
        host.start(path,SW_HIDE,nativeApiOnly);
        const auto target=host.target(0);
        require(target.sceneId==state.sceneId && target.generation>=state.generation && target.objectId==0,
            "isolated asset fixture exposes its current scene and generation context");
    }
    ~Fixture() {host.close();}
    ProbeState patch(std::set<ObjectId> ids,std::vector<BatchFieldPatch> patches) {
        const ProjectEditRequest request{std::move(ids),ProjectBatchComponentEdit{BatchPatchFields{std::move(patches)}},host.target(0)};
        const auto result=host.edit(request);
        if (FAILED(result.code)) {
            auto diagnostic=nlohmann::json{{"hresult",static_cast<std::uint32_t>(result.code)},
                {"phase",static_cast<unsigned>(result.phase)},{"durable",result.durable},
                {"message",probe_test::utf8(result.message)},{"targets",request.targets},
                {"requestContext",{{"sceneId",request.context->sceneId},{"generation",request.context->generation},
                    {"epoch",request.context->epoch},{"objectId",request.context->objectId}}}};
            try {
                std::ifstream input(path.parent_path()/L"library"/L"catalog.json",std::ios::binary);
                if (input) diagnostic["fixtureWorkspace"]=nlohmann::json::parse(input).value("studioWorkspace",nlohmann::json(nullptr));
            } catch (...) {}
            std::cerr<<"NATIVE_BATCH_REJECT "<<diagnostic.dump()<<'\n';
        }
        require(SUCCEEDED(result.code),"native component batch accepted");
        const auto completed=host.completion(result.receipt);
        check(SUCCEEDED(completed.code) && completed.durable && completed.receipt.sameOwner(result.receipt),
            "component batch has its own durable receipt");
        return host.scene();
    }
    void reject(std::set<ObjectId> ids,std::vector<BatchFieldPatch> patches,const char* name) {
        const auto before=host.scene();
        const auto previous=bytes(path);
        const ProjectEditRequest request{std::move(ids),ProjectBatchComponentEdit{BatchPatchFields{std::move(patches)}},host.target(0)};
        const auto result=host.edit(request,probe_test::EditEffect::Unchanged);
        const auto after=host.scene();
        check(FAILED(result.code) && after.sceneId==before.sceneId && after.generation==before.generation &&
            bytes(path)==previous,name);
    }
};

void componentPasteWork() {
    ProbeState before;
    before.sceneId="component-paste-work";
    std::array<ObjectId,24> targets{};
    for (ObjectId id=1;id<=61;++id) {
        auto object=SceneObject::create(id);
        if (id==2) object.basic.childSize=ChildSizeComponent{3,true,true,7,9};
        if (id==3) object.basic.text=TextComponent{};
        if (id>=4 && id<28) {
            targets[id-4]=id;
            object.basic.rectangle.emplace();
            object.basic.animation.emplace();
            object.custom.item.emplace();
            if (id==8) {
                object.disabledComponents.insert(ComponentType::Item);
                object.disabledComponents.insert(ComponentType::Animation);
            }
            before.links.push_back({id==6?ObjectId{5}:ObjectId{1},id});
        }
        before.objects.push_back(saveObject(object));
    }
    before.links.push_back({2,3});
    require(SUCCEEDED(prepareSceneCandidate(before)),"settle the shared 61-object paste fixture");

    ItemComponent item;item.name=L"Shared tooltip name";
    item.tooltip=ItemTooltipOptions{true,2,3,0,18,8,true};
    AnimationComponent animation;
    AnimationEffect effect;effect.kind=AnimationEffectKind::Opacity;effect.from=0;effect.to=1;
    effect.transition={Ease::Out,50,300};
    AnimationClip clip;clip.effects.push_back(effect);
    animation.clips.emplace(AnimationTrigger::Show,std::move(clip));
    const std::array<std::pair<ComponentType,ComponentValue>,2> updates{{
        {ComponentType::Item,item},{ComponentType::Animation,animation}}};
    const auto original=before;
    auto mixed=targets;
    mixed.back()=61; // The last object exists and lacks both component types.
    for (const auto& [type,value]:updates) {
        const auto sequential=[&](const auto& ids,InteractiveEditMetrics& metrics) {
            InteractiveEditMetricScope measured(metrics);
            require(SUCCEEDED(validateSceneCandidate(before)),"validate the same input before sequential paste");
            auto candidate=before;
            for (const auto id:ids) {
                auto applied=editObjectComponent(candidate,id,type,ComponentOperation::Update,value);
                if (FAILED(applied.code)) return std::pair<HRESULT,ProbeState>{applied.code,{}};
                candidate=std::move(applied.candidate);
            }
            const auto prepared=type==ComponentType::Animation?
                validateSceneCandidate(candidate):prepareSceneCandidate(candidate);
            require(SUCCEEDED(prepared) && !SceneEditTransaction::sameSnapshot(before,candidate),
                "sequential paste produces a different and valid snapshot");
            return std::pair<HRESULT,ProbeState>{S_OK,std::move(candidate)};
        };
        const auto batch=[&](const auto& ids,InteractiveEditMetrics& metrics) {
            InteractiveEditMetricScope measured(metrics);
            return editComponentsBatch(before,ids,
                ProjectBatchComponentEdit{BatchPasteComponentProperties{type,value}});
        };
        InteractiveEditMetrics sequentialWork,batchWork;
        auto [priorCode,prior]=sequential(targets,sequentialWork);
        const auto applied=batch(targets,batchWork);
        require(SUCCEEDED(priorCode) && SUCCEEDED(applied.code),"both paste paths accept the 24 same-type objects");
        check(applied.changedIds==std::set<ObjectId>(targets.begin(),targets.end()) &&
            applied.candidate.nextObjectId==prior.nextObjectId &&
            SceneEditTransaction::sameSnapshot(prior,applied.candidate),
            "one candidate matches the sequential paste including hierarchy, disabled types and component data");
        check(sequentialWork.wholeSceneEncodes==28 && batchWork.wholeSceneEncodes==5,
            "paste of 24 existing components reduces complete scene encodes from 28 to 5");

        InteractiveEditMetrics sequentialFailureWork,batchFailureWork;
        const auto priorRejection=sequential(mixed,sequentialFailureWork).first;
        const auto rejected=batch(mixed,batchFailureWork);
        check(priorRejection==HRESULT_FROM_WIN32(ERROR_NOT_FOUND) && rejected.code==priorRejection &&
            rejected.candidate.objects.empty() && SceneEditTransaction::sameSnapshot(original,before),
            "a missing component on the last target rejects the entire candidate");
        check(sequentialFailureWork.wholeSceneEncodes==24 && batchFailureWork.wholeSceneEncodes==2,
            "the same rejected paste reduces complete scene encodes from 24 to 2");
        std::cout<<(type==ComponentType::Item?"Item":"Animation")<<" paste scene encodes: "
            <<sequentialWork.wholeSceneEncodes<<" to "<<batchWork.wholeSceneEncodes<<" (accepted), "
            <<sequentialFailureWork.wholeSceneEncodes<<" to "<<batchFailureWork.wholeSceneEncodes<<" (rejected)\n";
    }
}

void imageCopyChildSize() {
    auto source=SceneObject::createImage(1),target=SceneObject::createImage(2),child=SceneObject::create(3);
    source.basic.image->path=L"source.whasset";
    target.basic.image->path=L"target.whasset";
    target.basic.childSize=ChildSizeComponent{0,true,false,5,0};
    setObjectSize(source,100,50,true);setObjectSize(target,60,30,true);setObjectSize(child,40,30,true);
    ProbeState before;before.objects={saveObject(source),saveObject(target),saveObject(child)};before.links={{2,3}};
    require(SUCCEEDED(prepareSceneCandidate(before)),"prepare common-size copy fixture");
    const std::array<ObjectId,1> ids{2};
    const auto copied=copyImageComponent(before,1,ids,std::nullopt,false,true);
    check(SUCCEEDED(copied.code) && object(copied.candidate,2).transform.width==100 &&
        object(copied.candidate,2).basic.childSize==target.basic.childSize,
        "copying image size accepts a zero Child Size target and preserves axis settings");
    before.objects[1].basic.childSize->childId=3;
    require(SUCCEEDED(prepareSceneCandidate(before)),"settle the same fixture with an active width binding");
    const auto rejected=copyImageComponent(before,1,ids,std::nullopt,false,true);
    check(rejected.code==E_ACCESSDENIED && rejected.candidate.objects.empty() &&
        object(before,2).transform.width==45,"copying image size rejects a bound width without publishing a candidate");
}
}

int hoverLayoutEditsOnly() {
    using namespace hud;
    auto group=SceneObject::createGroup(8100);setObjectSize(group,80,80);
    group.custom.objectGroup->countX=2;
    group.custom.objectGroup->templateId=8101;
    group.custom.objectGroup->hoverLayout=SlotHoverLayoutSettings{2,0};
    auto first=SceneObject::createSlot(8101),second=SceneObject::createSlot(8102);
    first.custom.slot->cell=SlotGridCell{0,0};second.custom.slot->cell=SlotGridCell{1,0};
    group.custom.objectGroup->cells={{{0,0},8101},{{1,0},8102}};
    first.basic.hoverFeedback.emplace();second.basic.hoverFeedback.emplace();
    first.basic.hoverFeedback->pressScale=0.82;second.basic.hoverFeedback->pressScale=0.91;
    ProbeState state;state.sceneId=newStateIdentity();state.generation=1;state.nextObjectId=8103;
    state.objects={saveObject(group),saveObject(first),saveObject(second)};state.links={{8100,8101},{8100,8102}};
    // Establish the native grid/input/OIL invariants before asserting leaf-edit isolation.
    if (FAILED(prepareSceneCandidate(state))) throw std::runtime_error("prepare canonical hover-layout fixture");
    const std::array<ObjectId,1> groupIds{8100};
    const auto layout=editComponentsBatch(state,std::span<const ObjectId>(groupIds),
        ProjectBatchComponentEdit{BatchPatchFields{{property(ProjectProperty::GroupHoverRadius,std::uint64_t(4)),
            property(ProjectProperty::GroupHoverExtraSpacing,1.75)}}});
    check(SUCCEEDED(layout.code) && layout.candidate.objects.size()==3,"neighbor layout edits use the normal typed candidate path");
    if (FAILED(layout.code) || layout.candidate.objects.empty()) return 1;
    const auto& result=layout.candidate;
    check(result.objects[0].custom.objectGroup->hoverLayout==SlotHoverLayoutSettings{4,1.75} &&
        !result.objects[0].basic.animation && result.objects[0].transform==state.objects[0].transform &&
        result.links==state.links && result.nextObjectId==state.nextObjectId,
        "layout-only editing preserves grid geometry and IDs without synthesizing Animation");
    check(sameSavedObject(result.objects[1],state.objects[1]) && sameSavedObject(result.objects[2],state.objects[2]),
        "editing neighbor layout does not overwrite either slot's independent emphasis settings");
    const std::array<ObjectId,2> slotIds{8101,8102};
    const auto slots=editComponentsBatch(result,std::span<const ObjectId>(slotIds),
        ProjectBatchComponentEdit{BatchPatchFields{{property(ProjectProperty::HoverFeedbackScale,1.6),
            property(ProjectProperty::HoverFeedbackEnterDuration,250.0)}}});
    check(SUCCEEDED(slots.code) && slots.candidate.objects.size()==3,"slot emphasis reuses existing multi-selection fields");
    if (SUCCEEDED(slots.code) && !slots.candidate.objects.empty()) {
        const auto& values=slots.candidate.objects;
        check(values[1].basic.hoverFeedback->scale==1.6 && values[2].basic.hoverFeedback->scale==1.6 &&
            values[1].basic.hoverFeedback->enter.durationMs==250 && values[2].basic.hoverFeedback->enter.durationMs==250 &&
            values[1].basic.hoverFeedback->pressScale==0.82 && values[2].basic.hoverFeedback->pressScale==0.91 &&
            values[0].custom.objectGroup->hoverLayout==result.objects[0].custom.objectGroup->hoverLayout,
            "common hover edits retain per-slot press exceptions and the one row-layout owner");
    }
    const auto invalid=editComponentsBatch(state,std::span<const ObjectId>(groupIds),
        ProjectBatchComponentEdit{BatchPatchFields{{property(ProjectProperty::GroupHoverExtraSpacing,-1.0)}}});
    check(FAILED(invalid.code) && invalid.candidate.objects.empty(),"negative neighbor spacing rejects the complete candidate");
    auto absent=state;absent.objects[0].custom.objectGroup->hoverLayout.reset();
    const auto unconfigured=editComponentsBatch(absent,std::span<const ObjectId>(groupIds),
        ProjectBatchComponentEdit{BatchPatchFields{{property(ProjectProperty::GroupHoverRadius,std::uint64_t(3))}}});
    check(FAILED(unconfigured.code) && unconfigured.candidate.objects.empty() && !absent.objects[0].custom.objectGroup->hoverLayout,
        "a leaf edit does not silently enable a previously absent row policy");
    std::cout<<(failures?"FAILED":"PASS")<<": hover-layout edits, "<<checks<<" checks\n";
    return failures?1:0;
}

int wmain(int count,wchar_t** arguments) {
    if (count==2 && std::wstring_view(arguments[1])==L"--hover-layout-only") {
        try {return hoverLayoutEditsOnly();}
        catch (const std::exception& error) {std::cerr<<error.what()<<'\n';return 1;}
    }
    const bool nativeApiOnly=count==2 && std::wstring_view(arguments[1])==L"--native-api-only";
    if (count!=1 && !nativeApiOnly) {
        std::cerr<<"Usage: BatchComponentEditTests [--native-api-only]\n";
        return 2;
    }
    try {
        componentPasteWork();
        imageCopyChildSize();
        std::wstring module(512,L'\0');
        for (;;) {
            const auto length=GetModuleFileNameW(nullptr,module.data(),static_cast<DWORD>(module.size()));
            require(length>0 && module.size()<32768,"isolated test executable path");
            if (length<module.size()) {module.resize(length);break;}
            module.resize(module.size()*2);
        }
        const auto root=std::filesystem::path(module).parent_path()/
            (L"batch-component-test-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64()));
        std::filesystem::create_directories(root);
        ProbeState barCandidate;
        barCandidate.objects.push_back(saveObject(SceneObject::create(1)));
        const auto barEdit=editObjectComponent(barCandidate,1,ComponentType::IndicatorBar,ComponentOperation::Add);
        check(SUCCEEDED(barEdit.code) && barEdit.candidate.objects.size()==1 &&
            barEdit.candidate.objects[0].basic.animation &&
            barEdit.candidate.objects[0].basic.animation->value.durationMs==1000,
            "new indicator bar value transition keeps its one-second duration in milliseconds");
        ProbeState groupCandidate;
        auto groupBase=SceneObject::create(2);
        groupBase.object.leftClickAllowed=true;
        groupBase.object.dragAllowed=false;
        groupBase.object.rightClickAllowed=false;
        groupBase.object.dragEnabled=false;
        groupCandidate.objects.push_back(saveObject(groupBase));
        const auto groupAdd=editObjectComponent(groupCandidate,2,ComponentType::ObjectGroup,ComponentOperation::Add);
        require(SUCCEEDED(groupAdd.code),"ObjectGroup component adds in isolated candidate");
        const auto& groupDefaults=object(groupAdd.candidate,2).transform;
        check(!groupDefaults.leftClickAllowed && !groupDefaults.dragAllowed && !groupDefaults.rightClickAllowed &&
            !groupDefaults.dragEnabled,"new ObjectGroup starts with all pointer permissions off without enabling movement");
        auto customizedGroup=groupAdd.candidate;
        customizedGroup.objects.front().transform.leftClickAllowed=true;
        customizedGroup.objects.front().transform.dragAllowed=false;
        customizedGroup.objects.front().transform.rightClickAllowed=false;
        const auto groupDisable=editObjectComponent(customizedGroup,2,ComponentType::ObjectGroup,ComponentOperation::SetEnabled,false);
        require(SUCCEEDED(groupDisable.code),"ObjectGroup component disables in isolated candidate");
        const auto groupEnable=editObjectComponent(groupDisable.candidate,2,ComponentType::ObjectGroup,ComponentOperation::SetEnabled,true);
        require(SUCCEEDED(groupEnable.code),"ObjectGroup component re-enables in isolated candidate");
        const auto& retainedGroup=object(groupEnable.candidate,2).transform;
        check(retainedGroup.leftClickAllowed && !retainedGroup.dragAllowed && !retainedGroup.rightClickAllowed &&
            !retainedGroup.dragEnabled,"re-enabling ObjectGroup preserves edited input permissions and movement state");
        const auto groupRemove=editObjectComponent(groupEnable.candidate,2,ComponentType::ObjectGroup,ComponentOperation::Remove);
        require(SUCCEEDED(groupRemove.code),"ObjectGroup component removes in isolated candidate");
        const auto& removedGroup=object(groupRemove.candidate,2).transform;
        check(removedGroup.leftClickAllowed && !removedGroup.dragAllowed && !removedGroup.rightClickAllowed &&
            !removedGroup.dragEnabled,
            "removing ObjectGroup does not reset the object's input properties");
        Fixture fixture(root/L"state.bin",nativeApiOnly);
        if (!nativeApiOnly) {
            fixture.host.inspect(20);
            check(probe_test::detailObject(fixture.host.controls())==20 &&
                probe_test::objectInfo(fixture.host.controls()).find(L"ID: 20")!=std::wstring::npos,
                "inspection and copyable properties keep the stable TreeView ID when names contain #");
        } else {
            std::cout<<"SKIP: TreeView and object-properties UI interaction in native-api-only mode\n";
        }

        auto inputSaved=fixture.patch({80},{property(ProjectProperty::LeftClickAllowed,false),
            property(ProjectProperty::DragAllowed,false),property(ProjectProperty::RightClickAllowed,true),
            property(ProjectProperty::DragEnabled,false)});
        check(!object(inputSaved,80).transform.leftClickAllowed && !object(inputSaved,80).transform.dragAllowed &&
            object(inputSaved,80).transform.rightClickAllowed && !object(inputSaved,80).transform.dragEnabled,
            "one durable batch stores three input permissions independently from movement activation");
        inputSaved=fixture.patch({80},{property(ProjectProperty::LeftClickAllowed,true)});
        check(object(inputSaved,80).transform.leftClickAllowed && !object(inputSaved,80).transform.dragAllowed &&
            object(inputSaved,80).transform.rightClickAllowed && !object(inputSaved,80).transform.dragEnabled,
            "editing one input permission preserves the other permissions and movement activation");
        const auto undoInput=fixture.host.edit(ProjectEditRequest{{},ProjectUndo{},fixture.host.target(0)});
        require(SUCCEEDED(undoInput.code),"permission patch undo accepted");
        require(SUCCEEDED(fixture.host.completion(undoInput.receipt).code),"permission patch undo completed");
        check(!object(fixture.host.scene(),80).transform.leftClickAllowed &&
            !object(fixture.host.scene(),80).transform.dragAllowed,
            "Undo restores only the changed input permission");
        const auto redoInput=fixture.host.edit(ProjectEditRequest{{},ProjectRedo{},fixture.host.target(0)});
        require(SUCCEEDED(redoInput.code),"permission patch redo accepted");
        require(SUCCEEDED(fixture.host.completion(redoInput.receipt).code),"permission patch redo completed");
        check(object(fixture.host.scene(),80).transform.leftClickAllowed &&
            !object(fixture.host.scene(),80).transform.dragAllowed,
            "Redo restores the permission without broadening other input permissions");

        const auto coverage=fixture.host.edit(ProjectEditRequest{{80},
            ProjectPatchProperty{ProjectProperty::TransparentClickThrough,false},fixture.host.target(80)});
        require(SUCCEEDED(coverage.code) && SUCCEEDED(fixture.host.completion(coverage.receipt).code),
            "Studio property saves the new coverage setting");
        check(!object(fixture.host.scene(),80).transform.transparentClickThrough,
            "the committed object uses rectangular coverage");
        const auto undoCoverage=fixture.host.edit(ProjectEditRequest{{},ProjectUndo{},fixture.host.target(0)});
        require(SUCCEEDED(undoCoverage.code) && SUCCEEDED(fixture.host.completion(undoCoverage.receipt).code),
            "coverage setting supports native Undo");
        check(object(fixture.host.scene(),80).transform.transparentClickThrough,"Undo restores alpha coverage");
        fixture.patch({80},{property(ProjectProperty::TransparentClickThrough,false)});

        const auto beforeMove=fixture.host.scene();
        const std::vector<ObjectId> childId{11};
        const auto movePreview=editComponentsBatch(beforeMove,std::span<const ObjectId>(childId),
            ProjectBatchComponentEdit{BatchPatchFields{{property(ProjectProperty::Parents,std::vector<ObjectId>{20})}}});
        check(SUCCEEDED(movePreview.code) && movePreview.changedIds.contains(10) &&
            movePreview.changedIds.contains(11) && movePreview.changedIds.contains(20),
            "reparent change set includes both graph endpoints and the moved child");
        auto saved=fixture.patch({11},{property(ProjectProperty::Parents,std::vector<ObjectId>{20})});
        const auto& moved=object(saved,11);
        check(std::find(saved.links.begin(),saved.links.end(),ObjectLink{20,11})!=saved.links.end() &&
            std::abs(moved.transform.x+180)<0.001 && std::abs(moved.transform.y+120)<0.001 &&
            std::abs(moved.transform.scale-1.25)<0.001 && std::abs(moved.transform.rotation-15)<0.001 &&
            moved.transform.position==ObjectPosition::Topmost && moved.transform.sortingLayer==SortingLayer::Inventory,
            "reparent keeps world pose and adopts new parent's display band and layer");
        const auto& detached=object(saved,10);
        const auto& beforeDetach=object(beforeMove,10).transform;
        check(detached.basic.childSize==ChildSizeComponent{0,true,true,7,9} &&
            !detached.componentEnabled(ComponentType::ChildSize) &&
            detached.transform.width==beforeDetach.width && detached.transform.height==beforeDetach.height,
            "reparent clears only the Child Size target and keeps its disabled state, settings and last box");
        check(object(saved,80).basic.childSize==ChildSizeComponent{0,true,false,7,0},
            "reparent leaves an unrelated unconfigured Child Size binding attached");
        fixture.reject({10,20},{property(ProjectProperty::Children,std::vector<ObjectId>{11})},
            "nonempty children assignment cannot target multiple parents");

        saved=fixture.patch({40,41},{property(ProjectProperty::Width,180.0),property(ProjectProperty::Height,70.0)});
        check(object(saved,40).basic.text && object(saved,41).basic.text &&
            object(saved,40).basic.text->sizeMode==TextSizeMode::Fixed && object(saved,41).basic.text->sizeMode==TextSizeMode::Fixed &&
            object(saved,40).basic.text->width==180 && object(saved,40).basic.text->height==70 &&
            object(saved,41).transform.width==180 && object(saved,41).transform.height==70,
            "common text size patch activates Fixed mode and mirrors text geometry");
        saved=fixture.patch({40,41},{BatchPatchText{{TextProperty::Width,200.0}},
            BatchPatchText{{TextProperty::Height,90.0}}});
        check(object(saved,40).basic.text->width==200 && object(saved,40).transform.width==200 &&
            object(saved,41).basic.text->height==90 && object(saved,41).transform.height==90,
            "text component size patches mirror common object size");
        saved=fixture.patch({40,41},{BatchPatchText{{TextProperty::SizeMode,std::uint32_t(0)}}});
        check(object(saved,40).basic.text->sizeMode==TextSizeMode::Automatic &&
            object(saved,41).basic.text->sizeMode==TextSizeMode::Automatic,
            "text size mode patch applies to every selected text component");
        saved=fixture.patch({40,41},{BatchPatchText{{TextProperty::SizeMode,std::uint32_t(1)}}});
        check(object(saved,40).basic.text->sizeMode==TextSizeMode::Fixed &&
            object(saved,40).basic.text->width==object(saved,40).transform.width &&
            object(saved,41).basic.text->height==object(saved,41).transform.height,
            "Fixed text mode maintains common size mirrors");

        saved=fixture.patch({50},{property(ProjectProperty::ClickPath,std::wstring(L"hud-object://toggle/10"))});
        const auto& action=object(saved,50).basic.clickAction;
        check(action && action->type==LaunchType::Object &&
            parseObjectAction(action->path) && parseObjectAction(action->path)->id==10,
            "item click action path retains its explicitly selected Object launch type");
        fixture.reject({70},{property(ProjectProperty::ClickPath,std::wstring(L"hud-object://toggle/9999"))},
            "click action rejects missing object target without a durable write");
        fixture.reject({70},{property(ProjectProperty::ClickPath,std::wstring(L"hud-object://toggle/invalid"))},
            "click action rejects malformed object target without a durable write");

        saved=fixture.patch({80},{property(ProjectProperty::Outline,true)});
        check(object(saved,80).basic.outline && object(saved,80).basic.outline->enabled &&
            !object(saved,80).basic.image && !object(saved,80).custom.objectGroup,
            "outline attaches without synthesizing image or object group components");
        saved=fixture.patch({80},{property(ProjectProperty::UpdateMs,std::int64_t(250))});
        check(object(saved,80).transform.updateMs==250,
            "object UpdateMs persists through native batch edit");
        fixture.reject({80},{property(ProjectProperty::UpdateMs,
            std::int64_t(maxObjectUpdateMs)+1)},
            "object UpdateMs rejects values beyond one day without a durable write");
        fixture.reject({80},{property(ProjectProperty::UpdateMs,
            std::numeric_limits<std::int64_t>::max())},
            "object UpdateMs rejects narrowing overflow without a durable write");
        const auto beforeDuplicate=fixture.host.scene();
        std::set<ObjectId> previousIds;
        for (const auto& value:beforeDuplicate.objects) previousIds.insert(value.id);
        const auto sourceInput=object(beforeDuplicate,80).transform;
        const auto duplicated=fixture.host.edit(ProjectEditRequest{{80},ProjectDuplicateObject{},fixture.host.target(80)});
        require(SUCCEEDED(duplicated.code),"duplicate existing explicitly permitted object through actual native API");
        const auto afterDuplicate=fixture.host.scene();
        std::optional<ObjectId> duplicateId;
        for (const auto& value:afterDuplicate.objects) if (!previousIds.contains(value.id)) {
            require(!duplicateId,"one source object creates exactly one duplicate");duplicateId=value.id;
        }
        require(duplicateId.has_value(),"native duplicate exposes its fresh object ID");
        const auto& copiedInput=object(afterDuplicate,*duplicateId).transform;
        check(copiedInput.leftClickAllowed==sourceInput.leftClickAllowed &&
            copiedInput.dragAllowed==sourceInput.dragAllowed && copiedInput.rightClickAllowed==sourceInput.rightClickAllowed &&
            copiedInput.dragEnabled==sourceInput.dragEnabled && copiedInput.hoverEnabled==sourceInput.hoverEnabled &&
            !copiedInput.transparentClickThrough,
            "new blank-object defaults do not overwrite copied explicit input and activation values");
        auto retainedSource=object(afterDuplicate,80).transform;
        for (const auto& previous:beforeDuplicate.objects) if (previous.id!=80 &&
            previous.transform.position==sourceInput.position && previous.transform.sortingLayer==sourceInput.sortingLayer) {
            const auto beforeOrder=std::pair{previous.transform.loadOrder,previous.id};
            const auto afterOrder=std::pair{object(afterDuplicate,previous.id).transform.loadOrder,previous.id};
            check((beforeOrder<std::pair{sourceInput.loadOrder,ObjectId{80}})==
                (afterOrder<std::pair{retainedSource.loadOrder,ObjectId{80}}),"duplicating preserves the source's relative paint order");
        }
        if (retainedSource.loadOrder!=sourceInput.loadOrder)
            std::cout<<"Managed duplicate order key: "<<sourceInput.loadOrder<<" to "<<retainedSource.loadOrder<<'\n';
        retainedSource.loadOrder=sourceInput.loadOrder;
        check(retainedSource==sourceInput,"duplicating preserves the source's transform and permissions");
        check(object(afterDuplicate,*duplicateId).basic.childSize==ChildSizeComponent{0,true,false,7,0},
            "duplicating an object with an unconfigured Child Size binding preserves its settings");
        const auto linked=fixture.host.edit(ProjectEditRequest{{20},ProjectEditComponent{
            ComponentType::ChildSize,ComponentOperation::Add,ChildSizeComponent{11,true,false,5,0}},
            fixture.host.target(20)});
        require(SUCCEEDED(linked.code),"add Child Size to the live parent before reparenting");
        const auto beforeLiveMove=fixture.host.scene();
        const auto liveMoved=fixture.host.edit(ProjectEditRequest{{11},
            ProjectPatchProperty{ProjectProperty::Parents,std::vector<ObjectId>{10}},fixture.host.target(11)});
        require(SUCCEEDED(liveMoved.code),"typed live reparenting accepts the detached Child Size parent");
        const auto afterLiveMove=fixture.host.scene();
        const auto& liveDetached=object(afterLiveMove,20);
        check(liveDetached.basic.childSize==ChildSizeComponent{0,true,false,5,0} &&
            liveDetached.transform.width==object(beforeLiveMove,20).transform.width &&
            liveDetached.transform.height==object(beforeLiveMove,20).transform.height,
            "live graph edit clears only the outgoing Child Size reference and preserves the last parent box");
        const auto width=liveDetached.transform.width+9;
        const auto height=liveDetached.transform.height+5;
        const auto resized=fixture.host.edit(ProjectEditRequest{{20},ProjectSetObjectSize{width,height},fixture.host.target(20)});
        require(SUCCEEDED(resized.code),"the native size command accepts a dormant binding");
        const auto batchResized=fixture.patch({20},{property(ProjectProperty::Width,width+11)});
        check(object(batchResized,20).transform.width==width+11 && object(batchResized,20).transform.height==height &&
            object(batchResized,20).basic.childSize==ChildSizeComponent{0,true,false,5,0},
            "manual size commands leave detached axis settings intact");
        const auto hidden=fixture.host.edit(ProjectEditRequest{{20},ProjectSetActive{false},fixture.host.target(20)});
        require(SUCCEEDED(hidden.code),"deactivate the parent before isolated fixed visual edits");
        RectangleComponent rectangle;
        const auto attachRectangle=fixture.host.edit(ProjectEditRequest{{20},ProjectSetRectangle{rectangle},fixture.host.target(20)});
        require(SUCCEEDED(attachRectangle.code),"attach a Rectangle to the inactive parent");
        const auto attached=fixture.host.scene();
        rectangle=*object(attached,20).basic.rectangle;
        rectangle.width=width+13;
        const auto resizedRectangle=fixture.host.edit(ProjectEditRequest{{20},ProjectSetRectangle{rectangle},fixture.host.target(20)});
        require(SUCCEEDED(resizedRectangle.code),"a dormant binding allows a fixed Rectangle width edit");
        const auto rectScene=fixture.host.scene();
        check(object(rectScene,20).transform.width==rectangle.width,"Rectangle width updates the existing common box");
        TextComponent text;text.sizeMode=TextSizeMode::Fixed;text.width=width+15;text.height=height;
        const auto resizedText=fixture.host.edit(ProjectEditRequest{{20},ProjectSetText{text},fixture.host.target(20)});
        require(SUCCEEDED(resizedText.code),"a dormant binding allows a fixed Text width edit");
        check(object(fixture.host.scene(),20).transform.width==text.width,"fixed Text width updates the existing common box");
        text.sizeMode=TextSizeMode::Automatic;
        const auto rejectedAuto=fixture.host.edit(ProjectEditRequest{{20},ProjectSetText{text},fixture.host.target(20)},
            probe_test::EditEffect::Unchanged);
        check(FAILED(rejectedAuto.code),"automatic Text still conflicts with a configured Child Size component");
        const auto dormant=loadProbeState(fixture.path);
        check(dormant.found && SUCCEEDED(dormant.code) &&
            object(dormant.state,20).basic.childSize==ChildSizeComponent{0,true,false,5,0},
            "cold read retains the dormant binding before reconnecting it");
        const auto movedBack=fixture.host.edit(ProjectEditRequest{{11},
            ProjectPatchProperty{ProjectProperty::Parents,std::vector<ObjectId>{20}},fixture.host.target(11)});
        require(SUCCEEDED(movedBack.code),"restore the direct child before reconnecting Child Size");
        const auto reconnected=fixture.host.edit(ProjectEditRequest{{20},ProjectSetChildSize{ChildSizeComponent{11,true,false,5,0}},
            fixture.host.target(20)});
        require(SUCCEEDED(reconnected.code),"reconnect the previous Child Size target");
        const auto afterReconnect=fixture.host.scene();
        const auto boundWidth=object(afterReconnect,11).transform.width+5;
        check(object(afterReconnect,20).transform.width==boundWidth && object(afterReconnect,20).transform.height==height,
            "reconnecting derives the linked width and keeps the unlinked height");
        const auto rejectedResize=fixture.host.edit(ProjectEditRequest{{20},ProjectSetObjectSize{boundWidth+3,height},
            fixture.host.target(20)},probe_test::EditEffect::Unchanged);
        check(FAILED(rejectedResize.code),"the native size command rejects a change to the bound width");
        const auto boundScene=fixture.host.scene();
        rectangle=*object(boundScene,20).basic.rectangle;rectangle.width=boundWidth+5;
        text=*object(boundScene,20).basic.text;text.width=boundWidth+6;
        const auto rejectedRectangle=fixture.host.edit(ProjectEditRequest{{20},ProjectSetRectangle{rectangle},fixture.host.target(20)},
            probe_test::EditEffect::Unchanged);
        const auto rejectedText=fixture.host.edit(ProjectEditRequest{{20},ProjectSetText{text},fixture.host.target(20)},
            probe_test::EditEffect::Unchanged);
        check(FAILED(rejectedRectangle.code) && FAILED(rejectedText.code),"Rectangle and fixed Text still reject a bound width edit");
        fixture.reject({20},{property(ProjectProperty::Width,boundWidth+7)},"batch sizing rejects a change to the bound width");
        const auto unboundHeight=fixture.patch({20},{property(ProjectProperty::Height,height+8)});
        check(object(unboundHeight,20).transform.width==boundWidth && object(unboundHeight,20).transform.height==height+8,
            "batch sizing still accepts changes to the unbound axis");
        check(fixture.host.close(),"isolated native batch fixture closes normally");
        const auto reloaded=loadProbeState(fixture.path);
        require(SUCCEEDED(reloaded.code) && reloaded.found,"new-format permission scene reloads");
        const auto& retainedInput=object(reloaded.state,80).transform;
        check(retainedInput.leftClickAllowed && !retainedInput.dragAllowed && retainedInput.rightClickAllowed &&
            !retainedInput.dragEnabled,"save and restart preserve each input permission and movement activation");
        const auto& retainedCopy=object(reloaded.state,*duplicateId).transform;
        check(retainedCopy.leftClickAllowed==sourceInput.leftClickAllowed && retainedCopy.dragAllowed==sourceInput.dragAllowed &&
            retainedCopy.rightClickAllowed==sourceInput.rightClickAllowed && retainedCopy.dragEnabled==sourceInput.dragEnabled &&
            retainedCopy.hoverEnabled==sourceInput.hoverEnabled && !retainedCopy.transparentClickThrough &&
            !retainedInput.transparentClickThrough,
            "native duplicate retains the copied input values through durable save and cold read");
        const auto& reloadedDetached=object(reloaded.state,10);
        check(reloadedDetached.basic.childSize==ChildSizeComponent{0,true,true,7,9} &&
            !reloadedDetached.componentEnabled(ComponentType::ChildSize) &&
            object(reloaded.state,20).basic.childSize==ChildSizeComponent{11,true,false,5,0} &&
            object(reloaded.state,20).transform.height==height+8 &&
            object(reloaded.state,*duplicateId).basic.childSize==ChildSizeComponent{0,true,false,7,0},
            "cold read retains detached, copied and reconnected Child Size settings");
    } catch (HRESULT code) {
        ++checks;++failures;std::cerr<<"FAIL: unexpected native component HRESULT "<<static_cast<std::int32_t>(code)<<'\n';
    } catch (const std::exception& error) {check(false,error.what());}
      catch (...) {check(false,"unexpected native component fixture failure");}
    std::cout<<(failures?"FAILED":"PASS")<<": "<<checks<<
        (nativeApiOnly?" batch component edit native API checks\n":" batch component edit checks\n");
    return failures?1:0;
}
