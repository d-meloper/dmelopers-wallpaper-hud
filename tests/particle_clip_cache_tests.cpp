#include "native/particle_clip_cache.hpp"
#include "native/image.hpp"
#include "native/profile_transaction.hpp"
#include <winioctl.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stop_token>
#include <thread>
#include <vector>
namespace {
constexpr std::int64_t diskBudget=1024ll*1024*1024;
constexpr std::int64_t clipFileLimit=64ll*1024*1024;
int failures{},checks{};
void check(bool value,const char* name) {
    ++checks;
    std::cout<<(value?"PASS ":"FAIL ")<<name<<"\n";
    if(!value) ++failures;
}
void put(const std::filesystem::path& path,std::uint64_t bytes) {
    std::ofstream out(hud::profile_detail::ioPath(path),std::ios::binary);
    if (bytes) { out.seekp(static_cast<std::streamoff>(bytes-1));out.put('x'); }
    if (!out) throw E_FAIL;
}
void putSparse(const std::filesystem::path& path,std::int64_t bytes) {
    const auto handle=CreateFileW(hud::profile_detail::ioPath(path).c_str(),GENERIC_READ|GENERIC_WRITE,
        0,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(handle==INVALID_HANDLE_VALUE) throw HRESULT_FROM_WIN32(GetLastError());
    struct Close { HANDLE value;~Close(){CloseHandle(value);} } close{handle};
    DWORD returned{};
    // The cache accounts logical file bytes. Sparse fixtures exercise that
    // boundary while keeping their physical allocation small.
    if(!DeviceIoControl(handle,FSCTL_SET_SPARSE,nullptr,0,nullptr,0,&returned,nullptr))
        throw HRESULT_FROM_WIN32(GetLastError());
    LARGE_INTEGER size{},verified{};
    size.QuadPart=bytes;
    if(!SetFilePointerEx(handle,size,nullptr,FILE_BEGIN) || !SetEndOfFile(handle) || !GetFileSizeEx(handle,&verified))
        throw HRESULT_FROM_WIN32(GetLastError());
    if(verified.QuadPart!=bytes) throw E_FAIL;
}
std::string key(unsigned value) {
    constexpr char digits[]="0123456789abcdef";
    std::string result(64,'a');
    for(unsigned i=0;i<8;++i) {result[63-i]=digits[value&15];value>>=4;}
    return result;
}
bool pathExists(const std::filesystem::path& path) {
    return std::filesystem::exists(hud::profile_detail::ioPath(path));
}
std::uint64_t clipBytes(const std::filesystem::path& root) {
    std::uint64_t result{};
    for(const auto& entry:std::filesystem::directory_iterator(root))
        if(entry.is_regular_file() && entry.path().extension()==".pclip") result+=entry.file_size();
    return result;
}
std::optional<hud::ImageResult> waitResult(hud::ImageLoader& loader,HWND window,UINT ready) {
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
    while(std::chrono::steady_clock::now()<deadline) {
        MSG message{};
        while(PeekMessageW(&message,window,0,0,PM_REMOVE))
            if(message.message==ready) if(auto result=loader.take()) return result;
        MsgWaitForMultipleObjects(0,nullptr,FALSE,20,QS_POSTMESSAGE);
    }
    return {};
}
bool waitRemoved(const std::filesystem::path& path) {
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(3);
    while(std::chrono::steady_clock::now()<deadline) {
        if(!pathExists(path)) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
}
void workerChecks(const std::filesystem::path& fixture,hud::ParticleClipRequest request) {
    constexpr UINT ready=WM_APP+193,stopped=WM_APP+194;
    const auto window=CreateWindowExW(0,L"STATIC",L"",0,0,0,0,0,HWND_MESSAGE,nullptr,GetModuleHandleW(nullptr),nullptr);
    check(window!=nullptr,"message-only worker fixture created");
    if(!window) return;
    const auto profile=fixture/("worker-"+std::to_string(GetCurrentProcessId()));
    const auto cache=profile/L"cache"/L"particle-clips";
    const auto first=request;
    ++request.config.lifeMinMs;++request.config.lifeMaxMs;
    request.key=hud::particleClipKey(request.config,request.width,request.height,request.dpi,request.image->storagePath);
    std::weak_ptr<const hud::DecodedImage> stoppedImage;
    {
        hud::ImageLoader loader(window,ready,stopped,nullptr,profile/L"images");
        loader.requestParticleClips(101,first);
        auto result=waitResult(loader,window,ready);
        check(result && result->generation==101 && result->particleClips &&
            pathExists(cache/(first.key+".pclip")),"worker preserves newly written clip before first authoritative snapshot");
        loader.collectParticleClips({request.key});
        loader.requestParticleClips(102,request);
        result=waitResult(loader,window,ready);
        check(result && result->generation==102 && result->particleClips &&
            !pathExists(cache/(first.key+".pclip")) &&
            pathExists(cache/(request.key+".pclip")),"worker applies latest settings snapshot after preparing current clip");
        loader.requestParticleClips(103,first);
        result=waitResult(loader,window,ready);
        check(result && result->generation==103 && result->particleClips &&
            !pathExists(cache/(first.key+".pclip")) &&
            pathExists(cache/(request.key+".pclip")),"late obsolete bake is collected even when latest snapshot is unchanged");
        const auto blocked=CreateFileW(hud::profile_detail::ioPath(cache/(request.key+".pclip")).c_str(),GENERIC_READ,FILE_SHARE_READ,
            nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
        check(blocked!=INVALID_HANDLE_VALUE,"worker blocked-delete fixture reached");
        loader.collectParticleClips({});
        loader.requestParticleClips(104,request);
        result=waitResult(loader,window,ready);
        check(result && result->generation==104 && result->particleClips &&
            pathExists(cache/(request.key+".pclip")),"worker preserves RAM result when deletion is blocked");
        if(blocked!=INVALID_HANDLE_VALUE) CloseHandle(blocked);
        loader.requestParticleClips(105,request);
        result=waitResult(loader,window,ready);
        check(result && result->generation==105 && result->particleClips &&
            !pathExists(cache/(request.key+".pclip")),"worker retries pending cleanup on a cache-hit opportunity");
        const auto abandoned=cache/(request.key+".pclip.4294967295.1.tmp");
        put(abandoned,4096);
        const auto blockedTemporary=CreateFileW(hud::profile_detail::ioPath(abandoned).c_str(),GENERIC_READ,FILE_SHARE_READ,
            nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
        check(blockedTemporary!=INVALID_HANDLE_VALUE,"worker blocked abandoned-temp fixture reached");
        loader.collectParticleClips({request.key});
        loader.requestParticleClips(106,request);
        result=waitResult(loader,window,ready);
        check(result && result->generation==106 && result->particleClips && pathExists(abandoned) &&
            !pathExists(cache/(request.key+".pclip")),"incomplete orphan cleanup prevents new disk publication but preserves RAM playback");
        if(blockedTemporary!=INVALID_HANDLE_VALUE) CloseHandle(blockedTemporary);
        loader.requestParticleClips(107,request);
        result=waitResult(loader,window,ready);
        check(result && result->generation==107 && result->particleClips && !pathExists(abandoned) &&
            pathExists(cache/(request.key+".pclip")),"orphan cleanup retry restores disk publication after unlock");
        auto stopRequest=request;
        auto privateImage=std::make_shared<hud::DecodedImage>(*request.image);
        stoppedImage=privateImage;stopRequest.image=std::move(privateImage);
        result.reset();
        loader.requestParticleClips(108,std::move(stopRequest));
        loader.stop();
    }
    check(stoppedImage.expired(),"worker stop drains queued or in-flight image ownership");
    const auto emptyProfile=profile/L"empty-startup";
    const auto emptyCache=emptyProfile/L"cache"/L"particle-clips";
    hud::prepareParticleClips(first,emptyCache);
    {
        hud::ImageLoader loader(window,ready,stopped,nullptr,emptyProfile/L"images");
        loader.collectParticleClips({});
        check(waitRemoved(emptyCache/(first.key+".pclip")),"initial empty snapshot wakes worker and removes prior cache without a clip request");
        loader.stop();
    }
    DestroyWindow(window);
}
void admissionChecks(const std::filesystem::path& fixture,const hud::ParticleClipRequest& request) {
    const auto foreign=fixture/L"foreign-byte-admission";
    std::filesystem::create_directories(hud::profile_detail::ioPath(foreign));
    const auto unknown=foreign/L"foreign-data.bin";
    putSparse(unknown,diskBudget);
    auto result=hud::prepareParticleClips(request,foreign);
    check(result && !pathExists(foreign/(request.key+".pclip")) &&
        std::filesystem::file_size(hud::profile_detail::ioPath(unknown))==diskBudget,
        "foreign regular-file bytes block publication without deleting foreign data");
    DeleteFileW(hud::profile_detail::ioPath(unknown).c_str());

    const auto entryRoot=fixture/L"entry-admission";
    std::filesystem::create_directories(hud::profile_detail::ioPath(entryRoot));
    for(unsigned i=0;i<1024;++i) put(entryRoot/("entry-"+std::to_string(i)+".data"),0);
    result=hud::prepareParticleClips(request,entryRoot);
    std::size_t count{};
    for(const auto& entry:std::filesystem::directory_iterator(hud::profile_detail::ioPath(entryRoot))) { (void)entry;++count; }
    check(result && !pathExists(entryRoot/(request.key+".pclip")) && count==1024,
        "1024 existing entries block creation of another temporary file");
    for(unsigned i=0;i<1024;++i)
        DeleteFileW(hud::profile_detail::ioPath(entryRoot/("entry-"+std::to_string(i)+".data")).c_str());
    result=hud::prepareParticleClips(request,entryRoot);
    check(result && pathExists(entryRoot/(request.key+".pclip")),"publication recovers when entry pressure is removed");
    check(hud::collectParticleClips(entryRoot,{}),"entry-admission fixture cleanup");

    const auto replacement=fixture/L"replacement-admission";
    std::filesystem::create_directories(hud::profile_detail::ioPath(replacement));
    const auto target=replacement/(request.key+".pclip");
    constexpr auto oldBytes=diskBudget-100;
    putSparse(target,oldBytes);
    result=hud::prepareParticleClips(request,replacement);
    check(result && std::filesystem::file_size(hud::profile_detail::ioPath(target))==oldBytes,
        "replacement admission counts existing target until atomic publication");
    const std::vector<std::string> retained{request.key};
    check(hud::collectParticleClips(replacement,retained) && !pathExists(target),
        "oversized replacement fixture removed by maintenance");
    result=hud::prepareParticleClips(request,replacement);
    check(result && std::filesystem::file_size(hud::profile_detail::ioPath(target))<=clipFileLimit,
        "publication recovers after oversized obsolete backing is removed");
    check(hud::collectParticleClips(replacement,{}),"replacement-admission fixture cleanup");
}
}
int wmain(int argc,wchar_t** argv) {
    if(argc!=2) return 2;
    const std::filesystem::path root=argv[1];
    std::filesystem::create_directories(root);
    auto image=std::make_shared<hud::DecodedImage>();
    image->width=image->height=8;image->stride=32;image->pixels.resize(256,255);
    image->storagePath=L"content-identity.whasset";
    hud::ParticleClipRequest request;
    request.width=1920;request.height=1080;request.dpi=96;request.image=image;
    request.config.imagePath=image->storagePath;request.config.count=4;
    std::string first,last;
    for(unsigned i=0;i<24;++i) {
        request.config.lifeMinMs=1000+i*10;request.config.lifeMaxMs=1500+i*10;
        request.key=hud::particleClipKey(request.config,request.width,request.height,request.dpi,image->storagePath);
        if(!i) first=request.key;last=request.key;
        if(!hud::prepareParticleClips(request,root)) return 3;
    }
    const std::vector<std::string> keepLast{last};
    check(hud::collectParticleClips(root,keepLast),"collect changed settings succeeds");
    check(!pathExists(root/(first+".pclip")) && pathExists(root/(last+".pclip")),
        "old settings removed and current settings retained");
    std::size_t count{};
    for(const auto& entry:std::filesystem::directory_iterator(root)) if(entry.path().extension()==".pclip") ++count;
    check(count==1,"24 changes retain exactly one current clip");
    const auto orphan=root/(last+".pclip.4294967295.1.tmp");
    const auto live=root/(last+".pclip."+std::to_string(GetCurrentProcessId())+".2.tmp");
    const auto unknown=root/"notes.tmp";
    const auto malformed=root/(last+".pclip.0.3.tmp");
    put(orphan,4096);put(live,17);put(unknown,19);put(malformed,23);
    std::filesystem::path shortestOrphan;
    for(DWORD pid=1;pid<10;++pid) {
        const auto process=OpenProcess(SYNCHRONIZE,FALSE,pid);
        if(process) { CloseHandle(process);continue; }
        if(GetLastError()!=ERROR_INVALID_PARAMETER) continue;
        shortestOrphan=root/(last+".pclip."+std::to_string(pid)+".1.tmp");
        put(shortestOrphan,29);break;
    }
    std::filesystem::create_directories(root/"keep-directory");
    put(root/"keep-directory"/(first+".pclip"),31);
    check(hud::collectParticleClips(root,keepLast),"collect abandoned temporaries succeeds");
    check(!pathExists(orphan),"dead owner temp removed");
    check(shortestOrphan.empty() || !pathExists(shortestOrphan),"shortest valid temporary name removed when its owner is proven absent");
    check(pathExists(live),"live owner temp preserved");
    check(pathExists(unknown) && pathExists(malformed) &&
        pathExists(root/"keep-directory"/(first+".pclip")),"foreign names and subdirectory preserved");
    const auto active=key(900);
    put(root/(active+".pclip"),104);
    const std::vector<std::string> protectedKey{active};
    check(hud::collectParticleClips(root,keepLast,protectedKey),"collect protects active key outside current set");
    check(pathExists(root/(active+".pclip")),"active clip survives");
    check(hud::collectParticleClips(root,keepLast),"collect after active release succeeds");
    check(!pathExists(root/(active+".pclip")),"released obsolete active clip removed");
    check(hud::collectParticleClips(root,{}),"empty current set succeeds");
    check(clipBytes(root)==0 && pathExists(live) && pathExists(unknown),"empty set removes clips only");

    put(root/(active+".pclip"),104);
    const auto locked=CreateFileW(hud::profile_detail::ioPath(root/(active+".pclip")).c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    check(locked!=INVALID_HANDLE_VALUE,"blocked-delete fixture lock reached");
    check(!hud::collectParticleClips(root,{}),"blocked delete reports incomplete");
    check(pathExists(root/(active+".pclip")),"blocked delete preserves file");
    if(locked!=INVALID_HANDLE_VALUE) CloseHandle(locked);
    check(hud::collectParticleClips(root,{}) && !pathExists(root/(active+".pclip")),"retry removes unlocked obsolete file");

    put(root/(active+".pclip"),104);
    std::stop_source canceled;canceled.request_stop();
    bool stopped{};
    try { hud::collectParticleClips(root,{}, {},canceled.get_token()); }
    catch(HRESULT result) { stopped=result==HRESULT_FROM_WIN32(ERROR_CANCELLED); }
    check(stopped && pathExists(root/(active+".pclip")),"canceled collection leaves current files untouched");
    check(hud::collectParticleClips(root,{}),"collection resumes after cancellation");

    put(root/(last+".pclip"),3);
    const auto rebuilt=hud::prepareParticleClips(request,root);
    check(rebuilt && std::filesystem::file_size(root/(last+".pclip"))>104,"corrupt current clip rebuilt");
    check(hud::collectParticleClips(root,{}),"reset corrupt fixture");
    put(root/(last+".pclip"),3);
    const auto blockedPublish=CreateFileW(hud::profile_detail::ioPath(root/(last+".pclip")).c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    check(blockedPublish!=INVALID_HANDLE_VALUE,"blocked-publish fixture lock reached");
    const auto ram=hud::prepareParticleClips(request,root);
    check(ram && ram->key==last && std::filesystem::file_size(root/(last+".pclip"))==3,"publish failure preserves prepared RAM result");
    if(blockedPublish!=INVALID_HANDLE_VALUE) CloseHandle(blockedPublish);
    check(hud::collectParticleClips(root,{}),"reset publish fixture");
    bool generatedTmp{};
    for(const auto& entry:std::filesystem::directory_iterator(root)) {
        const auto name=entry.path().filename().string();
        if(name.starts_with(last+".pclip.") && entry.path()!=live && entry.path()!=malformed) generatedTmp=true;
    }
    check(!generatedTmp,"normal publish failure leaves no generated temp");

    std::vector<std::string> budgetKeys;
    const auto base=std::filesystem::file_time_type::clock::now();
    for(unsigned i=0;i<17;++i) {
        budgetKeys.push_back(key(i));
        const auto path=root/(budgetKeys.back()+".pclip");
        putSparse(path,clipFileLimit);
        std::filesystem::last_write_time(path,base+std::chrono::seconds(i));
    }
    const std::vector<std::string> oldestPinned{budgetKeys.front()};
    check(hud::collectParticleClips(root,budgetKeys,oldestPinned),"over-budget maintenance succeeds");
    check(clipBytes(root)==diskBudget,"maintenance evicts one clip to reach the 1 GiB disk budget");
    check(pathExists(root/(budgetKeys.front()+".pclip")) &&
        !pathExists(root/(budgetKeys[1]+".pclip")) && pathExists(root/(budgetKeys[2]+".pclip")),
        "oldest active survives while only the oldest unprotected current cache is evicted");
    check(hud::collectParticleClips(root,{}),"reset budget fixture");
    const auto oversized=key(999);
    putSparse(root/(oversized+".pclip"),clipFileLimit+1);
    const std::vector<std::string> oversizedKey{oversized};
    check(hud::collectParticleClips(root,oversizedKey,oversizedKey) &&
        !pathExists(root/(oversized+".pclip")),"oversized invalid cache removed even while key retained");
    const std::vector<std::string> invalidKey{"invalid"};
    put(root/(active+".pclip"),104);
    check(!hud::collectParticleClips(root,invalidKey) && pathExists(root/(active+".pclip")),
        "invalid retained snapshot rejected without deleting valid file");
    check(hud::collectParticleClips(root,{}),"final clip cleanup");
    workerChecks(root,request);
    admissionChecks(root,request);
    std::cout<<"{\"checks\":"<<checks<<",\"failures\":"<<failures<<",\"remainingClipBytes\":"<<clipBytes(root)<<"}\n";
    return failures?1:0;
}
