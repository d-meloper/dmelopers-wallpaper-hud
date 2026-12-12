#include <windows.h>
#include <objbase.h>
#include "native/domains/persistence/probe_state.hpp"
#include "native/domains/persistence/persistence_system.hpp"
#include "native/domains/persistence/state_core.hpp"
#include "native/profile_transaction.hpp"
#include "native/domains/persistence/state_resources.hpp"
#include "native/image.hpp"
#include "native/image_assets.hpp"
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
#include <set>
#include <stdexcept>
#include <thread>
#include <random>
#include <psapi.h>

bool migration01TransientFinalMarkerFailure(const std::filesystem::path&,nlohmann::json&);

namespace {
using namespace hud;
using Path=std::filesystem::path;
using Json=nlohmann::json;
int failures{},checks{};
Json results=Json::array();
Path suiteRoot;
constexpr std::uint64_t stressSeed=0xD40120261018ull;
std::uint64_t peakChildWorkingSet{};
Json stressMetrics=Json::object();
void require(bool value,const std::string& reason) { if (!value) throw std::runtime_error(reason); }
void check(bool value,const std::string& name) {
    ++checks; if (!value) { ++failures; std::cerr<<"FAIL: "<<name<<'\n'; }
    results.push_back({{"name",name},{"passed",value}});
}
template<class F> void scenario(const std::string& name,F body) {
    try { body(); }
    catch (HRESULT hr) { check(false,name+" unexpected HRESULT "+std::to_string(static_cast<std::int32_t>(hr))); }
    catch (const std::exception& error) { check(false,name+" unexpected "+error.what()); }
    catch (...) { check(false,name+" unexpected exception"); }
}
Path fixture(const std::string& name) { const auto path=suiteRoot/profile_detail::path(name); std::filesystem::create_directories(path); return path; }
void write(const Path& path,const std::string& bytes) { std::filesystem::create_directories(profile_detail::ioPath(path.parent_path())); std::ofstream out(profile_detail::ioPath(path),std::ios::binary|std::ios::trunc); out.write(bytes.data(),bytes.size()); require(bool(out),"fixture write"); }
std::string read(const Path& path) { std::ifstream in(profile_detail::ioPath(path),std::ios::binary); require(bool(in),"fixture read"); return {std::istreambuf_iterator<char>(in),{}}; }
Json journalValue(const Path& root,Path* directory=nullptr) {
    for (const auto& item:std::filesystem::directory_iterator(profile_detail::ioPath(root/L".transactions"))) if (item.is_directory()) {
        if (directory) *directory=profile_detail::normalized(item.path()); return Json::parse(read(item.path()/L"journal.json"));
    }
    throw std::runtime_error("journal exists");
}
struct Bytes {
    std::string value;
    template<class T> void pod(T item) { value.append(reinterpret_cast<const char*>(&item),sizeof(item)); }
};
ProbeState scene(ObjectId id=3) {
    ProbeState value; value.sceneId="test-scene"; value.generation=1;
    value.objects.push_back(saveObject(SceneObject::create(id))); value.selectedId=id; initializeSceneIdentity(value); return value;
}
template<class F> bool throws(F body) { try { body(); return false; } catch (...) { return true; } }
void codecs() {
    const auto root=fixture("codec");
    const auto path=root/L"current.bin";
    auto originalState=scene();
    auto item=SceneObject::createItem(4);
    item.custom.item->name=L"저장 이름 😶";
    item.basic.animation.emplace();
    item.basic.animation->show={Ease::Smoothstep,100,250};
    item.object.updateMs=750;
    originalState.objects.push_back(saveObject(item));
    require(SUCCEEDED(saveProbeState(path,originalState)),"current scene fixture writes");
    const auto original=read(path);
    const auto loaded=loadProbeState(path);
    check(SUCCEEDED(loaded.code)&&loaded.found&&loaded.state.objects.size()==2&&
        loaded.state.objects[0].id==3&&loaded.state.nextObjectId>=5&&
        loaded.state.objects[1].custom.item && loaded.state.objects[1].custom.item->name==item.custom.item->name&&
        loaded.state.objects[1].basic.animation && loaded.state.objects[1].basic.animation->show==item.basic.animation->show &&
        loaded.state.objects[1].transform.updateMs==750,
        "v55 scene reads item name, animation, and update interval while observing allocator");
    check(read(path)==original,"current scene read preserves original bytes");
    const auto rewritten=root/L"rewritten.bin";
    check(SUCCEEDED(saveProbeState(rewritten,loaded.state))&&SUCCEEDED(loadProbeState(rewritten).code),
        "current scene canonical writer/read roundtrip");
    auto future=original; const std::uint32_t nextVersion=sceneFormatVersion+1;
    std::memcpy(future.data()+4,&nextVersion,sizeof(nextVersion)); write(root/L"future.bin",future);
    const auto unsupported=loadProbeState(root/L"future.bin");
    check(FAILED(unsupported.code)&&!unsupported.writable&&read(root/L"future.bin")==future,
        "future binary version rejects without overwriting original");
    content::ContentContract contract; contract.requirements.requiredCapabilities={"unimplemented-capability"};
    Json metadata={{"version",2},{"instances",Json::array()},{"contentContract",content::toJson(contract)}};
    auto invalid=scene(); invalid.libraryMetadata=metadata.dump(); std::vector<unsigned char> encoded;
    check(FAILED(encodeProbeState(invalid,encoded)),"writer rejects unsupported scene requirements");
    invalid=scene(); invalid.libraryMetadata=Json{{"version",999},{"instances",Json::array()}}.dump();
    check(FAILED(encodeProbeState(invalid,encoded)),"writer rejects unknown required metadata version");
    auto broken=original; broken.resize(5); write(root/L"broken.bin",broken);
    check(FAILED(loadProbeState(root/L"broken.bin").code)&&read(root/L"broken.bin")==broken,
        "truncated header preserved");
    const auto missing=loadProbeState(root/L"missing.bin");
    check(SUCCEEDED(missing.code)&&!missing.found&&missing.writable&&!missing.state.sceneId.empty(),
        "missing scene has identity but no automatic file write");
}
void limits() {
    const auto root=fixture("limits"); auto normal=scene(); const auto target=root/L"scene.bin"; require(SUCCEEDED(saveProbeState(target,normal)),"normal scene"); const auto before=read(target);
    auto invalid=normal; invalid.objects[0].transform.updateMs=maxObjectUpdateMs+1;
    check(FAILED(saveProbeState(target,invalid))&&read(target)==before,"update interval outside one-day bound preserves good file");
    invalid=normal; invalid.objects[0].name=std::wstring(stateLimits::stringUnits+1,L'x'); check(FAILED(saveProbeState(target,invalid))&&read(target)==before,"string writer limit preserves good file");
    invalid=normal; invalid.objects[0].name.assign(stateLimits::stringUnits,L'x'); check(SUCCEEDED(saveProbeState(root/L"name-max.bin",invalid))&&SUCCEEDED(loadProbeState(root/L"name-max.bin").code),"inclusive UTF16 string reader/writer bound");
    invalid=normal; invalid.libraryMetadata=std::string(stateLimits::metadataBytes+1,'x'); check(FAILED(saveProbeState(target,invalid))&&read(target)==before,"metadata writer limit preserves good file");
    invalid=normal; invalid.objects.resize(stateLimits::objects+1,normal.objects.front()); check(FAILED(saveProbeState(target,invalid))&&read(target)==before,"object count writer limit preserves good file");
    invalid=normal; invalid.links.assign(stateLimits::links+1,{3,3}); check(FAILED(saveProbeState(target,invalid))&&read(target)==before,"link count writer limit preserves good file");
    invalid=normal; invalid.objects[0].transform.scale=std::numeric_limits<double>::quiet_NaN(); check(FAILED(saveProbeState(target,invalid))&&read(target)==before,"NaN transform rejected before publication");
    ProbeState boundary; boundary.sceneId="boundary";
    for (ObjectId id=1;id<=257;++id) {
        auto value=SceneObject::create(id);
        if (id<257) value.name.assign(32679,L'x');
        boundary.objects.push_back(saveObject(value));
    }
    std::vector<unsigned char> encoded;
    require(SUCCEEDED(encodeProbeState(boundary,encoded)),"v54 boundary fixture encodes");
    const auto remaining=stateLimits::sceneBytes-encoded.size();
    require(remaining%sizeof(wchar_t)==0 &&
        boundary.objects.back().name.size()+remaining/sizeof(wchar_t)<=stateLimits::stringUnits,
        "v54 boundary fixture has a valid final object name length");
    boundary.objects.back().name.append(remaining/sizeof(wchar_t),L'y');
    const auto exact=root/L"exact.bin";
    require(SUCCEEDED(saveProbeState(exact,boundary)) &&
        std::filesystem::file_size(exact)==stateLimits::sceneBytes && SUCCEEDED(loadProbeState(exact).code),
        "exact 16 MiB v54 scene is writable and readable");
    const auto exactBytes=read(exact);
    boundary.selectedHighlight=80;
    check(FAILED(saveProbeState(exact,boundary)) && read(exact)==exactBytes &&
        SUCCEEDED(loadProbeState(exact).code),
        "trailing scene field over 16 MiB limit cannot replace the exact-cap file");
    write(root/L"oversized-reader.bin",std::string(stateLimits::sceneBytes+1,'x')); check(FAILED(loadProbeState(root/L"oversized-reader.bin").code),"reader rejects file beyond same final byte cap");
}
void identity() {
    const auto root=fixture("identity"); auto state=scene(80); const auto reserved=reserveObjectId(state.nextObjectId); state.objects.clear();
    const auto path=root/L"empty-after-delete.bin"; require(SUCCEEDED(saveProbeState(path,state)),"empty allocated scene save"); auto loaded=loadProbeState(path);
    check(SUCCEEDED(loaded.code)&&loaded.state.nextObjectId>reserved&&reserveObjectId(loaded.state.nextObjectId)>reserved,"deleted maximum and canceled reservation not reused after restart");
    auto observed=scene(); observed.nextObjectId=1; auto item=SceneObject::createItem(4); item.basic.clickAction=makeObjectAction({900,ObjectActionMode::Toggle}); observed.objects.push_back(saveObject(item)); initializeSceneIdentity(observed);
    check(observed.nextObjectId>900,"dangling typed action reserves referenced runtime ID");
    observed=scene(); observed.libraryMetadata=Json{{"version",1},{"instances",Json::array({{{"id","i"},{"elements",{{"2",901u}}},{"baseline",{{"objects",Json::array({{{"id",902u}}})}}},{"tombstones",Json::array({903u})}}})}}.dump(); initializeSceneIdentity(observed);
    check(observed.nextObjectId>903,"legacy metadata baseline mapping tombstones reserve IDs conservatively");
    auto maximum=UINT64_MAX-2; check(reserveObjectId(maximum)==UINT64_MAX-2&&throws([&]{reserveObjectId(maximum);}),"allocator boundary never wraps into sentinel");
    check(throws([]{std::uint64_t next=UINT64_MAX; reserveObjectId(next);}),"exhausted allocator rejects");
    for (const auto value:{std::uint64_t{0},std::uint64_t{9007199254740991ull},std::uint64_t{9007199254740992ull},UINT64_MAX}) check(stateUnsigned(stateWireUnsigned(value))==value,"uint64 wire exact roundtrip "+std::to_string(value));
    for (const Json value:{Json(-1),Json(1.5),Json("-1"),Json("18446744073709551616"),Json(" 1"),Json(""),Json(true)}) check(throws([&]{stateUnsigned(value);}),"invalid uint64 wire rejected "+value.dump());
    ObjectGraph graph; graph.add(3);
    check(resolveObjectReference({3},"scene","scene",graph).status==ObjectReferenceStatus::Resolved,"typed resolver same namespace resolves");
    check(resolveObjectReference({3},"other","scene",graph).status==ObjectReferenceStatus::NamespaceMismatch,"typed resolver does not cross namespace");
    check(resolveObjectReference({UINT64_MAX},"scene","scene",graph).status==ObjectReferenceStatus::ExplicitMissing,"typed resolver explicit missing is distinct");
    check(resolveObjectReference({4},"scene","scene",graph).status==ObjectReferenceStatus::MissingTarget,"typed resolver nonexistent target distinct");
    check(resolveObjectReference({3},"scene","scene",graph,true).status==ObjectReferenceStatus::Alias,"typed resolver alias distinct");
    auto before=scene(); before.objects.push_back(saveObject(SceneObject::create(4))); before.nextObjectId=5;
    before.libraryMetadata=Json{{"version",2},{"instances",Json::array({{{"id","i"},{"elements",{{"10",3u},{"11",4u}}},{"baseline",{{"objects",Json::array()}}}}})}}.dump();
    auto after=before; after.objects.erase(after.objects.begin()); after.generation=2;
    SceneEditTransaction edit; edit.before=before; require(SUCCEEDED(edit.prepare(after)),"delete transaction prepare");
    const auto meta=Json::parse(edit.candidate.libraryMetadata); check(meta["instances"].size()==1&&meta["instances"][0]["tombstones"]==Json::array({10u}),"partial deletion records stable tombstone without losing remaining ownership");
    auto removed=edit.candidate; removed.objects.clear(); removed.generation=3; SceneEditTransaction full; full.before=edit.candidate; require(SUCCEEDED(full.prepare(removed)),"full delete transaction prepare"); check(Json::parse(full.candidate.libraryMetadata)["instances"].empty(),"explicit final member deletion removes empty instance ownership");
    ProbeState inverse; check(SUCCEEDED(edit.reverse(edit.candidate,inverse))&&inverse.objects.size()==2&&inverse.generation==3&&inverse.nextObjectId>=edit.candidate.nextObjectId,"reverse restores whole owned snapshot at new generation");
    auto stale=edit.candidate; stale.generation=50; check(FAILED(edit.reverse(stale,inverse)),"reverse rejects stale current generation");
    auto different=inverse; different.sceneId="other"; check(FAILED(edit.reapply(different,stale)),"redo rejects another workspace identity");
    auto unrelated=inverse; unrelated.generation=100; unrelated.objects[0].transform.x=777; check(FAILED(edit.reapply(unrelated,stale)),"redo rejects unrelated later edit in same workspace");
    ProbeState redone; check(SUCCEEDED(edit.reapply(inverse,redone))&&redone.generation==4&&redone.objects.size()==edit.candidate.objects.size()&&redone.libraryMetadata==edit.candidate.libraryMetadata,"normal reverse then redo succeeds with complete candidate ownership");
    auto changedInverse=inverse; changedInverse.objects[0].transform.x=777;
    check(FAILED(edit.reapply(changedInverse,redone)),"redo rejects changed content even at matching inverse generation");
    std::string emojiIdentity; for (unsigned index=0;index<256;++index) emojiIdentity+="\xF0\x9F\x98\xB6";
    check(validRequestIdentity(emojiIdentity)&&!validRequestIdentity(emojiIdentity+"a"),"Unicode request identity uses exact 256 codepoint boundary rather than byte count");
    check(validRequestIdentity(profile_detail::utf8(std::wstring(256,L'\uC548')))&&!validRequestIdentity(std::string("nul\0suffix",10))&&!validRequestIdentity(std::string("\xff",1)),"request identities preserve Korean and reject NUL or malformed UTF8");
}
void atomicFiles() {
    const auto root=fixture("transaction"); write(root/L"a","before-a"); write(root/L"b","before-b");
    { ProfileTransaction transaction(root,"success"); write(profileWritePath(root/L"a"),"after-a"); write(profileWritePath(root/L"b"),"after-b"); check(read(root/L"a")=="before-a"&&read(profileReadPath(root/L"a"))=="after-a","staging leaves original files and read redirect exposes candidate"); transaction.prepare(); check(read(root/L"a")=="before-a","prepare does not publish files"); transaction.commit(); check(transaction.committed(),"coordinator reports durable commit"); }
    check(read(root/L"a")=="after-a"&&read(root/L"b")=="after-b"&&!recoverProfile(root).readOnly,"multiple files commit together and clean recovery idempotent");
    { ProfileTransaction transaction(root,"cancel"); write(profileWritePath(root/L"a"),"canceled"); transaction.prepare(); transaction.rollback(); transaction.rollback(); }
    check(read(root/L"a")=="after-a","explicit prepared rollback idempotently preserves original");
    { ProfileTransaction transaction(root,"implicit"); write(profileWritePath(root/L"a"),"abandoned"); }
    check(read(root/L"a")=="after-a","destructor discards unfinished operation-owned stage");
    check(throws([&]{ProfileTransaction transaction(root,"immutable"); write(profileWritePath(root/L"a",true),"illegal"); transaction.prepare();})&&read(root/L"a")=="after-a","immutable existing target cannot be overwritten");
    { ProfileTransaction transaction(root,"denied-second"); write(profileWritePath(root/L"a"),"new-a"); write(profileWritePath(root/L"b"),"new-b"); transaction.prepare();
      const auto lease=CreateFileW((root/L"b").c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr); require(lease!=INVALID_HANDLE_VALUE,"lock second file");
      const bool rejected=throws([&]{transaction.commit();}); CloseHandle(lease); check(rejected&&read(root/L"a")=="after-a"&&read(root/L"b")=="after-b","locked second publication rolls back already-published first file"); }
    { ProfileTransaction transaction(root,"cancel-before-commit"); write(profileWritePath(root/L"a"),"cancel"); transaction.cancellation([]{return true;}); check(throws([&]{transaction.prepare();}),"cancellation interrupts prepare hashing"); }
    check(read(root/L"a")=="after-a"&&!recoverProfile(root).readOnly,"canceled preparation keeps original and permits retry");
    {
        ProfileTransaction transaction(root,"readonly-owned-stage"); const auto stage=profileWritePath(root/L"a"); write(stage,"readonly-candidate");
        require(SetFileAttributesW(stage.c_str(),FILE_ATTRIBUTE_READONLY)!=FALSE,"set fixture-only readonly attribute");
        const bool rejected=throws([&]{transaction.prepare();});
        require(SetFileAttributesW(stage.c_str(),FILE_ATTRIBUTE_NORMAL)!=FALSE,"restore owned stage attribute");
        check(rejected&&read(root/L"a")=="after-a","readonly candidate stage fails durability preparation without replacing good target");
    }
    {
        ProfileTransaction transaction(root,"stage-hash-changed"); const auto stage=profileWritePath(root/L"a"); write(stage,"candidate"); transaction.prepare(); write(stage,"changed-after-prepare");
        check(throws([&]{transaction.commit();})&&read(root/L"a")=="after-a","candidate hash mutation after prepare is rejected before publication");
    }
    check(throws([&]{ProfileTransaction transaction(root,"path-escape"); profileWritePath(root/L".."/L"outside");}),"transaction rejects destination outside profile root");
    bool directoryCommitted=false,directoryRedirectChecked=false,directoryFailuresPreserved=true; Json directoryRefusals=Json::array();
    for (unsigned attempt=0;attempt<20 && !directoryCommitted;++attempt) {
        Path preparedDirectory; const auto request="directory-"+std::to_string(attempt);
        try {
            ProfileTransaction transaction(root,request); const auto stage=profileWriteDirectory(root/L"package",true); preparedDirectory=stage; write(stage/L"nested/data","payload");
            if (!directoryRedirectChecked) { check(profileReadPath(root/L"package/nested/data")==stage/L"nested/data","staged directory redirects descendants"); directoryRedirectChecked=true; }
            transaction.prepare(); transaction.commit(); directoryCommitted=true;
        } catch (HRESULT code) {
            if (code!=E_ACCESSDENIED && code!=HRESULT_FROM_WIN32(ERROR_SHARING_VIOLATION) && code!=HRESULT_FROM_WIN32(ERROR_LOCK_VIOLATION)) throw;
            Json refused={{"requestId",request},{"hresult",static_cast<std::int32_t>(code)},{"targetExistedBefore",false},{"journalState",Json::array()}};
            try {
                refused["targetExistsAfterFailure"]=std::filesystem::exists(profile_detail::ioPath(root/L"package"));
                refused["sourceExistsAfterFailure"]=!preparedDirectory.empty()&&std::filesystem::exists(profile_detail::ioPath(preparedDirectory));
                for (const auto& operation:std::filesystem::directory_iterator(profile_detail::ioPath(root/L".transactions"))) {
                    const auto file=profile_detail::normalized(operation.path())/L"journal.json"; auto saved=Json::parse(read(file));
                    for (auto& entry:saved["entries"]) for (const auto* key:{"target","staged","backup"})
                        entry[std::string(key)+"ExistsAfterFailure"]=std::filesystem::exists(profile_detail::ioPath(profile_detail::checkedRelative(root,entry.at(key))));
                    refused["journalState"].push_back(std::move(saved));
                }
            } catch (...) { refused["diagnosticReadUnavailable"]=true; }
            bool restored=false;
            for (unsigned retry=0;retry<20;++retry) {
                const auto recovery=recoverProfile(root);
                if (!recovery.readOnly) {
                    restored=!std::filesystem::exists(profile_detail::ioPath(root/L"package"))&&read(root/L"a")=="after-a"&&read(root/L"b")=="after-b"; break;
                }
                Sleep(25);
            }
            directoryFailuresPreserved=directoryFailuresPreserved&&restored;
            refused["priorTargetsPreserved"]=restored;
            refused["targetAbsentAfterRecovery"]=!std::filesystem::exists(profile_detail::ioPath(root/L"package"));
            refused["beforeA"]="after-a"; refused["beforeB"]="after-b";
            refused["afterRecoveryA"]=read(root/L"a"); refused["afterRecoveryB"]=read(root/L"b");
            directoryRefusals.push_back(std::move(refused)); Sleep(25);
        }
    }
    stressMetrics["directoryIoRefusals"]=directoryRefusals;
    check(directoryCommitted&&directoryFailuresPreserved&&read(root/L"package/nested/data")=="payload","immutable directory publication preserves original targets on IO refusal and succeeds on explicit retry");
}
int crash(const Path& root,const std::string& phase) {
    std::filesystem::create_directories(profile_detail::ioPath(root)); write(root/L"a","before-a"); write(root/L"b","before-b");
    auto transaction=new ProfileTransaction(root,"crash-"+phase); write(profileWritePath(root/L"a"),"after-a"); write(profileWritePath(root/L"b"),"after-b");
    if (phase=="building") ExitProcess(77);
    transaction->prepare(); if (phase=="prepared") ExitProcess(77);
    Path directory; auto saved=journalValue(root,&directory); saved["phase"]="committing"; profile_detail::journal(directory/L"journal.json",saved);
    if (phase=="committing") ExitProcess(77);
    for (std::size_t index=0;index<saved["entries"].size();++index) {
        const auto& entry=saved["entries"][index]; const auto target=profile_detail::checkedRelative(root,entry["target"]), backup=profile_detail::checkedRelative(root,entry["backup"]),stage=profile_detail::checkedRelative(root,entry["staged"]);
        profile_detail::move(target,backup,false); if (phase=="backup-first"&&index==0) ExitProcess(77);
        profile_detail::move(stage,target,false); if (phase=="installed-first"&&index==0) ExitProcess(77);
    }
    if (phase=="installed-all") ExitProcess(77);
    saved["phase"]="committed"; profile_detail::journal(directory/L"journal.json",saved);
    if (phase=="cleanup") { const auto backup=profile_detail::checkedRelative(root,saved["entries"][0]["backup"]); std::filesystem::remove(profile_detail::ioPath(backup)); }
    ExitProcess(77); return 77;
}
void launchCrash(const Path& root,const std::string& phase) {
    std::wstring executable(32768,L'\0'); executable.resize(GetModuleFileNameW(nullptr,executable.data(),static_cast<DWORD>(executable.size())));
    auto command=L"\""+executable+L"\" --crash \""+root.wstring()+L"\" "+profile_detail::path(phase).wstring();
    STARTUPINFOW startup{sizeof(startup)}; startup.dwFlags=STARTF_USESHOWWINDOW; startup.wShowWindow=SW_HIDE; PROCESS_INFORMATION process{};
    require(CreateProcessW(executable.c_str(),command.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,nullptr,&startup,&process)!=FALSE,"start owned crash fixture"); CloseHandle(process.hThread);
    DWORD waited=WAIT_TIMEOUT; const auto deadline=GetTickCount64()+15000;
    while (GetTickCount64()<deadline) { PROCESS_MEMORY_COUNTERS memory{}; if (K32GetProcessMemoryInfo(process.hProcess,&memory,sizeof(memory))) peakChildWorkingSet=std::max<std::uint64_t>(peakChildWorkingSet,memory.PeakWorkingSetSize); waited=WaitForSingleObject(process.hProcess,10); if (waited!=WAIT_TIMEOUT) break; }
    if (waited!=WAIT_OBJECT_0) { TerminateProcess(process.hProcess,1); WaitForSingleObject(process.hProcess,2000); }
    DWORD code{}; GetExitCodeProcess(process.hProcess,&code); CloseHandle(process.hProcess); require(waited==WAIT_OBJECT_0&&code==77,"owned crash fixture exit boundary");
}
void recovery() {
    for (const auto phase:{"building","prepared","committing","backup-first","installed-first","installed-all","committed","cleanup"}) {
        const auto root=fixture(std::string("crash-")+phase); launchCrash(root,phase); const auto restored=recoverProfile(root); const bool committed=std::string(phase)=="committed"||std::string(phase)=="cleanup";
        check(SUCCEEDED(restored.code)&&!restored.readOnly&&read(root/L"a")== (committed?"after-a":"before-a")&&read(root/L"b")== (committed?"after-b":"before-b"),std::string("crash recovery restores one consistent outcome at ")+phase);
        check(!recoverProfile(root).readOnly,std::string("crash recovery second pass idempotent at ")+phase);
    }
    {
        const auto root=fixture("recovery-lock"); launchCrash(root,"installed-all");
        const auto lease=CreateFileW((root/L"a").c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr); require(lease!=INVALID_HANDLE_VALUE,"recovery target lease");
        const auto blocked=recoverProfile(root); CloseHandle(lease); check(blocked.readOnly&&FAILED(blocked.code),"rollback filesystem refusal retains journal and reports read-only");
        const auto retried=recoverProfile(root); check(!retried.readOnly&&read(root/L"a")=="before-a"&&read(root/L"b")=="before-b","partial rollback retry is idempotent after lock release");
    }
    {
        const auto root=fixture("journal-corrupt"); const auto directory=root/L".transactions/owner"; write(root/L"a","original"); write(directory/L"journal.json","{ truncated");
        const auto recovered=recoverProfile(root); check(recovered.readOnly&&read(root/L"a")=="original"&&std::filesystem::exists(directory/L"journal.json"),"malformed journal blocks writes and preserves original evidence");
        check(throws([&]{ProfileTransaction transaction(root,"must-refuse");}),"new transaction cannot bypass unresolved journal recovery");
    }
    {
        const auto root=fixture("journal-incomplete-building"); const auto directory=root/L".transactions/owner"; write(root/L"a","original"); write(directory/L"000-original-evidence","preserve-evidence");
        write(directory/L"journal.json",Json{{"format","WallpaperHUD.ProfileTransaction"},{"version",1},{"owner","owner"},{"phase","building"}}.dump());
        const auto recovered=recoverProfile(root); check(recovered.readOnly&&std::filesystem::exists(directory/L"000-original-evidence"),"structurally incomplete building journal preserves owned evidence read-only");
    }
}
void journalCommitFailure() {
    const auto root=fixture("commit-marker-write-failure"); write(root/L"a","before-a"); write(root/L"b","before-b");
    bool rejected{},injected{}; Path injectedObstruction;
    { ProfileTransaction transaction(root,"commit-marker-failure"); write(profileWritePath(root/L"a"),"after-a"); write(profileWritePath(root/L"b"),std::string(64*1024*1024,'b')); transaction.prepare();
      Path directory; journalValue(root,&directory); const auto pending=directory/L"journal.json.pending"; injectedObstruction=pending; std::atomic<bool> finished=false;
      std::jthread injector([&] { const auto deadline=GetTickCount64()+10000; while (!finished&&GetTickCount64()<deadline) { try { WIN32_FILE_ATTRIBUTE_DATA info{}; if (GetFileAttributesExW((root/L"a").c_str(),GetFileExInfoStandard,&info) && info.nFileSizeHigh==0 && info.nFileSizeLow==7) { std::filesystem::create_directory(pending); injected=true; return; } } catch (...) {} std::this_thread::yield(); } });
      rejected=throws([&]{transaction.commit();}); finished=true; injector.join();
    }
    check(injected,"fault injector reached final journal write window");
    check(rejected,"failed final durable marker write is returned as failure");
    // This directory is the test's deliberate I/O obstruction, rather than an
    // operation-owned writer artifact. Release it before retrying recovery.
    if (injected) std::filesystem::remove(profile_detail::ioPath(injectedObstruction));
    const auto restored=recoverProfile(root);
    check(read(root/L"a")=="before-a"&&read(root/L"b")=="before-b"&&!restored.readOnly,"failed final commit marker restores original multi-file state");
}
void rootsAndStore() {
    const auto root=fixture("roots"); std::vector<std::wstring> roots;
    check(!appendProfileResources(root,roots),"collection waits for scene and library domains");
    registerProfileResources(root,"scene",{L"scene-image"},10,true); registerProfileResources(root,"library",{L"package-image"},0,true);
    check(appendProfileResources(root,roots)&&roots.size()==2,"scene and library roots are both marked");
    registerProfileResources(root,"scene",{L"stale-image"},9,true); roots.clear(); appendProfileResources(root,roots); check(std::find(roots.begin(),roots.end(),L"scene-image")!=roots.end()&&std::find(roots.begin(),roots.end(),L"stale-image")==roots.end(),"older scene generation cannot replace newer GC roots");
    registerProfileResources(root,"library.inflight",{L"pending-image"},0,true); roots.clear(); check(appendProfileResources(root,roots)&&roots.size()==3,"inflight result adds GC root");
    registerProfileResources(root,"library",{},0,false); roots.clear(); check(!appendProfileResources(root,roots),"unreadable domain conservatively blocks collection");
    const auto path=root/L"scene.bin"; auto state=scene(); state.generation=10; require(SUCCEEDED(saveProbeState(path,state)),"store fixture save");
    ProbeStateStore store(path); const auto deadline=GetTickCount64()+5000; bool loaded=false;
    while (GetTickCount64()<deadline) { if (store.takeLoad()) { loaded=true; break; } Sleep(1); } require(loaded,"windowless store initial result");
    auto stale=state; stale.generation=9; const auto first=store.request(stale); const auto saveDeadline=GetTickCount64()+5000; std::optional<ProbeStateSave> saved;
    while (GetTickCount64()<saveDeadline) { saved=store.takeSave(); if (saved) break; Sleep(1); }
    check(saved&&saved->sequence==first&&saved->code==HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH)&&loadProbeState(path).state.generation==10,"windowless state store rejects stale durable generation with terminal result");
    state.generation=11; const auto second=store.request(state); const auto secondDeadline=GetTickCount64()+5000; saved.reset();
    while (GetTickCount64()<secondDeadline) { saved=store.takeSave(); if (saved) break; Sleep(1); }
    check(saved&&saved->sequence==second&&SUCCEEDED(saved->code)&&loadProbeState(path).state.generation==11,"windowless state store can retry a newer generation after failure"); store.stop();
}
void managedImages() {
    const auto root=fixture("image-roots"); const auto source=root/L"source.bmp",pool=root/L"images";
    Bytes bitmap; BITMAPFILEHEADER file{}; file.bfType=0x4d42; file.bfOffBits=sizeof(file)+sizeof(BITMAPINFOHEADER); file.bfSize=file.bfOffBits+4;
    BITMAPINFOHEADER info{}; info.biSize=sizeof(info); info.biWidth=info.biHeight=1; info.biPlanes=1; info.biBitCount=32; info.biCompression=BI_RGB;
    bitmap.pod(file); bitmap.pod(info); bitmap.pod(DWORD{0xff3388cc}); write(source,bitmap.value);
    ImageCache cache(pool); auto image=cache.load(source.wstring()); const Path stored(image->storagePath); require(std::filesystem::is_regular_file(stored),"managed image created");
    image.reset(); cache.collect({}); check(std::filesystem::exists(stored),"collector with unread profile domains preserves potentially referenced managed file");
    registerProfileResources(root,"scene",{},1,true); registerProfileResources(root,"library",{},0,true);
    image=cache.load(stored.wstring()); cache.collect({}); check(std::filesystem::exists(stored),"active decoded image lease blocks final managed file deletion");
    image.reset(); registerProfileResources(root,"scene",{stored.wstring()},2,true); cache.collect({}); check(std::filesystem::exists(stored),"durable scene registry root protects managed file without caller pins");
    registerProfileResources(root,"scene",{},3,true); registerProfileResources(root,"library.inflight",{stored.wstring()},0,true); cache.collect({}); check(std::filesystem::exists(stored),"inflight operation registry root protects managed file");
    registerProfileResources(root,"library.inflight",{},0,true); cache.collect({}); check(!std::filesystem::exists(stored),"known unreferenced managed file is collected after all roots and leases released");
    const auto temporary=pool/L".pending-DHUDIMG1-4294967295-999999",foreign=pool/L"keep.txt"; write(temporary,"unproven legacy ownership"); write(foreign,"user data"); cache.collect({});
    check(std::filesystem::exists(temporary)&&std::filesystem::exists(foreign)&&std::filesystem::exists(source),"unknown legacy pending file and user source are preserved by GC");
}
void malformedStress() {
    const auto root=fixture("malformed-seeded"); std::mt19937_64 random(stressSeed);
    const auto path=root/L"input.bin";
    std::vector<unsigned char> encoded;
    require(SUCCEEDED(encodeProbeState(scene(),encoded)),"current scene mutation seed encodes");
    const std::string original(reinterpret_cast<const char*>(encoded.data()),encoded.size());
    std::uint64_t truncated{},unexpectedAccepted{},mutated{},roundtripFailure{},preservationFailure{};
    for (std::size_t cut=0;cut<original.size();++cut) {
        const auto data=original.substr(0,cut); write(path,data);
        if (SUCCEEDED(loadProbeState(path).code)) ++unexpectedAccepted;
        if (read(path)!=data) ++preservationFailure;
        ++truncated;
    }
    for (unsigned cycle=0;cycle<256;++cycle) {
        auto data=original; const auto at=static_cast<std::size_t>(random()%data.size());
        data[at]^=static_cast<char>(1u<<(random()%8)); write(path,data);
        const auto loaded=loadProbeState(path); ++mutated;
        if (read(path)!=data) ++preservationFailure;
        if (!SUCCEEDED(loaded.code)) continue;
        std::vector<unsigned char> canonical;
        const auto encodedCode=encodeProbeState(loaded.state,canonical);
        const auto target=root/L"normalized.bin";
        const auto written=SUCCEEDED(encodedCode)?saveProbeState(target,loaded.state):encodedCode;
        const auto reread=SUCCEEDED(written)?loadProbeState(target):ProbeStateLoad{};
        if (FAILED(encodedCode) || FAILED(written) || FAILED(reread.code)) {
            ++roundtripFailure;
            write(root/(L"accepted-unwritable-"+std::to_wstring(cycle)+L".bin"),data);
            stressMetrics["acceptedUnwritable"].push_back({{"cycle",cycle},{"offset",at},
                {"encodeHresult",static_cast<std::int32_t>(encodedCode)},
                {"writeHresult",static_cast<std::int32_t>(written)}});
        }
    }
    check(unexpectedAccepted==0,"all current-format byte truncation boundaries reject");
    check(roundtripFailure==0,"accepted current-format mutations encode and roundtrip");
    check(preservationFailure==0,"malformed and truncated inputs are never rewritten by reader");
    for (const auto& metadata:std::vector<Json>{Json::array(),Json{{"version",999},{"instances",Json::array()}},
        Json{{"version",2},{"instances",0}},
        Json{{"version",2},{"instances",Json::array({{{"id","x"},{"elements",Json::array()}}})}},
        Json{{"version",2},{"instances",Json::array({{{"id","x"},{"elements",Json::object()}},
            {{"id","x"},{"elements",Json::object()}}})}},
        Json{{"version",2},{"instances",Json::array({{{"id","x"},{"elements",{{"1",3u},{"2",3u}}}}})}}}) {
        auto invalid=scene(); invalid.libraryMetadata=metadata.dump();
        check(FAILED(encodeProbeState(invalid,encoded)),"malformed metadata rejected by current writer "+metadata.dump());
    }
    for (const auto& elements:std::vector<Json>{Json{{"1",3u},{"01",4u}},Json{{"not-a-stable-id",3u}}}) {
        auto invalid=scene();
        invalid.libraryMetadata=Json{{"version",2},{"instances",Json::array({{{"id","x"},{"elements",elements}}})}}.dump();
        check(FAILED(encodeProbeState(invalid,encoded)),"ambiguous or invalid stable object ID keys rejected "+elements.dump());
    }
    auto nul=scene(); nul.objects[0].name=std::wstring(L"nul\0suffix",10);
    check(FAILED(encodeProbeState(nul,encoded)),"embedded NUL object name rejected");
    auto unicode=scene(); unicode.objects[0].name=std::wstring(16000,L'\uC548')+std::wstring(16000,L'\u2605');
    check(SUCCEEDED(saveProbeState(root/L"unicode.bin",unicode))&&
        loadProbeState(root/L"unicode.bin").state.objects[0].name==unicode.objects[0].name,
        "long Unicode object label persists without locale loss");
    auto maximumState=scene(UINT64_MAX-2); maximumState.nextObjectId=UINT64_MAX-1;
    check(SUCCEEDED(saveProbeState(root/L"near-max.bin",maximumState))&&
        SUCCEEDED(loadProbeState(root/L"near-max.bin").code),"last legal live object ID persists with exhausted allocator");
    stressMetrics["truncationInputs"]=truncated; stressMetrics["bitMutationInputs"]=mutated;
    stressMetrics["unexpectedAcceptedTruncations"]=unexpectedAccepted;
    stressMetrics["canonicalRoundtripFailures"]=roundtripFailure;
}
void repeatedRecoveryStress() {
    constexpr unsigned cycles=100; std::mt19937_64 random(stressSeed); std::uint64_t consistent{},idempotent{};
    const std::array<const char*,8> phases={"building","prepared","committing","backup-first","installed-first","installed-all","committed","cleanup"};
    for (unsigned cycle=0;cycle<cycles;++cycle) {
        const auto phase=phases[random()%phases.size()]; const auto root=fixture("recovery-stress/"+std::to_string(cycle)); launchCrash(root,phase); const auto first=recoverProfile(root); const auto second=recoverProfile(root);
        const bool committed=std::string(phase)=="committed"||std::string(phase)=="cleanup";
        if (!first.readOnly&&read(root/L"a")== (committed?"after-a":"before-a")&&read(root/L"b")== (committed?"after-b":"before-b")) ++consistent;
        if (!second.readOnly) ++idempotent;
    }
    stressMetrics["crashRecoveryCycles"]=cycles; stressMetrics["consistentRecoveryCycles"]=consistent; stressMetrics["idempotentRecoveryCycles"]=idempotent;
    check(consistent==cycles,"100 seeded crash/recovery cycles reach consistent writable outcome"); check(idempotent==cycles,"100 seeded second-pass recovery cycles stay writable");
}
void concurrentStress() {
    const auto root=fixture("concurrent-writers-readers"); write(root/L"a","0"); write(root/L"b","0");
    registerProfileResources(root,"scene",{},0,true); registerProfileResources(root,"library",{},0,true);
    std::atomic<unsigned> completed{},errors{},reads{},rootReads{}; std::atomic<std::uint64_t> generation{}; std::vector<std::jthread> threads;
    std::array<std::atomic<unsigned>,8> writerErrors{};
    struct WriterFailure { unsigned writer{},cycle{},stage{},kind{}; std::int64_t code{}; };
    std::array<WriterFailure,100> writerFailures{};
    std::atomic<unsigned> writerFailureCount{};
    std::atomic<unsigned> readerMismatch{},readerSnapshotError{},rootReadFalse{};
    const auto recordWriterFailure=[&](unsigned writer,unsigned cycle,unsigned stage,unsigned kind,std::int64_t code) {
        ++errors; ++writerErrors[stage];
        const auto index=writerFailureCount++;
        if (index<writerFailures.size()) writerFailures[index]={writer,cycle,stage,kind,code};
    };
    for (unsigned writer=0;writer<2;++writer) threads.emplace_back([&,writer] {
        for (unsigned cycle=0;cycle<50;++cycle) {
            unsigned stage=0;
            try {
                ProfileTransaction transaction(root,"stress-"+std::to_string(writer)+"-"+std::to_string(cycle)); const auto next=++generation;
                stage=1; const auto first=profileWritePath(root/L"a");
                stage=2; write(first,std::to_string(next));
                stage=3; const auto second=profileWritePath(root/L"b");
                stage=4; write(second,std::to_string(next));
                stage=5; transaction.prepare();
                stage=6; transaction.commit();
                stage=7; registerProfileResources(root,"scene",{L"scene-"+std::to_wstring(next)},next,true);
            } catch (HRESULT hr) { recordWriterFailure(writer,cycle,stage,1,static_cast<std::int32_t>(hr)); }
              catch (const std::filesystem::filesystem_error& error) { recordWriterFailure(writer,cycle,stage,2,error.code().value()); }
              catch (const std::exception&) { recordWriterFailure(writer,cycle,stage,3,0); }
              catch (...) { recordWriterFailure(writer,cycle,stage,4,0); }
        }
        ++completed;
    });
    for (unsigned reader=0;reader<4;++reader) threads.emplace_back([&] {
        do {
            try { auto mutex=profileMutex(root); std::lock_guard lock(*mutex); if (read(root/L"a")!=read(root/L"b")) { ++errors; ++readerMismatch; } ++reads; }
            catch (...) { ++errors; ++readerSnapshotError; }
            std::vector<std::wstring> paths; if (!appendProfileResources(root,paths)) { ++errors; ++rootReadFalse; } ++rootReads;
            std::this_thread::yield();
        } while (completed<2);
    });
    for (auto& thread:threads) thread.join();
    stressMetrics["concurrentWriterCommits"]=generation.load(); stressMetrics["concurrentReaderSnapshots"]=reads.load(); stressMetrics["concurrentRootSnapshots"]=rootReads.load(); stressMetrics["concurrentErrors"]=errors.load();
    stressMetrics["concurrentErrorBreakdown"]={{"writerTransaction",writerErrors[0].load()},
        {"writerFirstPath",writerErrors[1].load()},{"writerFirstWrite",writerErrors[2].load()},
        {"writerSecondPath",writerErrors[3].load()},{"writerSecondWrite",writerErrors[4].load()},
        {"writerPrepare",writerErrors[5].load()},{"writerCommit",writerErrors[6].load()},
        {"writerResourceRegistration",writerErrors[7].load()},{"readerMismatch",readerMismatch.load()},
        {"readerSnapshotException",readerSnapshotError.load()},{"rootReadFalse",rootReadFalse.load()}};
    const std::array<const char*,8> stages={"transaction","first path","first write","second path","second write","prepare","commit","resource registration"};
    const std::array<const char*,5> kinds={"none","HRESULT","filesystem_error","std_exception","unknown"};
    stressMetrics["concurrentWriterFailures"]=Json::array();
    for (unsigned index=0;index<writerFailureCount.load() && index<writerFailures.size();++index) {
        const auto& failure=writerFailures[index];
        stressMetrics["concurrentWriterFailures"].push_back({{"writer",failure.writer},{"cycle",failure.cycle},
            {"stage",stages[failure.stage]},{"kind",kinds[failure.kind]},{"code",failure.code}});
    }
    check(generation==100&&errors==0,"two writers and four snapshot readers preserve multi-file consistency across 100 commits");
    check(read(root/L"a")=="100"&&read(root/L"b")=="100"&&!recoverProfile(root).readOnly,"concurrent writer final commit remains readable and recovery clean");
}
void longUnicodePaths() {
    auto root=fixture("actual-unicode-long-path");
    for (unsigned depth=0;depth<7;++depth) root/=std::wstring(22,L'\uC548')+L"\U0001F636-"+std::to_wstring(depth);
    require(root.wstring().size()>260,"actual Unicode fixture exceeds traditional path length");
    std::filesystem::create_directories(profile_detail::ioPath(root));
    auto state=scene(); const auto path=root/L"scene.bin";
    check(SUCCEEDED(saveProbeState(path,state))&&SUCCEEDED(loadProbeState(path).code),"scene codec saves and reads actual Unicode plus emoji path longer than 260 without OS setting changes");
    launchCrash(root,"installed-first"); const auto recovered=recoverProfile(root);
    check(!recovered.readOnly&&read(root/L"a")=="before-a"&&read(root/L"b")=="before-b","crash recovery supports actual Unicode long profile paths");
    Bytes bitmap; BITMAPFILEHEADER file{}; file.bfType=0x4d42; file.bfOffBits=sizeof(file)+sizeof(BITMAPINFOHEADER); file.bfSize=file.bfOffBits+4;
    BITMAPINFOHEADER info{}; info.biSize=sizeof(info); info.biWidth=info.biHeight=1; info.biPlanes=1; info.biBitCount=32; info.biCompression=BI_RGB;
    bitmap.pod(file); bitmap.pod(info); bitmap.pod(DWORD{0xff3388cc}); const auto source=root/L"\uC774\uBBF8\uC9C0\U0001F636.bmp"; write(source,bitmap.value);
    ImageCache cache(root/L"images"); auto image=cache.load(source.wstring()); const Path stored(image->storagePath);
    check(!stored.wstring().starts_with(L"\\\\?\\")&&std::filesystem::exists(profile_detail::ioPath(stored)),"managed image I/O uses extended path while saved storage identity keeps original Unicode logical path");
    auto item=SceneObject::createItem(4); item.basic.image->path=stored.wstring(); state.objects.push_back(saveObject(item)); state.generation=2;
    require(SUCCEEDED(saveProbeState(path,state)),"save long image scene"); auto loaded=loadProbeState(path);
    check(SUCCEEDED(loaded.code)&&loaded.state.objects[1].basic.image->path==stored.wstring(),"long Unicode managed image reference persists unchanged in scene");
    registerProfileResources(root,"scene",sceneResourcePaths(loaded.state),2,true); registerProfileResources(root,"library",{},0,true);
    image.reset(); cache.collect({}); check(std::filesystem::exists(profile_detail::ioPath(stored)),"durable long-path scene root protects managed image");
    image=cache.load(stored.wstring()); state=scene(); state.generation=3; require(SUCCEEDED(saveProbeState(path,state)),"remove long image reference durably");
    registerProfileResources(root,"scene",{},3,true); cache.collect({}); check(std::filesystem::exists(profile_detail::ioPath(stored)),"live managed image lease protects long-path file after durable root removal");
    image.reset(); cache.collect({}); check(!std::filesystem::exists(profile_detail::ioPath(stored))&&std::filesystem::exists(profile_detail::ioPath(source)),"long-path GC removes only owned unreferenced image and preserves original Unicode source");
    stressMetrics["longUnicodeProfileUnits"]=root.wstring().size();
}
}
int wmain(int count,wchar_t** args) {
    const auto com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    if (count==4&&std::wstring(args[1])==L"--crash") return crash(std::filesystem::absolute(args[2]),profile_detail::utf8(args[3]));
    const bool mutationsOnly=count==3&&std::wstring(args[1])==L"--mutations-only";
    const bool faultOnly=count==3&&std::wstring(args[1])==L"--fault-only";
    if (count!=2&&!mutationsOnly&&!faultOnly) { std::cerr<<"Usage: Migration01StorageTests [--mutations-only|--fault-only] <isolated-fixture-root>\n"; return 2; }
    suiteRoot=std::filesystem::absolute(args[(mutationsOnly||faultOnly)?2:1])/(L"run-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64())); std::filesystem::create_directories(suiteRoot);
    if (mutationsOnly) scenario("seeded malformed stress",malformedStress);
    else if (!faultOnly) { scenario("codecs",codecs); scenario("limits",limits); scenario("identity",identity); scenario("atomic files",atomicFiles); scenario("crash recovery",recovery); scenario("final journal write failure",journalCommitFailure); scenario("roots and store",rootsAndStore); scenario("managed images",managedImages); scenario("seeded malformed stress",malformedStress); scenario("seeded recovery stress",repeatedRecoveryStress); scenario("concurrent writers readers",concurrentStress); scenario("actual Unicode long paths",longUnicodePaths); }
    if (!mutationsOnly) scenario("deterministic transient disk-full at final marker",[] { Json detail; const bool restored=migration01TransientFinalMarkerFailure(fixture("transient-final-marker-failure"),detail); stressMetrics["transientFinalMarkerFailure"]=detail; check(restored,"single transient disk-full at final commit marker cannot discard original files while reporting failure"); });
    PROCESS_MEMORY_COUNTERS memory{}; if (K32GetProcessMemoryInfo(GetCurrentProcess(),&memory,sizeof(memory))) stressMetrics["parentPeakWorkingSet"]=memory.PeakWorkingSetSize; stressMetrics["peakChildWorkingSet"]=peakChildWorkingSet;
    write(suiteRoot/L"storage-report.json",Json{{"checks",checks},{"failures",failures},{"seed",stressSeed},{"metrics",stressMetrics},{"results",results}}.dump(2));
    std::cout<<"STORAGE_REPORT "<<profile_detail::utf8((suiteRoot/L"storage-report.json").wstring())<<'\n'<<(failures?"FAILED":"PASS")<<": "<<checks<<" checks, "<<failures<<" failures\n";
    if (SUCCEEDED(com)) CoUninitialize(); return failures?1:0;
}
