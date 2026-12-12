#include "native/audio_assets.hpp"
#include "native/domains/audio/audio_decode.hpp"
#include "native/profile_transaction.hpp"
#include "native/domains/persistence/state_resources.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <iterator>
#include <mutex>
#include <numbers>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {
using namespace hud;
using Path=std::filesystem::path;
void expect(bool value,const char* message) {if(!value)throw std::runtime_error(message);}
template<class T>void put(std::ofstream& stream,T value){stream.write(reinterpret_cast<const char*>(&value),sizeof(value));}
void wave(const Path& path,unsigned rate,double seconds) {
    std::filesystem::create_directories(profile_detail::ioPath(path.parent_path()));
    std::ofstream file(profile_detail::ioPath(path),std::ios::binary|std::ios::trunc);
    const auto frames=static_cast<std::uint32_t>(rate*seconds);
    file.write("RIFF",4);put(file,std::uint32_t{36+frames*2});file.write("WAVEfmt ",8);
    put(file,std::uint32_t{16});put(file,std::uint16_t{1});put(file,std::uint16_t{1});
    put(file,std::uint32_t{rate});put(file,std::uint32_t{rate*2});put(file,std::uint16_t{2});put(file,std::uint16_t{16});
    file.write("data",4);put(file,std::uint32_t{frames*2});
    for(std::uint32_t index=0;index<frames;++index)
        put(file,static_cast<std::int16_t>(8191*std::sin(2*std::numbers::pi*440*index/rate)));
    file.close();expect(bool(file),"failed to write synthetic WAV");
}
struct Wake {
    std::mutex mutex;std::condition_variable ready;std::uint64_t count{};
    void signal(){std::lock_guard lock(mutex);++count;ready.notify_all();}
    std::uint64_t token(){std::lock_guard lock(mutex);return count;}
    void wait(std::uint64_t previous,std::chrono::steady_clock::time_point deadline) {
        std::unique_lock lock(mutex);ready.wait_until(lock,deadline,[&]{return count!=previous;});
    }
};
AudioDecodeEvent take(const std::shared_ptr<IAudioDecoder>& decoder,const std::shared_ptr<Wake>& wake) {
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(20);
    for(;;) {
        const auto token=wake->token();if(auto event=decoder->take())return *event;
        if(std::chrono::steady_clock::now()>=deadline)throw std::runtime_error("timed out waiting for asynchronous decoder");
        wake->wait(token,deadline);
    }
}
std::uint64_t decode(AudioDecodeService& service,const Path& source,bool testSeek) {
    auto wake=std::make_shared<Wake>();auto decoder=service.make(source,[wake]{wake->signal();});
    auto opened=take(decoder,wake);
    if(FAILED(opened.code))std::cerr<<"Native open HRESULT 0x"<<std::hex<<static_cast<unsigned long>(opened.code)
        <<" source="<<profile_detail::utf8(source.wstring())<<"\n";
    expect(opened.kind==AudioDecodeEventKind::Opened&&SUCCEEDED(opened.code),"native format open failed");
    expect(opened.metadata.sampleRate==48000&&opened.metadata.channels==2,"decoder did not normalize output");
    expect(opened.metadata.storageLease!=nullptr,"decoder failed to retain source file");
    std::uint64_t total{},previousEnd{};double peak{};
    for(unsigned attempt=0;attempt<1000;++attempt) {
        expect(decoder->read(7),"decoder refused serial read");const auto event=take(decoder,wake);
        expect(event.kind==AudioDecodeEventKind::Chunk&&event.generation==7&&SUCCEEDED(event.code),"native format read failed");
        expect(event.chunk&&event.chunk->frames()<=4800,"decoder chunk exceeds fixed bound");
        if(!event.chunk->samples.empty()) {
            expect(event.chunk->firstFrame+2>=previousEnd,"decoder timestamp moved backwards");
            previousEnd=event.chunk->firstFrame+event.chunk->frames();
        }
        for(const auto sample:event.chunk->samples){expect(std::isfinite(sample),"nonfinite PCM");peak=std::max(peak,std::abs(double(sample)));}
        total+=event.chunk->frames();if(event.chunk->endOfStream)break;
        expect(attempt!=999,"decoder never reached EOF");
    }
    expect(total>=4800&&peak>0.05&&peak<0.6,"decoded signal is empty or not the expected synthetic tone");
    if(testSeek) {
        expect(opened.metadata.seekable,"local WAV is not seekable");
        expect(decoder->read(8),"read before seek failed");
        expect(decoder->seek(7200,9),"seek request failed");
        auto sought=take(decoder,wake);
        expect(sought.kind==AudioDecodeEventKind::Seeked&&sought.generation==9&&SUCCEEDED(sought.code),"seek did not discard old in-flight result");
        expect(decoder->read(9),"read after seek failed");auto event=take(decoder,wake);
        expect(SUCCEEDED(event.code)&&event.chunk&&event.chunk->frames()>0&&event.chunk->firstFrame>=7200,
            "seek exposed preroll or lost result");
    }
    decoder->cancel();expect(!decoder->read(10)&&!decoder->seek(0,10)&&!decoder->take(),"canceled decoder remained live");
    const auto cleanupDeadline=std::chrono::steady_clock::now()+std::chrono::seconds(20);
    while(!decoder->stopped()) {
        const auto token=wake->token();if(decoder->stopped())break;
        expect(std::chrono::steady_clock::now()<cleanupDeadline,"decoder cleanup acknowledgement never arrived");
        wake->wait(token,cleanupDeadline);
    }
    expect(!decoder->take(),"decoder published a late result after cleanup acknowledgement");
    return total;
}
std::vector<unsigned char> fileBytes(const Path& path) {
    std::ifstream file(profile_detail::ioPath(path),std::ios::binary);
    expect(bool(file),"unable to open compressed audio fixture");
    return {std::istreambuf_iterator<char>(file),std::istreambuf_iterator<char>()};
}
void writeBytes(const Path& path,const std::vector<unsigned char>& bytes) {
    std::ofstream file(profile_detail::ioPath(path),std::ios::binary|std::ios::trunc);
    file.write(reinterpret_cast<const char*>(bytes.data()),static_cast<std::streamsize>(bytes.size()));
    file.close();expect(bool(file),"unable to write compressed audio fixture");
}
void compressedAudioPrefaces(const Path& root,const Path& fixtures) {
    const auto source=root/L"압축 원본 😶";
    const auto profile=root/L"압축 프로필 😶";
    std::filesystem::create_directories(profile_detail::ioPath(source));
    const auto importedBytes=[&](const wchar_t* name,const std::vector<unsigned char>& bytes) {
        const auto file=source/name;
        writeBytes(file,bytes);
        const auto hash=audioFileHash(file);
        const auto managed=importAudioAsset(profile,file);
        expect(verifyAudioAsset(managed,hash),"valid compressed preface failed offline verification");
        expect(fileBytes(file)==bytes && fileBytes(managed)==bytes,"compressed import changed source or saved bytes");
    };
    const auto rejectedBytes=[&](const wchar_t* name,const std::vector<unsigned char>& bytes) {
        const auto file=source/name;
        writeBytes(file,bytes);
        const auto hash=audioFileHash(file);
        const auto managed=profile/L"audio"/(std::wstring(hash.begin(),hash.end())+file.extension().wstring());
        bool rejected{};
        try {static_cast<void>(importAudioAsset(profile,file));}
        catch(HRESULT code){rejected=code==HRESULT_FROM_WIN32(ERROR_CRC);}
        expect(rejected,"malformed compressed preface passed signature verification");
        expect(fileBytes(file)==bytes && !std::filesystem::exists(profile_detail::ioPath(managed)),
            "rejected compressed import changed source or published a file");
    };

    auto m4a=fileBytes(fixtures/L"tone.m4a");
    // The fixture generator writes ftyp, then a free box. Swapping those
    // boxes preserves the absolute file offsets used by the track.
    const auto boxSize=[&](std::size_t at) {
        expect(at<=m4a.size() && m4a.size()-at>=8,"MP4 fixture box header is truncated");
        const auto* box=m4a.data()+at;
        return (std::uint32_t(box[0])<<24)|(std::uint32_t(box[1])<<16)|(std::uint32_t(box[2])<<8)|box[3];
    };
    const auto fileTypeSize=boxSize(0);
    const auto paddingSize=boxSize(fileTypeSize);
    expect(fileTypeSize>=16 && paddingSize>=8 && paddingSize<=m4a.size()-fileTypeSize &&
        std::string_view(reinterpret_cast<const char*>(m4a.data()+4),4)=="ftyp" &&
        std::string_view(reinterpret_cast<const char*>(m4a.data()+fileTypeSize+4),4)=="free",
        "MP4 fixture does not contain ftyp followed by free");
    std::rotate(m4a.begin(),m4a.begin()+fileTypeSize,m4a.begin()+fileTypeSize+paddingSize);
    importedBytes(L"leading-free.m4a",m4a);
    std::copy_n("skip",4,m4a.begin()+4);
    importedBytes(L"leading-skip.m4a",m4a);
    std::copy_n("wide",4,m4a.begin()+4);
    importedBytes(L"leading-wide.m4a",m4a);
    m4a[3]=7;
    rejectedBytes(L"truncated-box.m4a",m4a);

    const auto adts=fileBytes(fixtures/L"tone.aac");
    // ID3v2.3 with a 128-byte tag body uses a two-byte synchsafe size.
    std::vector<unsigned char> aac{'I','D','3',3,0,0,0,0,1,0};
    aac.resize(aac.size()+128);
    aac.insert(aac.end(),adts.begin(),adts.end());
    importedBytes(L"leading-id3.aac",aac);
    aac[8]=0x80;
    rejectedBytes(L"invalid-synchsafe-size.aac",aac);
    aac[8]=1;
    aac[6]=0x7f;
    rejectedBytes(L"tag-outside-file.aac",aac);

    aac={'I','D','3',4,0,0x10,0,0,0,0,'3','D','I',4,0,0x10,0,0,0,0};
    aac.insert(aac.end(),adts.begin(),adts.end());
    importedBytes(L"leading-id3-footer.aac",aac);
    aac[10]='I';
    rejectedBytes(L"invalid-id3-footer.aac",aac);
}
void canceledManagedVerification(const Path& root,const Path& source,bool alreadyImported) {
    const auto original=audioFileHash(source);
    const auto managed=root/L"audio"/(std::wstring(original.begin(),original.end())+canonicalAudioExtension(source));
    if(alreadyImported)expect(importAudioAsset(root,source)==managed,"existing cancellation fixture was not imported");

    bool sawTargetHash{};
    HRESULT received=S_OK;
    {
        ProfileTransaction transaction(root,"audio.verify.cancel");
        transaction.cancellation([&] {
            if(sawTargetHash)return true;
            const auto target=profile_detail::ioPath(profileReadPath(managed));
            constexpr DWORD sharing=FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE;
            const auto reader=CreateFileW(target.c_str(),GENERIC_READ,sharing,nullptr,OPEN_EXISTING,0,nullptr);
            if(reader==INVALID_HANDLE_VALUE)return false;
            CloseHandle(reader);
            // Copying denies readers; the verifier's hash lease allows readers
            // and denies writers. Latch cancellation only at that boundary.
            const auto writer=CreateFileW(target.c_str(),GENERIC_WRITE,sharing,nullptr,OPEN_EXISTING,0,nullptr);
            if(writer==INVALID_HANDLE_VALUE)sawTargetHash=GetLastError()==ERROR_SHARING_VIOLATION;
            else CloseHandle(writer);
            return sawTargetHash;
        });
        try {static_cast<void>(importAudioAsset(root,source));}
        catch(HRESULT code){received=code;}
    }
    expect(sawTargetHash,"cancellation fixture did not reach managed file verification");
    if(received!=HRESULT_FROM_WIN32(ERROR_CANCELLED))
        std::cerr<<(alreadyImported?"existing":"staged")<<" verification cancellation returned HRESULT 0x"
            <<std::hex<<static_cast<unsigned long>(received)<<"\n";
    expect(received==HRESULT_FROM_WIN32(ERROR_CANCELLED),"managed file verification reported cancellation as corruption");
    expect(audioFileHash(source)==original,"canceled verification modified the original audio");
    expect(alreadyImported?verifyAudioAsset(managed,original):!std::filesystem::exists(profile_detail::ioPath(managed)),
        "canceled verification changed published audio");
}
}

int wmain(int argc,wchar_t** argv) {
    try {
        expect(argc>=2,"usage: AudioDecodeTests <isolated-root> [generated-fixture-root]");
        const auto root=profile_detail::normalized(Path(argv[1])/std::to_wstring(GetCurrentProcessId()));
        auto sourceDirectory=root/L"원본 音声 😶";
        for(unsigned index=0;index<5;++index)sourceDirectory/=L"긴 경로와 이모지 😶를 보존하는 오디오 입력";
        const auto source=sourceDirectory/L"합성 효과음.WAV";
        wave(source,22050,0.35);
        const auto originalHash=audioFileHash(source);
        const auto metadata=probeAudioFile(source);
        expect(metadata.durationSeconds>0.30&&metadata.durationSeconds<0.40,"duration metadata mismatch");
        AudioDecodeService service;
        const auto frames=decode(service,source,true);
        expect(frames>16000&&frames<17500,"resampling lost a material part of the WAV");
        const auto longSource=sourceDirectory/L"긴 음악 31초.wav";wave(longSource,22050,31.0);
        {
            auto wake=std::make_shared<Wake>();auto decoder=service.make(longSource,[wake]{wake->signal();});
            const auto opened=take(decoder,wake);
            expect(SUCCEEDED(opened.code)&&opened.metadata.durationSeconds>30.9,"long source metadata failed");
            expect(decoder->read(1),"long source first read failed");const auto first=take(decoder,wake);
            expect(SUCCEEDED(first.code)&&first.chunk&&first.chunk->frames()<=4800&&!first.chunk->endOfStream,
                "long source was not returned as a bounded chunk");
            constexpr std::uint64_t target=48000*30+38400;
            expect(decoder->seek(target,2),"long source seek request failed");const auto sought=take(decoder,wake);
            expect(SUCCEEDED(sought.code)&&sought.kind==AudioDecodeEventKind::Seeked,"long source seek failed");
            std::uint64_t tail{};
            for(unsigned count=0;count<8;++count) {
                expect(decoder->read(2),"long source tail read failed");const auto part=take(decoder,wake);
                expect(SUCCEEDED(part.code)&&part.chunk&&part.chunk->firstFrame>=target,"long source exposed seek preroll");
                tail+=part.chunk->frames();if(part.chunk->endOfStream)break;
                expect(count!=7,"long source tail never ended");
            }
            expect(tail>=9000&&tail<=9700,"long source tail duration mismatch");
        }
        if(argc>=3) {
            const auto fixtures=profile_detail::normalized(Path(argv[2]));
            for(const auto* extension:{L".wav",L".mp3",L".flac",L".aac",L".m4a"}) {
                const auto fixture=fixtures/(std::wstring(L"tone")+extension);
                expect(std::filesystem::is_regular_file(profile_detail::ioPath(fixture)),"required format fixture missing");
                const auto count=decode(service,fixture,false);
                expect(count>12000&&count<30000,"native compressed format duration mismatch");
            }
            expect(decode(service,fixtures/L"tone-float.wav",false)>12000,"float WAV decode failed");
            compressedAudioPrefaces(root,fixtures);
        } else std::cout<<"SKIP: compressed format fixtures were not supplied\n";
        {
            auto wake=std::make_shared<Wake>();
            auto missing=service.make(root/L"missing.wav",[wake]{wake->signal();});
            const auto result=take(missing,wake);
            expect(result.kind==AudioDecodeEventKind::Opened&&FAILED(result.code),"missing file was accepted");
        }
        const auto profile=root/L"격리 프로필 😶";
        const auto imported=importAudioAsset(profile,source);
        expect(imported.parent_path()==profile/L"audio"&&validAudioResourceFileName(imported.filename().wstring()),"imported managed path is invalid");
        expect(managedAudioKey(profile,imported)==originalHash&&verifyAudioAsset(imported,originalHash),"managed resource identity differs");
        expect(importAudioAsset(profile,source)==imported&&audioFileHash(source)==originalHash,"dedup changed source or destination");
        expect(!managedAudioKey(profile,source)&&!validAudioResourceFileName(L"../file.wav"),"unmanaged resource was accepted");
        canceledManagedVerification(root/L"existing verification cancel",source,true);
        canceledManagedVerification(root/L"staged verification cancel",source,false);
        registerProfileResources(profile,"scene",{imported.wstring()},1,true);
        registerProfileResources(profile,"library",{},1,true);
        collectAudioAssets(profile,{});
        expect(std::filesystem::exists(profile_detail::ioPath(imported)),"GC removed a scene-pinned resource");
        registerProfileResources(profile,"scene",{},2,true);
        auto held=leaseAudioAsset(imported);
        collectAudioAssets(profile,{});
        expect(std::filesystem::exists(profile_detail::ioPath(imported)),"GC removed a leased resource");
        held.reset();collectAudioAssets(profile,{});
        expect(!std::filesystem::exists(profile_detail::ioPath(imported)),"GC retained an unreferenced unleased resource");
        const auto unknown=profile/L"audio"/(std::wstring(64,L'0')+L".wav");
        wave(unknown,22050,0.2);expect(!verifyAudioAsset(unknown),"hash mismatch accepted");
        collectAudioAssets(profile,{});expect(std::filesystem::exists(profile_detail::ioPath(unknown)),"GC removed a corrupt/unknown resource");
        std::stop_source stop;stop.request_stop();bool rejected{};
        try {static_cast<void>(importAudioAsset(profile,source,stop.get_token()));}catch(HRESULT code){rejected=code==HRESULT_FROM_WIN32(ERROR_CANCELLED);}
        expect(rejected,"canceled import was accepted");
        service.stop();std::cout<<"Audio decoder, native formats, wide paths, import/dedup, cancellation and GC tests passed\n";
        return 0;
    } catch(HRESULT code) {std::cerr<<"AudioDecodeTests HRESULT 0x"<<std::hex<<static_cast<unsigned long>(code)<<"\n";return 1;}
      catch(const std::exception& error){std::cerr<<"AudioDecodeTests: "<<error.what()<<"\n";return 1;}
}
