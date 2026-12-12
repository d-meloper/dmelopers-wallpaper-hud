#include <windows.h>
#include <objbase.h>
#include "native/domains/assets/library_service.hpp"
#include "native/domains/assets/asset_library.hpp"
#include "native/command_line.hpp"
#include "native/domains/persistence/state_core.hpp"
#include "native/profile_transaction.hpp"
#include "native/domains/assets/asset_script_edit.hpp"
#include "native/domains/scene/object_action.hpp"
#include "native/image.hpp"
#include "native/image_assets.hpp"
#include <algorithm>
#include <chrono>
#include <cstring>
#include <fstream>
#include <iostream>
#include <functional>
#include <limits>
#include <map>
#include <set>
#include <thread>

namespace {
using namespace hud;
using Json=nlohmann::json;
namespace fs=std::filesystem;
int checks{},failures{}; unsigned matchedScenarios{};Json findings=Json::array(); fs::path evidence; std::string selectedScenario;
void expect(bool condition,const std::string& name) {
    ++checks; if (!condition) ++failures;
    findings.push_back({{"name",name},{"passed",condition}});
    std::cout<<(condition?"PASS ":"FAIL ")<<name<<'\n';
}
void require(bool condition,const char* name) { if (!condition) throw std::runtime_error(name); }
std::string bytes(const fs::path& path) {
    std::ifstream input(profile_detail::ioPath(path),std::ios::binary); return std::string(std::istreambuf_iterator<char>(input),{});
}
void write(const fs::path& path,const std::string& value) { fs::create_directories(profile_detail::ioPath(path.parent_path())); std::ofstream output(profile_detail::ioPath(path),std::ios::binary); output<<value; }
Json read(const fs::path& path) { std::ifstream input(profile_detail::ioPath(path),std::ios::binary); return Json::parse(input); }
SavedImage importedImage(const fs::path& root,const fs::path& source,unsigned width,unsigned height,bool gif=false) {
    const auto resources=root/L"images";
    Json diagnostic={{"fixture",selectedScenario},{"stage","native image import"},
        {"source",profile_detail::utf8(source.wstring())},{"resourceRoot",profile_detail::utf8(resources.wstring())}};
    try {
        ImageCache cache(resources); const auto image=cache.load(source.wstring());
        require(bool(image),"native image import returns decoded data");
        const fs::path stored(image->storagePath);
        diagnostic["decoded"]={{"width",image->width},{"height",image->height},
            {"format",image->atlas.empty()?"static-pbgra":"gif-atlas-pbgra"},
            {"bytes",image->decodedBytes()},{"atlasPages",image->atlas.size()},{"frames",image->frames.size()},
            {"path",profile_detail::utf8(image->storagePath)},{"originalName",profile_detail::utf8(image->originalName)}};
        require(image->width==width && image->height==height && image->decodedBytes()>0,
            "native image import preserves expected decoded size");
        require(!image->storagePath.empty() && managedImageKey(resources,stored).has_value() &&
            fs::is_regular_file(profile_detail::ioPath(stored)),"native importer publishes an actual managed dhasset");
        require(image->originalName==source.filename().wstring() &&
            (gif?(!image->atlas.empty() && image->frames.size()==1 && image->pixels.empty()):
                (image->atlas.empty() && image->frames.empty() && image->pixels.size()==std::size_t(width)*height*4)),
            "native decoder preserves static pixels or the single-frame GIF atlas");
        ImageCache cold(resources); const auto reloaded=cold.load(image->storagePath);
        require(reloaded && reloaded->storagePath==image->storagePath && reloaded->originalName==image->originalName &&
            reloaded->width==width && reloaded->height==height && reloaded->decodedBytes()==image->decodedBytes() &&
            reloaded->atlas.empty()==image->atlas.empty() && reloaded->frames.size()==image->frames.size(),
            "completed managed image can be read back through the native importer");
        // ImageCache returns the image on success and throws native HRESULTs on failure.
        diagnostic["hresult"]=static_cast<std::int32_t>(S_OK); diagnostic["completed"]=true;
        std::cerr<<diagnostic.dump()<<'\n';
        return SavedImage{image->storagePath,static_cast<double>(image->width),static_cast<double>(image->height),{}};
    } catch (HRESULT code) {
        diagnostic["hresult"]=static_cast<std::int32_t>(code); diagnostic["completed"]=false;
        std::cerr<<diagnostic.dump()<<'\n'; throw;
    } catch (const std::wstring& error) {
        diagnostic["message"]=profile_detail::utf8(error); diagnostic["completed"]=false;
        std::cerr<<diagnostic.dump()<<'\n'; throw;
    } catch (const std::exception& error) {
        diagnostic["message"]=error.what(); diagnostic["completed"]=false;
        std::cerr<<diagnostic.dump()<<'\n'; throw;
    }
}
SavedImage staticImage(const fs::path& path) {
    std::string bitmap(54+4*4*4,'\0'); bitmap[0]='B';bitmap[1]='M';
    const auto put16=[&](std::size_t offset,std::uint16_t value) {
        for (unsigned byte=0;byte<2;++byte) bitmap[offset+byte]=char(value>>(byte*8));
    };
    const auto put32=[&](std::size_t offset,std::uint32_t value) {
        for (unsigned byte=0;byte<4;++byte) bitmap[offset+byte]=char(value>>(byte*8));
    };
    put32(2,static_cast<std::uint32_t>(bitmap.size()));put32(10,54);put32(14,40);
    put32(18,4);put32(22,4);put16(26,1);put16(28,32);put32(34,4*4*4);
    for (std::size_t at=54;at<bitmap.size();at+=4) {
        bitmap[at]=char(40);bitmap[at+1]=char(90);bitmap[at+2]=char(180);bitmap[at+3]=char(255);
    }
    write(path,bitmap); return importedImage(path.parent_path(),path,4,4);
}
ProbeState seed(const fs::path& root,std::uint64_t generation=5,ObjectId id=1,bool orderPeer=false) {
    fs::create_directories(profile_detail::ioPath(root)); ProbeState state; state.sceneId=newStateIdentity(); state.generation=generation;
    state.nextObjectId=id+1; state.selectedId=id;
    SavedObject object; object.id=id; object.name=L"service fixture"; object.transform.x=50; object.transform.y=80;
    state.objects.push_back(object);
    if (orderPeer) {
        state.objects.front().transform.loadOrder=1;
        object.id=state.nextObjectId++;
        object.name=L"ordering peer";
        state.objects.push_back(object);
    }
    require(SUCCEEDED(saveProbeState(root/L"scene.bin",state)),"save seed"); return state;
}
ProbeState seedOrderingScene(const fs::path& root,std::uint64_t generation=5,ObjectId id=1) {
    return seed(root,generation,id,true);
}
LibraryWorkResult next(LibraryService& service,std::chrono::milliseconds timeout=std::chrono::seconds(10)) {
    const auto end=std::chrono::steady_clock::now()+timeout;
    while (std::chrono::steady_clock::now()<end) {
        if (auto result=service.take()) return std::move(*result);
        if (service.stopped()) throw std::runtime_error("service stopped without result");
        service.waitForResult(std::chrono::milliseconds(20));
    }
    throw std::runtime_error("service result timeout");
}
void initialize(LibraryService& service) {
    const auto result=next(service); require(result.command.value("action",std::string{})=="app.initialize" && result.terminal,"initial terminal");
    require(service.consume(result.requestId,result.internal),"initial consume");
}
void serviceDiagnostic(const char* stage,const LibraryWorkResult& result) {
    std::cerr<<Json{{"fixture",selectedScenario},{"stage",stage},{"request",result.command},
        {"requestId",result.requestId},{"phase",result.phase},{"terminal",result.terminal},
        {"durable",result.durable},{"committedRevision",result.committedRevision},
        {"result",{{"hresult",static_cast<std::int32_t>(result.result.code)},
            {"status",result.result.status},{"errorCode",result.result.errorCode},
            {"message",profile_detail::utf8(result.result.message)},
            {"conflicts",result.result.conflicts},{"diagnostics",result.result.diagnostics}}}}.dump()<<'\n';
}
using DurableFiles=std::map<fs::path,std::string>;
DurableFiles durableFiles(const fs::path& root) {
    DurableFiles result;
    for (const auto& relative:{fs::path(L"scene.bin"),fs::path(L"library/catalog.json"),fs::path(L"environment.json")}) {
        const auto path=root/relative;
        if (fs::is_regular_file(profile_detail::ioPath(path))) result.emplace(path,bytes(path));
    }
    return result;
}
ProbeState editableAsset(const fs::path& root,ProbeState current) {
    LibraryService service(nullptr,0,root,root/L"scene.bin"); initialize(service);
    const auto invoke=[&](Json command,std::vector<ObjectId> selection={}) {
        command["sceneId"]=current.sceneId; command["expectedGeneration"]=current.generation;
        const auto request=command.at("requestId").get<std::string>();
        require(service.submit(command,current,selection),"submit native editable-asset setup");
        auto result=next(service);
        while (!result.terminal) {
            if (result.requestId!=request || result.phase!="prepared") {
                serviceDiagnostic("editable-asset unexpected response",result); throw std::runtime_error("editable-asset prepared owner");
            }
            require(service.ack(result.requestId,S_OK),"ack native editable-asset setup"); result=next(service);
        }
        const bool succeeded=SUCCEEDED(result.result.code) && result.durable && result.requestId==request;
        if (!succeeded) serviceDiagnostic("editable-asset setup failed",result);
        require(service.consume(result.requestId,result.internal),"consume native editable-asset setup");
        require(succeeded,"native editable-asset setup succeeds durably");
        const auto loaded=loadProbeState(root/L"scene.bin");
        require(SUCCEEDED(loaded.code) && loaded.found,"load native editable-asset setup result"); current=loaded.state;
    };
    std::vector<ObjectId> selection; for (const auto& object:current.objects) selection.push_back(object.id);
    invoke({{"requestId","fixture-save-selection"},{"action","asset.saveSelection"},{"name","Unrelated editable image fixture"}},selection);
    const auto saved=Json::parse(current.libraryMetadata).at("instances").at(0);
    invoke({{"requestId","fixture-open-asset"},{"action","asset.openForEditing"},{"id",saved.at("assetId")},{"decision","discard"}});
    const auto authoring=asset_script::readWorkspace(current);
    require(authoring.is_object() && authoring.at("version")==asset_script::workspaceVersion() &&
        authoring.at("assetId")==saved.at("assetId"),"native setup opens current asset workspace");
    require(!authoring.at("scripts").empty() && authoring.at("scripts").at(0).at("path").get<std::string>().ends_with(".ascrt"),"native setup uses v3 ascrt writer");
    return current;
}
bool rejectedCli(const Json& result,HRESULT code,const char* errorCode) {
    return result.is_object() && !result.value("ok",true) && result.value("terminal",false) &&
        result.value("hresult",std::int32_t{})==static_cast<std::int32_t>(code) &&
        result.value("errorCode",std::string{})==errorCode &&
        result.contains("operation") && !result.at("operation").value("durable",true);
}
bool waitIdle(LibraryService& service) {
    const auto end=std::chrono::steady_clock::now()+std::chrono::seconds(10);
    while (std::chrono::steady_clock::now()<end) { if (service.idle()) return true; std::this_thread::sleep_for(std::chrono::milliseconds(2)); }
    return false;
}
bool firstObjectInFront(const ProbeState& scene) {
    return scene.objects.at(0).transform.loadOrder>scene.objects.at(1).transform.loadOrder;
}
Json reorder(const std::string& request,const ProbeState& scene) {
    return {{"requestId",request},{"action","scene.reorderObjects"},
        {"targetIds",Json::array({stateWireUnsigned(scene.objects.at(0).id)})},
        {"operation",firstObjectInFront(scene)?"to-back":"to-front"},
        {"sceneId",scene.sceneId},{"expectedGeneration",scene.generation}};
}
void scenario(const char* name,const std::function<void(const fs::path&)>& body) {
    if (!selectedScenario.empty() && selectedScenario!=name) return;
    ++matchedScenarios;
    try { body(evidence/fs::path(name)); }
    catch (HRESULT hr) { expect(false,std::string(name)+" exception HRESULT "+std::to_string(static_cast<std::int32_t>(hr))); }
    catch (const std::exception& error) { expect(false,std::string(name)+" exception "+error.what()); }
    catch (...) { expect(false,std::string(name)+" exception unknown"); }
}
int cli(const fs::path& root,Json command,const std::string& suffix,Json* response=nullptr,bool badOutput=false) {
    const auto commandFile=root/fs::path(suffix+"-command.json");
    const auto resultFile=badOutput?root/L"missing-output-dir"/L"result.json":root/fs::path(suffix+"-result.json");
    if (!command.contains("requestId")) command["requestId"]=suffix;
    write(commandFile,command.dump());
    std::vector<std::wstring> words={L"WallpaperHUD.exe",L"--command-file",commandFile.wstring(),L"--command-result",resultFile.wstring(),L"--probe-state-file",(root/L"scene.bin").wstring()};
    std::vector<wchar_t*> args; for (auto& word:words) args.push_back(word.data());
    const int code=runInternalCommand(static_cast<int>(args.size()),args.data());
    Json result=Json::object();
    if (fs::is_regular_file(profile_detail::ioPath(resultFile))) result=read(resultFile);
    if (response) *response=result;
    if (code!=0) std::cerr<<Json{{"fixture",selectedScenario},{"stage",suffix},{"request",command},
        {"exitCode",code},{"resultFile",profile_detail::utf8(resultFile.wstring())},{"result",result}}.dump()<<'\n';
    return code;
}
}
#include "migration01_service_stress.hpp"
int wmain(int argc,wchar_t** argv) {
    using namespace hud;
    const auto com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    evidence=fs::absolute(argc>1?fs::path(argv[1]):fs::current_path()/L"out"/L"verification-migration01"/L"service")/fs::path(newStateIdentity());
    bool runStress=false;
    for (int index=2;index<argc;++index) {
        const std::wstring_view argument=argv[index];
        if (argument==L"--case" && index+1<argc && selectedScenario.empty()) selectedScenario=profile_detail::utf8(argv[++index]);
        else if (argument==L"--stress") runStress=true;
        else if (index==2 && argument.rfind(L"--",0)!=0 && selectedScenario.empty()) selectedScenario=profile_detail::utf8(argv[index]);
        else {std::cerr<<"Usage: Migration01ServiceTests <evidence-root> [--case <scenario-name>] [--stress]\n";return 2;}
    }
    fs::create_directories(evidence); std::cout<<"Evidence: "<<profile_detail::utf8(evidence.wstring())<<'\n';
    scenario("lifecycle",[](const fs::path& root){
        const auto original=seedOrderingScene(root); const auto originalBytes=bytes(root/L"scene.bin");
        LibraryService service(nullptr,0,root,root/L"scene.bin"); initialize(service);
        expect(waitIdle(service),"no-HWND initialization consumed becomes idle");
        expect(service.submit(reorder("accept",original),original,{1}),"submit accepted edit");
        auto prepared=next(service); expect(!prepared.terminal && prepared.phase=="prepared" && !prepared.durable,"prepared candidate is not durable terminal");
        expect(prepared.result.scene && !firstObjectInFront(*prepared.result.scene),"prepared contains changed candidate");
        expect(bytes(root/L"scene.bin")==originalBytes,"prepared does not publish scene file");
        expect(!service.consume("accept"),"consume cannot release prepared candidate");
        expect(!service.idle() && !service.workerIdle(),"awaiting ack is not idle");
        expect(!service.ack("different-request",S_OK),"wrong request ack rejected");
        expect(service.ack("accept",S_OK),"prepared consumer ack accepted");
        auto result=next(service); expect(result.terminal && result.durable && SUCCEEDED(result.result.code),"terminal success follows durable commit");
        expect(result.committedRevision==original.generation+1,"committed revision advances once");
        auto disk=loadProbeState(root/L"scene.bin"); expect(SUCCEEDED(disk.code) && !firstObjectInFront(disk.state) && disk.state.generation==original.generation+1,"durable scene visible before result consumption");
        expect(!service.idle(),"unconsumed terminal keeps service non-idle");
        expect(service.consume("accept") && !service.consume("accept"),"terminal consume exactly once");
        expect(waitIdle(service),"all consumed resources become idle");
        expect(service.operation("accept").value("consumed",false),"operation tracks consumed acknowledgement");
        const auto committedBytes=bytes(root/L"scene.bin");
        expect(!service.submit(reorder("accept",original),original,{1}),"duplicate consumed request not queued");
        auto duplicate=next(service); expect(duplicate.terminal && duplicate.durable && duplicate.committedRevision==original.generation+1 && !duplicate.result.scene,"duplicate terminal summary does not reapply scene");
        service.consume("accept"); expect(bytes(root/L"scene.bin")==committedBytes,"duplicate leaves durable scene bytes unchanged");
    });
    scenario("reject-prepare",[](const fs::path& root){
        const auto current=seedOrderingScene(root); const auto before=bytes(root/L"scene.bin"); LibraryService service(nullptr,0,root,root/L"scene.bin"); initialize(service);
        service.submit(reorder("reject",current),current); auto prepared=next(service); require(prepared.phase=="prepared","prepare");
        expect(service.ack("reject",E_FAIL),"consumer prepare rejection accepted"); auto result=next(service);
        expect(result.terminal && FAILED(result.result.code) && !result.durable && !result.rollback,"consumer rejection returns failure without claiming activation");
        expect(bytes(root/L"scene.bin")==before,"consumer rejection preserves exact original bytes"); service.consume(result.requestId);
    });
    scenario("commit-failure",[](const fs::path& root){
        const auto current=seedOrderingScene(root); const auto before=bytes(root/L"scene.bin"); LibraryService service(nullptr,0,root,root/L"scene.bin"); initialize(service);
        service.submit(reorder("commit-lock",current),current); auto prepared=next(service); require(prepared.phase=="prepared","prepare");
        const auto held=CreateFileW((root/L"scene.bin").c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr); require(held!=INVALID_HANDLE_VALUE,"hold scene");
        service.ack("commit-lock",S_OK); auto result=next(service); CloseHandle(held);
        expect(result.terminal && FAILED(result.result.code) && !result.durable && result.rollback,"commit failure after activation requests rollback");
        expect(result.result.scene && result.result.scene->generation==current.generation && firstObjectInFront(*result.result.scene),"rollback result contains full before snapshot");
        expect(bytes(root/L"scene.bin")==before,"commit I/O failure preserves original scene bytes"); service.consume(result.requestId);
        service.submit(reorder("retry",current),current); auto retry=next(service); require(retry.phase=="prepared","retry prepare"); service.ack("retry",S_OK); auto terminal=next(service);
        expect(SUCCEEDED(terminal.result.code) && terminal.durable,"new request succeeds after released I/O lock"); service.consume(terminal.requestId);
    });
    scenario("stale-and-wire",[](const fs::path& root){
        constexpr std::uint64_t large=9007199254740993ull; const auto current=seedOrderingScene(root,large,large); const auto before=bytes(root/L"scene.bin"); LibraryService service(nullptr,0,root,root/L"scene.bin"); initialize(service);
        auto stale=reorder("stale",current); stale["expectedGeneration"]=std::to_string(large-1); service.submit(stale,current,{large}); auto rejected=next(service);
        expect(rejected.terminal && rejected.result.status=="stale" && FAILED(rejected.result.code),"decimal-string stale generation rejected"); service.consume(rejected.requestId);
        service.submit(stale,current,{large}); auto duplicateFailure=next(service);
        expect(duplicateFailure.result.status=="stale" && FAILED(duplicateFailure.result.code),"consumed failed request replay preserves terminal failure status"); service.consume(duplicateFailure.requestId);
        expect(bytes(root/L"scene.bin")==before,"stale request preserves scene");
        auto exact=reorder("large-exact",current); exact["expectedGeneration"]=std::to_string(large); service.submit(exact,current,{large}); auto prepared=next(service);
        expect(prepared.phase=="prepared" && prepared.result.scene && prepared.result.scene->objects[0].id==large,"large uint64 ID and generation reach prepared exactly");
        service.ack(exact["requestId"],S_OK); auto result=next(service); expect(result.durable && result.committedRevision==large+1,"large generation durable increment exact"); service.consume(result.requestId);
        expect(stateUnsigned(stateWireUnsigned(large))==large && stateWireUnsigned(large).is_string(),"wire roundtrip preserves values beyond JS integer precision");
        auto committed=*result.result.scene;committed.generation=large+1;
        const auto nonemptyBefore=durableFiles(root);
        service.submit({{"requestId","large-library-command"},{"action","preset.saveEmpty"},{"name","wire library boundary"},
            {"sceneId",committed.sceneId},{"expectedGeneration",std::to_string(large+1)}},committed);
        const auto libraryResult=next(service); serviceDiagnostic("expected nonempty saveEmpty rejection",libraryResult);
        expect(libraryResult.terminal && !libraryResult.durable && libraryResult.result.code==E_INVALIDARG &&
            libraryResult.result.errorCode=="INVALID_REQUEST_OR_CONTENT" &&
            stateUnsigned(libraryResult.command.at("expectedGeneration"))==large+1,
            "nonempty scene with a large object ID reaches the empty-only preset admission check");
        expect(durableFiles(root)==nonemptyBefore,"nonempty saveEmpty refusal preserves scene catalog environment and restore");
        require(service.consume(libraryResult.requestId),"consume nonempty saveEmpty refusal");
        const auto emptyRoot=evidence/L"stale-and-wire-empty-workspace";
        require(!fs::exists(profile_detail::ioPath(emptyRoot)),"fresh empty workspace fixture");
        fs::create_directories(profile_detail::ioPath(emptyRoot)); ProbeState empty; initializeSceneIdentity(empty); empty.generation=large+1;
        require(SUCCEEDED(saveProbeState(emptyRoot/L"scene.bin",empty)),"seed isolated empty native workspace");
        LibraryService emptyService(nullptr,0,emptyRoot,emptyRoot/L"scene.bin"); initialize(emptyService);
        require(emptyService.submit({{"requestId","large-empty-library-command"},{"action","preset.saveEmpty"},
            {"name","wire empty library boundary"},{"sceneId",empty.sceneId},{"expectedGeneration",std::to_string(large+1)}},empty),
            "submit decimal generation on empty workspace");
        auto emptyResult=next(emptyService);
        if (!emptyResult.terminal) {
            require(emptyResult.phase=="prepared" && emptyResult.requestId=="large-empty-library-command","empty workspace prepared owner");
            require(emptyService.ack(emptyResult.requestId,S_OK),"ack empty workspace pack save"); emptyResult=next(emptyService);
        }
        if (FAILED(emptyResult.result.code)) serviceDiagnostic("empty saveEmpty failed",emptyResult);
        expect(emptyResult.terminal && emptyResult.durable && SUCCEEDED(emptyResult.result.code) &&
            stateUnsigned(emptyResult.command.at("expectedGeneration"))==large+1 &&
            emptyResult.model.at("presets").size()==1 && !emptyResult.result.scene,
            "decimal-string generation reaches native empty pack mutation exactly");
        require(emptyService.consume(emptyResult.requestId),"consume empty workspace pack save");
        expect(durableFiles(root)==nonemptyBefore,"independent empty pack save preserves original large-ID fixture");
    });
    scenario("cancel-prepared",[](const fs::path& root){
        const auto current=seedOrderingScene(root); const auto before=bytes(root/L"scene.bin"); LibraryService service(nullptr,0,root,root/L"scene.bin"); initialize(service);
        service.submit(reorder("cancel-me",current),current); auto prepared=next(service); require(prepared.phase=="prepared","prepare");
        expect(service.submit({{"action","app.cancel"},{"requestId","cancel-query"},{"targetRequestId","cancel-me"}},current),"cancel command accepted while worker awaits ack");
        bool canceled{},query{};
        for (int i=0;i<2;++i) { auto result=next(service); if (result.requestId=="cancel-query") { query=result.model.value("cancelRequested",false); } else if (result.requestId=="cancel-me") { canceled=result.terminal && result.result.status=="canceled" && !result.durable; } service.consume(result.requestId); }
        expect(query && canceled,"immediate cancel query and canceled terminal both delivered");
        expect(bytes(root/L"scene.bin")==before,"prepared cancellation preserves scene");
        expect(!service.cancel("cancel-me") && !service.ack("cancel-me",S_OK),"late cancel and ack rejected after terminal");
    });
    scenario("duplicate-prepared",[](const fs::path& root){
        const auto current=seedOrderingScene(root); LibraryService service(nullptr,0,root,root/L"scene.bin"); initialize(service);
        const auto command=reorder("same-request",current); service.submit(command,current); const auto first=next(service); require(first.phase=="prepared","first prepare");
        expect(!service.submit(command,current),"duplicate prepared request is not requeued"); const auto repeated=next(service);
        expect(repeated.phase=="prepared" && repeated.requestId==first.requestId && repeated.result.scene && repeated.result.scene->generation==first.result.scene->generation,"duplicate prepared request replays same candidate");
        expect(service.ack("same-request",S_OK) && !service.ack("same-request",S_OK),"prepared request accepts only one acknowledgement");
        const auto terminal=next(service); expect(terminal.durable && terminal.committedRevision==current.generation+1,"duplicate prepared request commits exactly one generation"); service.consume(terminal.requestId);
        expect(waitIdle(service) && !service.take(),"duplicate request leaves no second terminal queued");
    });
    scenario("queue-capacity",[](const fs::path& root){
        const auto current=seedOrderingScene(root); LibraryService service(nullptr,0,root,root/L"scene.bin"); initialize(service);
        service.submit(reorder("block",current),current); auto prepared=next(service); require(prepared.phase=="prepared","prepare");
        int accepted{}; std::set<std::string> expected{"block"};
        for (int i=0;i<63;++i) {
            const auto id="queue-"+std::to_string(i); expected.insert(id);
            accepted+=service.submit({{"action","settings.edit"},{"field","language"},{"value","en-US"},{"requestId",id}},current)?1:0;
        }
        expect(accepted==63,"prepared owner and 63 queued requests fill the 64-owner limit");
        HRESULT overflow=S_OK;
        try { service.submit({{"action","settings.edit"},{"field","language"},{"value","en-US"},{"requestId","overflow"}},current); }
        catch (HRESULT code) { overflow=code; }
        expect(overflow==HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA),"owner overflow throws quota synchronously at submit");
        expect(service.operation("overflow").value("error",std::string{})=="request_not_found" && !service.take() && !service.consume("overflow"),
            "unadmitted overflow retains no operation or asynchronous response owner");
        expect(service.ack("block",E_FAIL),"blocked prepared owner accepts consumer rejection");
        std::set<std::string> terminals; bool allTerminal=true,allConsumed=true;
        for (int i=0;i<64;++i) {
            auto result=next(service); allTerminal=allTerminal && result.terminal;
            terminals.insert(result.requestId); allConsumed=service.consume(result.requestId) && allConsumed;
        }
        expect(allTerminal && allConsumed && terminals==expected,"all 64 admitted owners reach terminal and are consumed exactly once");
        expect(waitIdle(service) && !service.take(),"queue drained with no retained overflow response becomes idle");
    });
    scenario("shutdown-prepared",[](const fs::path& root){
        const auto current=seedOrderingScene(root); const auto before=bytes(root/L"scene.bin"); const auto start=std::chrono::steady_clock::now();
        { LibraryService service(nullptr,0,root,root/L"scene.bin"); initialize(service); service.submit(reorder("shutdown",current),current); auto prepared=next(service); require(prepared.phase=="prepared","prepare"); service.submit({{"action","settings.edit"},{"field","language"},{"value","en-US"},{"requestId","queued-shutdown"}},current); }
        expect(std::chrono::steady_clock::now()-start<std::chrono::seconds(5),"service destructor exits pending ack and queued work promptly");
        expect(bytes(root/L"scene.bin")==before,"shutdown without consumer ack preserves original scene");
    });
    scenario("initialize-failure",[](const fs::path& root){
        fs::create_directories(root); write(root/L"not-a-directory","fixture"); LibraryService service(nullptr,0,root/L"not-a-directory",root/L"not-a-directory"/L"scene.bin");
        auto result=next(service); write(root/L"initial-result.json",Json{{"requestId",result.requestId},{"hresult",static_cast<std::int32_t>(result.result.code)},{"terminal",result.terminal},{"model",result.model}}.dump(2));
        expect(result.command.value("action",std::string{})=="app.initialize" && result.terminal && !result.model.value("writable",true),"unavailable profile root returns terminal read-only diagnostic");
        expect(result.model.is_object() && result.model.contains("assets"),"initialization failure retains minimal readable model"); service.consume(result.requestId,result.internal);
    });
    scenario("partial-domains",[](const fs::path& root){
        fs::create_directories(profile_detail::ioPath(root));
        ProbeState current; initializeSceneIdentity(current); current.generation=5;
        require(SUCCEEDED(saveProbeState(root/L"scene.bin",current)),"seed empty scene for preset.saveEmpty");
        const auto before=bytes(root/L"scene.bin");
        write(root/L"environment.json","{broken environment"); LibraryService service(nullptr,0,root,root/L"scene.bin");
        auto initial=next(service); expect(initial.terminal && initial.model.contains("environment") && !initial.model["environment"].value("writable",true),"corrupt environment has independent unwritable status"); service.consume(initial.requestId,initial.internal);
        expect(SUCCEEDED(initial.result.code),"partial environment failure does not fail all initialization");
        service.submit({{"action","preset.saveEmpty"},{"name","catalog still usable"},{"requestId","independent-catalog"}},current); auto saved=next(service);
        write(root/L"preset-result.json",Json{{"hresult",static_cast<std::int32_t>(saved.result.code)},{"status",saved.result.status},{"message",profile_detail::utf8(saved.result.message)},{"diagnostics",saved.result.diagnostics},{"conflicts",saved.result.conflicts}}.dump(2));
        expect(saved.terminal && saved.durable && SUCCEEDED(saved.result.code),"catalog/preset domain remains writable after environment damage"); service.consume(saved.requestId);
        expect(bytes(root/L"environment.json")=="{broken environment","independent write preserves damaged environment original");
        service.submit({{"action","app.recover"},{"source","environment"},{"settings",{{"language","en-US"},{"appearance","dark"},{"fps",75}}},{"requestId","recover-environment"}},current);
        const auto restored=next(service); expect(restored.terminal && restored.durable && SUCCEEDED(restored.result.code),"explicit environment recovery succeeds independently"); service.consume(restored.requestId);
        expect(read(root/L"environment.json")["settings"]["fps"]==75,"environment recovery commits validated candidate");
        bool original=false; const auto archive=root/L"library"/L"recovery-environment";
        if (fs::exists(archive)) for (const auto& file:fs::directory_iterator(archive)) if (file.is_regular_file() && bytes(file.path())=="{broken environment") original=true;
        expect(original,"environment recovery preserves exact corrupt original bytes");
        expect(bytes(root/L"scene.bin")==before,"independent catalog and environment writes preserve scene bytes");
    });
    scenario("malformed-scene-independent-env",[](const fs::path& root){
        auto current=seed(root);const auto before=bytes(root/L"scene.bin");current.libraryMetadata="{";LibraryService service(nullptr,0,root,root/L"scene.bin");initialize(service);
        expect(service.submit({{"action","settings.edit"},{"field","appearance"},{"value","light"},{"requestId","env-with-malformed-scene"}},current),"malformed scene resource roots do not reject independent environment submission");
        const auto terminal=next(service);expect(terminal.requestId=="env-with-malformed-scene" && terminal.terminal && terminal.durable && SUCCEEDED(terminal.result.code),"independent environment write with malformed scene metadata reaches durable terminal");service.consume(terminal.requestId);
        expect(read(root/L"environment.json")["settings"]["appearance"]=="light" && bytes(root/L"scene.bin")==before,"independent environment mutation preserves malformed scene source domain");
    });
    scenario("structured-failure-status",[](const fs::path& root){
        const auto current=seed(root);LibraryService service(nullptr,0,root,root/L"scene.bin");initialize(service);
        service.submit({{"requestId","missing-instance"},{"action","asset.removeInstance"},{"instanceId","explicit-absent"}},current);
        const auto conflict=next(service);expect(conflict.terminal && FAILED(conflict.result.code) && conflict.result.status=="conflict" && !conflict.result.conflicts.empty(),"service preserves structured instance conflict status");service.consume(conflict.requestId);
    });
    scenario("incompatible-catalog-status",[](const fs::path& root){
        const auto current=seed(root);write(root/L"library/catalog.json",Json{{"version",999},{"assets",Json::array()},{"presets",Json::array()}}.dump());const auto before=bytes(root/L"library/catalog.json");
        LibraryService service(nullptr,0,root,root/L"scene.bin");initialize(service);service.submit({{"requestId","future-catalog"},{"action","app.recover"},{"source","catalog"}},current);
        const auto incompatible=next(service);expect(incompatible.terminal && FAILED(incompatible.result.code) && incompatible.result.status=="incompatible" && bytes(root/L"library/catalog.json")==before,"service preserves incompatible status and future catalog bytes");service.consume(incompatible.requestId);
    });
    scenario("cli-envelopes",[](const fs::path& root){
        constexpr std::uint64_t large=9007199254740993ull;
        auto current=seed(root,large,large); current.objects[0].basic.image=staticImage(root/L"large-wire.bmp"); current.objects[0].custom.item.emplace(); current.objects[0].basic.clickAction=LaunchAction{L"C:\\private-fixture\\secret.exe",true,LaunchType::File,{0,0}}; require(SUCCEEDED(saveProbeState(root/L"scene.bin",current)),"seed private action");
        Json response; expect(cli(root,{{"action","app.commands"}},"commands",&response)==0,"CLI supported commands succeeds");
        const auto actions=response["actions"]; for (const auto* action:{"asset.reorder","preset.favorite","preset.reorder","asset.removeInstance","app.recover","app.cancel","app.operation"}) expect(std::find(actions.begin(),actions.end(),action)!=actions.end(),std::string("CLI advertises ")+action);
        expect(cli(root,{{"action","app.snapshot"}},"snapshot",&response)==0,"CLI snapshot succeeds on high uint64 scene");
        expect(response.value("requestId",std::string{})=="snapshot" && response.value("terminal",false),"CLI response envelope identifies terminal request");
        expect(response["snapshot"]["scene"]["objects"][0]["id"].get<std::uint64_t>()==large,"CLI snapshot raw JSON preserves high uint64");
        expect(response.dump().find("secret.exe")==std::string::npos && response.dump().find("shellId")==std::string::npos,"CLI default snapshot redacts personal action and PIDL");
        const auto unsupportedBefore=durableFiles(root);
        expect(cli(root,{{"action","app.unsupportedFixture"},
            {"expectedGeneration",std::to_string(large)},{"selection",Json::array({std::to_string(large)})}},"unsupported-action",&response)==1 &&
            rejectedCli(response,E_NOTIMPL,"UNSUPPORTED_OPERATION") && durableFiles(root)==unsupportedBefore,
            "CLI rejects an unsupported action without mutating the scene");
        current=editableAsset(root,current); const auto id=current.objects.at(0).id; const auto generation=current.generation;
        require(id>9007199254740991ull && generation>9007199254740991ull,"editable fixture preserves high allocator and generation");
        const Json command={{"action","scene.setImageFilterMode"},{"mode","nearest"},{"objectId",std::to_string(id)},
            {"sceneId",current.sceneId},{"expectedGeneration",std::to_string(generation)},{"selection",Json::array({std::to_string(id)})}};
        const auto success=cli(root,command,"large-cli",&response)==0 && response["operation"].value("durable",false) &&
            response["operation"]["diagnostics"][0].value("code",std::string{})=="image_filter_mode_set" &&
            stateUnsigned(response["operation"]["diagnostics"][0].at("objectId"))==id;
        expect(success,"CLI supported image mutation accepts exact decimal-string generation object and selection IDs");
        require(success,"large decimal positive must succeed before its negatives");
        auto saved=loadProbeState(root/L"scene.bin");
        expect(SUCCEEDED(saved.code) && saved.state.objects.at(0).id==id && saved.state.objects.at(0).basic.image->filterMode==ImageFilterMode::Nearest &&
            saved.state.generation==generation+1 && stateUnsigned(response["operation"]["committedRevision"])==generation+1,
            "CLI mutation responds only after exact large durable generation");
        const auto stable=durableFiles(root);
        auto malformed=command; malformed["expectedGeneration"]=true;
        expect(cli(root,malformed,"large-generation-type",&response)==1 && rejectedCli(response,E_INVALIDARG,"INVALID_REQUEST_OR_CONTENT") && durableFiles(root)==stable,
            "CLI rejects wrong generation JSON type at unsigned parser without mutation");
        malformed=command; malformed["expectedGeneration"]=std::to_string(generation+1); malformed["selection"]=Json::array({true});
        expect(cli(root,malformed,"large-selection-type",&response)==1 && rejectedCli(response,E_INVALIDARG,"INVALID_REQUEST_OR_CONTENT") && durableFiles(root)==stable,
            "CLI rejects wrong selection ID type at unsigned parser without mutation");
        auto stale=command; stale["mode"]="smooth";
        expect(cli(root,stale,"large-stale",&response)==1 && rejectedCli(response,HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),"STATE_CHANGED") &&
            response["operation"].value("status",std::string{})=="stale" && durableFiles(root)==stable,
            "CLI valid large IDs reach actual stale-generation rejection in asset workspace");
        expect(cli(root,{{"action","unsupported.action"}},"unsupported",&response)==1 && rejectedCli(response,E_NOTIMPL,"UNSUPPORTED_OPERATION"),"unsupported CLI action fails explicitly");
        expect(cli(root,{{"action","settings.edit"},{"field","language"},{"value","en-US"}},"output-failure",nullptr,true)==3,"CLI output write failure has exit code 3");
        expect(read(root/L"environment.json")["settings"]["language"]=="en-US","CLI output failure can follow durable mutation");
        { RuntimeLock held(root); expect(cli(root,{{"action","app.snapshot"}},"profile-lock",&response)==1 && response.value("error",std::string{})=="session_running","same profile lock rejects concurrent CLI without mutation"); }
        const auto overflowBefore=durableFiles(root);
        expect(cli(root,{{"action","app.snapshot"},{"selection",Json::array({"18446744073709551616"})}},"uint64-overflow",&response)==1 &&
            rejectedCli(response,E_INVALIDARG,"INVALID_REQUEST_OR_CONTENT") && durableFiles(root)==overflowBefore,"CLI uint64 overflow string reaches unsigned parser and preserves durable state");
    });
    scenario("script-user-controls-validation",[](const fs::path& root){
        auto current=editableAsset(root,seed(root,5,70017));
        const auto workspace=asset_script::readWorkspace(current);
        const auto scriptId=workspace.at("scripts").at(0).at("id").get<std::string>();
        const auto objectId=current.objects.at(0).id;
        Json valid={{"id","unrelated-active-control"},{"field","active"},{"kind","boolean"},
            {"label","Independent activity"},{"target",{{"objectId",objectId}}}};
        const auto canonical=LibraryManager::canonicalUserControls(current,Json::array({valid}));
        LibraryService service(nullptr,0,root,root/L"scene.bin");initialize(service);
        Json results=Json::array();unsigned sequence=0;
        const auto invoke=[&](const Json& controls,const std::string& owner=std::string{}) {
            Json command={{"requestId","control-definition-"+std::to_string(++sequence)},
                {"action","asset.script.setUserControls"},{"sceneId",current.sceneId},
                {"expectedGeneration",current.generation},{"scriptId",owner.empty()?scriptId:owner},{"userControls",controls}};
            require(service.submit(command,current),"submit isolated control declaration");
            auto result=next(service);bool prepared=false;
            while (!result.terminal) {
                require(result.requestId==command.at("requestId").get<std::string>() && result.phase=="prepared","control declaration prepared owner");
                prepared=true;require(service.ack(result.requestId,S_OK),"ack isolated declaration candidate");result=next(service);
            }
            results.push_back({{"command",command},{"hadPrepared",prepared},{"terminal",result.terminal},
                {"durable",result.durable},{"hresult",static_cast<std::int32_t>(result.result.code)},
                {"committedRevision",result.committedRevision},{"hasScene",result.result.scene.has_value()},
                {"candidateMetadata",result.result.scene?Json::parse(result.result.scene->libraryMetadata):Json(nullptr)}});
            write(root/L"control-definition-results.json",results.dump(2));
            require(service.consume(result.requestId,result.internal),"consume isolated declaration terminal");
            require(waitIdle(service),"control declaration worker drains");
            return std::pair(std::move(result),prepared);
        };
        const auto accept=[&](const Json& controls) {
            const auto previous=current.generation;auto [result,prepared]=invoke(controls);
            const bool succeeded=SUCCEEDED(result.result.code) && result.durable && result.result.scene && prepared;
            expect(succeeded,"valid control definition reaches native prepared and durable commit");
            require(succeeded,"positive control declaration is a prerequisite for rejection cases");
            const auto loaded=loadProbeState(root/L"scene.bin");
            require(SUCCEEDED(loaded.code) && loaded.found,"read control declaration native state");current=loaded.state;
            expect(current.generation==previous+1,"accepted control definition advances one durable generation");
        };
        accept(canonical);
        expect(asset_script::descriptor(asset_script::readWorkspace(current),scriptId)->at("userControls")==canonical,
            "positive workspace contains the declared native control");
        const auto reject=[&](const Json& controls,const std::string& name,const std::string& owner=std::string{}) {
            const auto before=durableFiles(root);const auto beforeGeneration=current.generation;
            const auto beforeMetadata=current.libraryMetadata;
            auto [result,prepared]=invoke(controls,owner);
            const bool rejected=FAILED(result.result.code) && !result.durable && !result.result.scene && !prepared;
            expect(rejected,name+" is rejected before candidate publication");
            const auto loaded=loadProbeState(root/L"scene.bin");
            expect(SUCCEEDED(loaded.code) && loaded.found && loaded.state.generation==beforeGeneration &&
                loaded.state.libraryMetadata==beforeMetadata && durableFiles(root)==before,
                name+" preserves generation, workspace and durable files");
            return rejected;
        };
        auto invalid=valid;invalid["field"]="unsupported.native.field";
        if (!reject(Json::array({invalid}),"unsupported field")) return;
        invalid=valid;invalid["kind"]="number";reject(Json::array({invalid}),"field-kind mismatch");
        invalid=valid;invalid["label"]="";reject(Json::array({invalid}),"empty control label");
        invalid=valid;invalid["min"]=0;reject(Json::array({invalid}),"numeric constraint on boolean field");
        invalid=valid;invalid["field"]="slotPresentation.sourceEnabled";
        reject(Json::array({invalid}),"component field missing on target");
        invalid=valid;invalid["target"]={{"objectId",objectId+5000}};
        reject(Json::array({invalid}),"unowned object target");
        reject(Json::array({valid,valid}),"duplicate control identity");
        Json add={{"requestId","add-other-script"},{"action","asset.script.add"},{"scriptId","other-script"},
            {"path","scripts/other.ascrt"},{"sceneId",current.sceneId},{"expectedGeneration",current.generation}};
        require(service.submit(add,current),"submit empty secondary script");auto added=next(service);
        require(!added.terminal && added.phase=="prepared" && service.ack(added.requestId,S_OK),"ack secondary script");
        added=next(service);require(added.terminal && added.durable && SUCCEEDED(added.result.code),"secondary script reaches durable state");
        require(service.consume(added.requestId,added.internal),"consume secondary script");
        const auto withOther=loadProbeState(root/L"scene.bin");require(SUCCEEDED(withOther.code),"read secondary script state");current=withOther.state;
        reject(Json::array({valid}),"target owned by another script","other-script");
        auto normalized=valid;normalized["label"]="Normalized label";
        accept(Json::array({normalized}));
        const auto normalizedControls=asset_script::descriptor(asset_script::readWorkspace(current),scriptId)->at("userControls");
        expect(normalizedControls==LibraryManager::canonicalUserControls(current,Json::array({normalized})),
            "service persists the same canonical control projection as Studio");
        accept(Json::array());
        expect(asset_script::descriptor(asset_script::readWorkspace(current),scriptId)->at("userControls").empty(),
            "explicit empty array clears control definitions");
        const auto stable=durableFiles(root);auto [same,prepared]=invoke(Json::array());
        expect(SUCCEEDED(same.result.code) && !same.result.scene && !prepared && same.committedRevision==current.generation &&
            durableFiles(root)==stable,"unchanged empty controls retain generation and durable bytes");
    });
    scenario("cli-asset-script-membership",[](const fs::path& root){
        auto current=seed(root);
        current.libraryMetadata=Json{{"version",2},{"instances",Json::array({{{"id","script-instance"},{"assetId","script-asset"},
            {"revision",1},{"devRevision","r1.dev.1"},{"hash",std::string(64,'0')},{"elements",{{"1",1u}}},
            {"nextStableId",2u},{"tombstones",Json::array()}}})}}.dump();
        asset_script::writeWorkspace(current,{{"version",asset_script::workspaceVersion()},{"assetId","script-asset"},
            {"scripts",asset_script::defaultDescriptors(current)}});
        require(SUCCEEDED(saveProbeState(root/L"scene.bin",current)),"save script workspace seed");
        write(root/L"library/catalog.json",Json{{"version",4},{"assets",Json::array()},{"presets",Json::array()},
            {"studioWorkspace",{{"kind","asset"},{"id","script-asset"},{"name","Script fixture"},{"baseDevRevision","r1.dev.1"},{"baselineHash",""}}}}.dump());
        Json response;const auto command=[&](const char* action,std::uint64_t generation)->Json {
            return {{"action",action},{"sceneId",current.sceneId},{"expectedGeneration",generation},{"scriptId","inventory"}};
        };
        const auto original=bytes(root/L"scene.bin");
        auto add=command("asset.script.add",current.generation);add["path"]="scripts/인벤토리 😶.json";
        expect(cli(root,add,"script-add-json-rejected",&response)!=0 && bytes(root/L"scene.bin")==original,
            "CLI rejects new JSON declaration names without changing the durable scene");
        add["path"]="scripts/인벤토리 😶.ascrt";
        expect(cli(root,add,"script-add",&response)==0 && response["operation"].value("durable",false),"CLI generic script add reaches durable result");
        expect(response.at("snapshot").at("library").at("studioWorkspace").at("scripts").at(1).at("path")==add.at("path"),
            "durable CLI snapshot reports the actual ascrt authoring path");
        auto move=command("asset.script.move",current.generation+1);move["objectIds"]=Json::array({"1"});
        expect(cli(root,move,"script-move",&response)==0 && response["operation"].value("durable",false),"CLI membership move commits one scene transaction");
        const auto moved=loadProbeState(root/L"scene.bin");
        expect(SUCCEEDED(moved.code) && asset_script::objectOwner(asset_script::readWorkspace(moved.state),1)=="inventory" &&
            moved.state.objects[0].name==current.objects[0].name,"CLI membership move preserves actual object values");
        const auto stable=bytes(root/L"scene.bin");
        auto duplicateMove=command("asset.script.move",moved.state.generation);duplicateMove["objectIds"]=Json::array({1u,"1"});
        expect(cli(root,duplicateMove,"script-duplicate-wire-id",&response)!=0 && bytes(root/L"scene.bin")==stable,
            "CLI rejects duplicate object identities after wire ID normalization without saving");
        expect(cli(root,command("asset.script.remove",current.generation+2),"script-remove-owned",&response)!=0 &&
            bytes(root/L"scene.bin")==stable,"CLI nonempty script deletion preserves durable scene");
        auto stale=command("asset.script.rename",current.generation);stale["path"]="scripts/stale.ascrt";
        expect(cli(root,stale,"script-stale",&response)!=0 && bytes(root/L"scene.bin")==stable,"CLI stale script rename cannot change membership");
        expect(cli(root,{{"action","app.commands"}},"script-actions",&response)==0 &&
            std::find(response["actions"].begin(),response["actions"].end(),"asset.script.move")!=response["actions"].end() &&
            std::find(response["actions"].begin(),response["actions"].end(),"scene.setupInventory")==response["actions"].end(),
            "CLI exposes generic script editing and removes inventory-specific assembly");
        const auto pendingPath=root/L"asset-script-migration.pending.json";
        const auto pendingBytes=Json{{"version",1},{"status","staging"},{"fixture",true}}.dump();
        write(pendingPath,pendingBytes);
        struct PendingMarkerCleanup {
            fs::path path;
            ~PendingMarkerCleanup() {std::error_code ignored;fs::remove(profile_detail::ioPath(path),ignored);}
        } cleanup{pendingPath};
        bool lockRejected=false;
        try {RuntimeLock blocked(root);}
        catch (HRESULT code) {lockRejected=code==HRESULT_FROM_WIN32(ERROR_RECOVERY_FAILURE);}
        expect(lockRejected,"in-process admission rejects a pending marker after acquiring its profile lock");
        expect(cli(root,{{"action","app.snapshot"}},"script-pending-journal",&response)==1 &&
            response.value("terminal",false) && !response.value("ok",true) &&
            response.value("hresult",std::int32_t{})==static_cast<std::int32_t>(HRESULT_FROM_WIN32(ERROR_RECOVERY_FAILURE)),
            "CLI refuses normal profile access while asset-script migration journal is incomplete");
        expect(bytes(root/L"scene.bin")==stable && bytes(pendingPath)==pendingBytes,
            "migration guard preserves byte-exact durable scene and pending marker");
        require(fs::remove(profile_detail::ioPath(pendingPath)),"remove fixture-only pending marker");
        bool lockRecovered=false;
        try {RuntimeLock resumed(root);lockRecovered=true;} catch (...) {}
        expect(lockRecovered,"pending-marker constructor failure releases its profile handle for same-process retry");
        expect(cli(root,{{"action","app.snapshot"}},"script-after-pending-cleanup",&response)==0 &&
            bytes(root/L"scene.bin")==stable,"fixture profile resumes after its pending marker is removed without changing scene");
    });
    scenario("cli-image-filter",[](const fs::path& root){
        auto current=seed(root);current.objects[0].basic.image=staticImage(root/L"filter.bmp");
        require(SUCCEEDED(saveProbeState(root/L"scene.bin",current)),"seed image filter object");
        current=editableAsset(root,current); const auto id=current.objects.at(0).id;
        Json response;
        const bool snapshot=cli(root,{{"action","app.snapshot"}},"filter-before",&response)==0 &&
            response["snapshot"]["scene"]["objects"][0]["imageFilterMode"]=="smooth";
        expect(snapshot,"CLI snapshot reports default image filter mode"); require(snapshot,"filter setup snapshot succeeds");
        const Json command={{"action","scene.setImageFilterMode"},{"objectId",id},{"mode","nearest"},
            {"sceneId",current.sceneId},{"expectedGeneration",current.generation}};
        const bool edited=cli(root,command,"filter-nearest",&response)==0 && response["operation"].value("durable",false) &&
            response["operation"]["diagnostics"][0].value("code",std::string{})=="image_filter_mode_set" &&
            response["operation"]["diagnostics"][0].value("changed",false) &&
            stateUnsigned(response["operation"]["diagnostics"][0].at("objectId"))==id;
        expect(edited,"CLI image filter edit reaches actual durable mutation"); require(edited,"filter positive must succeed before negatives");
        auto saved=loadProbeState(root/L"scene.bin");
        expect(SUCCEEDED(saved.code) && saved.state.generation==current.generation+1 && saved.state.objects[0].id==id &&
            saved.state.objects[0].basic.image->filterMode==ImageFilterMode::Nearest,
            "CLI image filter edit persists mode without replacing object");
        const auto stable=bytes(root/L"scene.bin"); const auto stableFiles=durableFiles(root);
        expect(cli(root,{{"action","scene.setImageFilterMode"},{"objectId",id},{"mode","nearest"},
            {"sceneId",current.sceneId},{"expectedGeneration",current.generation+1}},"filter-same",&response)==0 &&
            !response["operation"]["diagnostics"][0].value("changed",true) && bytes(root/L"scene.bin")==stable,"CLI same image filter mode is a no-op");
        expect(cli(root,{{"action","scene.setImageFilterMode"},{"objectId",id},{"mode","invalid"},
            {"sceneId",current.sceneId},{"expectedGeneration",current.generation+1}},"filter-invalid",&response)==1 &&
            rejectedCli(response,E_INVALIDARG,"INVALID_REQUEST_OR_CONTENT") && durableFiles(root)==stableFiles,
            "CLI invalid filter mode reaches enum validation and preserves durable files");
        expect(cli(root,{{"action","scene.setImageFilterMode"},{"objectId",id},{"mode","smooth"},
            {"sceneId",current.sceneId},{"expectedGeneration",current.generation}},"filter-stale",&response)==1 &&
            rejectedCli(response,HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),"STATE_CHANGED") && durableFiles(root)==stableFiles,
            "CLI valid filter target reaches stale generation without mutation");
    });
    scenario("cli-image-nine-slice",[](const fs::path& root){
        auto current=seed(root);current.objects[0].basic.image=staticImage(root/L"static.bmp");
        require(SUCCEEDED(saveProbeState(root/L"scene.bin",current)),"seed static nine-slice image");
        current=editableAsset(root,current); const auto id=current.objects.at(0).id; const auto missingId=current.nextObjectId;
        require(std::none_of(current.objects.begin(),current.objects.end(),[&](const auto& object){return object.id==missingId;}),"missing nine-slice target is not a remapped object");
        const auto command=[&](std::uint64_t generation,ObjectId id,bool enabled,
            unsigned left,unsigned top,unsigned right,unsigned bottom)->Json {
            return {{"action","scene.setImageNineSlice"},{"sceneId",current.sceneId},
                {"expectedGeneration",generation},{"objectId",id},{"enabled",enabled},
                {"left",left},{"top",top},{"right",right},{"bottom",bottom}};
        };
        Json response;
        expect(cli(root,{{"action","app.snapshot"}},"slice-before",&response)==0 &&
            response["snapshot"]["scene"]["objects"][0]["nineSlice"]==
                Json{{"enabled",false},{"left",0},{"top",0},{"right",0},{"bottom",0},{"borderDensity",1.0}},
            "CLI snapshot reports default nine-slice settings");
        const bool enabled=cli(root,command(current.generation,id,true,1,1,1,1),"slice-enable",&response)==0 &&
            response["operation"].value("durable",false) &&
            response["operation"]["diagnostics"][0].value("code",std::string{})=="image_nine_slice_set" &&
            response["operation"]["diagnostics"][0].value("changed",false) &&
            stateUnsigned(response["operation"]["diagnostics"][0].at("objectId"))==id;
        expect(enabled,"CLI enables static nine-slice with durable changed diagnostic");
        require(enabled,"nine-slice positive must succeed before negatives");
        auto saved=loadProbeState(root/L"scene.bin");
        expect(SUCCEEDED(saved.code) && saved.state.generation==current.generation+1 &&
            saved.state.objects[0].basic.image->nineSlice==ImageNineSlice{true,1,1,1,1},
            "CLI persists nine-slice margins on static image");
        const auto stable=bytes(root/L"scene.bin"); const auto stableFiles=durableFiles(root);
        expect(cli(root,command(current.generation+1,id,true,1,1,1,1),"slice-same",&response)==0 &&
            !response["operation"]["diagnostics"][0].value("changed",true) &&
            bytes(root/L"scene.bin")==stable,
            "CLI identical nine-slice edit preserves exact scene bytes and revision");
        expect(cli(root,command(current.generation+1,id,true,3,1,1,1),"slice-invalid",&response)==1 &&
            rejectedCli(response,E_INVALIDARG,"INVALID_REQUEST_OR_CONTENT") && durableFiles(root)==stableFiles,
            "CLI rejects actual source-width boundary sum and preserves durable files");
        expect(cli(root,command(current.generation,id,true,1,1,1,1),"slice-stale",&response)==1 &&
            rejectedCli(response,HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),"STATE_CHANGED") && durableFiles(root)==stableFiles,
            "CLI rejects exact stale nine-slice generation and preserves durable files");
        expect(cli(root,command(current.generation+1,missingId,true,1,1,1,1),"slice-missing",&response)==1 &&
            rejectedCli(response,HRESULT_FROM_WIN32(ERROR_NOT_FOUND),"OPERATION_FAILED") && durableFiles(root)==stableFiles,
            "CLI rejects actually missing remapped target and preserves durable files");
        expect(cli(root,command(current.generation+1,id,false,1,1,1,1),"slice-disable",&response)==0 &&
            response["operation"].value("durable",false),
            "CLI disables nine-slice without clearing its margins");
        saved=loadProbeState(root/L"scene.bin");
        expect(SUCCEEDED(saved.code) && saved.state.generation==current.generation+2 &&
            saved.state.objects[0].basic.image->nineSlice==ImageNineSlice{false,1,1,1,1},
            "CLI durable scene retains disabled nine-slice margins");

        auto dense=command(current.generation+2,id,false,1,1,1,1);
        dense["borderDensity"]=0.5;
        expect(cli(root,dense,"slice-density-disabled",&response)==0 &&
            response["operation"].value("durable",false) &&
            response["operation"]["diagnostics"][0].value("borderDensity",0.0)==0.5,
            "CLI accepts a subunit density while nine-slice is disabled");
        saved=loadProbeState(root/L"scene.bin");
        expect(SUCCEEDED(saved.code) && saved.state.generation==current.generation+3 &&
            saved.state.objects[0].basic.image->nineSlice==ImageNineSlice{false,1,1,1,1,0.5},
            "current scene retains a disabled nine-slice density after reload");
        expect(cli(root,command(current.generation+3,id,true,1,1,1,1),"slice-density-reenable",&response)==0 &&
            response["operation"].value("durable",false),
            "CLI re-enables nine-slice with the omitted density");
        saved=loadProbeState(root/L"scene.bin");
        expect(SUCCEEDED(saved.code) && saved.state.generation==current.generation+4 &&
            saved.state.objects[0].basic.image->nineSlice==ImageNineSlice{true,1,1,1,1,0.5},
            "CLI omitted density preserves the prior value after reload");
        const auto denseStable=bytes(root/L"scene.bin"); const auto denseFiles=durableFiles(root);
        expect(cli(root,command(current.generation+4,id,true,1,1,1,1),"slice-density-same",&response)==0 &&
            !response["operation"]["diagnostics"][0].value("changed",true) &&
            bytes(root/L"scene.bin")==denseStable,
            "CLI omitted density no-op preserves exact scene bytes and revision");
        for (const auto [label,density]:{std::pair{"zero",0.0},std::pair{"below-minimum",0.009},
            std::pair{"above-maximum",100.001}}) {
            auto invalid=command(current.generation+4,id,true,1,1,1,1);
            invalid["borderDensity"]=density;
            expect(cli(root,invalid,std::string("slice-density-")+label,&response)==1 &&
                rejectedCli(response,E_INVALIDARG,"INVALID_REQUEST_OR_CONTENT") && durableFiles(root)==denseFiles,
                std::string("CLI rejects actual ")+label+" nine-slice density and preserves durable files");
        }
        expect(cli(root,{{"action","app.snapshot"}},"slice-density-snapshot",&response)==0 &&
            response["snapshot"]["scene"]["objects"][0]["nineSlice"]["borderDensity"]==0.5,
            "CLI snapshot reports the persisted subunit density");

        const auto gifRoot=root/L"gif";
        const auto gifPath=gifRoot/L"single-frame.gif";
        const unsigned char gif[]={0x47,0x49,0x46,0x38,0x39,0x61,0x01,0x00,0x01,0x00,
            0x80,0x00,0x00,0xff,0xff,0xff,0x00,0x00,0x00,0x21,0xf9,0x04,0x01,
            0x00,0x00,0x00,0x00,0x2c,0x00,0x00,0x00,0x00,0x01,0x00,0x01,
            0x00,0x00,0x02,0x02,0x44,0x01,0x00,0x3b};
        write(gifPath,std::string(reinterpret_cast<const char*>(gif),sizeof(gif)));
        auto gifScene=seed(gifRoot);gifScene.objects[0].basic.image=importedImage(gifRoot,gifPath,1,1,true);
        require(SUCCEEDED(saveProbeState(gifRoot/L"scene.bin",gifScene)),"seed single-frame GIF");
        gifScene=editableAsset(gifRoot,gifScene); const auto gifId=gifScene.objects.at(0).id;
        const bool gifEditable=cli(gifRoot,{{"action","scene.setImageFilterMode"},{"sceneId",gifScene.sceneId},
            {"expectedGeneration",gifScene.generation},{"objectId",gifId},{"mode","nearest"}},"slice-gif-editable",&response)==0 &&
            response["operation"].value("durable",false) &&
            response["operation"]["diagnostics"][0].value("code",std::string{})=="image_filter_mode_set";
        expect(gifEditable,"GIF fixture supports actual asset mutation before nine-slice rejection"); require(gifEditable,"GIF edit precondition");
        const auto gifSaved=loadProbeState(gifRoot/L"scene.bin"); require(SUCCEEDED(gifSaved.code) && gifSaved.found,"load edited GIF fixture"); gifScene=gifSaved.state;
        const auto gifBefore=durableFiles(gifRoot);
        expect(cli(gifRoot,{{"action","scene.setImageNineSlice"},{"sceneId",gifScene.sceneId},
            {"expectedGeneration",gifScene.generation},{"objectId",gifId},{"enabled",true},
            {"left",0},{"top",0},{"right",0},{"bottom",0}},"slice-gif",&response)==1 &&
            rejectedCli(response,E_INVALIDARG,"INVALID_REQUEST_OR_CONTENT") && durableFiles(gifRoot)==gifBefore,
            "CLI rejects single-frame GIF nine-slice at image validation and preserves durable files");
    });
    scenario("nine-slice-density-scene-version",[](const fs::path& root){
        auto state=seed(root);
        state.objects[0].basic.image=SavedImage{};
        constexpr std::uint32_t margins[]={0,0x1020304,0x2030405,0x3040506,0x4050607};
        state.objects[0].basic.image->nineSlice={false,margins[1],margins[2],margins[3],margins[4],0.5};
        require(SUCCEEDED(saveProbeState(root/L"scene.bin",state)),"save v53 density fixture");
        const auto modern=loadProbeState(root/L"scene.bin");
        expect(SUCCEEDED(modern.code) && modern.state.objects[0].basic.image->nineSlice==
            state.objects[0].basic.image->nineSlice,"v53 scene round-trips disabled density and margins");

        const auto modernBytes=bytes(root/L"scene.bin");
        require(modernBytes.size()>=2*sizeof(std::uint32_t),"scene format header");
        std::uint32_t currentVersion{};
        std::memcpy(&currentVersion,modernBytes.data()+sizeof(std::uint32_t),sizeof(currentVersion));
        expect(currentVersion==sceneFormatVersion,"saved scene uses the current format version");
        auto legacyBytes=modernBytes;
        const std::uint32_t legacyVersion=46;
        std::memcpy(legacyBytes.data()+sizeof(std::uint32_t),&legacyVersion,sizeof(legacyVersion));
        write(root/L"legacy-v46.bin",legacyBytes);
        const auto legacy=loadProbeState(root/L"legacy-v46.bin");
        expect(legacy.code==HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED) &&
            bytes(root/L"scene.bin")==modernBytes,
            "v53 native loader rejects legacy versions without changing the source scene");

        for (const auto density:{0.0,0.009,100.001,std::numeric_limits<double>::infinity(),
            std::numeric_limits<double>::quiet_NaN()}) {
            state.objects[0].basic.image->nineSlice.borderDensity=density;
            std::vector<unsigned char> encoded;
            expect(encodeProbeState(state,encoded)==E_INVALIDARG,
                "native scene rejects out-of-range or nonfinite density");
        }
    });
    scenario("cli-initialize-identity",[](const fs::path& root){
        const auto current=seedOrderingScene(root); Json response;
        const auto code=cli(root,reorder("initialize",current),"initialize-alias",&response);
        const auto disk=loadProbeState(root/L"scene.bin");
        expect(code==0 && SUCCEEDED(disk.code) && !firstObjectInFront(disk.state) && disk.state.generation==current.generation+1,"caller request ID initialize commits the requested order");
    });
    scenario("service-initial-id-reuse",[](const fs::path& root){
        const auto current=seedOrderingScene(root);LibraryService service(nullptr,0,root,root/L"scene.bin");const auto initial=next(service);
        require(initial.internal && initial.terminal,"separate internal initialization result");
        expect(service.submit(reorder(initial.requestId,current),current),"public request may reuse displayed initialization ID without internal namespace collision");
        const auto prepared=next(service);expect(prepared.phase=="prepared" && !prepared.internal,"reused displayed initialization ID prepares external edit");
        expect(service.consume(initial.requestId,true),"internal initialization consumption does not consume same-ID external candidate");
        service.ack(prepared.requestId,S_OK);const auto terminal=next(service);expect(terminal.durable && terminal.result.scene && !firstObjectInFront(*terminal.result.scene),"reused displayed initialization ID executes durable external command");service.consume(terminal.requestId);
    });
    scenario("cli-unicode-identity",[](const fs::path& root){
        seed(root); Json response; std::string request;
        for(unsigned index=0;index<86;++index)request+="한";
        expect(cli(root,{{"requestId",request},{"action","app.snapshot"}},"unicode-id",&response)==0 && response.value("requestId",std::string{})==request,"Unicode request ID length is measured in code points and echoed exactly");
    });
    scenario("cli-deep-unicode-path",[](const fs::path& root){
        const auto deep=root/L"실제 한글 😶 경로"/std::wstring(90,L'깊')/std::wstring(90,L'경');seed(deep);Json response;
        expect(cli(deep,{{"action","app.snapshot"}},"deep-snapshot",&response)==0,"CLI runtime lock/input/output support original Unicode profile beyond MAX_PATH");
        expect(cli(deep,{{"action","settings.edit"},{"field","language"},{"value","ko-KR"}},"deep-environment",&response)==0 && read(deep/L"environment.json")["settings"]["language"]=="ko-KR","deep Unicode profile mutation and durable result use actual original path");
    });
    scenario("cli-startup-journal",[](const fs::path& root){
        // Preserve a real prepared journal through its ordinary fixture
        // rollback, then reproduce the file moves of an interrupted commit.
        const auto interrupt=[](const fs::path& profile,const ProbeState& before,bool installCandidate) {
            auto after=before;
            ++after.generation;
            after.objects.front().name=L"미확정 장면 😶";
            const auto journals=profile/L".transactions";
            const auto savedStage=profile/L"fixture-prepared";
            fs::path transactionDirectory;
            {
                ProfileTransaction transaction(profile,"cli-interruption-fixture");
                require(SUCCEEDED(saveProbeState(profile/L"scene.bin",after)),"stage the independently changed scene");
                transaction.generations(before.sceneId,before.generation,after.generation);
                transaction.prepare();
                for (const auto& entry:fs::directory_iterator(profile_detail::ioPath(journals))) {
                    const auto candidate=journals/entry.path().filename();
                    const auto path=candidate/L"journal.json";
                    if (fs::is_regular_file(profile_detail::ioPath(path)) &&
                        read(path).value("operation",std::string{})=="cli-interruption-fixture")
                        transactionDirectory=candidate;
                }
                require(!transactionDirectory.empty(),"find the fixture's prepared journal");
                fs::copy(profile_detail::ioPath(transactionDirectory),profile_detail::ioPath(savedStage),
                    fs::copy_options::recursive);
            }
            profile_detail::move(savedStage,transactionDirectory,false);
            const auto journalPath=transactionDirectory/L"journal.json";
            auto journal=read(journalPath);
            require(journal.at("phase")=="prepared" && journal.at("entries").size()==1,"one prepared scene replacement");
            const auto& entry=journal.at("entries").front();
            const auto target=profile_detail::checkedRelative(profile,entry.at("target"));
            const auto backup=profile_detail::checkedRelative(profile,entry.at("backup"));
            const auto staged=profile_detail::checkedRelative(profile,entry.at("staged"));
            require(profile_detail::hash(target)==entry.at("beforeHash").get_ref<const std::string&>() &&
                profile_detail::hash(staged)==entry.at("afterHash").get_ref<const std::string&>(),
                "prepared before and after hashes match the actual scene files");
            journal["phase"]="committing";
            profile_detail::journal(journalPath,journal);
            profile_detail::move(target,backup,false);
            if (installCandidate) profile_detail::move(staged,target,false);
            return backup;
        };

        const auto readable=root/L"첫 재열기 😶";
        const auto before=seedOrderingScene(readable);
        const auto originalBytes=bytes(readable/L"scene.bin");
        interrupt(readable,before,false);
        require(!fs::exists(profile_detail::ioPath(readable/L"scene.bin")),"the last good scene is now in the journal backup");
        Json first,second;
        const auto matchesBefore=[&](const Json& response) {
            const auto& scene=response.at("snapshot").at("scene");
            return scene.at("sceneId")==before.sceneId && scene.at("generation")==before.generation &&
                scene.at("writable")==true && scene.at("objects").size()==before.objects.size();
        };
        expect(cli(readable,{{"action","app.snapshot"}},"first-start",&first)==0 && matchesBefore(first) &&
            bytes(readable/L"scene.bin")==originalBytes,"the first CLI snapshot reports the recovered scene and exact prior bytes");
        expect(cli(readable,{{"action","app.snapshot"}},"second-start",&second)==0 && matchesBefore(second) &&
            first.at("snapshot").at("scene")==second.at("snapshot").at("scene"),
            "first and second CLI snapshots agree after startup recovery");

        const auto edited=root/L"복구 후 편집";
        auto retained=seedOrderingScene(edited);
        retained.links.push_back({retained.objects.front().id,retained.objects.back().id});
        require(SUCCEEDED(saveProbeState(edited/L"scene.bin",retained)),"save the pre-interruption scene link");
        const auto asset=[&] {
            AssetLibrary catalog(edited);
            auto authored=retained;
            authored.links.clear();
            authored.objects.front().basic.rectangle.emplace();
            const auto package=catalog.execute({{"action","asset.saveSelection"},{"name","CLI recovery fixture"}},
                authored,{authored.objects.front().id});
            require(SUCCEEDED(package.code) && package.scene.has_value(),"register the inactive fixture asset");
            return Json::parse(package.scene->libraryMetadata).at("instances").front().at("assetId").get<std::string>();
        }();
        interrupt(edited,retained,true);
        Json response;
        expect(cli(edited,{{"action","asset.add"},{"id",asset}},"add-after-recovery",&response)==0 &&
            response.at("operation").value("durable",false),"the normal asset-add command completes after recovering the prior scene");
        const auto durable=loadProbeState(edited/L"scene.bin");
        expect(SUCCEEDED(durable.code) && durable.found && durable.state.sceneId==retained.sceneId &&
            durable.state.generation==retained.generation+1 && durable.state.links==retained.links &&
            durable.state.objects.size()==retained.objects.size()+1 &&
            std::ranges::any_of(durable.state.objects,[&](const SavedObject& object) {
                return object.id==retained.objects.front().id && object.name==retained.objects.front().name;
            }),"the durable mutation keeps the recovered identity, objects and link without reviving the uncommitted edit");

        const auto blocked=root/L"복구 오류";
        const auto blockedBefore=seedOrderingScene(blocked);
        const auto backup=interrupt(blocked,blockedBefore,false);
        write(backup,"fixture corruption");
        expect(cli(blocked,{{"action","app.snapshot"}},"blocked-start",&response)==0 &&
            response.at("snapshot").at("library").at("recovery").at("required")==true &&
            response.at("snapshot").at("scene").at("sceneId")=="" &&
            response.at("snapshot").at("scene").at("writable")==false &&
            FAILED(response.at("snapshot").at("scene").at("hresult").get<std::int32_t>()),
            "an unresolved journal reports a read-only diagnostic without inventing an empty writable scene");
        expect(cli(blocked,reorder("blocked-edit",blockedBefore),"blocked-edit",&response)==1 &&
            bytes(backup)=="fixture corruption" && !fs::exists(profile_detail::ioPath(blocked/L"scene.bin")),
            "a scene mutation cannot publish while journal recovery remains unresolved");
    });
    scenario("cli-scene-recovery",[](const fs::path& root){
        const auto current=seed(root); const auto snapshot=root/L"candidate.bin"; fs::copy_file(root/L"scene.bin",snapshot); write(root/L"scene.bin","broken-scene-original"); Json response;
        expect(cli(root,{{"action","app.snapshot"}},"damaged-snapshot",&response)==0 && !response["snapshot"]["scene"].value("writable",true),"CLI damaged scene remains diagnosable and read-only");
        expect(cli(root,{{"action","app.recover"},{"source","snapshot"},{"path",profile_detail::utf8(snapshot.wstring())}},"recover-snapshot",&response)==0,"CLI explicit snapshot recovery succeeds from damaged scene");
        const auto disk=loadProbeState(root/L"scene.bin"); expect(SUCCEEDED(disk.code) && disk.found && disk.state.objects.size()==current.objects.size(),"snapshot recovery publishes readable complete scene");
        bool preserved=false; const auto archive=root/L"library"/L"recovery-scenes";
        if (fs::exists(archive)) for (const auto& file:fs::directory_iterator(archive)) if (file.is_regular_file() && bytes(file.path())=="broken-scene-original") preserved=true;
        expect(preserved,"scene recovery preserves exact damaged original");
    });
    if (runStress || selectedScenario=="stress500") scenario("stress500",stress500);
    if (!selectedScenario.empty() && !matchedScenarios) expect(false,"requested scenario was not found: "+selectedScenario);
    Json summary={{"checks",checks},{"failures",failures},{"results",findings}}; write(evidence/L"summary.json",summary.dump(2));
    std::cout<<"Checks "<<checks<<", failures "<<failures<<'\n'; if (SUCCEEDED(com)) CoUninitialize(); return failures?1:0;
}
