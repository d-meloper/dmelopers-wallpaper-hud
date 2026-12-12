#pragma once
#include "native/domains/persistence/persistence_system.hpp"
#include <psapi.h>
namespace {
Json serviceProcessSample(unsigned round) {
    DWORD handles{}; GetProcessHandleCount(GetCurrentProcess(),&handles);
    PROCESS_MEMORY_COUNTERS_EX memory{}; memory.cb=sizeof(memory);
    K32GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory),sizeof(memory));
    FILETIME created{},exited{},kernel{},user{}; GetProcessTimes(GetCurrentProcess(),&created,&exited,&kernel,&user);
    const auto ticks=[](FILETIME value){return (std::uint64_t(value.dwHighDateTime)<<32)|value.dwLowDateTime;};
    return {{"round",round},{"handles",handles},{"workingSetBytes",memory.WorkingSetSize},{"privateBytes",memory.PrivateUsage},
        {"kernelMilliseconds",ticks(kernel)/10000},{"userMilliseconds",ticks(user)/10000}};
}
void stress500(const fs::path& root) {
    auto current=seedOrderingScene(root); LibraryService service(nullptr,0,root,root/L"scene.bin"); initialize(service);
    Json samples=Json::array({serviceProcessSample(0)}); unsigned expectedFailures{},successful{},replayCount{},issued{};
    const auto started=std::chrono::steady_clock::now();
    std::string previous; Json previousCommand; std::string previousBytes;
    for (unsigned round=0;round<500;++round) {
        const auto name="stress-"+std::to_string(round); const auto before=bytes(root/L"scene.bin"); const auto mode=round%10;
        if (mode==4 && !previous.empty()) {
            ++issued; ++replayCount; service.submit(previousCommand,current); const auto result=next(service);
            expect(result.terminal && result.durable && SUCCEEDED(result.result.code) && !result.result.scene,"stress duplicate consumed terminal "+name);
            service.consume(result.requestId); expect(bytes(root/L"scene.bin")==before,"stress replay no scene mutation "+name);
        } else if (mode==6) {
            const auto blocker=name+"-blocker",queued=name+"-queued";
            service.submit(reorder(blocker,current),current); ++issued; auto prepare=next(service); require(prepare.phase=="prepared","stress queued cancellation blocker prepare");
            service.submit({{"requestId",queued},{"action","settings.edit"},{"field","language"},{"value","en-US"}},current); ++issued;
            expect(service.cancel(queued),"stress queued cancellation accepted "+name); service.ack(blocker,E_ABORT);
            bool queuedCanceled=false,blockerFailed=false;
            for(int n=0;n<2;++n) { const auto result=next(service); if(result.requestId==queued) queuedCanceled=result.result.status=="canceled"; if(result.requestId==blocker) blockerFailed=FAILED(result.result.code); service.consume(result.requestId); }
            expectedFailures+=2; expect(queuedCanceled && blockerFailed && bytes(root/L"scene.bin")==before,"stress canceled queued never executes "+name);
        } else {
            Json command; bool sceneChange=false,expectFailure=false,rejectConsumer=false;
            if(mode==0 || mode==7 || mode==9) {command=reorder(name,current);sceneChange=true;rejectConsumer=mode==9;expectFailure=rejectConsumer;}
            else if(mode==1) command={{"requestId",name},{"action","settings.edit"},{"field","language"},{"value",round%2?"ko-KR":"en-US"}};
            else if(mode==2) {command=reorder(name,current);command["expectedGeneration"]=std::to_string(current.generation+1);expectFailure=true;}
            else if(mode==3) {command={{"requestId",name},{"action",Json::array({"invalid-action"})}};expectFailure=true;}
            else if(mode==5) command={{"requestId",std::string("비ASCII-😶-")+name},{"action","settings.edit"},{"field","appearance"},{"value",round%2?"light":"dark"}};
            else command={{"requestId",name},{"action","app.operation"},{"targetRequestId","missing-target"}};
            ++issued; service.submit(command,current); auto result=next(service);
            if(sceneChange) {
                require(result.phase=="prepared" && !result.terminal,"stress prepare");
                expect(bytes(root/L"scene.bin")==before,"stress delayed consumer sees before file "+name);
                if(mode==7) std::this_thread::sleep_for(std::chrono::milliseconds(2));
                expect(service.ack(result.requestId,rejectConsumer?E_ABORT:S_OK),"stress prepared ack "+name); result=next(service);
            }
            expect(result.terminal && (expectFailure?FAILED(result.result.code):SUCCEEDED(result.result.code)),"stress expected terminal outcome "+name);
            if(expectFailure) {++expectedFailures;expect(!result.durable && bytes(root/L"scene.bin")==before,"stress rejected operation preserves file "+name);}
            else {++successful;expect(result.durable,"stress successful operation durable "+name);if(result.result.scene)current=*result.result.scene;previous=result.requestId;previousCommand=command;previousBytes=bytes(root/L"scene.bin");}
            service.consume(result.requestId);
        }
        if((round+1)%100==0) {
            {
                ProbeStateStore normal(root/L"scene.bin");
                const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
                while(!normal.takeLoad()) {require(std::chrono::steady_clock::now()<deadline,"normal store initial result");std::this_thread::sleep_for(std::chrono::milliseconds(2));}
                const auto request="normal-store-race-"+std::to_string(round); service.submit(reorder(request,current),current); ++issued;
                auto prepared=next(service); require(prepared.phase=="prepared","normal-store-race prepared");
                auto staleNormal=current;staleNormal.objects[0].transform.x+=123;normal.request(staleNormal);service.ack(request,S_OK);const auto terminal=next(service);
                require(terminal.durable && terminal.result.scene,"normal-store-race durable terminal");current=*terminal.result.scene;service.consume(terminal.requestId);
                std::optional<ProbeStateSave> save;
                while(!(save=normal.takeSave())){require(std::chrono::steady_clock::now()<deadline,"normal store save result");std::this_thread::sleep_for(std::chrono::milliseconds(2));}
                expect(save->code==HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),"stale normal store rejects after concurrent library commit "+request);
                const auto disk=loadProbeState(root/L"scene.bin");expect(SUCCEEDED(disk.code) && disk.state.generation==current.generation && disk.state.objects[0].transform.x==current.objects[0].transform.x,"concurrent normal store cannot overwrite new generation "+request);normal.stop();
            }
            const auto blocker="burst-"+std::to_string(round);service.submit(reorder(blocker,current),current);++issued;auto prepared=next(service);require(prepared.phase=="prepared","burst prepare");
            unsigned overflow{};
            std::set<std::string> admitted{blocker};
            for (unsigned n=0;n<80;++n) {
                const auto request=blocker+"-"+std::to_string(n);
                ++issued;
                try {
                    require(service.submit({{"requestId",request},{"action","settings.edit"},
                        {"field","language"},{"value","en-US"}},current),"burst admitted request queues");
                    admitted.insert(request);
                } catch (HRESULT code) {
                    if (code!=HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA)) throw;
                    ++overflow;
                    require(service.operation(request).value("error",std::string{})=="request_not_found",
                        "burst overflow has no response owner");
                }
            }
            expect(admitted.size()==64 && overflow==17,"stress burst admits 63 more owners and rejects 17 synchronously "+blocker);
            for (const auto& id:admitted) if (id!=blocker) require(service.cancel(id),"burst cancel admitted request");
            require(service.ack(blocker,E_ABORT),"burst reject prepared request");
            const auto admittedCount=admitted.size();
            for (std::size_t n=0;n<admittedCount;++n) {
                const auto result=next(service);
                require(result.terminal && admitted.erase(result.requestId)==1 && service.consume(result.requestId),
                    "burst admitted owner has exactly one terminal response");
            }
            expect(admitted.empty() && !service.take(),"stress burst drains all admitted owners "+blocker);
        }
        if((round+1)%25==0) {expect(waitIdle(service),"stress operation/results/leases drained round "+std::to_string(round+1));auto sample=serviceProcessSample(round+1);sample["issuedRequests"]=issued;samples.push_back(std::move(sample));}
        if(std::chrono::steady_clock::now()-started>std::chrono::minutes(3))throw std::runtime_error("stress bounded runtime exceeded3min");
    }
    const auto milliseconds=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-started).count();
    const auto handleGrowth=samples.back()["handles"].get<std::int64_t>()-samples.front()["handles"].get<std::int64_t>();
    const auto privateGrowth=samples.back()["privateBytes"].get<std::int64_t>()-samples.front()["privateBytes"].get<std::int64_t>();
    const auto workingGrowth=samples.back()["workingSetBytes"].get<std::int64_t>()-samples.front()["workingSetBytes"].get<std::int64_t>();
    expect(handleGrowth<=8,"stress500 bounded retained OS handles after all results consumed");
    write(root/L"stress-summary.json",Json{{"rounds",500},{"deterministicModeCycle",10},{"issuedRequests",issued},{"expectedFailures",expectedFailures},
        {"successfulFresh",successful},{"terminalReplays",replayCount},{"elapsedMilliseconds",milliseconds},{"handleGrowth",handleGrowth},
        {"privateBytesGrowth",privateGrowth},{"workingSetBytesGrowth",workingGrowth},
        {"historyLifetime","service session; completed operation summaries intentionally remain queryable"},{"samples",samples}}.dump(2));
}
}
