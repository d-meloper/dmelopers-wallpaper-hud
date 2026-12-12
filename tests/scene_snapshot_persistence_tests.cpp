#include <windows.h>
#include "native/domains/editor/edit_mode_prefab.hpp"
#include "native/domains/editor/editor_resize_handles.hpp"
#include "native/gallery_scene.hpp"
#include "native/domains/editor/object_group_edit.hpp"
#include "native/domains/persistence/scene_snapshot.hpp"
#include "native/domains/persistence/persistence_system.hpp"
#include "native/domains/editor/scene_edit_system.hpp"
#include "native/domains/editor/scene_resize_gesture.hpp"
#include "native/domains/editor/scene_rotation_gesture.hpp"
#include "native/domains/editor/scene_transform_edit.hpp"
#include "native/domains/editor/user_edit_geometry.hpp"
#include "native/logging_system.hpp"
#include "native/profile_transaction.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <thread>

namespace {
using namespace hud;
using namespace std::chrono_literals;
int checks{},failures{};
void check(bool value,const char* name) {
    ++checks;
    if (!value) { ++failures; std::cerr<<"FAIL: "<<name<<'\n'; }
}
template<class Predicate> void waitFor(Predicate&& predicate) {
    const auto deadline=std::chrono::steady_clock::now()+8s;
    while (!predicate()) {
        if (std::chrono::steady_clock::now()>deadline) throw std::runtime_error("isolated worker deadline");
        std::this_thread::sleep_for(2ms);
    }
}
ProbeStateSave waitSave(PersistenceSystem& store,std::uint64_t sequence) {
    std::optional<ProbeStateSave> result;
    waitFor([&] {
        while (auto value=store.takeSave()) if (value->sequence==sequence) result=std::move(value);
        return result.has_value();
    });
    return *result;
}
ProbeState scene() {
    ProbeState state;
    state.sceneId=newStateIdentity(); state.generation=7; state.nextObjectId=131;
    state.selectedHighlight=1;
    state.responsiveLayout=ResponsiveLayout{1920,1080};
    for (ObjectId id=1;id<=130;++id) {
        SavedObject object; object.id=id; object.name=L"객체 😶";
        object.transform.x=double(id); object.transform.loadOrder=static_cast<std::int64_t>(id);
        object.basic.rectangle.emplace();
        state.objects.push_back(std::move(object));
    }
    state.links.push_back({1,2});
    state.links.push_back({3,4});
    state.libraryMetadata=R"({"version":2,"instances":[{"id":"one","elements":{"1":1},"baseline":{"longImmutableBody":"unchanged"},"userOverrides":{"enabled":true}},{"id":"two","elements":{"2":2},"controlOverrides":{"scale":{"defaultValue":1.0}}}]})";
    return state;
}
void checkSize(const SceneSnapshot::Ref& snapshot,const char* name) {
    std::vector<unsigned char> bytes;
    check(SUCCEEDED(encodeProbeState(snapshot->materialize(),bytes)) && bytes.size()==snapshot->serializedBytes(),name);
}
void gallerySelectionMetadata(const std::filesystem::path& root) {
    using nlohmann::json;
    const auto original=scene();
    const auto accepted=SceneSnapshot::fromState(original);
    const json layer={{"images",json::object()},{"geometry",json::object()}};
    const auto added=accepted->withPersonalGallery(layer,8);
    ProbeState standalone;
    standalone.sceneId=newStateIdentity();
    const auto empty=SceneSnapshot::fromState(standalone)->withPersonalGallery(layer,1);
    checkSize(added,"adding the gallery layer accounts for exactly one new metadata member");
    checkSize(empty,"adding the gallery layer initializes empty metadata with the native disk budget");

    auto nextLayer=layer;
    auto updated=*accepted->object(1);
    updated.basic.image.emplace().path=L"retained.png";
    gallery_scene::recordLayer(nextLayer,{updated},{1},
        {{"galleryKey","gallery-test:images/retained.png"},{"galleryAssetId","gallery-test"}},
        [&](ObjectId id){return accepted->object(id);});
    const auto replacement=added->withPersonalGallery(nextLayer,9);
    checkSize(replacement,"replacing the gallery layer accounts for the previous member once");
    check(replacement->instance("one")==accepted->instance("one") &&
        replacement->instanceOptions("one")==accepted->instanceOptions("one") &&
        replacement->pageIdentity(0)==accepted->pageIdentity(0),
        "replacing the gallery layer reuses scene objects and preset instance data");
    const auto path=root/L"gallery-selection-metadata"/L"scene.bin";
    std::filesystem::create_directories(path.parent_path());
    check(SUCCEEDED(saveProbeState(path,replacement->materialize())),"save the replaced gallery layer");
    const auto loaded=loadProbeState(path);
    check(SUCCEEDED(loaded.code) && loaded.found && loaded.state.libraryMetadata==replacement->libraryMetadata(),
        "the gallery layer and untouched preset data survive reopening");
}
void galleryVisualPersistence(const std::filesystem::path& root) {
    using nlohmann::json;
    const auto state=scene();
    const auto accepted=SceneSnapshot::fromState(state);
    const std::string entry="gallery-test:images/retained.png";
    const std::string digest(64,'a');
    const std::wstring key(digest.begin(),digest.end());
    const std::wstring unowned(64,L'b');
    const ImageVisualTransform expected{2,-1,0};
    auto metadata=accepted->metadataRoot();
    check(gallery_scene::recordVisualKey(metadata,entry,digest,true),"first gallery adjustment adds the retention key");
    bool rejectedSplitMetadata=false;
    try {
        accepted->patch({},metadata.dump(),accepted->generation()+1);
    } catch (HRESULT error) {
        rejectedSplitMetadata=error==E_INVALIDARG;
    }
    check(rejectedSplitMetadata,"the old gallery edit submitted split metadata and failed as an invalid argument");
    const auto generation=accepted->generation()+1;
    const auto adjusted=accepted->patch({},accepted->serializeLibraryMetadata(std::move(metadata)),generation)
        ->withImageVisuals({{key,expected}},generation);
    check(adjusted->imageVisuals().at(key)==expected,"adjustment takes effect in the accepted snapshot");
    checkSize(adjusted,"gallery adjustment preserves accurate snapshot size accounting");
    const auto path=root/L"gallery-adjustment"/L"scene.bin";
    std::filesystem::create_directories(path.parent_path());
    auto candidate=adjusted->materialize();
    candidate.imageVisuals.emplace(unowned,ImageVisualTransform{0,0,0.5});
    check(SUCCEEDED(saveProbeState(path,candidate)),"save a zero-scale adjustment for an unassigned gallery image");
    const auto loaded=loadProbeState(path);
    check(SUCCEEDED(loaded.code) && loaded.found && loaded.state.imageVisuals==ImageVisualMap{{key,expected}},
        "zero scale and the gallery-owned key survive reload while an unowned adjustment is pruned");
    const auto persisted=json::parse(loaded.state.libraryMetadata);
    check(persisted.at("instances")==json::parse(state.libraryMetadata).at("instances"),
        "gallery adjustment preserves preset instances and their options across reload");

    auto subsequent=adjusted->metadataRoot();
    check(gallery_scene::visualKeyRecorded(adjusted->metadataRoot(),entry,digest) &&
        !gallery_scene::recordVisualKey(subsequent,entry,digest,true) && subsequent==adjusted->metadataRoot(),
        "continuous adjustments recognize the existing retention key without rewriting metadata");
    check(gallery_scene::recordVisualKey(subsequent,entry,digest,false) &&
        !subsequent.at(personalGalleryMetadataKey).contains("visualKeys"),
        "resetting an adjustment removes the retention key");

    const auto standalone=SceneSnapshot::fromState(ProbeState{});
    auto standaloneMetadata=standalone->metadataRoot();
    check(gallery_scene::recordVisualKey(standaloneMetadata,entry,digest,true) &&
        json::parse(standalone->serializeLibraryMetadata(std::move(standaloneMetadata))).at("instances")==json::array(),
        "an adjustment in a standalone scene serializes a valid empty instance list");
}
void galleryNineSlicePersistence(const std::filesystem::path& root) {
    using nlohmann::json;
    auto state=scene();
    auto& slot=state.objects.front();
    slot.custom.slot.emplace();
    slot.basic.image.emplace();
    slot.basic.image->path=std::wstring(64,L'a')+L".whasset";
    const auto base=slot;
    slot.basic.image->path=std::wstring(64,L'b')+L".whasset";
    slot.basic.image->nineSlice={true,12,10,12,10,1.0,ImageNineSliceBorderMode::FitShorterAxis};
    auto metadata=json::parse(state.libraryMetadata);
    const auto instances=metadata.at("instances");
    gallery_scene::record(metadata,{slot},{slot.id},
        {{"galleryKey","density-test:images/bubble.png"},{"galleryAssetId","density-test"}},
        [&](ObjectId) {return &base;});
    state.libraryMetadata=metadata.dump();
    auto accepted=SceneSnapshot::fromState(state);
    for (const double density:{0.5,0.0,2.0}) {
        const auto* previous=accepted->object(slot.id);
        auto replacement=*previous;
        auto& slice=replacement.basic.image->nineSlice;
        check(applyImageNineSlicePatch(slice,{ImageNineSliceProperty::BorderDensity,density}),
            "slot density accepts a bounded tenth");
        auto update=gallery_scene::libraryMetadataWithUpdatedNineSlice(*accepted,*previous,slice);
        check(update.has_value(),"gallery selection tracks the updated nine-slice overlay");
        if (!update) return;
        try {
            accepted=accepted->patch({replacement},std::move(update),accepted->generation()+1);
        } catch (HRESULT error) {
            std::cerr<<"gallery density candidate HRESULT 0x"<<std::hex<<static_cast<unsigned>(error)<<std::dec<<'\n';
            check(false,"slot density applies to the accepted snapshot");
            return;
        }
        check(accepted->object(slot.id)->basic.image->nineSlice==slice,
            "slot density reaches the accepted object");
        const auto choice=gallery_scene::selection(accepted->metadataRoot(),slot.id);
        check(choice && resource_data::readNineSlice(choice->at("appliedNineSlice"))==slice &&
            resource_data::readNineSlice(choice->at("baseNineSlice"))==base.basic.image->nineSlice,
            "density changes the gallery overlay while retaining the original underlay");
    }
    const auto path=root/L"gallery-nine-slice"/L"scene.bin";
    std::filesystem::create_directories(path.parent_path());
    check(SUCCEEDED(saveProbeState(path,accepted->materialize())),"save the slot density with its gallery selection");
    const auto reloaded=loadProbeState(path);
    check(SUCCEEDED(reloaded.code) && reloaded.found &&
        reloaded.state.objects.front().basic.image->nineSlice==accepted->object(slot.id)->basic.image->nineSlice &&
        json::parse(reloaded.state.libraryMetadata).at("instances")==instances,
        "reload preserves the applied density, border mode and source cuts, and all instance options");
}
void galleryVisualProjection() {
    SceneManager scene;
    ObjectGraph graph;
    std::vector<SceneObject> objects;
    const std::wstring imageKey(64,L'a'),otherKey(64,L'b'),unusedKey(64,L'c');
    for (const ObjectId id:{1,2,3}) {
        auto object=SceneObject::create(id);
        object.basic.image.emplace();
        object.basic.image->path=(id==3?otherKey:imageKey)+L".whasset";
        graph.add(id);
        objects.push_back(std::move(object));
    }
    scene.replaceScene(std::move(objects),std::move(graph));
    const ImageVisualTransform edited{12,-3,1.5};
    ImageVisualMap unused{{unusedKey,edited}};
    check(scene.swapImageVisuals(unused).empty() && scene.imageVisuals().at(unusedKey)==edited,
        "an unassigned image adjustment updates accepted visuals without invalidating the displayed scene");
    ImageVisualMap assigned{{imageKey,edited},{unusedKey,edited}};
    const auto affected=scene.swapImageVisuals(assigned);
    check(affected==std::vector<ObjectId>{1,2} && scene.objectAt(0).basic.image->offsetX==12 &&
        scene.objectAt(1).basic.image->scale==1.5 && scene.objectAt(2).basic.image->offsetX==0,
        "all and only instances of the changed image update immediately");
    check(scene.swapImageVisuals(assigned)==affected && scene.imageVisuals().at(unusedKey)==edited &&
        scene.objectAt(0).basic.image->offsetX==0 && scene.objectAt(1).basic.image->scale==1,
        "visual rollback restores the same consumers and retains the previous unassigned adjustment");
}
SceneSnapshot::Ref moveX(const SceneSnapshot::Ref& snapshot,double x) {
    auto object=*snapshot->object(1); object.transform.x=x;
    return snapshot->patch({object},{},snapshot->generation()+1);
}
void schedulerAndHistory(const ProbeState& baseline) {
    {
        auto before=baseline;
        before.libraryMetadata.clear();
        auto placed=before;
        auto added=placed.objects.front();
        added.id=placed.nextObjectId++;
        placed.objects.push_back(added);
        ++placed.generation;
        const auto snapshot=SceneSnapshot::fromState(placed);
        SceneEditSystem edits;
        edits.acceptDurableScene(before,{});
        // A library placement records its before/after snapshots before
        // accepting the new durable scene and resetting the interactive save.
        edits.recordSnapshot(edits.durableSnapshot(),snapshot,{},false);
        edits.acceptDurableScene(placed,{},snapshot);
        check(!edits.interactiveEnabled() && edits.undoCount()==1,
            "a completed prefab placement leaves scene history without interactive saves enabled");
        ProbeState undone;
        SceneEditSystem::Images images;
        check(SUCCEEDED(edits.prepare(placed,false,undone,images)) &&
            undone.objects.size()==before.objects.size() && undone.nextObjectId==placed.nextObjectId,
            "undo removes the placed object while retaining the allocator high-water mark");
        edits.complete(false);
        ProbeState redone;
        check(SUCCEEDED(edits.prepare(undone,true,redone,images)) && redone.objects.size()==placed.objects.size() &&
            redone.objects.back().id==added.id && redone.generation>undone.generation,
            "redo restores the same placed object in a newer generation");
    }
    {
        SceneEditSystem edits; edits.acceptDurableScene(baseline,{});
        const auto before=edits.acceptedSnapshot();
        const auto after=moveX(before,10);
        edits.acceptInteractive(after,{},1000);

        auto current=after->materialize();
        ++current.generation; ++current.nextObjectId;
        current.selectedId=2;
        current.framesPerSecond=30;
        current.settingsTab=1;
        current.selectedHighlight.reset();
        edits.acceptNative(SceneSnapshot::fromState(current),{},1100,false);
        const auto undo=edits.prepareSnapshotHistory(false);
        check(edits.undoCount()==1 && undo && undo->object(1)->transform.x==before->object(1)->transform.x &&
            undo->generation()==current.generation+1 && undo->header().nextObjectId==current.nextObjectId &&
            undo->header().selectedId==2 && undo->header().framesPerSecond==30 && undo->header().settingsTab==1 &&
            !undo->header().selectedHighlight,
            "interactive Undo retains newer saved display settings, selection, and allocator fence");
        if (undo) {
            check(undo->pageIdentity(0)==before->pageIdentity(0),"interactive Undo reuses the prior object page");
            checkSize(undo,"interactive Undo retains the exact budget after clearing the selected highlight");
            edits.acceptInteractive(undo,{},1200,false); edits.complete(false);

            current=undo->materialize();
            ++current.generation; ++current.nextObjectId;
            current.selectedId=3;
            current.framesPerSecond=120;
            current.settingsTab=4;
            current.selectedHighlight=3;
            edits.acceptNative(SceneSnapshot::fromState(current),{},1300,false);
            const auto redo=edits.prepareSnapshotHistory(true);
            check(edits.redoCount()==1 && redo && redo->object(1)->transform.x==10 &&
                redo->generation()==current.generation+1 && redo->header().nextObjectId==current.nextObjectId &&
                redo->header().selectedId==3 && redo->header().framesPerSecond==120 && redo->header().settingsTab==4 &&
                redo->header().selectedHighlight==3,
                "interactive Redo retains display settings and selection saved between Undo and Redo");
            if (redo) {
                check(redo->pageIdentity(0)==after->pageIdentity(0),"interactive Redo reuses the edited object page");
                checkSize(redo,"interactive Redo retains the exact budget with a selected highlight");
            }
        }
    }
    {
        SceneEditSystem edits; edits.acceptDurableScene(baseline,{});
        edits.acceptNative(moveX(edits.acceptedSnapshot(),10),{},1000,true,{},"prepared-size");
        edits.acceptNative(moveX(edits.acceptedSnapshot(),20),{},1100,true,{},"prepared-size");
        const auto undo=edits.prepareSnapshotHistory(false);
        check(edits.undoCount()==1 && !edits.interactiveHistoryEntry(false) && undo &&
            undo->object(1)->transform.x==SceneSnapshot::fromState(baseline)->object(1)->transform.x,
            "one Undo for a repeated prepared edit restores the pre-gesture scene");
    }
    {
        SceneEditSystem edits; edits.acceptDurableScene(baseline,{});
        edits.acceptInteractive(moveX(edits.acceptedSnapshot(),10),{},1000);
        edits.admitInteractiveSave(edits.acceptedSnapshot(),61);
        auto gesture=edits.acceptedSnapshot()->materialize(); gesture.generation++; gesture.objects[0].transform.y=200;
        SceneEditTransaction legacy; legacy.before=edits.acceptedSnapshot()->materialize(); legacy.candidate=gesture;
        edits.setAcceptedState(gesture); edits.queueLatestSave(legacy,{},true);
        edits.acceptInteractive(moveX(edits.acceptedSnapshot(),30),{},1100);
        check(!edits.hasLatestSave() && edits.interactiveSaveInFlight() &&
            edits.acceptedSnapshot()->object(1)->transform.y==200,
            "new cumulative interactive state replaces obsolete queued gesture save while preserving its changes");
        const auto latest=edits.acceptedSnapshot();
        check(edits.completeInteractiveSave(61,S_OK,false,1200) && edits.acceptedSnapshot()==latest &&
            edits.durableGeneration()==baseline.generation+1 && !edits.nextInteractiveSave(6099) &&
            edits.nextInteractiveSave(6100)==latest,
            "discarding queued gesture save leaves already-running interactive save and latest scheduling intact");
        legacy.candidate.generation=edits.acceptedGeneration()+1;
        edits.queueLatestSave(legacy,{},true);
        edits.acceptInteractive(moveX(edits.acceptedSnapshot(),40),{},1400);
        check(!edits.hasLatestSave(),"queued recorded gesture at equal next generation is superseded too");
        edits.queueLatestSave(legacy,{},false);
        edits.acceptInteractive(moveX(edits.acceptedSnapshot(),50),{},1500);
        const auto* traversal=edits.prepareLatestSave();
        check(traversal && !traversal->historyRecorded && traversal->edit.candidate.generation==legacy.candidate.generation,
            "unrecorded legacy history traversal candidate survives newer interactive input");
    }
    {
        SceneEditSystem edits; edits.acceptDurableScene(baseline,{});
        SceneEditTransaction running; running.before=baseline; running.candidate=baseline;
        running.candidate.generation++; running.candidate.objects[0].transform.y=200;
        edits.setAcceptedState(running.candidate); edits.queueLatestSave(running,{},true); edits.admitLatestSave(62);
        edits.acceptInteractive(moveX(edits.acceptedSnapshot(),30),{},1000);
        auto completed=edits.completeInFlightSave(62);
        check(completed && completed->historyRecorded && completed->edit.candidate.generation==baseline.generation+1,
            "new interactive input retains ownership of an already-running legacy gesture save");
        auto future=running; future.candidate.generation=edits.acceptedGeneration()+5;
        edits.queueLatestSave(future,{},true);
        edits.acceptInteractive(moveX(edits.acceptedSnapshot(),40),{},1100);
        const auto* retained=edits.prepareLatestSave();
        check(retained && retained->edit.candidate.generation==future.candidate.generation,
            "interactive input does not discard a queued candidate beyond its accepted generation");
        auto other=running; other.candidate.sceneId=newStateIdentity();
        edits.queueLatestSave(other,{},true);
        edits.acceptInteractive(moveX(edits.acceptedSnapshot(),50),{},1200);
        retained=edits.prepareLatestSave();
        check(retained && retained->edit.candidate.sceneId==other.candidate.sceneId,
            "interactive input does not discard a queued candidate for another scene");
    }
    {
        auto initial=baseline; initial.libraryMetadata.clear();
        auto candidate=initial; candidate.generation++; candidate.objects[0].transform.x=25;
        SceneEditTransaction legacy; legacy.before=initial;
        check(SUCCEEDED(legacy.prepare(candidate)),"legacy transaction still prepares against snapshot history owner");
        candidate=legacy.candidate;
        SceneEditSystem edits; edits.acceptDurableScene(initial,{});
        edits.record(legacy,{},{});
        edits.queueLatestSave(legacy,{},true);
        const auto* queued=edits.prepareLatestSave();
        check(queued && queued->historyRecorded && queued->edit.candidate.generation==candidate.generation,
            "legacy save candidate preserves already-recorded history marker");
        edits.admitLatestSave(17);
        check(!edits.hasLatestSave() && edits.hasInFlightSave(),"legacy save queue still transfers latest to running owner");
        auto completed=edits.completeInFlightSave(17);
        check(completed && completed->historyRecorded && !edits.hasInFlightSave(),"legacy completion retains history marker");
        edits.acceptDurableScene(candidate,{});
        ProbeState undo; SceneEditSystem::Images images;
        check(edits.undoCount()==1 && SUCCEEDED(edits.prepare(candidate,false,undo,images)) &&
            undo.objects[0].transform.x==initial.objects[0].transform.x && undo.generation>candidate.generation,
            "legacy history entry replays through shared immutable endpoints");
        edits.complete(false);
        ProbeState redo;
        check(SUCCEEDED(edits.prepare(undo,true,redo,images)) && redo.objects[0].transform.x==25 && redo.generation>undo.generation,
            "legacy redo retains monotonic generation with unified entry representation");
    }
    {
        SceneEditSystem edits; edits.acceptDurableScene(baseline,{});
        check(!edits.interactiveSaveDue(1000),"clean scene has no background save timer deadline");
        edits.acceptInteractive(moveX(edits.acceptedSnapshot(),2),{},1000);
        check(edits.interactiveDirty() && edits.acceptedGeneration()==8 && edits.durableGeneration()==7,
            "accepted generation advances independently from durable generation");
        const auto scheduled=edits.nextInteractiveSave(6000);
        check(!edits.nextInteractiveSave(5999) && scheduled==edits.acceptedSnapshot(),
            "quiet input dispatches at five seconds and never earlier");
        check(edits.interactiveSaveDue(1000)==6000 && edits.interactiveSaveDue(5999)==6000 &&
            edits.interactiveSaveDue(6250)==6250,"quiet timer schedules the exact five-second deadline and clamps overdue work to now");
        check(edits.nextInteractiveSave(1000,true)==edits.acceptedSnapshot(),"explicit flush bypasses quiet debounce");
        if (!scheduled) throw std::runtime_error("quiet save was not scheduled at its deadline");
        edits.admitInteractiveSave(scheduled,11);
        const auto savedGeneration=edits.acceptedGeneration();
        const auto historyBefore=edits.undoCount();
        edits.acceptInteractive(moveX(edits.acceptedSnapshot(),3),{},6050);
        edits.acceptInteractive(moveX(edits.acceptedSnapshot(),4),{},6100);
        check(edits.interactiveSaveInFlight() && edits.interactiveSavePending() && !edits.nextInteractiveSave(6200,true),
            "running save accepts further edits but admits no second running save");
        check(!edits.interactiveSaveDue(6200),"running worker requires no repeating save timer");
        check(!edits.completeInteractiveSave(99,S_OK,false,6300) && edits.interactiveSaveInFlight(),
            "unowned completion cannot settle running save");
        const auto current=edits.acceptedSnapshot();
        check(edits.completeInteractiveSave(11,S_OK,false,6300) && edits.acceptedSnapshot()==current &&
            edits.acceptedSnapshot()->object(1)->transform.x==4 && edits.durableGeneration()==savedGeneration &&
            edits.acceptedGeneration()==savedGeneration+2,"old success advances only durable watermark");
        check(edits.undoCount()==historyBefore+2 && edits.interactiveDirty(),"old success preserves accepted history and unsaved status");
        check(!edits.nextInteractiveSave(11099) && edits.nextInteractiveSave(11100)==current,
            "after old success only latest cumulative state is scheduled");
        check(edits.interactiveSaveDue(6300)==11100,"old completion keeps the latest input's quiet deadline");
        edits.admitInteractiveSave(current,12);
        edits.completeInteractiveSave(12,S_OK,false,11200);
        check(!edits.interactiveDirty() && !edits.interactiveSavePending() && edits.durableGeneration()==edits.acceptedGeneration(),
            "latest success clears dirty status without replacing accepted state");
        check(!edits.interactiveSaveDue(100000),"latest success removes background deadline entirely");
    }
    {
        SceneEditSystem edits; edits.acceptDurableScene(baseline,{});
        for (unsigned input=0;input<10;++input)
            edits.acceptInteractive(moveX(edits.acceptedSnapshot(),input),"continuous",1000+input*100);
        check(!edits.nextInteractiveSave(2000) && !edits.nextInteractiveSave(6899) &&
            edits.nextInteractiveSave(6900)==edits.acceptedSnapshot(),
            "continuous input restarts the five-second quiet period after every change");
        check(edits.interactiveSaveDue(1900)==6900 && edits.interactiveSaveDue(6899)==6900 &&
            edits.interactiveSaveDue(6901)==6901,"continuous input timer respects the last change and overdue clamp");
        edits.admitInteractiveSave(edits.acceptedSnapshot(),1);
        edits.acceptInteractive(moveX(edits.acceptedSnapshot(),20),"continuous",7000);
        edits.completeInteractiveSave(1,HRESULT_FROM_WIN32(ERROR_CANCELLED),true,7100);
        check(edits.interactiveDirty() && FAILED(edits.interactiveSaveError()) && edits.durableGeneration()==7 &&
            edits.acceptedSnapshot()->object(1)->transform.x==20,"superseded completion is never durable and retains latest state");
    }
    {
        SceneEditSystem edits; edits.acceptDurableScene(baseline,{});
        edits.acceptInteractive(moveX(edits.acceptedSnapshot(),2),{},1000);
        constexpr std::uint64_t delays[]{1000,2000,4000,8000,30000,30000};
        std::uint64_t now=6000,sequence=1;
        bool schedule=true,preserved=true,deadlines=true;
        for (const auto delay:delays) {
            const auto live=edits.acceptedSnapshot();
            edits.admitInteractiveSave(live,sequence);
            edits.completeInteractiveSave(sequence++,HRESULT_FROM_WIN32(ERROR_WRITE_FAULT),false,now);
            schedule=schedule && !edits.nextInteractiveSave(now+delay-1) && edits.nextInteractiveSave(now+delay)==live;
            deadlines=deadlines && edits.interactiveSaveDue(now)==now+delay &&
                edits.interactiveSaveDue(now+delay+1)==now+delay+1;
            preserved=preserved && edits.acceptedSnapshot()==live && edits.acceptedGeneration()==8 && edits.durableGeneration()==7;
            now+=delay;
        }
        check(schedule,"transient retry schedule is 1/2/4/8/30 seconds and stays capped at 30");
        check(deadlines,"retry timer sleeps until backoff deadline without periodic polling");
        check(preserved && !edits.interactiveConflict(),"failed saves never rewind live state or durable generation");
        edits.failInteractiveSave(HRESULT_FROM_WIN32(ERROR_WRITE_FAULT),now);
        check(edits.retryInteractiveSave(now+1) && edits.nextInteractiveSave(now+1),"manual retry bypasses transient backoff");
        check(edits.interactiveSaveDue(now+1)==now+1,"manual retry replaces future timer with immediate deadline");
        edits.admitInteractiveSave(edits.acceptedSnapshot(),sequence);
        edits.completeInteractiveSave(sequence,S_OK,false,now+2);
        edits.acceptInteractive(moveX(edits.acceptedSnapshot(),3),{},now+1000);
        edits.failInteractiveSave(HRESULT_FROM_WIN32(ERROR_WRITE_FAULT),now+6000);
        check(!edits.nextInteractiveSave(now+6999) && edits.nextInteractiveSave(now+7000),"successful save resets retry delay to 1 second");
        edits.failInteractiveSave(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),now+8000);
        const auto live=edits.acceptedSnapshot();
        check(edits.interactiveConflict() && !edits.nextInteractiveSave(now+500000,true) &&
            !edits.retryInteractiveSave(now+500000) && edits.acceptedSnapshot()==live,
            "external conflict blocks forced and manual overwrite while preserving live state");
        check(!edits.interactiveSaveDue(now+500000),"conflict leaves no automatic retry timer alive");
        edits.acceptDurableScene(baseline,{});
        check(!edits.interactiveEnabled() && !edits.interactiveDirty() && !edits.interactiveConflict() &&
            edits.acceptedGeneration()==baseline.generation,"explicit scene replacement resets session save scheduler");
        check(!edits.interactiveSaveDue(now+500000),"scene replacement cancels old scheduler deadline");
    }
    {
        SceneEditSystem edits; edits.acceptDurableScene(baseline,{});
        std::vector<std::weak_ptr<const SceneSnapshot>> retired;
        for (unsigned input=0;input<1000;++input) {
            edits.acceptInteractive(moveX(edits.acceptedSnapshot(),input),"one-slider-gesture",1000+input);
            if (input%100==0) retired.push_back(edits.acceptedSnapshot());
        }
        check(edits.undoCount()==1 && !edits.redoCount(),"1000 slider values make one logical history entry");
        check(std::all_of(retired.begin(),retired.end(),[](const auto& value){return value.expired();}),
            "slider grouping releases replaced history endpoints");
        edits.admitInteractiveSave(edits.acceptedSnapshot(),1);
        const auto beforeUndo=edits.acceptedGeneration();
        auto undo=edits.prepareSnapshotHistory(false);
        check(undo && undo->generation()==beforeUndo+1 && undo->object(1)->transform.x==baseline.objects[0].transform.x,
            "undo prepares prior value at a new monotonic generation during save");
        edits.acceptInteractive(std::move(undo),{},3000,false); edits.complete(false);
        check(edits.undoCount()==0 && edits.redoCount()==1 && edits.interactiveSaveInFlight() && edits.interactiveDirty(),
            "undo advances logical cursor immediately while save remains in flight");
        const auto afterUndo=edits.acceptedGeneration();
        auto redo=edits.prepareSnapshotHistory(true);
        check(redo && redo->generation()==afterUndo+1 && redo->object(1)->transform.x==999,
            "redo restores latest interaction value at another monotonic generation");
        edits.acceptInteractive(std::move(redo),{},3100,false); edits.complete(true);
        const auto current=edits.acceptedSnapshot();
        edits.completeInteractiveSave(1,S_OK,false,3200);
        check(edits.acceptedSnapshot()==current && edits.acceptedGeneration()>edits.durableGeneration() && edits.undoCount()==1,
            "pre-undo save success cannot rewind redo result or cursor");
        edits.acceptInteractive(edits.prepareSnapshotHistory(false),{},3300,false); edits.complete(false);
        edits.acceptInteractive(moveX(edits.acceptedSnapshot(),42),{},3400);
        check(!edits.redoCount() && edits.undoCount()==1 && edits.acceptedSnapshot()->object(1)->transform.x==42,
            "new edit after undo truncates redo branch immediately");
    }
    {
        SceneEditSystem edits; edits.acceptDurableScene(baseline,{});
        for (unsigned input=1;input<=25;++input)
            edits.acceptInteractive(moveX(edits.acceptedSnapshot(),input),{},1000+input);
        check(edits.undoCount()==20 && !edits.redoCount(),"history retains existing 20-interaction bound before storage");
        auto previous=edits.acceptedGeneration(); bool monotonic=true;
        for (unsigned index=0;index<20;++index) {
            auto value=edits.prepareSnapshotHistory(false);
            monotonic=monotonic && value && value->generation()>previous;
            previous=value->generation();
            edits.acceptInteractive(std::move(value),{},2000+index,false); edits.complete(false);
        }
        check(monotonic && edits.acceptedSnapshot()->object(1)->transform.x==5 && !edits.prepareSnapshotHistory(false) &&
            edits.redoCount()==20,"20 undos stop at retained boundary without generation rollback");
        for (unsigned index=0;index<20;++index) {
            auto value=edits.prepareSnapshotHistory(true);
            monotonic=monotonic && value && value->generation()>previous;
            previous=value->generation();
            edits.acceptInteractive(std::move(value),{},3000+index,false); edits.complete(true);
        }
        check(monotonic && edits.acceptedSnapshot()->object(1)->transform.x==25 && edits.undoCount()==20 &&
            !edits.prepareSnapshotHistory(true),"20 redos restore latest value without history growth");
    }
}
SceneObject measuredText(const SavedObject& value,double width,double height) {
    auto object=restoreObject(value);
    auto text=std::make_shared<PreparedText>(); text->value=*value.basic.text;
    text->width=width; text->height=height;
    object.preparedText=std::move(text); object.textWidth=width; object.textHeight=height;
    // A worker may have captured this old pose. Only its text measurement is
    // an input to geometry, never its pose or other mutable object options.
    object.object.x=-900; object.object.y=-700; object.object.scale=9;
    object.object.active=true; object.object.dragEnabled=true; object.object.dragSnapAlways=false;
    return object;
}
void optionGeometry() {
    ProbeState state; state.sceneId=newStateIdentity(); state.generation=4; state.nextObjectId=4;
    SavedObject child; child.id=1;
    child.transform.x=100; child.transform.y=200; child.transform.width=80; child.transform.height=30;
    child.transform.scale=2; child.transform.resizePivotX=ResizePivotX::Left; child.transform.resizePivotY=ResizePivotY::Top;
    child.transform.active=false; child.transform.dragEnabled=false; child.transform.dragSnapAlways=true; child.transform.updateMs=50;
    child.basic.text.emplace(); child.basic.rectangle.emplace(); child.basic.image.emplace();
    child.basic.rectangle->width=80; child.basic.rectangle->height=30;
    child.basic.image->width=80; child.basic.image->height=30;
    state.objects={child};
    ObjectGraph graph; graph.add(1);
    const auto before=SceneSnapshot::fromState(state);
    UserEditPatch patch; patch.objects={child}; patch.objects[0].basic.text->fontSize=36;
    auto prepared=measuredText(patch.objects[0],120,50);
    check(SUCCEEDED(prepareUserEditGeometry(*before,patch,std::span(&prepared,1),graph)),
        "synthetic automatic text measurement finishes geometry without font or renderer");
    const auto& resized=patch.objects[0];
    check(resized.transform.width==120 && resized.transform.height==50 && resized.transform.x==140 && resized.transform.y==180,
        "automatic text uses measured size and left/top pivot with current scale");
    check(resized.basic.rectangle->width==120 && resized.basic.rectangle->height==50 &&
        resized.basic.image->width==120 && resized.basic.image->height==50,
        "text size mirrors into common rectangle and image dimensions");
    check(resized.transform.scale==2 && !resized.transform.active && !resized.transform.dragEnabled &&
        resized.transform.dragSnapAlways && resized.transform.updateMs==50 && resized.basic.text->fontSize==36,
        "worker stale pose and control values cannot overwrite current option fields");
    check(before->object(1)->transform.width==80 && before->object(1)->transform.x==100 &&
        before->object(1)->basic.text->fontSize==24,"geometry proposal leaves accepted snapshot immutable");
    {
        auto movedState=state; movedState.objects[0].transform.x=500; movedState.objects[0].transform.y=600;
        const auto moved=SceneSnapshot::fromState(movedState);
        UserEditPatch rebased; rebased.objects={*moved->object(1)}; rebased.objects[0].basic.text->fontSize=36;
        check(SUCCEEDED(prepareUserEditGeometry(*moved,rebased,std::span(&prepared,1),graph)) &&
            rebased.objects[0].transform.x==540 && rebased.objects[0].transform.y==580,
            "late preparation uses current canonical pose instead of captured worker pose");
    }
    {
        UserEditPatch missing; missing.objects={child}; missing.objects[0].basic.text->fontSize=36;
        check(prepareUserEditGeometry(*before,missing,{},graph)==E_PENDING && missing.requiresTextPreparation &&
            missing.objects[0].transform.width==80,"missing text measurement requests preparation before acceptance");
        auto stale=prepared; auto oldLayout=std::make_shared<PreparedText>(); oldLayout->value=*child.basic.text;
        stale.preparedText=std::move(oldLayout);
        check(prepareUserEditGeometry(*before,missing,std::span(&stale,1),graph)==E_PENDING,
            "stale prepared text definition is rejected even when object ID matches");
    }
    SavedObject parent; parent.id=2; parent.transform.x=300; parent.transform.y=400;
    parent.transform.width=100; parent.transform.height=40;
    parent.transform.resizePivotX=ResizePivotX::Left; parent.transform.resizePivotY=ResizePivotY::Top;
    parent.basic.rectangle.emplace(); parent.basic.rectangle->width=100; parent.basic.rectangle->height=40;
    parent.basic.image.emplace(); parent.basic.image->width=100; parent.basic.image->height=40;
    parent.basic.childSize=ChildSizeComponent{1,true,true,20,10};
    SavedObject grandparent; grandparent.id=3; grandparent.transform.x=700; grandparent.transform.y=800;
    grandparent.transform.width=110; grandparent.transform.height=60;
    grandparent.basic.rectangle.emplace(); grandparent.basic.rectangle->width=110; grandparent.basic.rectangle->height=60;
    grandparent.basic.childSize=ChildSizeComponent{2,true,true,10,20};
    state.objects={child,parent,grandparent}; graph.add(2); graph.add(3); graph.connect(2,1); graph.connect(3,2);
    const auto lookup=[](const UserEditPatch& value,ObjectId id)->const SavedObject* {
        const auto found=std::find_if(value.objects.begin(),value.objects.end(),[&](const auto& item){return item.id==id;});
        return found==value.objects.end()?nullptr:&*found;
    };
    {
        const auto chain=SceneSnapshot::fromState(state);
        UserEditPatch value; value.objects={child}; value.objects[0].basic.text->fontSize=36;
        const auto code=prepareUserEditGeometry(*chain,value,std::span(&prepared,1),graph);
        const auto* p=lookup(value,2); const auto* g=lookup(value,3);
        check(SUCCEEDED(code) && value.objects.size()==3 && p && p->transform.width==140 && p->transform.height==60 &&
            g && g->transform.width==150 && g->transform.height==80,"ChildSize propagates measured dimensions through parent and grandparent");
        check(p && p->transform.x==320 && p->transform.y==390 && p->transform.sizeExplicit &&
            p->basic.image->width==140 && p->basic.rectangle->height==60,
            "ChildSize parent uses own resize pivot and common component size mirrors");
        check(chain->object(2)->transform.width==100 && chain->object(3)->transform.width==110,
            "dependency sizing retains immutable accepted parent chain");
    }
    {
        auto fixedState=state; fixedState.objects[1].basic.text.emplace();
        auto& text=*fixedState.objects[1].basic.text; text.sizeMode=TextSizeMode::Fixed; text.width=100; text.height=40;
        const auto fixed=SceneSnapshot::fromState(fixedState);
        UserEditPatch value; value.objects={child}; value.objects[0].basic.text->fontSize=36;
        const auto firstPass=prepareUserEditGeometry(*fixed,value,std::span(&prepared,1),graph);
        const auto* p=lookup(value,2);
        check(firstPass==E_PENDING && value.requiresTextPreparation && p && p->basic.text->width==140 && p->basic.text->height==60,
            "new fixed-text ancestor is retained and requests a second preparation pass");
        if (p) {
            auto parentText=measuredText(*p,140,60);
            const std::array ready{prepared,parentText};
            const auto secondPass=prepareUserEditGeometry(*fixed,value,ready,graph);
            p=lookup(value,2); const auto* g=lookup(value,3);
            check(SUCCEEDED(secondPass) && !value.requiresTextPreparation && p && p->transform.x==320 && p->transform.y==390 &&
                p->transform.width==140 && g && g->transform.width==150,"second text preparation settles ancestor chain without double-applying pivot");
        }
    }
    {
        auto automatic=state; automatic.objects[1].basic.text.emplace();
        const auto dormant=SceneSnapshot::fromState(automatic);
        UserEditPatch value; value.objects={child}; value.objects[0].basic.text->fontSize=36;
        check(SUCCEEDED(prepareUserEditGeometry(*dormant,value,std::span(&prepared,1),graph)) && value.objects.size()==1,
            "ChildSize on automatic-text parent remains dormant like existing resolver");
    }
    {
        auto invalid=state; invalid.objects[1].basic.childSize->widthOffset=-60;
        invalid.objects[1].transform.width=20; invalid.objects[1].basic.rectangle->width=20; invalid.objects[1].basic.image->width=20;
        invalid.objects[2].transform.width=30; invalid.objects[2].basic.rectangle->width=30;
        const auto accepted=SceneSnapshot::fromState(invalid);
        UserEditPatch value; value.objects={child}; value.objects[0].basic.text->fontSize=36;
        const auto shrunk=measuredText(value.objects[0],40,50);
        check(prepareUserEditGeometry(*accepted,value,std::span(&shrunk,1),graph)==E_INVALIDARG &&
            accepted->object(1)->transform.width==80 && accepted->object(2)->transform.width==20,
            "negative ChildSize result rejects proposal and preserves accepted geometry");
    }
}
std::vector<unsigned char> fileBytes(const std::filesystem::path& path) {
    std::ifstream input(path,std::ios::binary);
    if (!input) throw std::runtime_error("isolated scene bytes unavailable");
    return {std::istreambuf_iterator<char>(input),std::istreambuf_iterator<char>()};
}
int blockedSaveChild(const std::filesystem::path& path,const std::filesystem::path& marker) {
    LoggingSystem::instance().initialize(path.parent_path());
    PersistenceSystem store(path,{},[&](const ProbeState& candidate)->HRESULT {
        {
            std::ofstream entered(marker,std::ios::binary|std::ios::trunc);
            entered<<candidate.generation<<' '<<candidate.objects.at(0).transform.x<<'\n';
            entered.flush();
            if (!entered) return HRESULT_FROM_WIN32(ERROR_WRITE_FAULT);
        }
        // The parent terminates this owned test process. No transaction or
        // destination-file write has begun; its accepted edit is still live.
        Sleep(INFINITE);
        return E_ABORT;
    });
    std::optional<ProbeStateLoad> loaded;
    waitFor([&]{loaded=store.takeLoad();return loaded.has_value();});
    if (FAILED(loaded->code) || !loaded->found) return 3;
    SceneEditSystem edits; edits.acceptDurableScene(loaded->state,{});
    edits.acceptInteractive(moveX(edits.acceptedSnapshot(),9999),"force-close",GetTickCount64());
    const auto sequence=store.requestSnapshot(edits.acceptedSnapshot());
    if (!sequence) return 4;
    edits.admitInteractiveSave(edits.acceptedSnapshot(),sequence);
    Sleep(INFINITE);
    return 5;
}
void forcedClose(const std::filesystem::path& executable,const std::filesystem::path& root,const ProbeState& baseline) {
    const auto fixture=root/L"force-close"/newStateIdentity();
    std::filesystem::create_directories(fixture);
    const auto path=fixture/L"last-good.bin",marker=fixture/L"worker-entered.marker";
    auto durable=baseline; durable.generation=60; durable.objects[0].transform.x=123;
    // This profile exercises scene recovery with unowned objects; the
    // synthetic snapshot metadata has no pinned resource packages.
    durable.libraryMetadata.clear();
    check(SUCCEEDED(saveProbeState(path,durable)),"force-close fixture starts from isolated last-good scene");
    const auto original=fileBytes(path);
    struct OwnedChild {
        PROCESS_INFORMATION process{};
        ~OwnedChild() {
            if (process.hProcess) {
                if (WaitForSingleObject(process.hProcess,0)==WAIT_TIMEOUT) {
                    TerminateProcess(process.hProcess,0xD104); WaitForSingleObject(process.hProcess,5000);
                }
                CloseHandle(process.hProcess);
            }
            if (process.hThread) CloseHandle(process.hThread);
        }
    } child;
    // Windows paths cannot contain quotes; every path here ends in a filename,
    // so these arguments require neither shell interpolation nor slash folding.
    auto command=L"\""+executable.wstring()+L"\" --blocked-save-child \""+path.wstring()+L"\" \""+marker.wstring()+L"\"";
    STARTUPINFOW startup{}; startup.cb=sizeof(startup); startup.dwFlags=STARTF_USESHOWWINDOW; startup.wShowWindow=SW_HIDE;
    if (!CreateProcessW(executable.c_str(),command.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,
        nullptr,executable.parent_path().c_str(),&startup,&child.process)) throw HRESULT_FROM_WIN32(GetLastError());
    std::uint64_t admittedGeneration{}; double acceptedX{};
    waitFor([&] {
        if (WaitForSingleObject(child.process.hProcess,0)!=WAIT_TIMEOUT)
            throw std::runtime_error("owned force-close child exited before blocked-save marker");
        std::ifstream entered(marker,std::ios::binary);
        return bool(entered>>admittedGeneration>>acceptedX) && admittedGeneration==61 && acceptedX==9999;
    });
    check(admittedGeneration==61 && acceptedX==9999 && fileBytes(path)==original,
        "owned child accepts and admits next generation while last-good bytes remain unchanged");
    constexpr DWORD forcedExit=0xD104;
    if (!TerminateProcess(child.process.hProcess,forcedExit)) throw HRESULT_FROM_WIN32(GetLastError());
    check(WaitForSingleObject(child.process.hProcess,5000)==WAIT_OBJECT_0,"owned hidden child terminates before recovery check");
    DWORD exitCode{};
    check(GetExitCodeProcess(child.process.hProcess,&exitCode) && exitCode==forcedExit,
        "force-close uses only the process handle returned by this fixture");
    const auto recovered=recoverProfile(fixture);
    const auto restored=loadProbeState(path);
    check(SUCCEEDED(recovered.code) && !recovered.readOnly && SUCCEEDED(restored.code) && restored.found &&
        restored.state.sceneId==durable.sceneId && restored.state.generation==60 && restored.state.objects[0].transform.x==123,
        "recovery after forced unsaved exit restores last-good generation and value");
    check(fileBytes(path)==original,"forced unsaved exit preserves last-good scene bytes exactly");
    std::cout<<"force_close_fixture="<<profile_detail::utf8(fixture.wstring())<<'\n';
}
}

int inputPolicyOnly(const std::filesystem::path& evidenceRoot) {
    const auto demand=[](bool value,const char* name) {
        check(value,name);if (!value) throw std::runtime_error(name);
    };
    demand(evidenceRoot.is_absolute(),"input-policy snapshot root must be absolute and isolated");
    const auto root=evidenceRoot/(L"입력 스냅샷 😶-"+std::to_wstring(GetCurrentProcessId()));
    demand(!std::filesystem::exists(root),"input-policy snapshot checks require a fresh evidence directory");
    std::filesystem::create_directories(root);LoggingSystem::instance().initialize(root);
    ProbeState baseline;baseline.sceneId=newStateIdentity();baseline.generation=7;baseline.nextObjectId=131;baseline.selectedId=1;
    for (ObjectId id=1;id<=130;++id) {
        SavedObject value;value.id=id;value.name=L"입력 객체 😶";value.basic.rectangle.emplace();
        value.transform.x=double(id);value.transform.y=200;
        const auto bits=static_cast<unsigned>((id-1)%16);
        value.transform.leftClickAllowed=(bits&1)!=0;value.transform.dragAllowed=(bits&2)!=0;
        value.transform.rightClickAllowed=(bits&4)!=0;value.transform.dragEnabled=(bits&8)!=0;
        baseline.objects.push_back(std::move(value));
    }
    baseline.links={{1,2},{3,4}};
    const auto flags=[](const Object& value,unsigned bits) {
        return value.leftClickAllowed==((bits&1)!=0) && value.dragAllowed==((bits&2)!=0) &&
            value.rightClickAllowed==((bits&4)!=0) && value.dragEnabled==((bits&8)!=0);
    };
    const auto at=[&](const SceneSnapshot::Ref& snapshot,ObjectId id)->const SavedObject& {
        const auto* value=snapshot?snapshot->object(id):nullptr;
        demand(value!=nullptr,"snapshot retains each explicitly requested object ID");return *value;
    };
    const auto original=SceneSnapshot::fromState(baseline);
    demand(original && original->size()==130 && original->pageCount()==3,"input flags span full and partial immutable object pages");
    checkSize(original,"input policy snapshot byte budget matches the current native codec");
    auto middle=at(original,65);middle.transform.leftClickAllowed=false;middle.transform.dragAllowed=true;
    middle.transform.rightClickAllowed=true;middle.transform.dragEnabled=false;
    const auto patched=original->patch({middle},{},8);
    demand(patched && patched->pageIdentity(0)==original->pageIdentity(0) &&
        patched->pageIdentity(1)!=original->pageIdentity(1) && patched->pageIdentity(2)==original->pageIdentity(2),
        "one pointer-policy edit copies only its object page");
    demand(flags(at(original,65).transform,0) && flags(at(patched,65).transform,6),
        "permission edits retain the old snapshot and keep drag activation independent");
    auto first=at(patched,1);first.transform.leftClickAllowed=true;first.transform.dragAllowed=false;
    first.transform.rightClickAllowed=false;first.transform.dragEnabled=true;
    auto last=at(patched,130);last.transform.leftClickAllowed=false;last.transform.dragAllowed=true;
    last.transform.rightClickAllowed=false;last.transform.dragEnabled=true;
    const auto latest=patched->patch({first,last},{},9);
    demand(latest && latest->pageIdentity(0)!=patched->pageIdentity(0) && latest->pageIdentity(1)==patched->pageIdentity(1) &&
        latest->pageIdentity(2)!=patched->pageIdentity(2),"a cross-page permission patch preserves the untouched middle page");
    checkSize(latest,"patched permission flags preserve the exact native serialized budget");
    const auto expected=[](ObjectId id) {
        return id==1?9u:id==65?6u:id==130?10u:static_cast<unsigned>((id-1)%16);
    };
    for (ObjectId id=1;id<=130;++id)
        demand(flags(at(latest,id).transform,expected(id)),"immutable patch retains the independently specified four-flag combinations");

    const auto path=root/L"scene.bin";
    demand(SUCCEEDED(saveProbeState(path,baseline)),"initial input-policy fixture is durably saved");
    PersistenceSystem store(path);std::optional<ProbeStateLoad> loaded;
    waitFor([&]{loaded=store.takeLoad();return loaded.has_value();});
    demand(loaded->found && SUCCEEDED(loaded->code) && loaded->state.generation==7 && loaded->state.objects.size()==130,
        "scene store loads only the explicitly named input-policy fixture");
    SceneEditSystem edits;edits.acceptDurableScene(baseline,{});
    edits.acceptInteractive(patched,{},1000,false);edits.acceptInteractive(latest,{},1001,false);
    demand(edits.acceptedSnapshot()==latest && edits.acceptedGeneration()==9 && edits.durableGeneration()==7,
        "accepted pointer-policy edits do not advance the durable watermark before storage");
    const auto admitted=edits.nextInteractiveSave(1001,true);
    demand(admitted==latest,"an explicit flush admits the current immutable input policy without a debounce assumption");
    const auto sequence=store.requestSnapshot(admitted);
    demand(sequence!=0,"scene store accepts the non-null permission snapshot");
    edits.admitInteractiveSave(admitted,sequence);
    const auto saved=waitSave(store,sequence);
    demand(SUCCEEDED(saved.code) && !saved.superseded && saved.generation==9,"scene store durably saves the exact input-policy snapshot");
    demand(edits.completeInteractiveSave(sequence,saved.code,saved.superseded,1002) &&
        edits.acceptedSnapshot()==latest && edits.durableGeneration()==9 && !edits.interactiveDirty(),
        "durable completion preserves the accepted snapshot and advances only the saved generation");
    store.stop();
    const auto restored=loadProbeState(path);
    demand(restored.found && SUCCEEDED(restored.code) && restored.state.generation==9 &&
        restored.state.objects.size()==130 && restored.state.sceneId==baseline.sceneId &&
        restored.state.links==baseline.links,
        "native read-back retains generation, object IDs and existing relationships");
    for (const auto& value:restored.state.objects)
        demand(value.id>=1 && value.id<=130 && flags(value.transform,expected(value.id)) &&
            value.name==L"입력 객체 😶" && value.transform.x==double(value.id) && value.basic.rectangle.has_value(),
            "durable scene preserves every permission, movement state and unrelated object value");
    demand(original->generation()==7 && flags(at(original,65).transform,0) &&
        latest->generation()==9 && flags(at(latest,65).transform,6),"storage never mutates retained old or accepted object pages");
    std::cout<<checks<<" input-policy snapshot checks, "<<failures<<" failures\n";
    return failures?1:0;
}

void canvasCornerDimensions() {
    const auto body=[](ObjectId id,double x,double y,double width,double height,double scale=1.0) {
        SavedObject object;
        object.id=id;
        object.transform.x=x;object.transform.y=y;object.transform.scale=scale;
        object.transform.width=width;object.transform.height=height;object.transform.sizeExplicit=true;
        object.transform.loadOrder=static_cast<std::int64_t>(id);
        object.basic.rectangle.emplace().width=width;
        object.basic.rectangle->height=height;
        return object;
    };
    const Screen screen{{0,0,1920,1080},96};
    const SceneResizeHandle corner{1,1};
    ProbeState state;
    state.objects={body(1,400,780,80,40,1.5)};
    initializeSceneIdentity(state);
    auto snapshot=SceneSnapshot::fromState(state);
    ObjectGraph graph;graph.add(1);
    const std::array targets{SceneResizeTarget{1}};
    const ObjectId ids[]{1};
    auto displayed=readSceneTransformPaths(*snapshot,graph,ids);
    const SceneResizeFrame frame{{400,300},{1,0},{0,1},120,60,false};
    if (!displayed) throw std::runtime_error("resolve single corner resize geometry");
    auto basis=makeSceneResizeBasis(*snapshot,graph,screen,*displayed,frame,targets);
    if (!basis || !basis->availability.allows(corner)) throw std::runtime_error("create single corner resize basis");
    const auto larger=planSceneResizeGesture(*snapshot,graph,screen,*basis,corner,{60,30});
    check(larger.objects.size()==1 && larger.objects.front().transform.width==120 && larger.objects.front().transform.height==60 &&
        larger.objects.front().transform.scale==1.5 && larger.objects.front().transform.x==430 && larger.objects.front().transform.y==765,
        "corner resize preserves object scale and writes both dimensions with the opposite corner fixed");
    const auto minimum=planSceneResizeGesture(*snapshot,graph,screen,*basis,corner,{-200,-100});
    check(minimum.objects.size()==1 && minimum.objects.front().transform.width==22 && minimum.objects.front().transform.height==11 &&
        minimum.objects.front().transform.x==357 && minimum.objects.front().transform.y==802,
        "corner shrink preserves the minimum visible extent after whole-unit sizing and anchor rounding");
    check(planSceneResizeGesture(*snapshot,graph,screen,*basis,corner,{}).objects.empty(),
        "a stationary handle leaves the accepted dimensions and centre alone");

    state.objects[0].transform.rotation=90;
    snapshot=SceneSnapshot::fromState(state);
    displayed=readSceneTransformPaths(*snapshot,graph,ids);
    if (!displayed) throw std::runtime_error("resolve rotated corner resize geometry");
    const SceneResizeFrame rotated{{400,300},{0,-1},{1,0},120,60,false};
    basis=makeSceneResizeBasis(*snapshot,graph,screen,*displayed,rotated,targets);
    if (!basis || !basis->availability.allows(corner)) throw std::runtime_error("create rotated corner resize basis");
    const auto rotatedLarger=planSceneResizeGesture(*snapshot,graph,screen,*basis,corner,{30,-60});
    check(rotatedLarger.objects.size()==1 && rotatedLarger.objects.front().transform.rotation==90 &&
        rotatedLarger.objects.front().transform.width==120 && rotatedLarger.objects.front().transform.height==60 &&
        rotatedLarger.objects.front().transform.x==415 && rotatedLarger.objects.front().transform.y==810,
        "the fixed corner follows the local axes of a rotated body");

    state.objects={body(1,400,780,80,40,1.5),body(2,600,780,36,20,2)};
    state.objects[1].transform.rotation=90;
    initializeSceneIdentity(state);
    graph.add(2);
    snapshot=SceneSnapshot::fromState(state);
    const ObjectId groupIds[]{1,2};
    displayed=readSceneTransformPaths(*snapshot,graph,groupIds);
    if (!displayed) throw std::runtime_error("resolve aggregate corner resize geometry");
    const std::array groupTargets{SceneResizeTarget{1},SceneResizeTarget{2}};
    const SceneResizeFrame groupFrame{{480,300},{1,0},{0,1},280,72,true};
    basis=makeSceneResizeBasis(*snapshot,graph,screen,*displayed,groupFrame,groupTargets);
    if (!basis || !basis->availability.allows(corner)) throw std::runtime_error("create aggregate corner resize basis");
    const auto groupLarger=planSceneResizeGesture(*snapshot,graph,screen,*basis,corner,{140,36});
    const auto groupAfter=snapshot->patch(groupLarger.objects,std::nullopt,state.generation);
    check(groupLarger.objects.size()==2 && groupAfter->object(1)->transform.width==120 && groupAfter->object(1)->transform.height==60 &&
        groupAfter->object(1)->transform.scale==1.5 && groupAfter->object(1)->transform.x==430 &&
        groupAfter->object(2)->transform.width==54 && groupAfter->object(2)->transform.height==30 &&
        groupAfter->object(2)->transform.scale==2 && groupAfter->object(2)->transform.rotation==90 &&
        groupAfter->object(2)->transform.x==730 && groupAfter->object(2)->transform.y==762,
        "mixed aggregate rotations resize both dimensions and use one spacing factor without changing either scale");

    state.objects={body(1,400,780,80,40,1.5),body(2,600,780,40,40,1.5),body(3,60,0,20,20)};
    state.links={{2,3}};
    initializeSceneIdentity(state);
    graph.add(3);graph.connect(2,3);
    snapshot=SceneSnapshot::fromState(state);
    const ObjectId subtreeIds[]{1,2,3};
    displayed=readSceneTransformPaths(*snapshot,graph,subtreeIds);
    if (!displayed) throw std::runtime_error("resolve inherited aggregate resize geometry");
    const SceneResizeFrame subtreeFrame{{522.5,300},{1,0},{0,1},365,60,true};
    basis=makeSceneResizeBasis(*snapshot,graph,screen,*displayed,subtreeFrame,groupTargets);
    check(basis && !basis->availability.allows(corner),
        "an inherited subtree hides the corner for the whole selection");
    if (basis) {
        HRESULT rejected=S_OK;
        try { (void)planSceneResizeGesture(*snapshot,graph,screen,*basis,corner,{182.5,30}); }
        catch (HRESULT code) { rejected=code; }
        check(rejected==E_ACCESSDENIED,"an inherited subtree cannot fall back to scaling through a hidden corner");
    }

    state.objects={body(1,400,780,80,40,1.5),body(3,60,0,80,10)};
    state.objects[0].basic.childSize=ChildSizeComponent{3,true,false,0,0};
    state.links={{1,3}};
    initializeSceneIdentity(state);
    ObjectGraph boundGraph;boundGraph.add(1);boundGraph.add(3);boundGraph.connect(1,3);
    snapshot=SceneSnapshot::fromState(state);
    displayed=readSceneTransformPaths(*snapshot,boundGraph,ids);
    if (!displayed) throw std::runtime_error("resolve protected-axis resize geometry");
    basis=makeSceneResizeBasis(*snapshot,boundGraph,screen,*displayed,frame,targets);
    check(basis && !basis->availability.allows(corner) && !basis->availability.allows({1,0}) &&
        basis->availability.allows({0,1}),"a child-owned width keeps the editable height handle available");

    ProbeState linked;
    linked.objects={body(1,400,780,100,80),body(2,0,0,70,90)};
    linked.objects[0].custom.slot.emplace();
    linked.objects[1].custom.item.emplace();
    linked.links={{1,2}};
    initializeSceneIdentity(linked);
    ObjectGraph linkedGraph;linkedGraph.add(1);linkedGraph.add(2);linkedGraph.connect(1,2);
    auto linkedSnapshot=SceneSnapshot::fromState(linked);
    linked.objects[0]=planSlotItemSizeLink(*linkedSnapshot,linkedGraph,1,true);
    linkedSnapshot=SceneSnapshot::fromState(linked);
    const auto linkedWorld=readSceneTransformPaths(*linkedSnapshot,linkedGraph,ids);
    if (!linkedWorld) throw std::runtime_error("resolve linked corner resize geometry");
    const std::array linkedTargets{SceneResizeTarget{1,true,true}};
    const SceneResizeFrame slotFrame{{400,300},{1,0},{0,1},100,80,false};
    const auto slotBasis=makeSceneResizeBasis(*linkedSnapshot,linkedGraph,screen,*linkedWorld,slotFrame,linkedTargets);
    if (!slotBasis || !slotBasis->availability.allows(corner)) throw std::runtime_error("create linked corner resize basis");
    const auto slotLarger=planSceneResizeGesture(*linkedSnapshot,linkedGraph,screen,*slotBasis,corner,{50,40});
    const auto linkedAfter=linkedSnapshot->patch(slotLarger.objects,std::nullopt,linked.generation);
    check(slotLarger.objects.size()==2 && linkedAfter->object(1)->transform.width==150 && linkedAfter->object(1)->transform.height==120 &&
        linkedAfter->object(2)->transform.width==105 && linkedAfter->object(2)->transform.height==135 &&
        linkedAfter->object(1)->transform.scale==1 && linkedAfter->object(2)->transform.scale==1,
        "corner resize shares the editable Slot size and updates its linked Item exactly once");
}

void canvasSlotItemTransforms() {
    const Screen screen{{0,0,1920,1080},96,1,
        {{L"main",{0,0,1920,1080},{0,0,1920,1040},96,1,true},
         {L"detail",{-1600,0,0,900},{-1600,0,0,900},144,1.25,false}}};
    ProbeState state;
    auto& slot=state.objects.emplace_back();
    slot.id=1;slot.custom.slot.emplace();
    slot.transform.x=400;slot.transform.y=350;
    slot.transform.width=100;slot.transform.height=80;slot.transform.sizeExplicit=true;
    auto& item=state.objects.emplace_back();
    item.id=2;item.custom.item.emplace();
    item.transform.x=10;item.transform.y=-10;
    item.transform.width=40;item.transform.height=30;item.transform.sizeExplicit=true;
    state.links={{1,2}};
    initializeSlotItemLink(state.objects[0],state.objects[1]);
    initializeSceneIdentity(state);
    const auto& newLink=state.objects[0].custom.slot->itemSizeLink;
    check(newLink && newLink->sizeEnabled && newLink->positionRatios==SlotItemPositionRatios{0.1,-0.125},
        "a newly attached compatible Item keeps its position ratio and starts with linked dimensions");
    state.objects[0].custom.slot->itemSizeLink->sizeEnabled=false;

    ObjectGraph graph;graph.add(1);graph.add(2);graph.connect(1,2);
    auto snapshot=SceneSnapshot::fromState(state);
    Object alias=state.objects[0].transform;
    alias.monitorId=L"detail";alias.rotation=90;alias.scale=2;
    const auto move=makeSceneSlotItemMoveBasis(*snapshot,graph,2,alias);
    if (!move) throw std::runtime_error("prepare independent Item position handle");
    check(planSceneSlotItemMoveGesture(*snapshot,graph,screen,*move,{}).objects.empty(),
        "a stationary Item move handle does not create a transform edit");
    const auto pixelDelta=[&](Point delta) {
        const auto factor=screen.forMonitor(alias.monitorId).layoutFactor()*alias.scale;
        const auto logical=rotateScenePoint({delta.x*factor,delta.y*factor},alias.rotation);
        return Point{logical.x,-logical.y};
    };
    const auto moved=planSceneSlotItemMoveGesture(*snapshot,graph,screen,*move,pixelDelta({120,-52}));
    const auto result=snapshot->patch(moved.objects,std::nullopt,state.generation);
    const auto ratios=sceneSlotItemPosition(*result->object(1),*result->object(2));
    check(moved.objects.size()==2 && result->object(1)->transform==snapshot->object(1)->transform &&
        result->object(2)->transform.x==130 && result->object(2)->transform.y==-62 &&
        savedObjectSize(*result->object(2))==savedObjectSize(*snapshot->object(2)) &&
        std::abs(ratios.x-1.3)<1e-12 && std::abs(ratios.y+0.775)<1e-12,
        "a rotated, scaled alias on a different-DPI monitor moves both relative axes without changing either size or clamping to the Slot");
    SceneTransformEditRequest percent{ProjectProperty::X,ratios.x*100,{},true,true};
    auto inspector=snapshot->patch(planSceneTransformEdit(*snapshot,graph,{2},percent).objects,std::nullopt,state.generation);
    percent.field=ProjectProperty::Y;percent.value=ratios.y*100;
    inspector=inspector->patch(planSceneTransformEdit(*inspector,graph,{2},percent).objects,std::nullopt,state.generation);
    check(inspector->object(2)->transform==result->object(2)->transform &&
        sceneSlotItemPosition(*inspector->object(1),*inspector->object(2))==ratios,
        "the canvas Item handle computes the same saved ratios and local pose as ObjectEditor X and Y");

    const ObjectId itemId[]{2};
    const auto displayedItems=readSceneTransformPaths(*snapshot,graph,itemId);
    const auto displayedItem=composeTransform(alias,snapshot->object(2)->transform);
    const SceneResizeFrame itemFrame{{-800,450},{0,1},{-1,0},150,112.5,false};
    const std::array itemTargets{SceneResizeTarget{2,true,false,&displayedItem,&alias}};
    const auto itemResize=displayedItems?makeSceneResizeBasis(*snapshot,graph,screen,*displayedItems,itemFrame,itemTargets):std::nullopt;
    if (!itemResize) throw std::runtime_error("prepare independent Item size handle");
    const auto widened=planSceneResizeGesture(*snapshot,graph,screen,*itemResize,{1,0},pixelDelta({20,0}));
    const auto wider=snapshot->patch(widened.objects,std::nullopt,state.generation);
    check(wider->object(2)->transform.width==80 && wider->object(2)->transform.height==30 &&
        wider->object(2)->transform.x==10 && wider->object(2)->transform.y==-10 &&
        wider->object(1)->transform==snapshot->object(1)->transform &&
        sceneSlotItemPosition(*wider->object(1),*wider->object(2))==SlotItemPositionRatios{0.1,-0.125},
        "the rotated alias side handle expands equally from the authored Item centre without moving its Slot");
    const auto corner=planSceneResizeGesture(*snapshot,graph,screen,*itemResize,{1,1},
        {-itemFrame.height/2,itemFrame.width/2});
    const auto larger=snapshot->patch(corner.objects,std::nullopt,state.generation);
    check(savedObjectSize(*larger->object(2))==SceneObjectSize{80,60} &&
        larger->object(2)->transform.x==10 && larger->object(2)->transform.y==-10 &&
        sceneSlotItemPosition(*larger->object(1),*larger->object(2))==SlotItemPositionRatios{0.1,-0.125},
        "the rotated alias corner handle enlarges both dimensions around the same persisted centre and offset ratios");

    const auto enabled=planSlotItemSizeLink(*snapshot,graph,1,true);
    const auto linked=snapshot->patch({enabled},std::nullopt,state.generation);
    const auto linkedMove=makeSceneSlotItemMoveBasis(*linked,graph,2,alias);
    if (!linkedMove) throw std::runtime_error("prepare linked Item position handle");
    const auto linkedEdits=planSceneSlotItemMoveGesture(*linked,graph,screen,*linkedMove,pixelDelta({120,-52}));
    const auto linkedResult=linked->patch(linkedEdits.objects,std::nullopt,state.generation);
    const auto* updatedLink=activeSlotItemSizeLink(*linkedResult,graph,1);
    check(updatedLink && updatedLink->sizeEnabled && linkedResult->object(2)->transform==result->object(2)->transform &&
        linkedResult->object(1)->transform==result->object(1)->transform &&
        sceneSlotItemPosition(*linkedResult->object(1),*linkedResult->object(2))==ratios,
        "the same Item move updates only relative position with linking on");
    const auto linkedResize=planSceneResizeGesture(*linked,graph,screen,*itemResize,{1,1},
        {-itemFrame.height/2,itemFrame.width/2});
    const auto linkedLarger=linked->patch(linkedResize.objects,std::nullopt,state.generation);
    const auto* resizedLink=activeSlotItemSizeLink(*linkedLarger,graph,1);
    check(savedObjectSize(*linkedLarger->object(2))==SceneObjectSize{80,60} &&
        savedObjectSize(*linkedLarger->object(1))==SceneObjectSize{200,160} &&
        linkedLarger->object(2)->transform.x==10 && linkedLarger->object(2)->transform.y==-10 &&
        resizedLink && resizedLink->sizeEnabled,
        "a linked Item corner resizes around the Item centre and drives its owning Slot");

    const EditorResizeFrame frame{{{450,400},{0,1},{-1,0},128,96,false},desktopFrontSurface,1};
    const SceneResizeAvailability directions{true,true,true};
    auto handles=editorResizeHandles(frame,screen,directions);
    const auto mode=editorSlotItemMoveToggle(frame,screen,handles,&frame);
    check(handles.size()==8 && mode && mode->hit.togglesItemMove(),
        "when the mode is off, coincident frames retain the Slot handles and single move toggle");
    if (mode) handles.push_back(*mode);
    check(std::ranges::all_of(handles,[&](const EditorResizeHandle& handle) {
        const auto hit=hitEditorResizeHandle(handles,handle.center);
        return hit && hit->slotItem==handle.hit.slotItem && hit->handle==handle.hit.handle;
    }),"all coincident-frame handles still hit their own target and axis");
    check(std::ranges::count_if(handles,[](const EditorResizeHandle& handle) { return handle.hit.togglesItemMove(); })==1 &&
        !hitEditorResizeHandle(handles,frame.geometry.center),
        "the single toggle is separate from body input");
    const EditorResizeFrame tiny{{{450,400},{1,0},{0,1},1,1,false},desktopFrontSurface,1};
    const auto tinyToggle=editorSlotItemMoveToggle(tiny,screen);
    check(tinyToggle && tinyToggle->hit.togglesItemMove() &&
        !hitEditorResizeHandle(std::span(&*tinyToggle,1),tiny.geometry.center),
        "the move glyph keeps even a one-pixel Item body available for transfer");

    auto& group=state.objects.emplace_back();
    group.id=3;group.custom.objectGroup.emplace().cells.emplace(SlotGridCell{},1);
    state.links.push_back({3,1});
    initializeSceneIdentity(state);
    graph.add(3);graph.connect(3,1);
    snapshot=SceneSnapshot::fromState(state);
    const ObjectId slotId[]{1};
    const auto displayed=readSceneTransformPaths(*snapshot,graph,slotId);
    const SceneResizeFrame slotFrame{{400,730},{1,0},{0,1},100,80,false};
    const std::array targets{SceneResizeTarget{1,true,true,nullptr,nullptr,true}};
    const auto basis=displayed?makeSceneResizeBasis(*snapshot,graph,screen,*displayed,slotFrame,targets):std::nullopt;
    if (!basis) throw std::runtime_error("prepare centered managed Slot size handle");
    const auto resized=planSceneResizeGesture(*snapshot,graph,screen,*basis,{1,0},{25,0});
    const auto resizedSnapshot=snapshot->patch(resized.objects,std::nullopt,state.generation);
    check(resizedSnapshot->object(1)->transform.x==400 && resizedSnapshot->object(1)->transform.width==150 &&
        resizedSnapshot->object(2)->transform.x==15 && resizedSnapshot->object(2)->transform.width==40,
        "a managed Slot resizes around its grid center and keeps the unlinked Item size and relative position");
}

void slotItemSnapGuides() {
    const Screen screen{{0,0,1920,1080},96,1,
        {{L"main",{0,0,1920,1080},{0,0,1920,1040},96,1,true},
         {L"alias",{-1600,0,0,900},{-1600,0,0,900},144,1.25,false}}};
    ProbeState state;
    SavedObject slot,item;
    slot.id=1;slot.custom.slot.emplace();slot.transform.width=100;slot.transform.height=40;
    item.id=2;item.custom.item.emplace();item.transform.x=20;item.transform.y=-12;
    initializeSlotItemLink(slot,item);
    // The saved inspector ratio and the rendered whole-unit centre can differ.
    slot.custom.slot->itemSizeLink->positionRatios=SlotItemPositionRatios{0.202,-0.305};
    state.objects={slot,item};state.links={{1,2}};
    initializeSceneIdentity(state);
    const auto snapshot=SceneSnapshot::fromState(state);
    ObjectGraph graph;graph.add(1);graph.add(2);graph.connect(1,2);
    auto alias=slot.transform;
    alias.x=460;alias.y=160;alias.scale=2;alias.monitorId=L"alias";
    const auto viewport=screen.forMonitor(alias.monitorId);
    const auto slotCentre=viewport.toPixels({alias.x,alias.y});
    const auto sizeFactor=viewport.layoutFactor()*alias.scale;
    const auto snapRig=[&](double rotation) {
        auto pose=alias;
        pose.rotation=rotation;
        const auto displayedItem=composeTransform(pose,item.transform);
        const auto basis=makeSceneSlotItemMoveBasis(*snapshot,graph,item.id,pose,SceneSlotItemMovePresentation{
            viewport.toPixels({displayedItem.x,displayedItem.y}),
            {slotCentre,unrotateScenePoint({1,0},rotation),unrotateScenePoint({0,1},rotation),
                alias.width*sizeFactor,alias.height*sizeFactor,false}});
        if (!basis) throw std::runtime_error("prepare displayed alias Slot/Item snap fixture");
        return *basis;
    };
    const auto displace=[](const SceneSlotItemMoveBasis& move,Point desired) {
        const auto itemCentre=move.presentation->itemCentre;
        return Point{desired.x-itemCentre.x,desired.y-itemCentre.y};
    };
    const auto evaluate=[&](const SceneSlotItemMoveBasis& move,Point raw,bool shift,DragSnapResult& guides) {
        const auto plan=planSceneSlotItemMoveGesture(*snapshot,graph,screen,move,displace(move,raw),shift,&guides);
        return snapshot->patch(plan.objects,std::nullopt,state.generation);
    };
    const auto closeFloat=[](double left,double right) { return std::abs(left-right)<1e-8; };
    const auto plain=snapRig(0),rotated=snapRig(45),diagonal=snapRig(30);
    DragSnapResult guides;
    const auto centre=evaluate(rotated,{slotCentre.x+18,slotCentre.y-18},true,guides);
    const auto centred=sceneSlotItemPosition(*centre->object(slot.id),*centre->object(item.id));
    check(guides.x && guides.y && centre->object(item.id)->transform.x==0 && centre->object(item.id)->transform.y==0 &&
        closeFloat(centred.x,0) && closeFloat(centred.y,0) && centre->object(slot.id)->transform==snapshot->object(slot.id)->transform,
        "both screen axes snap at 12 OS DIPs on the displayed alias monitor using the saved relative Item centre");
    const auto halfChord=alias.height*sizeFactor/(2*std::sqrt(0.5));
    check(guides.x && closeFloat(guides.x->first,slotCentre.y-halfChord) && closeFloat(guides.x->last,slotCentre.y+halfChord) &&
        guides.y && closeFloat(guides.y->first,slotCentre.x-halfChord) && closeFloat(guides.y->last,slotCentre.x+halfChord),
        "screen-parallel guidance ends at the actual rotated Slot edges");
    const DragSnapGuides display{item.id,ObjectPosition::Desktop,alias.monitorId,guides.x,guides.y,false};
    const auto rendered=dragSnapGuideItems(display,screen);
    check(rendered.size()==2 && rendered[0].detailTier==DetailPaintTier::Overlay &&
        closeFloat(rendered[0].geometry.right-rendered[0].geometry.left,1.5) &&
        closeFloat(rendered[1].geometry.bottom-rendered[1].geometry.top,1.5),
        "guide paint has one local-monitor OS DIP thickness in the renderer coordinate space");

    const auto x=evaluate(plain,{slotCentre.x+17,slotCentre.y+60},true,guides);
    check(guides.x && !guides.y && x->object(2)->transform.x==0 && x->object(2)->transform.y!=0,
        "X can snap independently while the other screen axis retains the raw move");
    const auto y=evaluate(plain,{slotCentre.x+60,slotCentre.y-17},true,guides);
    check(!guides.x && guides.y && y->object(2)->transform.x!=0 && y->object(2)->transform.y==0,
        "Y can snap independently while the other screen axis retains the raw move");
    const auto& displayed=rotated.presentation->itemCentre;
    const auto rawOutside=Point{slotCentre.x+18.125,displayed.y+90};
    const auto outside=evaluate(rotated,rawOutside,true,guides);
    check(!guides.x && !guides.y,"distances above 12 OS DIPs produce no independent Item guide");
    const auto unsnappedOutside=evaluate(rotated,rawOutside,false,guides);
    check(outside->object(2)->transform==unsnappedOutside->object(2)->transform,
        "the independent Item hits neither screen centre nor grid when outside the Slot threshold");
    const auto closeEnough=evaluate(diagonal,{slotCentre.x+14,slotCentre.y+30},true,guides);
    const auto diagonalCentre=[&](const auto& scene) {
        const auto world=composeTransform(diagonal.presentedSlot,scene->object(item.id)->transform);
        return viewport.toPixels({world.x,world.y});
    };
    const auto closeError=std::abs(diagonalCentre(closeEnough).x-slotCentre.x);
    check(guides.x && !guides.y && closeError>0.00001 && closeError<=viewport.factor()/2,
        "a 30-degree Slot at 144 DPI keeps the one-axis guide if the saved centre is inside the stripe");
    const auto tooFar=evaluate(diagonal,{slotCentre.x+14,slotCentre.y+24},true,guides);
    check(!guides.x && !guides.y && std::abs(diagonalCentre(tooFar).x-slotCentre.x)>viewport.factor()/2,
        "whole-unit rounding suppresses a guide when the actual Item centre falls outside the stripe");

    const Point stationary{slotCentre.x+9,slotCentre.y+12};
    bool shift=false;
    unsigned updates=0;
    const auto onEdge=[&](bool moving,bool down,bool repeat) {
        if (const auto value=dragSnapShiftEdge(moving,shift,down,repeat)) {
            shift=*value;
            ++updates;
            return evaluate(rotated,stationary,shift,guides);
        }
        return SceneSnapshot::Ref{};
    };
    check(!onEdge(false,true,false) && !onEdge(true,true,true),"idle and key-repeat samples do not reevaluate a drag");
    const auto keyedSnap=onEdge(true,true,false);
    check(keyedSnap && guides.x && guides.y && updates==1,"pressing Shift reuses the stationary raw drag pointer");
    check(!onEdge(true,true,false) && updates==1,"releasing one Shift while the other is held leaves the drag unchanged");
    const auto keyedRaw=onEdge(true,false,false);
    const auto raw=evaluate(rotated,stationary,false,guides);
    check(keyedRaw && !guides.x && !guides.y && updates==2 && keyedRaw->object(2)->transform==raw->object(2)->transform,
        "the final Shift release restores the same unsnapped pose without mouse movement");
}

void sceneAngleControls(const std::filesystem::path& root) {
    ProbeState state;
    initializeSceneIdentity(state);
    SavedObject slot,item,level,fullTurn;
    slot.id=1;slot.custom.slot.emplace();slot.transform.rotation=40;
    item.id=2;item.custom.item.emplace();item.transform.rotation=-50;
    level.id=3;level.basic.image.emplace();level.basic.image->shadow.angle=15.125;
    fullTurn.id=4;fullTurn.transform.rotation=360;fullTurn.basic.text.emplace();fullTurn.basic.text->shadow.angle=360;
    state.objects={slot,item,level,fullTurn};state.links={{1,2}};state.nextObjectId=5;
    ObjectGraph graph;
    for (auto& object:state.objects) {
        object.transform.loadOrder=static_cast<std::int64_t>(object.id);
        graph.add(object.id);
    }
    graph.connect(1,2);
    const auto original=SceneSnapshot::fromState(state);
    const ObjectId itemId[]{2};
    const auto originalWorld=readSceneTransformPaths(*original,graph,itemId);
    check(originalWorld && sceneTransformValue(ProjectProperty::Rotation,originalWorld->at(2),item.transform)==350 &&
        sameAngleDirection(-180,180),"legacy rotation projects to its positive on-screen direction");
    auto unchanged=planSceneTransformEdit(*original,graph,{2},{ProjectProperty::Rotation,350});
    check(unchanged.objects.empty() && unchanged.value==350 && original->object(2)->transform.rotation==-50,
        "entering the legacy item direction leaves the local rotation unchanged");
    unchanged=planSceneTransformEdit(*original,graph,{3,4},{ProjectProperty::Rotation,360});
    check(unchanged.objects.empty() && unchanged.value==0,"0 and 360 share a mixed-selection value without a scene edit");
    for (const auto angle:{0.0,90.0,180.0,270.0,360.0}) {
        const auto plan=planSceneTransformEdit(*original,graph,{2},{ProjectProperty::Rotation,angle});
        const auto updated=original->patch(plan.objects,std::nullopt,state.generation);
        const auto world=readSceneTransformPaths(*updated,graph,itemId);
        check(world && sameAngleDirection(world->at(2).rotation,angle) &&
            updated->object(1)->transform==original->object(1)->transform,
            "world angle applies to a child while preserving its parent transform");
    }
    SceneTransformEditRequest relative{ProjectProperty::Rotation,310};
    relative.localSpace=true;
    check(planSceneTransformEdit(*original,graph,{2},relative).objects.empty(),
        "an equivalent local-space item angle leaves its existing representation unchanged");
    check(validAngleInput(0) && validAngleInput(360) && !validAngleInput(-1) && !validAngleInput(361),
        "the editor admits both endpoints and rejects out-of-range angles");

    auto imageShadow=level.basic.image->shadow;
    auto text=*fullTurn.basic.text;
    check(applyImageShadowPatch(imageShadow,{ImageShadowProperty::Angle,0.0}) &&
        applyImageShadowPatch(imageShadow,{ImageShadowProperty::Angle,360.0}) && imageShadow.angle==0 &&
        applyTextPatch(text,{TextProperty::ShadowAngle,0.0}) && text.shadow.angle==360 &&
        imageShadow.angleRadians()==text.shadow.angleRadians(),"shadow endpoints preserve storage and render the same direction");
    check(applyImageShadowPatch(imageShadow,{ImageShadowProperty::Angle,90.125}) && imageShadow.angle==90.125 &&
        applyTextPatch(text,{TextProperty::ShadowAngle,90.125}) && text.shadow.angle==90.125 &&
        !applyImageShadowPatch(imageShadow,{ImageShadowProperty::Angle,450.0}) &&
        !applyTextPatch(text,{TextProperty::ShadowAngle,-1.0}),"shadow input keeps fractional precision and rejects invalid angles");
    const auto right=rotateScenePoint({1,0},90);
    check(std::abs(right.x)<1e-12 && right.y==-1 && std::sin(text.shadow.angleRadians())>0,
        "positive rotation and positive shadow angle both turn clockwise on screen");
    const auto path=root/L"angle-controls.bin";
    const auto code=saveProbeState(path,original->materialize());
    const auto reloaded=loadProbeState(path);
    check(SUCCEEDED(code) && SUCCEEDED(reloaded.code) && reloaded.state.objects.size()==4 &&
        reloaded.state.objects[1].transform.rotation==-50 && reloaded.state.objects[3].transform.rotation==360 &&
        reloaded.state.objects[2].basic.image->shadow.angle==15.125 && reloaded.state.objects[3].basic.text->shadow.angle==360,
        "scene save and reload retain raw legacy angles and fractional shadow values");
}

void canvasRotationGesture(const std::filesystem::path& root) {
    ProbeState state;
    initializeSceneIdentity(state);
    SavedObject slot,item,other;
    slot.id=1;slot.custom.slot.emplace();
    slot.transform.x=100;slot.transform.y=100;slot.transform.scale=2;slot.transform.rotation=90;
    slot.transform.width=100;slot.transform.height=100;slot.transform.monitorId=L"left";
    item.id=2;item.custom.item.emplace();item.transform.x=20;item.transform.rotation=-100;
    initializeSlotItemLink(slot,item);
    other.id=3;other.transform.x=50;other.transform.y=50;other.transform.rotation=15;other.transform.monitorId=L"right";
    state.objects={slot,item,other};state.links={{1,2}};state.nextObjectId=4;
    ObjectGraph graph;
    for (auto& object:state.objects) {
        object.transform.loadOrder=static_cast<std::int64_t>(object.id);
        graph.add(object.id);
    }
    graph.connect(1,2);
    const auto before=SceneSnapshot::fromState(state);
    const Screen screen{{0,0,400,400},96,1,{
        {L"left",{0,0,400,400},{0,0,400,400},96,1,true},
        {L"right",{400,0,800,400},{400,0,800,400},192,1,false}}};
    const SceneResizeFrame frame{{400,300},{1,0},{0,1},300,200,true};
    const auto along=[](Point center,double degrees) {
        const auto ray=unrotateScenePoint({40,0},degrees);
        return Point{center.x+ray.x,center.y+ray.y};
    };

    const auto single=makeSceneRotationBasis(*before,graph,screen,frame,{2});
    if (!single) throw std::runtime_error("create single rotation basis");
    check(!single->aggregate && single->pivot.x==100 && single->pivot.y==340,
        "a single selected object's pivot supersedes its aggregate outline center");
    const auto from=along(single->pivot,0);
    const auto at20=along(single->pivot,20);
    const auto turn=planSceneRotationGesture(*before,graph,*single,from,at20,false);
    check(turn.objects.size()==1 && turn.objects[0].id==2 && turn.objects[0].transform.x==20 &&
        turn.objects[0].transform.y==0 && turn.objects[0].transform.rotation==-80 && turn.value==10,
        "clockwise single rotation crosses zero and edits only the existing local rotation field");
    const auto snapped=planSceneRotationGesture(*before,graph,*single,from,at20,true);
    check(snapped.value==15 && snapped.objects.size()==1 && snapped.objects[0].transform.rotation==-75,
        "single rotation with Shift snaps the displayed world angle");
    check(planSceneRotationGesture(*before,graph,*single,from,from,true).objects.empty(),
        "a Shift press without a drag has no edit");
    bool refusedPivot=false;
    try { (void)planSceneRotationGesture(*before,graph,*single,from,single->pivot,false); }
    catch (HRESULT code) { refusedPivot=code==E_BOUNDS; }
    check(refusedPivot,"a pointer sample on the pivot has no unstable angle");

    const auto group=makeSceneRotationBasis(*before,graph,screen,frame,{1,2,3});
    if (!group) throw std::runtime_error("create aggregate rotation basis");
    const auto groupPress=along(group->pivot,0);
    const auto groupPoint=along(group->pivot,90);
    const auto orbit=planSceneRotationGesture(*before,graph,*group,groupPress,groupPoint,false);
    const auto rotated=before->patch(orbit.objects,std::nullopt,state.generation);
    check(orbit.objects.size()==2 && rotated->object(2)->transform==before->object(2)->transform &&
        rotated->object(1)->transform.x==400 && rotated->object(1)->transform.y==400 && rotated->object(1)->transform.rotation==180 &&
        rotated->object(3)->transform.x==0 && rotated->object(3)->transform.y==0 && rotated->object(3)->transform.rotation==105,
        "aggregate rotation transforms each selected hierarchy root once in physical pixels across monitor DPI");
    const auto step=planSceneRotationGesture(*before,graph,*group,groupPress,along(group->pivot,22),true);
    const auto stepped=before->patch(step.objects,std::nullopt,state.generation);
    check(stepped->object(1)->transform.rotation==105 && stepped->object(3)->transform.rotation==30,
        "aggregate Shift snap uses the shared delta and preserves differing start angles");

    const auto withItem=makeSceneRotationBasis(*before,graph,screen,frame,{2,3});
    if (!withItem) throw std::runtime_error("create rotation for separate Item and unrelated root");
    const auto itemOrbit=planSceneRotationGesture(*before,graph,*withItem,groupPress,groupPoint,false);
    const auto linked=before->patch(itemOrbit.objects,std::nullopt,state.generation)->materialize();
    const auto path=root/L"canvas-rotation.bin";
    const auto saved=saveProbeState(path,linked);
    const auto reloaded=loadProbeState(path);
    check(SUCCEEDED(saved) && SUCCEEDED(reloaded.code) && reloaded.state.objects.size()==3 &&
        reloaded.state.objects[0].transform==before->object(1)->transform &&
        reloaded.state.objects[0].custom.slot->itemSizeLink->positionRatios==SlotItemPositionRatios{-1.5,1.3} &&
        reloaded.state.objects[1].transform.x==-150 && reloaded.state.objects[1].transform.y==130 &&
        sameAngleDirection(reloaded.state.objects[1].transform.rotation,-10),
        "a rotated Item rebases its Slot ratios and survives a cold read without rotating the unselected parent");

    auto blocked=*before->object(3);
    blocked.transform.blockEditInput=true;
    const auto blockedScene=before->patch({blocked},std::nullopt,state.generation);
    check(!makeSceneRotationBasis(*blockedScene,graph,screen,frame,{1,3}),
        "a restricted root prevents partial aggregate rotation");
}

void slotItemSizeLinkPersistence(const std::filesystem::path& root) {
    ProbeState state;
    SavedObject slot,item,other;
    slot.id=1;slot.custom.slot.emplace();slot.transform.width=100;slot.transform.height=80;
    item.id=2;item.custom.item.emplace();item.transform.width=70;item.transform.height=90;
    item.transform.x=5;item.transform.y=-8;item.transform.rotation=25;
    other.id=3;other.custom.slot.emplace();
    state.objects={slot,item,other};state.links={{1,2}};
    initializeSceneIdentity(state);
    ObjectGraph graph;
    for (const auto& object:state.objects) graph.add(object.id);
    graph.connect(1,2);
    auto before=SceneSnapshot::fromState(state);
    check(canEnableSlotItemSizeLink(*before,graph,1) && !canEnableSlotItemSizeLink(*before,graph,3),
        "only the Slot with an attached Item can capture the sizes");
    auto conflict=slot;conflict.basic.childSize=ChildSizeComponent{2,true,false,0,0};
    auto conflicted=before->patch({conflict},std::nullopt,state.generation);
    check(!canEnableSlotItemSizeLink(*conflicted,graph,1),"reverse ChildSize and Slot Item size cannot own the same dependency");

    state.objects[0]=planSlotItemSizeLink(*before,graph,1,true);
    const SlotItemSizeLink captured{2,0.7,1.125,SlotItemPositionRatios{0.05,-0.1}};
    check(state.objects[0].custom.slot->itemSizeLink==captured,"enabling captures the Item size and offset relative to its Slot");
    auto sizeOnly=state;
    sizeOnly.objects[0].custom.slot->itemSizeLink->positionRatios.reset();
    const auto originalLink=sizeOnly.objects[0].custom.slot->itemSizeLink;
    for (const auto policy:{SceneInputPolicy::AssetSource,SceneInputPolicy::AssetPackage}) {
        auto exact=sizeOnly;
        check(SUCCEEDED(prepareSceneCandidate(exact,{},nullptr,policy)) &&
            exact.objects[0].custom.slot->itemSizeLink==originalLink &&
            exact.objects[1].transform.x==5 && exact.objects[1].transform.y==-8,
            "exact package preparation preserves the size-only Slot record and Item offset");
    }
    auto compatibility=sizeOnly;
    check(SUCCEEDED(prepareSceneCandidate(compatibility,{},nullptr,SceneInputPolicy::AssetSourceWithDerivedSlotPositions)) &&
        compatibility.objects[0].custom.slot->itemSizeLink==captured,
        "prior package projection reproduces the same position ratios from the authored geometry");
    check(SUCCEEDED(prepareSceneCandidate(sizeOnly)) && sizeOnly.objects[0].custom.slot->itemSizeLink==captured,
        "runtime preparation captures the missing position ratios after exact package admission");
    auto linked=SceneSnapshot::fromState(state);
    check(sceneTransformRestrictions(*linked,graph,*linked->object(2)).canResizeBoth() &&
        !canEditSceneTransformSize(*linked,graph,*linked->object(1),false) &&
        canEditSceneTransformSize(*linked,graph,*linked->object(1),true),
        "the ObjectEditor can resize either linked object without granting generic Slot size writes");
    SceneTransformEditRequest request;
    request.linkedResizeBases=captureSceneSlotItemResizeBases(*linked,graph,{2});
    request.sizes.emplace(2,SceneObjectSize{25,63});
    auto resized=planSceneTransformEdit(*linked,graph,{2},request);
    auto narrow=linked->patch(resized.objects,std::nullopt,state.generation);
    check(resized.objects.size()==2 && narrow->object(1)->transform.width==50 && narrow->object(1)->transform.height==40 &&
        narrow->object(2)->transform.x==3 && narrow->object(2)->transform.y==-4 && narrow->object(2)->transform.rotation==25,
        "an Item aspect change scales the Slot uniformly and keeps the Item relative placement");
    const SceneTransformEditRequest move{ProjectProperty::X,-2,{},false};
    const auto moved=planSceneTransformEdit(*narrow,graph,{2},move);
    const auto updatedPosition=narrow->patch(moved.objects,std::nullopt,state.generation);
    check(updatedPosition->object(1)->transform.x==narrow->object(1)->transform.x-5 &&
        updatedPosition->object(2)->transform.x==3 && moved.value==-2,
        "editing Item screen X moves the Slot by the same amount with the Item offset retained");
    auto batchBaseline=narrow->materialize();
    check(SUCCEEDED(prepareSceneCandidate(batchBaseline)),"prepare the accepted narrow Slot for a native batch edit");
    const std::array<ObjectId,1> itemOnly{2};
    const auto batchMove=editComponentsBatch(batchBaseline,itemOnly,
        ProjectBatchComponentEdit{BatchPatchField{{ProjectProperty::X,-2.0}}});
    check(SUCCEEDED(batchMove.code) && batchMove.changedIds==std::set<ObjectId>{1,2} &&
        batchMove.candidate.objects[1].transform.x==-2 &&
        batchMove.candidate.objects[0].custom.slot->itemSizeLink->positionRatios==SlotItemPositionRatios{-0.04,-0.1},
        "the native local-coordinate batch edit persists the Item and its owning Slot ratio");
    request.sizes[2]={70,80};
    auto widened=planSceneTransformEdit(*narrow,graph,{2},request);
    auto resizedAgain=narrow->patch(widened.objects,std::nullopt,state.generation);
    check(resizedAgain->object(1)->transform.width==94 && resizedAgain->object(1)->transform.height==75 &&
        resizedAgain->object(2)->transform.width==70 && resizedAgain->object(2)->transform.height==80,
        "a repeated preview scales the Slot from the original gesture geometry");
    request.sizes[2]={70,90};
    auto originalSize=planSceneTransformEdit(*resizedAgain,graph,{2},request);
    auto restored=resizedAgain->patch(originalSize.objects,std::nullopt,state.generation);
    check(restored->object(1)->transform.width==100 && restored->object(1)->transform.height==80 &&
        restored->object(1)->custom.slot->itemSizeLink==captured,"restoring the Item dimensions restores the original Slot link");

    SceneTransformEditRequest bodyRequest;
    bodyRequest.resizeLinkedSlot=true;
    bodyRequest.sizes.emplace(1,SceneObjectSize{200,80});
    auto bodyResized=restored->patch(planSceneTransformEdit(*restored,graph,{1},bodyRequest).objects,
        std::nullopt,state.generation);
    check(bodyResized->object(1)->transform.width==200 && bodyResized->object(1)->transform.height==80 &&
        bodyResized->object(2)->transform.width==99 && bodyResized->object(2)->transform.height==127 &&
        bodyResized->object(2)->transform.x==10 && bodyResized->object(2)->transform.y==-8,
        "editing the Slot aspect preserves the Item aspect and its normalized position");
    auto settledBody=bodyResized->materialize();
    check(SUCCEEDED(prepareSceneCandidate(settledBody)) && settledBody.objects[0].transform.width==200 &&
        settledBody.objects[0].transform.height==80,
        "resolving a linked pair keeps the explicitly edited Slot aspect");

    const auto itemBeforeImage=restored->object(2)->transform;
    UserEditPatch imageChange;
    auto updated=*restored->object(1);
    updated.basic.image.emplace();
    updated.basic.image->path=L"C:\\gallery-fixture\\slot.png";
    updated.basic.image->width=updated.transform.width;
    updated.basic.image->height=updated.transform.height;
    imageChange.objects.push_back(std::move(updated));
    const UserEditImageResize shape{{1},432,154};
    check(SUCCEEDED(prepareUserEditGeometry(*restored,imageChange,{},graph,&shape)) &&
        imageChange.objects.size()==1 && imageChange.objects[0].transform.width==100 &&
        imageChange.objects[0].transform.height==80 && imageChange.objects[0].custom.slot->itemSizeLink==captured,
        "a gallery image on a linked Slot retains the Item-driven dimensions");
    UserEditPatch itemImageChange;
    auto updatedItem=*restored->object(2);
    updatedItem.basic.image.emplace().path=L"C:\\gallery-fixture\\other-item.gif";
    setObjectSizeFields(updatedItem.transform,updatedItem.basic,itemBeforeImage.width,itemBeforeImage.height,false,false);
    itemImageChange.objects.push_back(updatedItem);
    const UserEditImageResize itemShape{{2},100,100};
    const auto changedItemGeometry=prepareUserEditGeometry(*restored,itemImageChange,{},graph,&itemShape);
    const auto itemOverlay=restored->patch(itemImageChange.objects,std::nullopt,state.generation);
    check(SUCCEEDED(changedItemGeometry) && itemOverlay->object(2)->transform==itemBeforeImage &&
        itemOverlay->object(1)->transform==restored->object(1)->transform &&
        itemOverlay->object(1)->custom.slot->itemSizeLink==captured,
        "a different Slot Item image retains both saved transforms and the Slot-Item ratios");

    auto itemMetadata=restored->metadataRoot();
    gallery_scene::record(itemMetadata,itemImageChange.objects,{2},{{"galleryAssetId","test-gallery"},{"galleryKey","test-gallery:item"}},
        [&](ObjectId id) {return restored->object(id);});
    const auto itemEffective=itemOverlay->patch({},restored->serializeLibraryMetadata(std::move(itemMetadata)),state.generation)->materialize();
    const auto itemUnderlay=gallery_scene::authoring(itemEffective);
    check(itemUnderlay.objects[0].custom.slot->itemSizeLink==captured &&
        itemUnderlay.objects[1].transform==itemBeforeImage,"removing the Item gallery layer restores the original pair");
    auto itemProjected=itemUnderlay;
    gallery_scene::restoreAfterAuthoringSave(itemProjected,itemEffective,itemUnderlay);
    check(itemProjected.objects[0].custom.slot->itemSizeLink==itemOverlay->object(1)->custom.slot->itemSizeLink &&
        itemProjected.objects[1].transform==itemOverlay->object(2)->transform,
        "reapplying the Item gallery layer restores both geometry and link ratios");

    auto galleryMetadata=restored->metadataRoot();
    gallery_scene::record(galleryMetadata,imageChange.objects,{1},{{"galleryAssetId","test-gallery"},{"galleryKey","test-gallery:slot"}},
        [&](ObjectId id) {return restored->object(id);});
    auto selected=restored->patch(imageChange.objects,restored->serializeLibraryMetadata(std::move(galleryMetadata)),state.generation);
    const auto effective=selected->materialize();
    const auto underlay=gallery_scene::authoring(effective);
    check(underlay.objects[0].custom.slot->itemSizeLink==captured && underlay.objects[0].transform.width==100,
        "Studio authoring retains the authored Slot size and link");
    auto projected=underlay;
    gallery_scene::restoreAfterAuthoringSave(projected,effective,underlay);
    check(projected.objects[0].custom.slot->itemSizeLink==captured &&
        projected.objects[0].transform.width==100 && projected.objects[1].transform==itemBeforeImage,
        "restoring the Slot gallery choice leaves the driving Item unchanged");

    const auto path=root/L"slot-item-size.bin";
    const auto saved=restored->materialize();
    check(SUCCEEDED(saveProbeState(path,effective)),"the gallery edit and Slot size link write through the native state codec");
    const auto reloaded=loadProbeState(path);
    check(reloaded.found && SUCCEEDED(reloaded.code) &&
        reloaded.state.objects[0].custom.slot->itemSizeLink==captured &&
        reloaded.state.objects[1].transform==itemBeforeImage,
        "native state loading restores the Item reference, ratios and unchanged Item transform");
    auto transferred=saved;transferred.links={{3,2}};
    SceneEditTransaction transfer;transfer.before=saved;
    check(SUCCEEDED(transfer.prepare(std::move(transferred))) &&
        !transfer.candidate.objects[0].custom.slot->itemSizeLink && !transfer.candidate.objects[2].custom.slot->itemSizeLink &&
        transfer.candidate.objects[1].transform.width==70 && transfer.candidate.objects[1].transform.height==90,
        "moving the captured Item detaches the old link and preserves its last dimensions");
    const auto disabled=planSlotItemSizeLink(*restored,graph,1,false);
    check(disabled.custom.slot->itemSizeLink && !disabled.custom.slot->itemSizeLink->sizeEnabled &&
        disabled.custom.slot->itemSizeLink->positionRatios==captured.positionRatios,
        "disabling size keeps the relative position link");
    auto independent=restored->patch({disabled},std::nullopt,state.generation);
    UserEditPatch independentImageChange;
    independentImageChange.objects.push_back(std::move(updatedItem));
    check(SUCCEEDED(prepareUserEditGeometry(*independent,independentImageChange,{},graph,&itemShape)) &&
        independentImageChange.objects.size()==1 && independentImageChange.objects.front().transform==itemBeforeImage,
        "an Item in a Slot keeps its dimensions when size linking is disabled");
    const SceneTransformEditRequest percent{ProjectProperty::X,12.5,{},true,true};
    const auto movedByRatio=planSceneTransformEdit(*independent,graph,{2},percent);
    independent=independent->patch(movedByRatio.objects,std::nullopt,state.generation);
    const SceneTransformEditRequest slotResize{ProjectProperty::Width,200};
    auto expanded=independent->patch(planSceneTransformEdit(*independent,graph,{1},slotResize).objects,
        std::nullopt,state.generation);
    const auto independentPath=root/L"slot-item-independent-position.bin";
    check(SUCCEEDED(saveProbeState(independentPath,expanded->materialize())),"save the independent position link");
    const auto independentReload=loadProbeState(independentPath);
    check(movedByRatio.value==12.5 && independentReload.found && SUCCEEDED(independentReload.code) &&
        independentReload.state.objects[0].custom.slot->itemSizeLink.has_value() &&
        !independentReload.state.objects[0].custom.slot->itemSizeLink->sizeEnabled &&
        independentReload.state.objects[1].transform.x==25 && independentReload.state.objects[1].transform.width==70,
        "an edited percentage follows the Slot size after save and load with size linking disabled");
}

void imageSelectionObjectDimensions(const std::filesystem::path& root) {
    auto photo=SceneObject::createImage(1);
    photo.object.leftClickAllowed=true;
    photo.basic.editExposure.emplace();
    photo.basic.image->path=L"C:\\image-fixture\\wide.png";
    setObjectSize(photo,160,90);
    ProbeState state;
    state.objects.push_back(saveObject(photo));
    initializeSceneIdentity(state);
    const auto graph=batchGraph(state);
    const auto before=SceneSnapshot::fromState(state);
    auto selected=*before->object(1);
    const auto key=std::wstring(64,L'a')+L".whasset";
    selected.basic.image->path=L"C:\\image-fixture\\"+key;
    UserEditPatch selection;
    selection.objects.push_back(selected);
    const UserEditImageResize resize{{1},300,300};
    check(SUCCEEDED(prepareUserEditGeometry(*before,selection,{},graph,&resize)) &&
        savedObjectSize(selection.objects.front())==std::pair{120.0,120.0},
        "a new image reference changes a regular object to the source ratio at the previous area");

    auto edited=before->patch(selection.objects,std::nullopt,state.generation);
    auto shaped=*edited->object(1);
    setObjectSizeFields(shaped.transform,shaped.basic,104,83,true,false);
    edited=edited->patch({shaped},std::nullopt,state.generation);
    auto selectedAgain=*edited->object(1);
    selectedAgain.basic.image->path=L"C:\\image-fixture\\managed\\"+key;
    UserEditPatch reselection;
    reselection.objects.push_back(selectedAgain);
    check(SUCCEEDED(prepareUserEditGeometry(*edited,reselection,{},graph,&resize)) &&
        reselection.objects.front().transform==shaped.transform,
        "reselecting the same managed image through a different path preserves manual dimensions");

    const auto path=root/L"image-selection-size.bin";
    auto saved=edited->patch(reselection.objects,std::nullopt,state.generation)->materialize();
    check(SUCCEEDED(saveProbeState(path,saved)),"save regular object dimensions independently from its image");
    const auto loaded=loadProbeState(path);
    if (!loaded.found || FAILED(loaded.code) || loaded.state.objects.empty()) {
        check(false,"reload the image-bearing scene");
        return;
    }
    const auto hasSelectedImage=[&](const SavedObject& object) {
        return object.basic.image && object.basic.image->path==selectedAgain.basic.image->path &&
            object.basic.image->width==104 && object.basic.image->height==83;
    };
    check(loaded.state.objects.front().transform==shaped.transform && hasSelectedImage(loaded.state.objects.front()),
        "reloading keeps the saved box and the selected image reference");

    const edit_mode::SceneScope scope{loaded.state.sceneId,{{1,"image-fixture"}},{1},{1}};
    const std::map<ObjectId,edit_mode::ObjectOrigin> origins{{1,{"image-fixture",{"asset",2,"image"}}}};
    std::set<ObjectId> drafts;
    const auto duplicate=edit_mode::duplicateObjects(loaded.state,scope,{1},1,origins,{},drafts);
    check(duplicate.candidate && duplicate.candidate->objects.size()==2 &&
        savedObjectSize(duplicate.candidate->objects.back())==std::pair{104.0,83.0} &&
        hasSelectedImage(duplicate.candidate->objects.back()),
        "duplicating the object carries the logical dimensions and existing image reference");
}

void ownedGroupDefaultFields() {
    ProbeState state;
    state.sceneId=newStateIdentity(); state.generation=1; state.nextObjectId=2;
    state.objects.push_back(saveObject(SceneObject::createGroup(1)));
    edit_mode::SceneEdits edits;
    edits.objects.emplace(1,edit_mode::ObjectOrigin{"fixture-instance",{"fixture",40,"object-group"}});
    edit_mode::writeSceneEdits(state,edits);

    const auto imagePath=[](wchar_t digit) { return L"C:\\group-fixture\\"+std::wstring(64,digit)+L".whasset"; };
    auto source=saveObject(SceneObject::createItem());
    source.basic.editExposure.emplace();
    source.basic.image->path=imagePath(L'a');
    source.basic.clickAction=LaunchAction{L"https://old.example",false,LaunchType::Text};
    source.custom.item->name=L"inherited";
    setObjectSizeFields(source.transform,source.basic,60,50,true,false);
    initializePublicObjectGroup(state,1,"general-object",source);
    const auto get=[&](ObjectId id) -> SavedObject& {
        const auto found=std::ranges::find(state.objects,id,&SavedObject::id);
        if (found==state.objects.end()) throw std::runtime_error("missing public group fixture object");
        return *found;
    };
    const auto config=[&]() -> const ObjectGroupComponent& {return *get(1).custom.objectGroup;};
    const auto first=config().cells.at({0,0}),second=config().cells.at({1,0}),defaults=config().templateId;
    get(first).name=L"unlisted local object title";
    get(first).custom.item->name=L"local launch title";
    get(first).basic.image->path=imagePath(L'b');
    get(first).basic.image->flipX=true;
    get(first).basic.clickAction=LaunchAction{L"https://local.example",false,LaunchType::Text};
    get(first).transform.rotation=15;
    get(first).transform.scale=2;
    setObjectSizeFields(get(first).transform,get(first).basic,73,50,true,false);

    resizePublicObjectGroup(state,1,3,1,12,8);
    const auto third=config().cells.at({2,0});
    check(get(first).basic.image->flipX && get(first).name==L"unlisted local object title" &&
        get(third).basic.image->path==imagePath(L'a'),
        "expanding a public group keeps existing edits and only seeds new cells");
    get(third).basic.image->path.clear();
    auto resourceMetadata=gallery_scene::metadata(state);
    gallery_scene::assignObjectLayer(resourceMetadata,get(second),{{"image",{{"assetId","fixture"},{"key","stale"},
        {"base",profile_detail::utf8(imagePath(L'd'))},{"applied",profile_detail::utf8(imagePath(L'a'))},{"missing",false}}}});
    const nlohmann::json oldSelection={{"layer","default-draft"},{"state","selected"},
        {"sourceImage",{{"managedFile","old-selection.whasset"},{"assetResourceSource","fixture/default/images/local.png"}}}};
    auto& choices=resourceMetadata[resource_layers::selectionKey];
    choices={{"version",1},{"instances",nlohmann::json::object()}};
    choices["authoredObjects"][std::to_string(first)]={{"assetId","fixture"},{"image",oldSelection}};
    state.libraryMetadata=resourceMetadata.dump();
    if (FAILED(prepareSceneCandidate(state))) throw std::runtime_error("prepare the accepted public group fixture");
    const auto before=state;

    auto& target=get(defaults);
    target.name=L"shared title";
    target.custom.item->name=L"shared launch title";
    target.basic.image->path=imagePath(L'c');
    target.basic.image->flipY=true;
    target.basic.clickAction=LaunchAction{L"https://new.example",true,LaunchType::Text};
    target.transform.rotation=30;
    target.transform.scale=1.5;
    setObjectSizeFields(target.transform,target.basic,80,64,true,false);
    resetPublicObjectGroup(state,1);
    check(get(first).name==L"shared title" && get(first).custom.item->name==L"shared launch title" &&
        get(first).basic.image->path==imagePath(L'c') && !get(first).basic.image->flipX && get(first).basic.image->flipY &&
        get(first).basic.clickAction==LaunchAction{L"https://new.example",true,LaunchType::Text} &&
        get(first).transform.rotation==30 && get(first).transform.scale==1.5 &&
        savedObjectSize(get(first))==std::pair{80.0,64.0},
        "the target overwrites independent image, Item name, launch target and shared transform fields");
    check(get(second).custom.item->name==L"shared launch title" && get(second).basic.image->path==imagePath(L'c') &&
        get(second).basic.clickAction==get(defaults).basic.clickAction && get(second).transform.rotation==30 &&
        get(second).transform.scale==1.5 && savedObjectSize(get(second))==std::pair{80.0,64.0},
        "cells already following the target adopt the new settings");
    check(get(third).basic.image && get(third).basic.image->path==imagePath(L'c') && get(third).basic.image->flipY,
        "a previously cleared image receives the target image and style");
    const auto resultingLayers=gallery_scene::metadata(state);
    check(!gallery_scene::selection(resultingLayers,second) && !resultingLayers.contains(resource_layers::selectionKey),
        "the inherited image retires both old image layers so they cannot reappear after reopening");
    SceneEditTransaction history;
    history.before=before;
    auto changed=state;
    ++changed.generation;
    ProbeState undone,redone;
    const auto imageFlipped=[first](const ProbeState& candidate,bool flip) {
        const auto member=std::ranges::find(candidate.objects,first,&SavedObject::id);
        return member!=candidate.objects.end() && member->basic.image && member->basic.image->flipX==flip;
    };
    if (FAILED(history.prepare(std::move(changed)))) throw std::runtime_error("prepare public group edit transaction");
    if (FAILED(history.reverse(history.candidate,undone))) throw std::runtime_error("undo public group edit transaction");
    if (FAILED(history.reapply(undone,redone))) throw std::runtime_error("redo public group edit transaction");
    check(imageFlipped(undone,true) && imageFlipped(redone,false) && redone.links==before.links &&
        gallery_scene::metadata(undone).contains(resource_layers::selectionKey) &&
        !gallery_scene::metadata(redone).contains(resource_layers::selectionKey),
        "the group reset and retired image layers apply in one reversible scene candidate");

    get(defaults).basic.image.reset();
    get(defaults).basic.clickAction.reset();
    resetPublicObjectGroup(state,1);
    check(!get(first).basic.image && !get(first).basic.clickAction && !get(second).basic.image &&
        !get(second).basic.clickAction && !get(third).basic.image && !get(third).basic.clickAction,
        "components removed from the target are removed from every managed cell");
}

void ownedGroupSlotLink(const std::filesystem::path& root) {
    ProbeState state;
    state.sceneId=newStateIdentity(); state.generation=1; state.nextObjectId=2;
    state.objects.push_back(saveObject(SceneObject::createGroup(1)));
    edit_mode::SceneEdits edits;
    edits.objects.emplace(1,edit_mode::ObjectOrigin{"fixture-instance",{"fixture",40,"object-group"}});
    edit_mode::writeSceneEdits(state,edits);

    auto slot=saveObject(SceneObject::createSlot());
    auto item=saveObject(SceneObject::createItem());
    slot.basic.editExposure.emplace();
    item.basic.editExposure.emplace();
    setObjectSizeFields(slot.transform,slot.basic,100,100,true,false);
    setObjectSizeFields(item.transform,item.basic,40,40,true,false);
    initializePublicObjectGroup(state,1,"bubble-slot",slot,{}, {},edit_mode::PreparedSlotItem{"slot-item",item});
    const auto get=[&](ObjectId id) -> SavedObject& {
        const auto found=std::ranges::find(state.objects,id,&SavedObject::id);
        if (found==state.objects.end()) throw std::runtime_error("missing linked group fixture object");
        return *found;
    };
    const auto& group=*get(1).custom.objectGroup;
    const auto templateId=group.templateId,localSlotId=group.cells.at({0,0}),inheritedSlotId=group.cells.at({1,0});
    const auto localItemId=group.publicPrefab->appliedDefaults.at({0,0}).itemId;
    const auto inheritedItemId=group.publicPrefab->appliedDefaults.at({1,0}).itemId;
    auto& localItem=get(localItemId);
    localItem.transform.x=25;
    localItem.transform.y=-20;
    setObjectSizeFields(localItem.transform,localItem.basic,60,50,true,false);
    get(localSlotId).custom.slot->itemSizeLink=captureSlotItemLink(get(localSlotId),localItem,true);
    const auto before=SceneSnapshot::fromState(state);
    auto& target=get(templateId);
    setObjectSizeFields(target.transform,target.basic,200,125,true,false);
    const auto sourceEdits=std::vector{target};
    const auto next=SceneSnapshot::fromState(state);
    ObjectGraph graph;
    for (const auto& object:state.objects) graph.add(object.id);
    for (const auto& link:state.links) graph.connect(link.parent,link.child);
    const auto patch=planPublicObjectGroupDefaultsPatch(*before,*next,graph,1,sourceEdits);
    resetPublicObjectGroup(state,1);
    const auto& link=get(localSlotId).custom.slot->itemSizeLink;
    const auto& inheritedLink=get(inheritedSlotId).custom.slot->itemSizeLink;
    check(link && inheritedLink && link->itemId==localItemId && link->sizeEnabled &&
        link->widthRatio==inheritedLink->widthRatio && link->heightRatio==inheritedLink->heightRatio &&
        link->positionRatios==inheritedLink->positionRatios &&
        get(localItemId).transform.x==get(inheritedItemId).transform.x &&
        get(localItemId).transform.y==get(inheritedItemId).transform.y &&
        savedObjectSize(get(localItemId))==std::pair{40.0,40.0},
        "group defaults rebase each link to its own Item and apply the target Item transform");
    const auto path=root/L"public-group-slot-link.bin";
    const auto prepared=prepareSceneCandidate(state);
    check(SUCCEEDED(prepared) && SUCCEEDED(saveProbeState(path,state)),"save rebased public-group Item link");
    const auto reloaded=loadProbeState(path);
    const auto actual=std::ranges::find(reloaded.state.objects,localSlotId,&SavedObject::id);
    check(reloaded.found && SUCCEEDED(reloaded.code) && actual!=reloaded.state.objects.end() &&
        actual->custom.slot && actual->custom.slot->itemSizeLink==get(localSlotId).custom.slot->itemSizeLink,
        "public-group Item link rebase survives reload");
    check(patch.has_value(),"transform-only group defaults can use the sparse edit path");
    if (patch) {
        const auto sparse=before->patch(patch->objects,patch->libraryMetadata,before->generation());
        const auto* sparseSlot=sparse->object(localSlotId);
        const auto* sparseItem=sparse->object(localItemId);
        check(sparseSlot && sparseSlot->custom.slot &&
            sparseSlot->custom.slot->itemSizeLink==get(localSlotId).custom.slot->itemSizeLink &&
            sparseItem && sparseItem->transform.x==get(localItemId).transform.x &&
            sparseItem->transform.y==get(localItemId).transform.y &&
            savedObjectSize(*sparseItem)==savedObjectSize(get(localItemId)),
            "sparse and full group defaults apply the same Item transform and link");
    }

    const auto inheritedMode=[&] {return get(inheritedSlotId).custom.slot->itemSizeLink->sizeEnabled;};
    check(inheritedMode(),"a new cell without an override inherits the linked default");
    get(templateId).custom.slot->itemSizeLink->sizeEnabled=false;
    resetPublicObjectGroup(state,1);
    check(!inheritedMode(),"an intentional group size-link change reaches an inherited cell");
    get(templateId).custom.slot->itemSizeLink->sizeEnabled=true;
    resetPublicObjectGroup(state,1);
    get(inheritedSlotId).custom.slot->itemSizeLink->sizeEnabled=false;
    auto& defaults=get(templateId);
    setObjectSizeFields(defaults.transform,defaults.basic,240,125,true,false);
    resetPublicObjectGroup(state,1);
    check(inheritedMode() && get(localSlotId).custom.slot->itemSizeLink->sizeEnabled,
        "a later group size change replaces a manually disabled size link with the shared mode");
}

int wmain(int count,wchar_t** args) {
    const bool child=count==4 && std::wstring_view(args[1])==L"--blocked-save-child";
    const bool inputPolicy=count==3 && std::wstring_view(args[1])==L"--input-policy-only";
    if (count!=2 && !child && !inputPolicy) return 2;
    const auto com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    if (FAILED(com)) return 2;
    if (inputPolicy) {
        int result=1;
        try {result=inputPolicyOnly(std::filesystem::path(args[2]));}
        catch (HRESULT error) {std::cerr<<"HRESULT "<<std::hex<<error<<'\n';}
        catch (const std::exception& error) {std::cerr<<error.what()<<'\n';}
        LoggingSystem::instance().shutdown();CoUninitialize();return result;
    }
    if (child) {
        int result=3;
        try { result=blockedSaveChild(args[2],args[3]); } catch (...) {}
        CoUninitialize(); return result;
    }
    try {
        const auto root=std::filesystem::absolute(args[1])/std::to_wstring(GetCurrentProcessId());
        std::filesystem::create_directories(root);
        LoggingSystem::instance().initialize(root);
        const auto path=root/L"scene.bin";
        const auto original=scene();
        canvasCornerDimensions();
        canvasSlotItemTransforms();
        slotItemSnapGuides();
        ownedGroupDefaultFields();
        ownedGroupSlotLink(root);
        sceneAngleControls(root);
        canvasRotationGesture(root);
        slotItemSizeLinkPersistence(root);
        imageSelectionObjectDimensions(root);
        gallerySelectionMetadata(root);
        galleryVisualPersistence(root);
        galleryNineSlicePersistence(root);
        galleryVisualProjection();
        schedulerAndHistory(original);
        optionGeometry();
        forcedClose(std::filesystem::absolute(args[0]),root,original);
        auto accepted=SceneSnapshot::fromState(original);
        check(accepted->pageCount()==3 && accepted->size()==130,"64-object pages include partial last page");
        check(accepted->header().objects.empty() && accepted->header().libraryMetadata.empty(),"header has no duplicate scene or metadata authority");
        checkSize(accepted,"cold snapshot exact disk budget");
        const auto first=accepted;
        auto replacement=*accepted->object(65); replacement.transform.scale=1.25;
        auto options=*accepted->instanceOptions("one"); options["userOverrides"]["enabled"]=false;
        accepted=accepted->patchObjectsAndOptions({replacement},"one",options,8);
        check(accepted->generation()==8 && first->generation()==7 && first->object(65)->transform.scale==1,
            "accepted generation and prior snapshot stay immutable");
        check(accepted->pageIdentity(0)==first->pageIdentity(0) && accepted->pageIdentity(1)!=first->pageIdentity(1) &&
            accepted->pageIdentity(2)==first->pageIdentity(2),"only affected object page copied");
        check(&accepted->header()==&first->header(),"scalar edit shares the scene header");
        check(accepted->instance("one")==first->instance("one") && accepted->instance("two")==first->instance("two") &&
            accepted->instanceOptions("two")==first->instanceOptions("two"),"immutable instance baseline and other options retained");
        check(!accepted->instanceOptions("one")->at("userOverrides").at("enabled").get<bool>() &&
            first->instanceOptions("one")->at("userOverrides").at("enabled").get<bool>(),"only edited instance options replaced");
        checkSize(accepted,"options-only metadata byte budget matches actual codec");
        const auto textBytes=accepted->serializedBytes();
        replacement=*accepted->object(65); replacement.name+=L" 이름 길이 😶";
        accepted=accepted->patch({replacement},{},10);
        check(accepted->serializedBytes()>textBytes,"changed object string budget increases");
        checkSize(accepted,"changed object exact disk budget");
        auto huge=*accepted->instanceOptions("one"); huge["userOverrides"]["text"]=std::string(stateLimits::metadataBytes,'x');
        bool rejected=false;
        try { accepted->patchObjectsAndOptions({},"one",std::move(huge),11); } catch (HRESULT) {rejected=true;}
        check(rejected && accepted->generation()==10,"oversized metadata rejected before acceptance");
        check(SUCCEEDED(saveProbeState(path,accepted->materialize())),"isolated initial durable scene saved");

        std::atomic<bool> writing{};
        std::atomic<int> failWrites{};
        PersistenceSystem store(path,{},[&](const ProbeState& candidate) {
            if (candidate.generation==11) {
                writing=true;
                std::this_thread::sleep_for(1500ms);
            }
            if (failWrites>0) { --failWrites; return HRESULT_FROM_WIN32(ERROR_WRITE_FAULT); }
            return S_OK;
        });
        std::optional<ProbeStateLoad> loaded;
        waitFor([&]{loaded=store.takeLoad();return loaded.has_value();});
        check(loaded->found && SUCCEEDED(loaded->code),"snapshot worker loads only isolated profile");
        const auto generation11=accepted->patch({}, {},11);
        const auto inflight=store.requestSnapshot(generation11);
        waitFor([&]{return writing.load();});
        std::vector<double> applyTimes; applyTimes.reserve(1000);
        std::vector<std::weak_ptr<const SceneSnapshot>> retired;
        const auto inputStart=std::chrono::steady_clock::now();
        for (unsigned input=0;input<1000;++input) {
            const auto start=std::chrono::steady_clock::now();
            auto changed=*accepted->object(input%2?65:1);
            changed.transform.scale=1+double(input)/1000;
            auto value=*accepted->instanceOptions(input%2?"one":"two");
            value["userOverrides"]["scale"]=changed.transform.scale;
            accepted=accepted->patchObjectsAndOptions({changed},input%2?"one":"two",std::move(value),12+input);
            if (input%100==0) retired.push_back(accepted);
            applyTimes.push_back(std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count());
        }
        const auto elapsed=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-inputStart).count();
        std::sort(applyTimes.begin(),applyTimes.end());
        std::cout<<"snapshot input p95_ms="<<applyTimes[949]<<" total_1000_ms="<<elapsed<<'\n';
        check(accepted->generation()==1011 && accepted->object(1)->transform.scale==1.998 && accepted->object(65)->transform.scale==1.999,
            "1000 interleaved edits preserve latest values of both objects");
        check(accepted->instanceOptions("one")->at("userOverrides").at("scale")==1.999 &&
            accepted->instanceOptions("two")->at("userOverrides").at("scale")==1.998,"1000 interleaved instance options remain independent");
        check(loadProbeState(path).state.generation==10,"accepted input runs before delayed worker save");
        check(applyTimes[949]<16,"snapshot patch p95 remains below 16ms with delayed storage");
        check(std::all_of(retired.begin(),retired.end(),[](const auto& snapshot){return snapshot.expired();}),
            "superseded input snapshots release without growth proportional to input count");
        const auto pending=store.requestSnapshot(accepted);
        auto finalSnapshot=accepted->patch({}, {},1012);
        const auto latest=store.requestSnapshot(finalSnapshot);
        bool oldSaved=false, superseded=false, latestSaved=false;
        waitFor([&] {
            while (auto saved=store.takeSave()) {
                if (saved->sequence==inflight) oldSaved=SUCCEEDED(saved->code) && saved->generation==11;
                if (saved->sequence==pending) superseded=saved->superseded;
                if (saved->sequence==latest) latestSaved=SUCCEEDED(saved->code) && saved->generation==1012;
            }
            return oldSaved && superseded && latestSaved;
        });
        check(oldSaved && superseded && latestSaved,"one running save finishes and only latest pending snapshot is written");
        check(loadProbeState(path).state.generation==1012 && accepted->generation()==1011,
            "old save completion cannot mutate immutable accepted snapshots");
        failWrites=1;
        const auto failedSnapshot=finalSnapshot->patch({}, {},1013);
        const auto failed=waitSave(store,store.requestSnapshot(failedSnapshot));
        check(FAILED(failed.code) && loadProbeState(path).state.generation==1012 && failedSnapshot->generation()==1013,
            "transient failure preserves latest live snapshot and prior durable scene");
        const auto retried=waitSave(store,store.requestSnapshot(failedSnapshot));
        check(SUCCEEDED(retried.code) && loadProbeState(path).state.generation==1013,"retry persists same latest snapshot without rollback");
        auto outside=failedSnapshot->materialize(); outside.objects[0].transform.scale=7;
        check(SUCCEEDED(saveProbeState(path,outside)),"isolated external change fixture saved at same generation");
        const auto afterOutside=failedSnapshot->patch({}, {},1014);
        const auto conflict=waitSave(store,store.requestSnapshot(afterOutside));
        check(conflict.code==HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH) && loadProbeState(path).state.objects[0].transform.scale==7,
            "same-generation external file change stops automatic overwrite");
        store.acknowledgeDurable(outside.sceneId,outside.generation);
        waitFor([&]{return store.idle();});
        const auto authorized=waitSave(store,store.requestSnapshot(afterOutside));
        check(SUCCEEDED(authorized.code),"explicit native durable acknowledgement admits legitimate library transition");
        store.stop();
        check(loadProbeState(path).state.generation==1014,"normal worker drain leaves latest durable generation for reload");
        {
            PersistenceSystem historyStore(path);
            waitFor([&]{return historyStore.takeLoad().has_value();});
            auto current=afterOutside->materialize(),target=current;
            ++target.generation;
            target.objects.at(0).transform.scale=2;
            const auto prepared=SceneEditSystem::prepareHistoryCandidate(current,std::move(target));
            check(SUCCEEDED(prepared.code),"prepare history candidate from the accepted scene");
            const auto saveHistory=[&] {
                return waitSave(historyStore,historyStore.requestPrepared(prepared.edit.candidate,prepared.edit.encodedCandidate));
            };
            current.objects.at(0).transform.scale=7;
            check(SUCCEEDED(saveProbeState(path,current)),"replace the history baseline at the same generation");
            const auto externalBytes=fileBytes(path);
            check(saveHistory().code==HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH) && fileBytes(path)==externalBytes,
                "prepared history save preserves an external same-generation change");
            historyStore.acknowledgeDurable(current.sceneId,current.generation);
            waitFor([&]{return historyStore.idle();});
            check(SUCCEEDED(saveHistory().code) && loadProbeState(path).state.objects.at(0).transform.scale==2,
                "prepared history save succeeds after explicit durable acknowledgement");
        }
        const auto corruptPath=root/L"external-corrupt.bin";
        auto corruptBaseline=finalSnapshot->materialize(); corruptBaseline.libraryMetadata.clear();
        check(SUCCEEDED(saveProbeState(corruptPath,corruptBaseline)),"isolated corrupt-file fixture starts durable");
        {
            PersistenceSystem corruptStore(corruptPath);
            waitFor([&]{return corruptStore.takeLoad().has_value();});
            { std::ofstream output(corruptPath,std::ios::binary|std::ios::trunc); output<<"bad"; }
            const auto corrupt=waitSave(corruptStore,corruptStore.requestSnapshot(afterOutside));
            check(corrupt.code==HRESULT_FROM_WIN32(ERROR_INVALID_DATA) && std::filesystem::file_size(corruptPath)==3,
                "external corruption classified as blocked and never overwritten");
            corruptStore.stop();
        }
        std::cout<<checks<<" checks, "<<failures<<" failures\n";
        LoggingSystem::instance().shutdown();
    } catch (HRESULT hr) { std::cerr<<"HRESULT "<<std::hex<<hr<<'\n';++failures; }
      catch (const std::exception& error) { std::cerr<<error.what()<<'\n';++failures; }
    CoUninitialize();
    return failures?1:0;
}
