#include "audio_decode.hpp"
#include "native/audio_assets.hpp"
#include "native/profile_transaction.hpp"

#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <propvarutil.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <limits>
#include <map>
#include <mutex>
#include <thread>
#include <utility>

namespace hud {
namespace {
using Microsoft::WRL::ComPtr;
using Path=std::filesystem::path;
constexpr DWORD firstAudio=static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM);
constexpr DWORD allStreams=static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS);
constexpr DWORD mediaSource=static_cast<DWORD>(MF_SOURCE_READER_MEDIASOURCE);
void checked(HRESULT code) { if (FAILED(code)) throw code; }
void require(bool condition) { if (!condition) throw E_INVALIDARG; }
void canceled(std::stop_token stop) {
    profileCancellationPoint();
    if (stop.stop_requested()) throw HRESULT_FROM_WIN32(ERROR_CANCELLED);
}

// Only these function addresses are resolved at runtime. No MF DLL is an
// executable import, allowing a saved scene to load on Windows N unchanged.
class MfRuntime {
public:
    MfRuntime() {
        const auto code=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
        checked(code);com_=true;
        try {
            platform_=LoadLibraryExW(L"mfplat.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
            if (!platform_) throw HRESULT_FROM_WIN32(GetLastError());
            readwrite_=LoadLibraryExW(L"mfreadwrite.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
            if (!readwrite_) throw HRESULT_FROM_WIN32(GetLastError());
            startup=resolve<decltype(startup)>(platform_,"MFStartup");
            shutdown=resolve<decltype(shutdown)>(platform_,"MFShutdown");
            createFile=resolve<decltype(createFile)>(platform_,"MFCreateFile");
            createType=resolve<decltype(createType)>(platform_,"MFCreateMediaType");
            createReader=resolve<decltype(createReader)>(readwrite_,"MFCreateSourceReaderFromByteStream");
            checked(startup(MF_VERSION,MFSTARTUP_NOSOCKET));started_=true;
        } catch (...) { release();throw; }
    }
    ~MfRuntime() { release(); }
    MfRuntime(const MfRuntime&)=delete;
    MfRuntime& operator=(const MfRuntime&)=delete;
    decltype(&MFStartup) startup{};
    decltype(&MFShutdown) shutdown{};
    decltype(&MFCreateFile) createFile{};
    decltype(&MFCreateMediaType) createType{};
    decltype(&MFCreateSourceReaderFromByteStream) createReader{};
private:
    template<class T> static T resolve(HMODULE module,const char* name) {
        const auto value=GetProcAddress(module,name);
        if (!value) throw HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
        return reinterpret_cast<T>(value);
    }
    void release() noexcept {
        if (started_ && shutdown) shutdown();started_=false;
        if (readwrite_) FreeLibrary(readwrite_);readwrite_=nullptr;
        if (platform_) FreeLibrary(platform_);platform_=nullptr;
        if (com_) CoUninitialize();com_=false;
    }
    HMODULE platform_{},readwrite_{};
    bool started_{},com_{};
};

bool acceptedType(const Path& path,REFGUID type) {
    const auto extension=canonicalAudioExtension(path);
    if (extension==L".wav") return type==MFAudioFormat_PCM || type==MFAudioFormat_Float;
    if (extension==L".mp3") return type==MFAudioFormat_MP3;
    if (extension==L".flac") return type==MFAudioFormat_FLAC;
    if (extension==L".aac" || extension==L".m4a") return type==MFAudioFormat_AAC || type==MFAudioFormat_ADTS;
    return false;
}

class NativeReader {
public:
    NativeReader(MfRuntime& runtime,const Path& path) {
        require(path.is_absolute() && supportedAudioExtension(path));
        const auto source=profileReadPath(path);
        const auto attributes=GetFileAttributesW(profile_detail::ioPath(source).c_str());
        if (attributes==INVALID_FILE_ATTRIBUTES) throw HRESULT_FROM_WIN32(GetLastError());
        require(!(attributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)));
        metadata_.storageLease=leaseAudioAsset(path);
        checked(runtime.createFile(MF_ACCESSMODE_READ,MF_OPENMODE_FAIL_IF_NOT_EXIST,MF_FILEFLAGS_NONE,
            profile_detail::ioPath(source).c_str(),&stream_));
        checked(runtime.createReader(stream_.Get(),nullptr,&reader_));
        checked(reader_->SetStreamSelection(allStreams,FALSE));
        ComPtr<IMFMediaType> native;
        checked(reader_->GetNativeMediaType(firstAudio,0,&native));
        GUID major{},subtype{};
        checked(native->GetGUID(MF_MT_MAJOR_TYPE,&major));checked(native->GetGUID(MF_MT_SUBTYPE,&subtype));
        if (major!=MFMediaType_Audio || !acceptedType(path,subtype)) throw MF_E_INVALIDMEDIATYPE;
        ComPtr<IMFMediaType> output;
        checked(runtime.createType(&output));
        checked(output->SetGUID(MF_MT_MAJOR_TYPE,MFMediaType_Audio));
        checked(output->SetGUID(MF_MT_SUBTYPE,MFAudioFormat_Float));
        checked(output->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS,audioPcmChannels));
        checked(output->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND,audioPcmSampleRate));
        checked(output->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE,32));
        checked(output->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT,audioPcmChannels*sizeof(float)));
        checked(output->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND,audioPcmSampleRate*audioPcmChannels*sizeof(float)));
        checked(output->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT,TRUE));
        checked(reader_->SetCurrentMediaType(firstAudio,nullptr,output.Get()));
        checked(reader_->SetStreamSelection(firstAudio,TRUE));
        validateOutput();
        PROPVARIANT duration{};
        if (SUCCEEDED(reader_->GetPresentationAttribute(mediaSource,MF_PD_DURATION,&duration)) && duration.vt==VT_UI8)
            metadata_.durationSeconds=static_cast<double>(duration.uhVal.QuadPart)/10000000.0;
        PropVariantClear(&duration);
        DWORD capabilities{};
        metadata_.seekable=SUCCEEDED(stream_->GetCapabilities(&capabilities)) && (capabilities&MFBYTESTREAM_IS_SEEKABLE);
        PROPVARIANT characteristics{};
        if (SUCCEEDED(reader_->GetPresentationAttribute(mediaSource,
            MF_SOURCE_READER_MEDIASOURCE_CHARACTERISTICS,&characteristics)) && characteristics.vt==VT_UI4)
            metadata_.seekable=metadata_.seekable && (characteristics.ulVal&MFMEDIASOURCE_CAN_SEEK);
        PropVariantClear(&characteristics);
    }
    const AudioMetadata& metadata() const noexcept { return metadata_; }

    std::shared_ptr<const AudioPcmChunk> read(const std::atomic<bool>* cancel=nullptr) {
        auto result=std::make_shared<AudioPcmChunk>();
        result->samples.reserve(audioDecodeChunkFrames*audioPcmChannels);
        bool first=true;
        unsigned emptySamples{};
        while (result->frames()<audioDecodeChunkFrames) {
            if (cancel && cancel->load(std::memory_order_acquire)) throw HRESULT_FROM_WIN32(ERROR_CANCELLED);
            if (pendingAt_<pendingSize_) {
                const auto offset=pendingAt_/audioPcmChannels;
                if (first) { result->firstFrame=pendingFirst_+offset;first=false; }
                const auto count=std::min(pendingSize_-pendingAt_,
                    (audioDecodeChunkFrames-result->frames())*audioPcmChannels);
                result->samples.insert(result->samples.end(),pending_.get()+pendingAt_,pending_.get()+pendingAt_+count);
                pendingAt_+=count;
                if (pendingAt_==pendingSize_) {pendingSize_=0;pendingAt_=0;}
                continue;
            }
            if (eof_) {result->endOfStream=true;break;}
            DWORD actual{},flags{};LONGLONG timestamp{};ComPtr<IMFSample> sample;
            checked(reader_->ReadSample(firstAudio,0,&actual,&flags,&timestamp,&sample));
            if (flags&MF_SOURCE_READERF_ERROR) throw MF_E_INVALID_STREAM_DATA;
            if (flags&MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) validateOutput();
            if (flags&MF_SOURCE_READERF_ENDOFSTREAM) eof_=true;
            if (!sample) {
                if (++emptySamples>256) throw MF_E_INVALID_STREAM_DATA;
                continue;
            }
            DWORD total{};checked(sample->GetTotalLength(&total));
            // A single decoded sample is bounded before converting/copying it.
            if (total>audioDecodeMaxSampleBytes || total%(audioPcmChannels*sizeof(float))) throw MF_E_INVALID_STREAM_DATA;
            if (!total) {if (++emptySamples>256) throw MF_E_INVALID_STREAM_DATA;continue;}
            emptySamples=0;
            ComPtr<IMFMediaBuffer> buffer;checked(sample->ConvertToContiguousBuffer(&buffer));
            BYTE* bytes{};DWORD length{};
            checked(buffer->Lock(&bytes,nullptr,&length));
            struct Unlock {IMFMediaBuffer* value;~Unlock(){value->Unlock();}} unlock{buffer.Get()};
            require(length==total);
            pendingSize_=length/sizeof(float);
            std::memcpy(pending_.get(),bytes,length);
            for (std::size_t index=0;index<pendingSize_;++index)
                if (!std::isfinite(pending_[index])) throw MF_E_INVALID_STREAM_DATA;
            const long double frameTime=static_cast<long double>(timestamp)*audioPcmSampleRate/10000000.0L;
            const auto timestampFrame=frameTime<0?std::int64_t(std::ceil(frameTime)):std::int64_t(std::llround(frameTime));
            // Source Reader seeks can return decoder preroll. Discard everything
            // before the requested sample rather than exposing it to playback.
            std::uint64_t skip{};
            if (timestampFrame<0) {
                const auto prefix=std::min<std::uint64_t>(pendingSize_/audioPcmChannels,
                    static_cast<std::uint64_t>(-(timestampFrame+1))+1);
                const auto samples=static_cast<std::size_t>(prefix)*audioPcmChannels;
                pendingSize_-=samples;
                std::memmove(pending_.get(),pending_.get()+samples,pendingSize_*sizeof(float));
            }
            const auto positive=timestampFrame>0?static_cast<std::uint64_t>(timestampFrame):0;
            if (trimFrame_>positive) skip=std::min<std::uint64_t>(pendingSize_/audioPcmChannels,trimFrame_-positive);
            pendingAt_=static_cast<std::size_t>(skip)*audioPcmChannels;
            pendingFirst_=positive;
            if (pendingAt_==pendingSize_) {pendingSize_=0;pendingAt_=0;continue;}
            trimFrame_=0;
            nextFrame_=pendingFirst_+pendingSize_/audioPcmChannels;
        }
        if (first) result->firstFrame=nextFrame_;
        // EOF belongs to the last real chunk as well as an empty terminal read.
        if (eof_ && pendingSize_==0) result->endOfStream=true;
        return result;
    }

    void seek(std::uint64_t frame) {
        if (!metadata_.seekable) throw MF_E_INVALIDREQUEST;
        const auto ticks=static_cast<long double>(frame)*10000000.0L/audioPcmSampleRate;
        if (ticks>static_cast<long double>(std::numeric_limits<LONGLONG>::max())) throw E_INVALIDARG;
        PROPVARIANT position{};position.vt=VT_I8;position.hVal.QuadPart=static_cast<LONGLONG>(ticks);
        checked(reader_->Flush(firstAudio));
        checked(reader_->SetCurrentPosition(GUID_NULL,position));
        pendingSize_=0;pendingAt_=0;eof_=false;trimFrame_=frame;nextFrame_=frame;
    }
private:
    void validateOutput() {
        ComPtr<IMFMediaType> output;checked(reader_->GetCurrentMediaType(firstAudio,&output));
        GUID subtype{};UINT32 rate{},channels{},bits{};
        checked(output->GetGUID(MF_MT_SUBTYPE,&subtype));
        checked(output->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND,&rate));
        checked(output->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS,&channels));
        checked(output->GetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE,&bits));
        if (subtype!=MFAudioFormat_Float || rate!=audioPcmSampleRate || channels!=audioPcmChannels || bits!=32)
            throw MF_E_INVALIDMEDIATYPE;
    }
    AudioMetadata metadata_;
    ComPtr<IMFByteStream> stream_;
    ComPtr<IMFSourceReader> reader_;
    std::unique_ptr<float[]> pending_{new float[audioDecodeMaxSampleBytes/sizeof(float)]};
    std::size_t pendingSize_{},pendingAt_{};
    std::uint64_t pendingFirst_{},nextFrame_{},trimFrame_{};
    bool eof_{};
};

enum class DecodeWork { Open,Read,Seek,Close };
struct DecodeState {
    std::mutex mutex;
    std::atomic<bool> canceled{};
    std::atomic<bool> stopped{};
    std::atomic<bool> attached{};
    Path path;
    std::shared_ptr<AudioDecodeWake> wake;
    std::optional<AudioDecodeEvent> event;
    std::unique_ptr<NativeReader> reader; // Only a pool worker touches this owner.
    AudioMetadata metadata;
    std::uint64_t epoch{},generation{},seekFrame{};
    bool busy{true},opened{},openAcknowledged{},readOutstanding{},seekPending{};
    DecodeWork work{DecodeWork::Open};
};

class DecodePool final {
public:
    DecodePool() {
        try {
            for (auto& thread:threads_) thread=std::thread([this]{run();});
        } catch (...) {
            stop();for (auto& thread:threads_) if (thread.joinable()) thread.join();throw;
        }
    }
    ~DecodePool() {stop();for(auto& thread:threads_) if(thread.joinable()) thread.join();}
    bool attach(const std::shared_ptr<DecodeState>& state) {
        std::lock_guard lock(mutex_);
        if (closing_ || states_.size()>=64 || queueCount_==queue_.size()) return false;
        states_.emplace(state.get(),state);state->attached.store(true);push(state);ready_.notify_one();return true;
    }
    bool enqueue(const std::shared_ptr<DecodeState>& state) {
        std::lock_guard lock(mutex_);
        if (closing_ && !state->canceled.load()) return false;
        if (queueCount_==queue_.size()) return false;
        push(state);ready_.notify_one();return true;
    }
    void close(const std::shared_ptr<DecodeState>& state) noexcept {
        bool enqueueClose{};
        {
            std::lock_guard lock(state->mutex);
            state->canceled.store(true,std::memory_order_release);++state->epoch;
            state->event.reset();state->seekPending=false;
            if (!state->attached.load()) {state->stopped.store(true);state->wake={};return;}
            if (!state->busy) {state->busy=true;state->work=DecodeWork::Close;enqueueClose=true;}
        }
        if (enqueueClose) enqueue(state);
    }
    void stop() noexcept {
        std::array<std::shared_ptr<DecodeState>,64> states;std::size_t count{};
        {
            std::lock_guard lock(mutex_);
            if (closing_) return;
            closing_=true;
            for (const auto& [_,state]:states_) states[count++]=state;
        }
        for (std::size_t index=0;index<count;++index) close(states[index]);
        {std::lock_guard lock(mutex_);stopping_=true;}
        ready_.notify_all();
    }
private:
    void push(const std::shared_ptr<DecodeState>& state) noexcept {
        queue_[(queueHead_+queueCount_)%queue_.size()]=state;++queueCount_;
    }
    void run() noexcept {
        std::unique_ptr<MfRuntime> runtime;HRESULT startupCode{S_OK};
        try {runtime=std::make_unique<MfRuntime>();}
        catch(HRESULT code){startupCode=code;}
        catch(...){startupCode=E_FAIL;}
        for (;;) {
            std::shared_ptr<DecodeState> state;
            {
                std::unique_lock lock(mutex_);
                ready_.wait(lock,[&]{return stopping_ || queueCount_;});
                if (!queueCount_) return;
                state=std::move(queue_[queueHead_]);queueHead_=(queueHead_+1)%queue_.size();--queueCount_;
            }
            execute(state,runtime.get(),startupCode);
        }
    }
    void execute(const std::shared_ptr<DecodeState>& state,MfRuntime* runtime,HRESULT startupCode) noexcept {
        DecodeWork work;std::uint64_t epoch{},generation{},frame{};
        {
            std::lock_guard lock(state->mutex);
            if (state->seekPending && state->work!=DecodeWork::Open) {
                state->work=DecodeWork::Seek;state->seekPending=false;
            }
            work=state->work;epoch=state->epoch;generation=state->generation;frame=state->seekFrame;
        }
        AudioDecodeEvent event;event.generation=generation;
        event.kind=work==DecodeWork::Open?AudioDecodeEventKind::Opened:
            work==DecodeWork::Seek?AudioDecodeEventKind::Seeked:AudioDecodeEventKind::Chunk;
        bool closeNow=work==DecodeWork::Close || state->canceled.load(std::memory_order_acquire);
        if (!closeNow) {
            try {
                checked(startupCode);require(runtime!=nullptr);
                if (work==DecodeWork::Open) {
                    state->reader=std::make_unique<NativeReader>(*runtime,state->path);
                    event.metadata=state->reader->metadata();
                } else if (work==DecodeWork::Read) {
                    require(state->reader!=nullptr);event.chunk=state->reader->read(&state->canceled);
                } else if (work==DecodeWork::Seek) {
                    require(state->reader!=nullptr);state->reader->seek(frame);
                }
            } catch(HRESULT code){event.code=code;}
              catch(const std::bad_alloc&){event.code=E_OUTOFMEMORY;}
              catch(...){event.code=E_FAIL;}
        }
        std::shared_ptr<AudioDecodeWake> wake;bool again{};
        {
            std::lock_guard lock(state->mutex);
            closeNow=closeNow || state->canceled.load(std::memory_order_acquire);
            if (!closeNow && epoch==state->epoch) {
                if (work==DecodeWork::Open && SUCCEEDED(event.code)) {
                    state->opened=true;state->metadata=event.metadata;
                }
                event.metadata=state->metadata;
                state->event=std::move(event);
                wake=state->wake;
            }
            state->busy=closeNow;
            if (!closeNow && state->seekPending) {
                state->seekPending=false;state->work=DecodeWork::Seek;state->busy=true;again=true;
            }
        }
        if (closeNow) {
            state->reader.reset();state->metadata.storageLease.reset();
            {
                std::lock_guard lock(state->mutex);wake=std::move(state->wake);
                state->stopped.store(true,std::memory_order_release);
            }
            std::lock_guard lock(mutex_);states_.erase(state.get());
        } else if (again && !enqueue(state)) {
            {std::lock_guard lock(state->mutex);state->busy=false;}
            close(state);
        }
        if (wake && *wake) {try{(*wake)();}catch(...){}}
    }
    std::mutex mutex_;
    std::condition_variable ready_;
    std::array<std::shared_ptr<DecodeState>,128> queue_;
    std::size_t queueHead_{},queueCount_{};
    std::map<DecodeState*,std::shared_ptr<DecodeState>> states_;
    std::array<std::thread,2> threads_;
    bool closing_{},stopping_{};
};

class Decoder final:public IAudioDecoder {
public:
    Decoder(std::weak_ptr<DecodePool> pool,std::shared_ptr<DecodeState> state):pool_(std::move(pool)),state_(std::move(state)){}
    ~Decoder() override {cancel();}
    bool read(std::uint64_t generation) override {
        const auto pool=pool_.lock();if(!pool)return false;
        {
            std::lock_guard lock(state_->mutex);
            if (state_->canceled.load() || !state_->opened || !state_->openAcknowledged ||
                state_->busy || state_->readOutstanding || state_->event.has_value()) return false;
            state_->generation=generation;state_->busy=true;state_->readOutstanding=true;state_->work=DecodeWork::Read;
        }
        if(pool->enqueue(state_))return true;
        {std::lock_guard lock(state_->mutex);state_->busy=false;}
        pool->close(state_);return false;
    }
    bool seek(std::uint64_t frame,std::uint64_t generation) override {
        const auto pool=pool_.lock();if(!pool)return false;
        bool enqueue{};
        {
            std::lock_guard lock(state_->mutex);
            if (state_->canceled.load() || !state_->opened || !state_->openAcknowledged) return false;
            ++state_->epoch;state_->generation=generation;state_->seekFrame=frame;
            state_->event.reset();state_->readOutstanding=false;
            if (state_->busy) state_->seekPending=true;
            else {state_->work=DecodeWork::Seek;state_->busy=true;enqueue=true;}
        }
        if (!enqueue || pool->enqueue(state_)) return true;
        {std::lock_guard lock(state_->mutex);state_->busy=false;}
        pool->close(state_);return false;
    }
    void cancel() noexcept override {
        if (const auto pool=pool_.lock()) pool->close(state_);
        else {state_->canceled.store(true);std::lock_guard lock(state_->mutex);state_->event.reset();
            if(!state_->attached.load()){state_->stopped.store(true);state_->wake={};}}
    }
    bool stopped() const noexcept override {return state_->stopped.load(std::memory_order_acquire);}
    std::optional<AudioDecodeEvent> take() override {
        std::lock_guard lock(state_->mutex);
        if (!state_->event) return {};
        auto event=std::move(*state_->event);state_->event.reset();
        if (event.kind==AudioDecodeEventKind::Opened) state_->openAcknowledged=true;
        if (event.kind==AudioDecodeEventKind::Chunk) state_->readOutstanding=false;
        return event;
    }
private:
    std::weak_ptr<DecodePool> pool_;
    std::shared_ptr<DecodeState> state_;
};
} // namespace

struct AudioDecodeService::Impl {std::shared_ptr<DecodePool> pool=std::make_shared<DecodePool>();};
AudioDecodeService::AudioDecodeService():impl_(std::make_shared<Impl>()){}
AudioDecodeService::~AudioDecodeService(){stop();impl_.reset();}
std::shared_ptr<IAudioDecoder> AudioDecodeService::make(const Path& path,AudioDecodeWake wake) {
    auto state=std::make_shared<DecodeState>();state->path=path;state->wake=std::make_shared<AudioDecodeWake>(std::move(wake));
    auto decoder=std::make_shared<Decoder>(impl_->pool,state);
    if (!impl_->pool->attach(state)) {
        std::shared_ptr<AudioDecodeWake> notify;
        {
            std::lock_guard lock(state->mutex);
            state->busy=false;
            state->event=AudioDecodeEvent{AudioDecodeEventKind::Opened,HRESULT_FROM_WIN32(ERROR_BUSY)};
            notify=state->wake;
        }
        if(notify && *notify){try{(*notify)();}catch(...){}}
    }
    return decoder;
}
void AudioDecodeService::stop() noexcept {if(impl_)impl_->pool->stop();}
AudioMetadata probeAudioFile(const Path& path,std::stop_token stop) {
    canceled(stop);MfRuntime runtime;NativeReader reader(runtime,path);
    canceled(stop);const auto chunk=reader.read();canceled(stop);
    if (!chunk || chunk->samples.empty()) throw MF_E_INVALID_STREAM_DATA;
    return reader.metadata();
}
} // namespace hud
