#include "audio_system.hpp"

#include <mmdeviceapi.h>
#include <xaudio2.h>
#include <xapofx.h>
#include <wrl/client.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cwctype>
#include <deque>
#include <limits>
#include <map>
#include <mutex>
#include <random>
#include <set>
#include <thread>
#include <utility>

namespace hud {
namespace {
using Microsoft::WRL::ComPtr;
using Clock=std::chrono::steady_clock;
constexpr std::size_t frameBytes=sizeof(float)*audioPcmChannels;
constexpr std::size_t chunkBytes=audioDecodeChunkFrames*frameBytes;
constexpr std::size_t decoderReservation=audioDecodeMaxSampleBytes+chunkBytes;
constexpr HRESULT capacityError=HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA);
constexpr HRESULT unavailableError=HRESULT_FROM_WIN32(ERROR_DEVICE_NOT_AVAILABLE);
constexpr HRESULT cancelledError=HRESULT_FROM_WIN32(ERROR_CANCELLED);

bool validVolume(float value) { return std::isfinite(value) && value>=0 && value<=1; }
bool sameObject(const AudioOwner& a,const AudioOwner& b) {
    return a.sceneId==b.sceneId && a.sceneEpoch==b.sceneEpoch && a.objectId==b.objectId;
}
bool conflicts(const AudioOwner& owner,const AudioPlayOptions& options,const AudioOwner& other,const AudioPlayOptions& otherOptions) {
    return sameObject(owner,other) || (!options.exclusiveGroup.empty() && options.exclusiveGroup==otherOptions.exclusiveGroup &&
        owner.sceneId==other.sceneId && owner.sceneEpoch==other.sceneEpoch);
}
std::wstring pathKey(const std::filesystem::path& path) {
    auto key=path.lexically_normal().wstring();
    std::transform(key.begin(),key.end(),key.begin(),[](wchar_t value){return static_cast<wchar_t>(std::towupper(value));});
    return key;
}
struct WakeEvent {
    HANDLE handle{CreateEventW(nullptr,FALSE,FALSE,nullptr)};
    ~WakeEvent() { if (handle) CloseHandle(handle); }
    void signal() const noexcept { if (handle) SetEvent(handle); }
};
struct Module {
    HMODULE value{};
    ~Module(){ if(value) FreeLibrary(value); }
};
class EndpointNotification final : public IMMNotificationClient {
public:
    explicit EndpointNotification(std::shared_ptr<AudioOutputSignal> signal):signal_(std::move(signal)){}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id,void** result) override {
        if(!result) return E_POINTER;
        *result=nullptr;
        if(id==__uuidof(IUnknown) || id==__uuidof(IMMNotificationClient)) { *result=static_cast<IMMNotificationClient*>(this);AddRef();return S_OK; }
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override {return ++references_;}
    ULONG STDMETHODCALLTYPE Release() override {const auto left=--references_;if(!left)delete this;return left;}
    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow,ERole role,LPCWSTR) override {
        if(flow==eRender && role!=eCommunications) changed();return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override {changed();return S_OK;}
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override {changed();return S_OK;}
    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR,DWORD) override {changed();return S_OK;}
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR,const PROPERTYKEY) override {return S_OK;}
private:
    void changed() noexcept {signal_->deviceChanged.store(true,std::memory_order_release);if(signal_->wake)SetEvent(signal_->wake);}
    std::atomic<ULONG> references_{1};
    std::shared_ptr<AudioOutputSignal> signal_;
};
class EngineCallback final : public IXAudio2EngineCallback {
public:
    explicit EngineCallback(std::shared_ptr<AudioOutputSignal> signal):signal_(std::move(signal)){}
    void STDMETHODCALLTYPE OnProcessingPassStart() override {}
    void STDMETHODCALLTYPE OnProcessingPassEnd() override {}
    void STDMETHODCALLTYPE OnCriticalError(HRESULT error) override {
        signal_->error.store(error,std::memory_order_release);if(signal_->wake)SetEvent(signal_->wake);
    }
private:
    std::shared_ptr<AudioOutputSignal> signal_;
};
class VoiceCallback final : public IXAudio2VoiceCallback {
public:
    explicit VoiceCallback(std::shared_ptr<AudioVoiceSignal> signal):signal_(std::move(signal)){}
    void STDMETHODCALLTYPE OnVoiceProcessingPassStart(UINT32) override {}
    void STDMETHODCALLTYPE OnVoiceProcessingPassEnd() override {}
    void STDMETHODCALLTYPE OnStreamEnd() override {signal_->ended.store(true,std::memory_order_release);wake();}
    void STDMETHODCALLTYPE OnBufferStart(void*) override {}
    void STDMETHODCALLTYPE OnBufferEnd(void*) override {signal_->completedBuffers.fetch_add(1,std::memory_order_release);wake();}
    void STDMETHODCALLTYPE OnLoopEnd(void*) override {}
    void STDMETHODCALLTYPE OnVoiceError(void*,HRESULT error) override {signal_->error.store(error,std::memory_order_release);wake();}
private:
    void wake() noexcept {if(signal_->wake)SetEvent(signal_->wake);}
    std::shared_ptr<AudioVoiceSignal> signal_;
};
class NativeVoice final : public IAudioOutputVoice {
public:
    explicit NativeVoice(std::shared_ptr<AudioVoiceSignal> signal):callback_(std::move(signal)){}
    ~NativeVoice() override {if(voice_)voice_->DestroyVoice();}
    HRESULT create(IXAudio2& engine) {
        WAVEFORMATEX format{};format.wFormatTag=WAVE_FORMAT_IEEE_FLOAT;format.nChannels=audioPcmChannels;
        format.nSamplesPerSec=audioPcmSampleRate;format.wBitsPerSample=32;
        format.nBlockAlign=static_cast<WORD>(frameBytes);format.nAvgBytesPerSec=audioPcmSampleRate*format.nBlockAlign;
        return engine.CreateSourceVoice(&voice_,&format,0,1.0f,&callback_);
    }
    HRESULT submit(const float* samples,std::size_t frames,bool end,bool loop) override {
        if(!voice_ || !samples || !frames || frames>std::numeric_limits<UINT32>::max()/frameBytes) return E_INVALIDARG;
        XAUDIO2_BUFFER buffer{};buffer.AudioBytes=static_cast<UINT32>(frames*frameBytes);
        buffer.pAudioData=reinterpret_cast<const BYTE*>(samples);
        if(loop)buffer.LoopCount=XAUDIO2_LOOP_INFINITE;
        const auto code=voice_->SubmitSourceBuffer(&buffer);
        return SUCCEEDED(code) && end && !loop?finish():code;
    }
    HRESULT start() override {return voice_->Start();}
    HRESULT pause() override {return voice_->Stop();}
    HRESULT finish() override {
        if(endSubmitted_)return S_OK;
        // The mastering limiter delays 1,024 frames at the fixed output rate.
        // Flush the full delay even when the end marker lands on a processing
        // boundary. Storage is shared, immutable and lives past every voice.
        static const float silence[1024*audioPcmChannels]{};
        XAUDIO2_BUFFER tail{};tail.AudioBytes=sizeof(silence);
        tail.pAudioData=reinterpret_cast<const BYTE*>(silence);tail.Flags=XAUDIO2_END_OF_STREAM;
        const auto code=voice_->SubmitSourceBuffer(&tail);
        if(SUCCEEDED(code))endSubmitted_=true;
        return code;
    }
    HRESULT volume(float value) override {return voice_->SetVolume(value);}
    std::uint64_t consumedFrames() const noexcept override {
        XAUDIO2_VOICE_STATE state{};if(voice_)voice_->GetState(&state);return state.SamplesPlayed;
    }
private:
    VoiceCallback callback_;
    IXAudio2SourceVoice* voice_{};
    bool endSubmitted_{};
};
class NativeOutput final : public IAudioOutput {
public:
    explicit NativeOutput(std::shared_ptr<AudioOutputSignal> signal):signal_(std::move(signal)),callback_(signal_){}
    ~NativeOutput() override {
        if(enumerator_ && notification_)enumerator_->UnregisterEndpointNotificationCallback(notification_.Get());
        notification_.Reset();enumerator_.Reset();
        if(master_)master_->DestroyVoice();
        if(engine_) {engine_->UnregisterForCallbacks(&callback_);engine_->StopEngine();engine_.Reset();}
    }
    HRESULT initialize() override {
        if(master_)return S_OK;
        if(!enumerator_) {
            auto code=CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&enumerator_));
            if(FAILED(code))return code;
            notification_.Attach(new EndpointNotification(signal_));
            code=enumerator_->RegisterEndpointNotificationCallback(notification_.Get());
            if(FAILED(code)){notification_.Reset();return code;}
        }
        if(!defaultDeviceAvailable())return unavailableError;
        if(!module_.value)module_.value=LoadLibraryExW(L"xaudio2_9.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        if(!module_.value)return HRESULT_FROM_WIN32(GetLastError());
        using Create=HRESULT(WINAPI*)(IXAudio2**,UINT32,XAUDIO2_PROCESSOR);
        const auto create=reinterpret_cast<Create>(GetProcAddress(module_.value,"XAudio2Create"));
        if(!create)return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
        if(!engine_) {
            auto code=create(&engine_,0,XAUDIO2_USE_DEFAULT_PROCESSOR);if(FAILED(code))return code;
            code=engine_->RegisterForCallbacks(&callback_);if(FAILED(code)){engine_.Reset();return code;}
        }
        return configureMasteringVoice();
    }
    bool defaultDeviceAvailable() const noexcept override {
        if(!enumerator_)return false;
        ComPtr<IMMDevice> device;DWORD state{};
        return SUCCEEDED(enumerator_->GetDefaultAudioEndpoint(eRender,eConsole,&device)) &&
            SUCCEEDED(device->GetState(&state)) && (state&DEVICE_STATE_ACTIVE)!=0;
    }
    std::unique_ptr<IAudioOutputVoice> createVoice(std::shared_ptr<AudioVoiceSignal> signal,HRESULT& code) override {
        if(!engine_ || !master_){code=unavailableError;return {};}
        auto voice=std::make_unique<NativeVoice>(std::move(signal));code=voice->create(*engine_.Get());
        if(FAILED(code))return {};return voice;
    }
    HRESULT masterVolume(float value) override {return master_?master_->SetVolume(value):unavailableError;}
    HRESULT discardMasteringHistory() override {
        // StopEngine preserves the limiter's lookahead. Replace the effect
        // while the graph is stopped, keeping the endpoint and source voices.
        engine_->StopEngine();
        return configureMasteringVoice();
    }
    void idle(bool value) override {if(engine_){if(value)engine_->StopEngine();else engine_->StartEngine();}}
private:
    HRESULT configureMasteringVoice() {
        using Effect=HRESULT(__cdecl*)(REFCLSID,IUnknown**,const void*,UINT32);
        const auto effect=reinterpret_cast<Effect>(GetProcAddress(module_.value,"CreateFX"));
        if(!effect)return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
        ComPtr<IUnknown> limiter;
        const auto code=effect(__uuidof(FXMasteringLimiter),&limiter,nullptr,0);
        if(FAILED(code))return code;
        XAUDIO2_EFFECT_DESCRIPTOR descriptor{limiter.Get(),TRUE,audioPcmChannels};
        XAUDIO2_EFFECT_CHAIN chain{1,&descriptor};
        if(master_)return master_->SetEffectChain(&chain);
        return engine_->CreateMasteringVoice(&master_,audioPcmChannels,audioPcmSampleRate,0,nullptr,&chain,AudioCategory_Media);
    }

    Module module_;
    std::shared_ptr<AudioOutputSignal> signal_;
    EngineCallback callback_;
    ComPtr<IXAudio2> engine_;
    IXAudio2MasteringVoice* master_{};
    ComPtr<IMMDeviceEnumerator> enumerator_;
    ComPtr<IMMNotificationClient> notification_;
};
}

struct AudioSystem::Impl : std::enable_shared_from_this<AudioSystem::Impl> {
    enum class CommandKind {Play,Pause,Resume,Seek,Volume,Master};
    struct PowerRequest { std::uint64_t suspendGeneration{};bool suspended{}; };
    struct Ticket {
        AudioPlaybackHandle handle;AudioOwner owner;std::filesystem::path source;AudioPlayOptions options;
        PowerRequest submittedPower;
        std::atomic<bool> cancel{};
        std::atomic<AudioResultKind> cancelKind{AudioResultKind::Stopped};
    };
    struct Command {CommandKind kind;std::shared_ptr<Ticket> ticket;double number{};};
    struct Buffer {std::shared_ptr<const AudioPcmChunk> pcm;std::size_t offset{},frames{};};
    struct Entry {
        std::shared_ptr<Ticket> ticket;
        std::shared_ptr<IAudioDecoder> decoder;
        AudioMetadata metadata;
        std::shared_ptr<AudioPcmChunk> building;
        std::shared_ptr<const AudioPcmChunk> clip;
        std::deque<Buffer> buffers;
        std::shared_ptr<AudioVoiceSignal> signal;
        std::unique_ptr<IAudioOutputVoice> voice;
        std::wstring key;
        std::uint64_t decodeGeneration{1},borrowed{},voiceBaseFrame{},resumeFrame{},sourceFrames{};
        bool opened{},reading{},seeking{},eof{},streaming{},prepared{},started{},userPaused{},recovering{};
    };
    struct Cache {std::shared_ptr<const AudioPcmChunk> pcm;AudioMetadata metadata;std::uint64_t access{};};

    explicit Impl(Dependencies value):dependencies(std::move(value)),wake(std::make_shared<WakeEvent>()) {
        static std::atomic<std::uint64_t> nextSystem{1};system=nextSystem.fetch_add(1);
        playlistRandom.seed(GetTickCount64() ^ (std::uint64_t(GetCurrentProcessId())<<32) ^ system);
        outputSignal=std::make_shared<AudioOutputSignal>();outputSignal->wake=wake->handle;
    }
    ~Impl(){if(thread.joinable())thread.join();}
    Dependencies dependencies;
    std::shared_ptr<WakeEvent> wake;
    std::shared_ptr<AudioOutputSignal> outputSignal;
    mutable std::mutex mutex;
    std::thread thread;
    std::map<std::uint64_t,std::shared_ptr<Ticket>> tickets;
    std::deque<Command> commands;
    std::deque<AudioResult> results;
    AudioRuntimeSnapshot published;
    HWND window{};UINT resultMessage{},stoppedMessage{};
    std::uint64_t system{},nextHandle{1};
    std::mt19937_64 playlistRandom;
    std::size_t resultCredits{};
    std::atomic<bool> launched{};
    std::atomic<bool> stopping{},finished{true},muted{};
    // The mutex covers host power and play-request ordering. The controller
    // owns the last power state applied to its entries.
    PowerRequest requestedPower,appliedPower;
    std::atomic<bool> gainDirty{true};
    std::atomic<float> master{1.0f};
    std::map<std::uint64_t,Entry> entries;
    std::map<std::wstring,Cache> cache;
    std::unique_ptr<AudioDecodeService> decodeService;
    std::vector<std::shared_ptr<IAudioDecoder>> retiredDecoders;
    std::unique_ptr<IAudioOutput> output;
    std::uint64_t access{};
    std::size_t peakBytes{};
    HRESULT backendCode{S_OK};
    bool outputReady{},masterDirty{true},masteringHistoryStale{};
    std::optional<std::weak_ptr<AudioVoiceSignal>> pausedMasteringVoice;
    Clock::time_point retryAt{};

    void notify(bool stopped=false) {
        HWND target;UINT message;
        {std::lock_guard lock(mutex);target=window;message=stopped?stoppedMessage:resultMessage;}
        if(target && message)PostMessageW(target,message,0,0);
    }
    void launchLocked() {
        if(launched)return;
        if(!wake->handle)throw HRESULT_FROM_WIN32(GetLastError());
        finished=false;launched=true;
        try {thread=std::thread([self=shared_from_this()]{self->run();});}
        catch(...){launched=false;finished=true;throw;}
    }
    void emit(const Entry& entry,AudioResultKind kind,HRESULT code,std::wstring message={}) {
        {std::lock_guard lock(mutex);results.push_back({entry.ticket->handle,entry.ticket->owner,kind,code,std::move(message)});}
        notify();
    }
    bool hasPlayingVoice() const {
        return std::any_of(entries.begin(),entries.end(),[](const auto& value) {
            return value.second.voice && !value.second.userPaused;
        });
    }
    void releaseEntry(std::uint64_t id,AudioResultKind kind,HRESULT code,std::wstring message={}) {
        const auto found=entries.find(id);if(found==entries.end())return;
        auto& entry=found->second;
        // DestroyVoice has returned before any submitted PCM or callback state
        // is released. Decoder cancellation only schedules worker cleanup.
        const bool stoppedPlayingVoice=entry.voice && !entry.userPaused && kind==AudioResultKind::Stopped;
        entry.voice.reset();entry.signal.reset();
        // A paused voice must not invalidate another voice's retained history.
        // If the stopped voice owned that history, the next voice won't match its weak identity.
        if(stoppedPlayingVoice && !hasPlayingVoice())masteringHistoryStale=true;
        retireDecoder(entry);
        emit(entry,kind,code,std::move(message));
        const bool started=entry.started;
        entries.erase(found);
        {std::lock_guard lock(mutex);tickets.erase(id);if(!started && resultCredits) --resultCredits;}
    }
    std::size_t pcmBytes(std::size_t extra=0) const {
        std::set<const AudioPcmChunk*> seen;
        std::size_t bytes=extra+retiredDecoders.size()*decoderReservation;
        const auto append=[&](const std::shared_ptr<const AudioPcmChunk>& pcm) {
            if(pcm && seen.insert(pcm.get()).second)bytes+=pcm->samples.capacity()*sizeof(float);
        };
        for(const auto& [_,value]:cache)append(value.pcm);
        for(const auto& [_,entry]:entries) {
            append(entry.clip);append(entry.building);
            for(const auto& buffer:entry.buffers)append(buffer.pcm);
            if(entry.decoder)bytes+=decoderReservation;
        }
        return bytes;
    }
    bool room(std::size_t extra) {
        while(pcmBytes(extra)>pcmBudget) {
            auto oldest=cache.end();
            for(auto at=cache.begin();at!=cache.end();++at)
                if(at->second.pcm.use_count()==1 && (oldest==cache.end() || at->second.access<oldest->second.access))oldest=at;
            if(oldest==cache.end())return false;
            cache.erase(oldest);
        }
        peakBytes=std::max(peakBytes,pcmBytes(extra));return true;
    }
    unsigned streamCount() const {
        return static_cast<unsigned>(std::count_if(entries.begin(),entries.end(),[](const auto& value){return value.second.streaming;}));
    }
    bool playbackPowerBlocked() const {
        std::lock_guard lock(mutex);
        return requestedPower.suspended || requestedPower.suspendGeneration!=appliedPower.suspendGeneration;
    }
    bool ensureOutput() {
        if(outputReady)return true;
        if(!output)output=dependencies.output?dependencies.output(outputSignal):std::make_unique<NativeOutput>(outputSignal);
        backendCode=output?output->initialize():E_OUTOFMEMORY;
        if(SUCCEEDED(backendCode))backendCode=output->masterVolume(muted.load()?0.0f:master.load());
        outputReady=SUCCEEDED(backendCode);
        if(outputReady) {
            masterDirty=false;
            retryAt={};
        } else retryAt=Clock::now()+std::chrono::seconds(2);
        return outputReady;
    }
    HRESULT pauseVoice(Entry& entry) {
        if(entry.userPaused)return S_OK;
        entry.userPaused=true;
        if(!entry.voice)return S_OK;
        const auto code=entry.voice->pause();
        if(SUCCEEDED(code) && !hasPlayingVoice())pausedMasteringVoice=entry.signal;
        return code;
    }
    HRESULT startVoice(Entry& entry) {
        // Stop and cached replay can share a controller pass. A pause can
        // preserve the limiter history only for the same source voice.
        const bool resumeDifferentVoice=pausedMasteringVoice && pausedMasteringVoice->lock()!=entry.signal;
        if(masteringHistoryStale || resumeDifferentVoice) {
            const auto code=output->discardMasteringHistory();
            if(FAILED(code))return code;
            masteringHistoryStale=false;
            pausedMasteringVoice.reset();
        }
        const auto code=entry.voice->start();
        if(SUCCEEDED(code)) {
            pausedMasteringVoice.reset();
            output->idle(false);
        }
        return code;
    }
    std::uint64_t position(const Entry& entry) const {
        auto frame=entry.voiceBaseFrame+(entry.voice?entry.voice->consumedFrames():0);
        const auto length=entry.clip?entry.clip->frames():entry.sourceFrames?entry.sourceFrames:
            entry.metadata.durationSeconds>0 && entry.metadata.durationSeconds<double(std::numeric_limits<std::uint64_t>::max()/audioPcmSampleRate)?
            static_cast<std::uint64_t>(entry.metadata.durationSeconds*audioPcmSampleRate):0;
        if(entry.ticket->options.loop && length)frame%=length;
        return entry.voice?frame:entry.resumeFrame;
    }
    void destroyVoice(Entry& entry) {
        entry.resumeFrame=position(entry);
        entry.voice.reset();entry.signal.reset();entry.buffers.clear();
    }
    void startDecoder(Entry& entry) {
        if(!room(decoderReservation))throw capacityError;
        const auto event=wake;
        entry.decoder=dependencies.decoder?dependencies.decoder(entry.ticket->source,[event]{event->signal();}):
            decodeService->make(entry.ticket->source,[event]{event->signal();});
        if(!entry.decoder)throw E_OUTOFMEMORY;
    }
    void retireDecoder(Entry& entry) {
        if(!entry.decoder)return;
        entry.decoder->cancel();
        if(!entry.decoder->stopped())retiredDecoders.push_back(std::move(entry.decoder));
        entry.decoder.reset();entry.reading=false;
    }
    bool convertToStreaming(Entry& entry) {
        if(!entry.metadata.seekable || streamCount()>=maxStreams)return false;
        entry.building.reset();entry.streaming=true;entry.prepared=false;entry.eof=false;entry.reading=false;
        ++entry.decodeGeneration;entry.seeking=true;
        return entry.decoder->seek(entry.resumeFrame,entry.decodeGeneration);
    }
    bool attachClip(Entry& entry,const Cache& value) {
        retireDecoder(entry);entry.building.reset();
        entry.metadata=value.metadata;entry.clip=value.pcm;entry.opened=true;entry.reading=false;
        entry.eof=true;entry.prepared=true;entry.streaming=false;return true;
    }
    void settleCancelled() {
        for(auto at=entries.begin();at!=entries.end();) {
            const auto current=at++;
            const auto& ticket=*current->second.ticket;
            if(ticket.cancel.load())releaseEntry(current->first,ticket.cancelKind.load(),cancelledError);
        }
    }
    void admit(std::shared_ptr<Ticket> ticket) {
        settleCancelled();
        Entry entry;entry.ticket=std::move(ticket);const auto id=entry.ticket->handle.value;
        if(entry.ticket->cancel.load()){const auto kind=entry.ticket->cancelKind.load();entries.emplace(id,std::move(entry));releaseEntry(id,kind,cancelledError);return;}
        // Requests held on either side of a missed suspend edge keep their
        // admission state even when the worker first sees an already resumed system.
        if(entry.ticket->submittedPower.suspended) {
            entries.emplace(id,std::move(entry));
            releaseEntry(id,AudioResultKind::Failed,HRESULT_FROM_WIN32(ERROR_NOT_READY),L"절전 중에는 새 오디오를 재생할 수 없습니다.");return;
        }
        if(entry.ticket->submittedPower.suspendGeneration!=appliedPower.suspendGeneration) {
            entries.emplace(id,std::move(entry));releaseEntry(id,AudioResultKind::Cancelled,cancelledError);return;
        }
        std::vector<std::uint64_t> victims;
        for(const auto& [otherId,other]:entries)
            if(conflicts(entry.ticket->owner,entry.ticket->options,other.ticket->owner,other.ticket->options))victims.push_back(otherId);
        if(entry.ticket->options.conflict==AudioConflict::IgnoreWhilePlaying && !victims.empty()) {
            entries.emplace(id,std::move(entry));releaseEntry(id,AudioResultKind::Ignored,S_FALSE);return;
        }
        if(entry.ticket->options.conflict==AudioConflict::Replace) {
            for(const auto otherId:victims)if(!entries.at(otherId).started)releaseEntry(otherId,AudioResultKind::Replaced,cancelledError);
            std::set<std::uint64_t> borrowed;
            for(const auto& [_,other]:entries)if(other.borrowed)borrowed.insert(other.borrowed);
            for(const auto otherId:victims) {
                const auto other=entries.find(otherId);
                if(other!=entries.end() && other->second.started && !borrowed.contains(otherId)){entry.borrowed=otherId;break;}
            }
        }
        std::size_t charge=entries.size()+1;
        for(const auto& [_,other]:entries)if(other.borrowed && entries.contains(other.borrowed))--charge;
        if(entry.borrowed && entries.contains(entry.borrowed))--charge;
        entries.emplace(id,std::move(entry));
        auto& current=entries.at(id);
        if(charge>maxPlaybacks){releaseEntry(id,AudioResultKind::Failed,capacityError,L"동시 오디오 재생 한도를 초과했습니다.");return;}
        current.key=pathKey(current.ticket->source);
        if(const auto found=cache.find(current.key);found!=cache.end()) {found->second.access=++access;attachClip(current,found->second);return;}
        try {startDecoder(current);} catch(HRESULT code){releaseEntry(id,AudioResultKind::Failed,code,L"오디오를 준비하지 못했습니다.");}
        catch(...){releaseEntry(id,AudioResultKind::Failed,E_FAIL,L"오디오를 준비하지 못했습니다.");}
    }
    void resetForSeek(Entry& entry,std::uint64_t frame) {
        destroyVoice(entry);entry.resumeFrame=frame;entry.prepared=false;entry.recovering=false;
        if(entry.clip){entry.prepared=true;return;}
        entry.eof=false;entry.reading=false;entry.seeking=true;++entry.decodeGeneration;
        if(!entry.decoder) {entry.opened=false;entry.seeking=false;startDecoder(entry);return;}
        if(!entry.decoder->seek(frame,entry.decodeGeneration))throw E_FAIL;
    }
    void processCommand(Command command) {
        if(command.kind==CommandKind::Play){admit(std::move(command.ticket));return;}
        if(command.kind==CommandKind::Master){masterDirty=true;return;}
        const auto found=entries.find(command.ticket->handle.value);if(found==entries.end())return;
        auto& entry=found->second;
        try {
            HRESULT code=S_OK;
            switch(command.kind) {
            case CommandKind::Pause:code=pauseVoice(entry);break;
            case CommandKind::Resume:entry.userPaused=false;if(entry.voice && !playbackPowerBlocked())code=startVoice(entry);break;
            case CommandKind::Volume:entry.ticket->options.volume=static_cast<float>(command.number);if(entry.voice)code=entry.voice->volume(entry.ticket->options.volume);break;
            case CommandKind::Seek: {
                if((!entry.clip && !entry.metadata.seekable) ||
                    (entry.metadata.durationSeconds>=0 && command.number>entry.metadata.durationSeconds))break;
                const auto frame=static_cast<std::uint64_t>(command.number*audioPcmSampleRate);
                // Build and cache a complete clip from frame zero. Commit applies the requested offset.
                if(entry.recovering || !entry.opened || entry.building)entry.resumeFrame=frame;
                else resetForSeek(entry,frame);
                break;
            }
            default:break;
            }
            if(FAILED(code))releaseEntry(found->first,AudioResultKind::Failed,code,L"오디오 재생 상태를 변경하지 못했습니다.");
        } catch(HRESULT code){releaseEntry(found->first,AudioResultKind::Failed,code,L"오디오 위치를 변경하지 못했습니다.");}
        catch(...){releaseEntry(found->first,AudioResultKind::Failed,E_FAIL,L"오디오 위치를 변경하지 못했습니다.");}
    }
    void decodeEvent(std::uint64_t id,AudioDecodeEvent event) {
        auto found=entries.find(id);if(found==entries.end())return;auto& entry=found->second;
        if(event.kind!=AudioDecodeEventKind::Opened && event.generation!=entry.decodeGeneration)return;
        if(FAILED(event.code)){releaseEntry(id,AudioResultKind::Failed,event.code,L"오디오 디코딩을 완료하지 못했습니다.");return;}
        if(event.kind==AudioDecodeEventKind::Opened) {
            entry.metadata=std::move(event.metadata);entry.opened=true;
            if(entry.metadata.sampleRate!=audioPcmSampleRate || entry.metadata.channels!=audioPcmChannels ||
                !std::isfinite(entry.metadata.durationSeconds) || entry.metadata.durationSeconds < -1) {
                releaseEntry(id,AudioResultKind::Failed,E_INVALIDARG,L"지원하지 않는 오디오 출력 형식입니다.");return;
            }
            entry.streaming=entry.metadata.durationSeconds<0 || entry.metadata.durationSeconds>clipSeconds || entry.resumeFrame>0;
            if(entry.streaming && streamCount()>maxStreams){releaseEntry(id,AudioResultKind::Failed,capacityError,L"긴 오디오 동시 재생 한도를 초과했습니다.");return;}
            if(entry.streaming && entry.ticket->options.loop && !entry.metadata.seekable) {
                releaseEntry(id,AudioResultKind::Failed,E_NOTIMPL,L"이 음원은 반복 재생할 수 없습니다.");return;
            }
            if(!entry.streaming) {
                entry.building=std::make_shared<AudioPcmChunk>();
                const auto predicted=static_cast<std::size_t>(std::ceil(entry.metadata.durationSeconds*audioPcmSampleRate))*audioPcmChannels;
                if(!room(predicted*sizeof(float))){releaseEntry(id,AudioResultKind::Failed,capacityError);return;}
                entry.building->samples.reserve(predicted);
            }
            if(entry.resumeFrame) {
                if(!entry.metadata.seekable){releaseEntry(id,AudioResultKind::Failed,E_NOTIMPL,L"오디오 위치를 복원할 수 없습니다.");return;}
                entry.seeking=true;++entry.decodeGeneration;
                if(!entry.decoder->seek(entry.resumeFrame,entry.decodeGeneration))releaseEntry(id,AudioResultKind::Failed,E_FAIL);
            }
            return;
        }
        if(event.kind==AudioDecodeEventKind::Seeked){entry.seeking=false;entry.eof=false;return;}
        entry.reading=false;
        if(!event.chunk || event.chunk->samples.size()%audioPcmChannels || event.chunk->frames()>audioDecodeChunkFrames ||
            std::any_of(event.chunk->samples.begin(),event.chunk->samples.end(),[](float value){return !std::isfinite(value);})) {
            releaseEntry(id,AudioResultKind::Failed,E_INVALIDARG,L"잘못된 오디오 데이터입니다.");return;
        }
        const auto& chunk=event.chunk;
        if(chunk->firstFrame>std::numeric_limits<std::uint64_t>::max()-chunk->frames()) {releaseEntry(id,AudioResultKind::Failed,E_INVALIDARG);return;}
        if(chunk->endOfStream)entry.sourceFrames=chunk->firstFrame+chunk->frames();
        if(!entry.streaming) {
            const auto oldCapacity=entry.building->samples.capacity();
            const auto needed=entry.building->samples.size()+chunk->samples.size();
            if(needed*sizeof(float)>clipBudget || needed/audioPcmChannels>std::size_t(clipSeconds*audioPcmSampleRate)) {
                if(!convertToStreaming(entry))releaseEntry(id,AudioResultKind::Failed,capacityError,L"오디오 스트리밍을 준비할 수 없습니다.");return;
            }
            // reserve may temporarily retain the old allocation while copying.
            const auto allocation=needed>oldCapacity?needed*sizeof(float):0;
            if(!room(allocation+chunk->samples.capacity()*sizeof(float))){releaseEntry(id,AudioResultKind::Failed,capacityError,L"오디오 메모리 한도를 초과했습니다.");return;}
            if(needed>oldCapacity)entry.building->samples.reserve(needed);
            entry.building->samples.insert(entry.building->samples.end(),chunk->samples.begin(),chunk->samples.end());
            if(chunk->endOfStream) {
                if(entry.building->samples.empty()){releaseEntry(id,AudioResultKind::Failed,E_INVALIDARG,L"음원이 비어 있습니다.");return;}
                entry.building->endOfStream=true;entry.clip=entry.building;entry.building.reset();
                entry.eof=true;entry.prepared=true;cache[entry.key]={entry.clip,entry.metadata,++access};
                retireDecoder(entry);
            }
        } else {
            if(!room(chunk->samples.capacity()*sizeof(float))){releaseEntry(id,AudioResultKind::Failed,capacityError,L"오디오 메모리 한도를 초과했습니다.");return;}
            if(chunk->frames()) {
                entry.buffers.push_back({chunk,0,chunk->frames()});
                if(entry.voice) {
                    const auto code=entry.voice->submit(chunk->samples.data(),chunk->frames(),chunk->endOfStream && !entry.ticket->options.loop,false);
                    if(FAILED(code)){releaseEntry(id,AudioResultKind::Failed,code);return;}
                }
            }
            if(chunk->endOfStream) {
                entry.eof=true;
                if(!entry.voice && entry.buffers.empty() && entry.resumeFrame && (entry.started ||
                    (chunk->firstFrame==entry.resumeFrame && std::floor(entry.metadata.durationSeconds*audioPcmSampleRate)==entry.resumeFrame))) {
                    if(!entry.ticket->options.loop)releaseEntry(id,AudioResultKind::Completed,S_OK);
                    else entry.resumeFrame=0;
                    return;
                }
                if(entry.voice && !entry.ticket->options.loop) {
                    const auto code=entry.voice->finish();
                    if(FAILED(code)){releaseEntry(id,AudioResultKind::Failed,code);return;}
                }
            }
            if(!entry.voice && (entry.buffers.size()>=2 || entry.eof))entry.prepared=true;
        }
    }
    void commit(std::uint64_t id) {
        auto found=entries.find(id);if(found==entries.end())return;auto& entry=found->second;
        if(!entry.prepared || entry.voice || entry.ticket->cancel.load() || playbackPowerBlocked())return;
        if(!ensureOutput()) {
            if(entry.started){entry.recovering=true;return;}
            releaseEntry(id,AudioResultKind::Failed,backendCode,L"오디오 출력 장치를 사용할 수 없습니다.");return;
        }
        std::vector<std::uint64_t> victims;
        if(entry.ticket->options.conflict==AudioConflict::Replace && !entry.started)
            for(const auto& [otherId,other]:entries)if(otherId!=id && conflicts(entry.ticket->owner,entry.ticket->options,other.ticket->owner,other.ticket->options))victims.push_back(otherId);
        unsigned voiceCount{};for(const auto& [_,other]:entries)voiceCount+=other.voice?1:0;
        unsigned removedVoices{};for(const auto otherId:victims)removedVoices+=entries.at(otherId).voice?1:0;
        if(voiceCount-removedVoices>=maxPlaybacks){releaseEntry(id,AudioResultKind::Failed,capacityError);return;}
        // Candidates are decoded before old playback is retired. Source voices
        // can briefly include one stopped candidate, but started voices stay <=32.
        entry.signal=std::make_shared<AudioVoiceSignal>();entry.signal->wake=wake->handle;
        HRESULT code=S_OK;auto candidate=output->createVoice(entry.signal,code);
        if(!candidate || FAILED(code)){entry.signal.reset();releaseEntry(id,AudioResultKind::Failed,FAILED(code)?code:E_FAIL);return;}
        code=candidate->volume(entry.ticket->options.volume);
        if(SUCCEEDED(code) && entry.clip) {
            const auto size=entry.clip->frames();const auto offset=std::min<std::uint64_t>(entry.resumeFrame,size);
            if(offset==size && !entry.ticket->options.loop){candidate.reset();releaseEntry(id,AudioResultKind::Completed,S_OK);return;}
            const auto begin=entry.ticket->options.loop && offset==size?0:static_cast<std::size_t>(offset);
            entry.buffers.push_back({entry.clip,begin,size-begin});
            code=candidate->submit(entry.clip->samples.data()+begin*audioPcmChannels,size-begin,!entry.ticket->options.loop,entry.ticket->options.loop && begin==0);
            if(SUCCEEDED(code) && entry.ticket->options.loop && begin) {
                entry.buffers.push_back({entry.clip,0,size});code=candidate->submit(entry.clip->samples.data(),size,false,true);
            }
        } else if(SUCCEEDED(code)) {
            for(const auto& buffer:entry.buffers) {
                code=candidate->submit(buffer.pcm->samples.data()+buffer.offset*audioPcmChannels,buffer.frames,
                    buffer.pcm->endOfStream && !entry.ticket->options.loop,false);
                if(FAILED(code))break;
            }
        }
        if(SUCCEEDED(code) && entry.eof && !entry.ticket->options.loop)code=candidate->finish();
        if(FAILED(code)){candidate.reset();entry.signal.reset();releaseEntry(id,AudioResultKind::Failed,code);return;}
        if(entry.buffers.empty()){candidate.reset();entry.signal.reset();releaseEntry(id,AudioResultKind::Failed,E_INVALIDARG,L"음원이 비어 있습니다.");return;}
        // A stop can arrive while the output candidate is being prepared.
        if(entry.ticket->cancel.load()) {
            candidate.reset();entry.signal.reset();
            releaseEntry(id,entry.ticket->cancelKind.load(),cancelledError);return;
        }
        if(playbackPowerBlocked()) {
            candidate.reset();entry.signal.reset();
            // Keep the decoded clip and its lease until park settles the entry.
            // Only the prepared voice referred to these cached-clip submissions.
            if(entry.clip)entry.buffers.clear();
            return;
        }
        for(const auto otherId:victims)releaseEntry(otherId,AudioResultKind::Replaced,cancelledError);
        entry.borrowed=0;entry.voiceBaseFrame=entry.resumeFrame;entry.voice=std::move(candidate);entry.prepared=false;entry.recovering=false;
        if(!entry.userPaused)code=startVoice(entry);
        if(FAILED(code)){releaseEntry(id,AudioResultKind::Failed,code);return;}
        if(!entry.started){entry.started=true;emit(entry,AudioResultKind::Started,S_OK);}
    }
    void park(bool deviceLoss,HRESULT code) {
        settleCancelled();
        std::vector<std::uint64_t> ended;
        for(auto& [id,entry]:entries) {
            if(!entry.started || (entry.ticket->options.usage!=AudioUsage::Music && !entry.ticket->options.loop)){ended.push_back(id);continue;}
            if(entry.voice)entry.voice->pause();destroyVoice(entry);
            retireDecoder(entry);
            entry.reading=false;entry.seeking=false;entry.opened=bool(entry.clip);entry.prepared=false;entry.recovering=true;
        }
        for(const auto id:ended)releaseEntry(id,deviceLoss?AudioResultKind::Failed:AudioResultKind::Cancelled,deviceLoss?code:cancelledError);
        outputReady=false;output.reset();masterDirty=true;masteringHistoryStale=false;
        pausedMasteringVoice.reset();
        backendCode=deviceLoss?code:S_OK;
        if(deviceLoss && !entries.empty() && !playbackPowerBlocked())ensureOutput();
    }
    void recover() {
        if(playbackPowerBlocked())return;
        bool waiting=false;for(const auto& [_,entry]:entries)waiting=waiting||entry.recovering;
        if(!waiting || (!outputReady && Clock::now()<retryAt))return;
        if(!ensureOutput() || playbackPowerBlocked())return;
        std::vector<std::uint64_t> ids;for(const auto& [id,entry]:entries)if(entry.recovering)ids.push_back(id);
        for(const auto id:ids) {
            auto& entry=entries.at(id);entry.recovering=false;
            if(entry.clip){entry.prepared=true;continue;}
            try {entry.opened=false;entry.eof=false;startDecoder(entry);}catch(HRESULT code){releaseEntry(id,AudioResultKind::Failed,code);}
            catch(...){releaseEntry(id,AudioResultKind::Failed,E_FAIL);}
        }
    }
    void progress() {
        std::erase_if(retiredDecoders,[](const auto& value){return value->stopped();});
        std::vector<std::uint64_t> ids;for(const auto& [id,_]:entries)ids.push_back(id);
        for(const auto id:ids) {
            auto at=entries.find(id);if(at==entries.end())continue;
            if(at->second.ticket->cancel.load()){releaseEntry(id,at->second.ticket->cancelKind.load(),cancelledError);continue;}
            if(at->second.recovering)continue;
            if(!at->second.started && !at->second.prepared && !at->second.streaming)
                if(const auto cached=cache.find(at->second.key);cached!=cache.end()){cached->second.access=++access;attachClip(at->second,cached->second);}
            if(at->second.decoder) {
                for(unsigned batch=0;batch<4;++batch) {
                    auto event=at->second.decoder->take();if(!event)break;
                    decodeEvent(id,std::move(*event));at=entries.find(id);if(at==entries.end())break;
                    if(!at->second.decoder)break;
                }
            }
            at=entries.find(id);if(at==entries.end())continue;auto& entry=at->second;
            if(entry.signal) {
                const auto error=entry.signal->error.load();if(FAILED(error)){releaseEntry(id,AudioResultKind::Failed,error);continue;}
                auto completed=entry.signal->completedBuffers.exchange(0);
                while(completed-- && !entry.buffers.empty())entry.buffers.pop_front();
                if(!entry.ticket->options.loop && entry.eof && entry.buffers.empty() && entry.signal->ended.load(std::memory_order_acquire)) {
                    releaseEntry(id,AudioResultKind::Completed,S_OK);continue;
                }
            }
            if(entry.prepared) {
                commit(id);at=entries.find(id);
                if(at==entries.end() || at->second.prepared)continue;
            }
            auto& current=at->second;
            if(current.decoder && current.opened && !current.reading && !current.seeking && !current.recovering) {
                if(current.eof && current.ticket->options.loop && current.streaming) {
                    current.eof=false;current.seeking=true;++current.decodeGeneration;
                    if(!current.metadata.seekable || !current.decoder->seek(0,current.decodeGeneration)){releaseEntry(id,AudioResultKind::Failed,E_NOTIMPL,L"이 음원은 반복 재생할 수 없습니다.");continue;}
                } else if(!current.eof && (!current.streaming || current.buffers.size()<3)) {
                    if(!room(chunkBytes)){releaseEntry(id,AudioResultKind::Failed,capacityError);continue;}
                    if(!current.decoder->read(current.decodeGeneration)){releaseEntry(id,AudioResultKind::Failed,E_FAIL);continue;}
                    current.reading=true;
                }
            }
        }
    }
    void publish() {
        AudioRuntimeSnapshot snapshot;snapshot.pcmBytes=pcmBytes();snapshot.peakPcmBytes=std::max(peakBytes,snapshot.pcmBytes);
        peakBytes=snapshot.peakPcmBytes;
        for(const auto& [_,value]:cache)snapshot.cacheBytes+=value.pcm->samples.capacity()*sizeof(float);
        snapshot.backendCode=backendCode;snapshot.outputReady=outputReady;snapshot.stopped=false;
        bool playing=false;
        const bool suspended=playbackPowerBlocked();
        for(const auto& [_,entry]:entries) {
            const auto state=entry.recovering || (entry.started && !entry.voice)?AudioPlaybackState::Recovering:!entry.started?AudioPlaybackState::Preparing:
                entry.userPaused || suspended?AudioPlaybackState::Paused:AudioPlaybackState::Playing;
            snapshot.playbacks.push_back({entry.ticket->handle,entry.ticket->owner,state,double(position(entry))/audioPcmSampleRate,
                entry.metadata.durationSeconds,entry.ticket->options.loop,entry.streaming,entry.metadata.seekable || bool(entry.clip)});
            snapshot.streams+=entry.streaming?1:0;snapshot.sourceVoices+=entry.voice?1:0;
            playing=playing||(entry.voice && !entry.userPaused && !suspended);
        }
        if(outputReady) {
            if(masterDirty || gainDirty.exchange(false)){const auto code=output->masterVolume(muted.load()?0.0f:master.load());if(FAILED(code)){outputSignal->error.store(code);wake->signal();}masterDirty=false;}
            output->idle(!playing);
        }
        {std::lock_guard lock(mutex);snapshot.pendingCommands=commands.size();published=std::move(snapshot);}
    }
    void run() noexcept {
        const auto com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
        try {
            if(FAILED(com))throw com;
            if(!dependencies.decoder)decodeService=std::make_unique<AudioDecodeService>();
            while(!stopping.load()) {
                std::deque<Command> batch;
                PowerRequest power;
                {std::lock_guard lock(mutex);batch.swap(commands);power=requestedPower;}
                if(stopping.load())break;
                const bool parkNeeded=power.suspendGeneration!=appliedPower.suspendGeneration;
                const bool resumed=appliedPower.suspended && !power.suspended;
                appliedPower=power;
                if(parkNeeded)park(false,S_OK);
                if(resumed || (parkNeeded && !power.suspended))retryAt={};
                for(auto& command:batch) {
                    if(stopping.load())break;
                    processCommand(std::move(command));
                }
                const auto critical=outputSignal->error.exchange(S_OK);
                if(FAILED(critical))park(true,critical);
                if(outputSignal->deviceChanged.exchange(false)) {
                    retryAt={};
                    if(outputReady && !output->defaultDeviceAvailable())park(true,unavailableError);
                }
                recover();progress();publish();
                DWORD wait=INFINITE;
                if(!appliedPower.suspended && std::any_of(entries.begin(),entries.end(),[](const auto& value){return value.second.recovering;})) {
                    const auto remaining=std::chrono::duration_cast<std::chrono::milliseconds>(retryAt-Clock::now()).count();
                    wait=static_cast<DWORD>(std::clamp<std::int64_t>(remaining,1,2000));
                }
                WaitForSingleObject(wake->handle,wait);
            }
        } catch(HRESULT code){backendCode=code;}
        catch(...){backendCode=E_FAIL;}
        stopping=true;
        // Commands accepted but not admitted still receive a terminal result.
        std::deque<Command> remaining;
        {std::lock_guard lock(mutex);remaining.swap(commands);}
        // Also covers an exception halfway through a swapped command batch.
        std::vector<std::shared_ptr<Ticket>> abandoned;
        {std::lock_guard lock(mutex);for(const auto& [id,ticket]:tickets)if(!entries.contains(id))abandoned.push_back(ticket);}
        for(auto& ticket:abandoned) {Entry entry;entry.ticket=std::move(ticket);entries.emplace(entry.ticket->handle.value,std::move(entry));}
        while(!entries.empty())releaseEntry(entries.begin()->first,AudioResultKind::Cancelled,cancelledError);
        output.reset();outputReady=false;cache.clear();
        if(decodeService){decodeService->stop();decodeService.reset();}
        while(std::any_of(retiredDecoders.begin(),retiredDecoders.end(),[](const auto& value){return !value->stopped();}))
            WaitForSingleObject(wake->handle,1000);
        retiredDecoders.clear();
        if(SUCCEEDED(com))CoUninitialize();
        {std::lock_guard lock(mutex);published={};published.stopped=true;published.backendCode=backendCode;}
        finished=true;notify(true);
    }
    bool command(AudioPlaybackHandle handle,CommandKind kind,double value=0) {
        std::lock_guard lock(mutex);
        if(stopping.load() || handle.system!=system || commands.size()>=maxCommands)return false;
        const auto found=tickets.find(handle.value);if(found==tickets.end() || found->second->cancel.load())return false;
        commands.push_back({kind,found->second,value});wake->signal();return true;
    }
    template<class Match> void cancel(Match match) {
        {std::lock_guard lock(mutex);for(auto& [_,ticket]:tickets)if(match(*ticket))ticket->cancel=true;}
        wake->signal();
    }
};

AudioSystem::AudioSystem():AudioSystem(Dependencies{}){}
AudioSystem::AudioSystem(Dependencies dependencies):impl_(std::make_shared<Impl>(std::move(dependencies))){}
AudioSystem::~AudioSystem(){requestStop();if(impl_->thread.joinable())impl_->thread.join();}
void AudioSystem::bind(HWND window,UINT resultMessage,UINT stoppedMessage) {
    std::lock_guard lock(impl_->mutex);impl_->window=window;impl_->resultMessage=resultMessage;impl_->stoppedMessage=stoppedMessage;
}
AudioSubmitResult AudioSystem::play(AudioOwner owner,std::filesystem::path source,AudioPlayOptions options) {
    if(owner.sceneId.empty() || owner.sceneId.size()>128 || !owner.objectId || source.empty() || !source.is_absolute() ||
        source.wstring().find(L'\0')!=std::wstring::npos || options.exclusiveGroup.size()>128 || !validVolume(options.volume) ||
        static_cast<unsigned>(options.usage)>static_cast<unsigned>(AudioUsage::Music) ||
        static_cast<unsigned>(options.conflict)>static_cast<unsigned>(AudioConflict::IgnoreWhilePlaying) ||
        (!options.exclusiveGroup.empty() && options.conflict!=AudioConflict::Replace))return {E_INVALIDARG,{}};
    std::lock_guard lock(impl_->mutex);
    if(impl_->stopping.load())return {HRESULT_FROM_WIN32(ERROR_SHUTDOWN_IN_PROGRESS),{}};
    if(impl_->commands.size()>=maxCommands || impl_->resultCredits>510)return {capacityError,{}};
    if(!impl_->nextHandle)return {HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW),{}};
    try {impl_->launchLocked();}catch(HRESULT code){return {code,{}};}catch(...){return {E_FAIL,{}};}
    auto ticket=std::make_shared<Impl::Ticket>();ticket->owner=std::move(owner);ticket->source=std::move(source);ticket->options=std::move(options);
    ticket->handle={impl_->nextHandle,impl_->system};
    ticket->submittedPower=impl_->requestedPower;
    const auto admitted=impl_->tickets.emplace(ticket->handle.value,ticket).first;
    try {impl_->commands.push_back({Impl::CommandKind::Play,ticket});}
    catch (...) {impl_->tickets.erase(admitted);throw;}
    // Reserve results and consume identity only after both publication owners exist.
    ++impl_->nextHandle;impl_->resultCredits+=2;impl_->wake->signal();
    return {S_OK,ticket->handle};
}
AudioSubmitResult AudioSystem::playPlaylist(AudioOwner owner,std::span<const std::wstring> tracks,AudioPlayOptions options) {
    if (tracks.empty() || tracks.size()>256) return {E_INVALIDARG,{}};
    for (const auto& track:tracks)
        if (track.empty() || track.find(L'\0')!=std::wstring::npos || !std::filesystem::path(track).is_absolute()) return {E_INVALIDARG,{}};
    std::filesystem::path selected;
    {
        std::lock_guard lock(impl_->mutex);
        if (impl_->stopping.load()) return {HRESULT_FROM_WIN32(ERROR_SHUTDOWN_IN_PROGRESS),{}};
        selected=tracks[std::uniform_int_distribution<std::size_t>(0,tracks.size()-1)(impl_->playlistRandom)];
    }
    // Selection owns its path before the caller's immutable definition can be released.
    return play(std::move(owner),std::move(selected),std::move(options));
}
bool AudioSystem::pause(AudioPlaybackHandle handle){return impl_->command(handle,Impl::CommandKind::Pause);}
bool AudioSystem::resume(AudioPlaybackHandle handle){return impl_->command(handle,Impl::CommandKind::Resume);}
bool AudioSystem::seek(AudioPlaybackHandle handle,double seconds) {
    if(!std::isfinite(seconds) || seconds<0 || seconds>double(std::numeric_limits<std::uint64_t>::max()/audioPcmSampleRate))return false;
    {
        std::lock_guard lock(impl_->mutex);
        const auto found=std::find_if(impl_->published.playbacks.begin(),impl_->published.playbacks.end(),[&](const auto& value){return value.handle==handle;});
        if(found==impl_->published.playbacks.end() || !found->seekable || (found->durationSeconds>=0 && seconds>found->durationSeconds))return false;
    }
    return impl_->command(handle,Impl::CommandKind::Seek,seconds);
}
bool AudioSystem::setVolume(AudioPlaybackHandle handle,float volume){return validVolume(volume) && impl_->command(handle,Impl::CommandKind::Volume,volume);}
bool AudioSystem::setMasterVolume(float volume) {
    if(!validVolume(volume) || impl_->stopping.load())return false;impl_->master=volume;impl_->gainDirty=true;
    impl_->wake->signal();return true;
}
void AudioSystem::setMuted(bool value){impl_->muted=value;impl_->gainDirty=true;impl_->wake->signal();}
void AudioSystem::stop(AudioPlaybackHandle handle){impl_->cancel([&](const auto& ticket){return ticket.handle==handle;});}
void AudioSystem::stopOwner(const AudioOwner& owner){impl_->cancel([&](const auto& ticket){return ticket.owner==owner;});}
void AudioSystem::stopObject(const std::string& scene,std::uint64_t epoch,std::uint64_t id){impl_->cancel([&](const auto& ticket){return ticket.owner.sceneId==scene && ticket.owner.sceneEpoch==epoch && ticket.owner.objectId==id;});}
void AudioSystem::stopAll(){impl_->cancel([](const auto&){return true;});}
void AudioSystem::suspend() {
    {
        std::lock_guard lock(impl_->mutex);
        if(!impl_->requestedPower.suspended)++impl_->requestedPower.suspendGeneration;
        impl_->requestedPower.suspended=true;
    }
    impl_->wake->signal();
}
void AudioSystem::resumeFromSuspend() {
    {std::lock_guard lock(impl_->mutex);impl_->requestedPower.suspended=false;}
    impl_->wake->signal();
}
void AudioSystem::requestStop() noexcept {impl_->stopping=true;impl_->wake->signal();if(!impl_->launched)impl_->finished=true;}
bool AudioSystem::stopped() const noexcept{return impl_->finished.load();}
std::optional<AudioResult> AudioSystem::takeResult() {
    std::lock_guard lock(impl_->mutex);if(impl_->results.empty())return {};
    auto result=std::move(impl_->results.front());impl_->results.pop_front();if(impl_->resultCredits)--impl_->resultCredits;return result;
}
AudioRuntimeSnapshot AudioSystem::snapshot() const {std::lock_guard lock(impl_->mutex);return impl_->published;}

} // namespace hud
