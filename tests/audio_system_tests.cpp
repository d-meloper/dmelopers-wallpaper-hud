#include "native/domains/audio/audio_system.hpp"

#include <algorithm>
#include <chrono>
#include <deque>
#include <fstream>
#include <iostream>
#include <map>
#include <mutex>
#include <stdexcept>
#include <thread>

namespace {
using namespace hud;
using namespace std::chrono_literals;
void require(bool value,const char* message) {if(!value)throw std::runtime_error(message);}
template<class Check> void until(Check check,const char* message) {
    const auto deadline=std::chrono::steady_clock::now()+10s;
    while(!check()) {if(std::chrono::steady_clock::now()>=deadline)throw std::runtime_error(message);std::this_thread::sleep_for(1ms);}
}
class Reader final : public IAudioDecoder {
public:
    Reader(std::filesystem::path source,AudioDecodeWake wake):wake_(std::move(wake)),name_(source.filename().wstring()) {
        long_=name_.find(L"long")!=std::wstring::npos;
        frames_=long_?960000:name_.find(L"eight")!=std::wstring::npos?384000:9600;
        emptyEnd_=name_.find(L"empty-end")!=std::wstring::npos;
        if(emptyEnd_)frames_=2400;
        if(name_.find(L"initial-empty")!=std::wstring::npos)frames_=0;
        held_=name_.find(L"held")!=std::wstring::npos;
        delayedCleanup_=name_.find(L"cleanup")!=std::wstring::npos;
        if(!held_)open();
    }
    void open() {
        AudioDecodeEvent event;event.kind=AudioDecodeEventKind::Opened;
        event.code=name_.find(L"bad")!=std::wstring::npos?E_FAIL:S_OK;
        event.metadata={long_?20.0:double(frames_)/audioPcmSampleRate,true,audioPcmSampleRate,audioPcmChannels};
        {std::lock_guard lock(mutex_);events_.push_back(std::move(event));}
        wake_();
    }
    bool read(std::uint64_t generation) override {
        if(cancelled_)return false;
        auto chunk=std::make_shared<AudioPcmChunk>();chunk->firstFrame=position_;
        const auto count=static_cast<std::size_t>(std::min<std::uint64_t>(audioDecodeChunkFrames,frames_-position_));
        chunk->samples.assign(count*audioPcmChannels,0.25f);position_+=count;chunk->endOfStream=position_==frames_ && (!emptyEnd_ || count==0);
        {std::lock_guard lock(mutex_);events_.push_back({AudioDecodeEventKind::Chunk,S_OK,generation,{},chunk});}
        wake_();return true;
    }
    bool seek(std::uint64_t frame,std::uint64_t generation) override {
        if(cancelled_)return false;position_=std::min(frame,frames_);
        {std::lock_guard lock(mutex_);events_.clear();events_.push_back({AudioDecodeEventKind::Seeked,S_OK,generation,{},{}});}
        wake_();return true;
    }
    void cancel() noexcept override {cancelled_=true;if(!delayedCleanup_)stopped_=true;wake_();}
    bool stopped() const noexcept override {return stopped_.load();}
    void finishCleanup(){if(cancelled_)stopped_=true;wake_();}
    std::optional<AudioDecodeEvent> take() override {
        std::lock_guard lock(mutex_);if(events_.empty())return {};
        auto result=std::move(events_.front());events_.pop_front();return result;
    }
private:
    std::mutex mutex_;std::deque<AudioDecodeEvent> events_;AudioDecodeWake wake_;std::wstring name_;
    std::uint64_t frames_{},position_{};std::atomic<bool> cancelled_{},stopped_{};bool long_{},held_{},delayedCleanup_{},emptyEnd_{};
};
// Holds the controller at the same boundary for both sides of a power cycle.
struct ControllerGate {
    std::atomic<bool> armed{},entered{},released{};
    void hold() {
        if(!armed.exchange(false))return;
        entered=true;
        const auto deadline=std::chrono::steady_clock::now()+10s;
        while(!released && std::chrono::steady_clock::now()<deadline)std::this_thread::sleep_for(1ms);
    }
};
struct ReleaseGate {
    ControllerGate& gate;
    ~ReleaseGate(){gate.released=true;}
};
struct OutputState {
    ControllerGate idleGate,createVoiceGate,initializeGate;
    struct Block {std::size_t frames{},left{};bool end{},loop{};};
    struct Voice {
        std::mutex mutex;std::deque<Block> blocks;std::shared_ptr<AudioVoiceSignal> signal;
        std::atomic<std::uint64_t> consumed{};bool running{},destroyed{},finished{};float volume{};
    };
    std::mutex mutex;std::vector<std::weak_ptr<Voice>> voices;
    std::vector<std::shared_ptr<Reader>> readers;
    std::shared_ptr<AudioOutputSignal> signal;
    std::atomic<bool> available{true};std::atomic<unsigned> initializations{},peakRunning{};
    std::atomic<bool> delayStreamEnd{};
    std::atomic<unsigned> masteringDiscards{};
    std::atomic<HRESULT> masteringDiscardCode{S_OK};
    std::atomic<float> master{1};
    std::atomic<HRESULT> masterVolumeCode{S_OK};
    void failOutput() {
        std::shared_ptr<AudioOutputSignal> target;
        {std::lock_guard lock(mutex);target=signal;}
        if(target){target->error=E_FAIL;if(target->wake)SetEvent(target->wake);}
    }
    void device(bool value) {
        available=value;
        std::shared_ptr<AudioOutputSignal> target;
        {std::lock_guard lock(mutex);target=signal;}
        if(target){target->deviceChanged=true;if(target->wake)SetEvent(target->wake);}
    }
    void releaseHeld() {
        std::vector<std::shared_ptr<Reader>> copy;{std::lock_guard lock(mutex);copy=readers;}
        for(auto& reader:copy)reader->open();
    }
    void finishCleanup() {
        std::vector<std::shared_ptr<Reader>> copy;{std::lock_guard lock(mutex);copy=readers;}
        for(auto& reader:copy)reader->finishCleanup();
    }
    void advance(std::size_t frames) {
        std::vector<std::shared_ptr<Voice>> copy;
        {std::lock_guard lock(mutex);for(auto& weak:voices)if(auto voice=weak.lock())copy.push_back(std::move(voice));}
        for(auto& voice:copy) {
            std::lock_guard lock(voice->mutex);if(voice->destroyed || !voice->running)continue;
            auto left=frames;
            while(left && !voice->blocks.empty()) {
                auto& block=voice->blocks.front();
                if(block.loop){voice->consumed+=left;left=0;break;}
                const auto count=std::min(left,block.left);block.left-=count;left-=count;voice->consumed+=count;
                if(!block.left) {
                    const auto end=block.end;voice->blocks.pop_front();++voice->signal->completedBuffers;
                    if((end || (voice->finished && voice->blocks.empty())) && !delayStreamEnd)voice->signal->ended=true;
                }
            }
            if(voice->signal->wake)SetEvent(voice->signal->wake);
        }
    }
};
class Voice final : public IAudioOutputVoice {
public:
    Voice(std::shared_ptr<OutputState> state,std::shared_ptr<AudioVoiceSignal> signal):state_(std::move(state)),data_(std::make_shared<OutputState::Voice>()) {
        data_->signal=std::move(signal);std::lock_guard lock(state_->mutex);state_->voices.push_back(data_);
    }
    ~Voice() override {std::lock_guard lock(data_->mutex);data_->destroyed=true;data_->blocks.clear();}
    HRESULT submit(const float* samples,std::size_t frames,bool end,bool loop) override {
        if(!samples || !frames || samples[0]!=0.25f)return E_INVALIDARG;
        std::lock_guard lock(data_->mutex);data_->blocks.push_back({frames,frames,end,loop});return S_OK;
    }
    HRESULT start() override {std::lock_guard lock(data_->mutex);data_->running=true;return S_OK;}
    HRESULT pause() override {std::lock_guard lock(data_->mutex);data_->running=false;return S_OK;}
    HRESULT finish() override {std::lock_guard lock(data_->mutex);data_->finished=true;return S_OK;}
    HRESULT volume(float value) override {std::lock_guard lock(data_->mutex);data_->volume=value;return S_OK;}
    std::uint64_t consumedFrames() const noexcept override {return data_->consumed.load();}
private:
    std::shared_ptr<OutputState> state_;std::shared_ptr<OutputState::Voice> data_;
};
class Output final : public IAudioOutput {
public:
    Output(std::shared_ptr<OutputState> state,std::shared_ptr<AudioOutputSignal> signal):state_(std::move(state)) {
        std::lock_guard lock(state_->mutex);state_->signal=std::move(signal);
    }
    HRESULT initialize() override {
        ++state_->initializations;state_->initializeGate.hold();
        return state_->available?S_OK:HRESULT_FROM_WIN32(ERROR_DEVICE_NOT_AVAILABLE);
    }
    bool defaultDeviceAvailable() const noexcept override {return state_->available;}
    std::unique_ptr<IAudioOutputVoice> createVoice(std::shared_ptr<AudioVoiceSignal> signal,HRESULT& code) override {
        state_->createVoiceGate.hold();
        code=S_OK;return std::make_unique<Voice>(state_,std::move(signal));
    }
    HRESULT masterVolume(float value) override {state_->master=value;return state_->masterVolumeCode;}
    HRESULT discardMasteringHistory() override {
        ++state_->masteringDiscards;
        std::lock_guard lock(state_->mutex);
        for(auto& weak:state_->voices)if(auto voice=weak.lock()) {
            std::lock_guard voiceLock(voice->mutex);
            if(voice->running && !voice->destroyed)return E_UNEXPECTED;
        }
        return state_->masteringDiscardCode;
    }
    void idle(bool) override {state_->idleGate.hold();}
private:
    std::shared_ptr<OutputState> state_;
};
struct Harness {
    std::shared_ptr<OutputState> state=std::make_shared<OutputState>();
    AudioSystem audio{AudioSystem::Dependencies{
        [target=state](const std::filesystem::path& source,AudioDecodeWake wake) {
            auto reader=std::make_shared<Reader>(source,std::move(wake));
            std::lock_guard lock(target->mutex);target->readers.push_back(reader);return reader;
        },
        [target=state](std::shared_ptr<AudioOutputSignal> signal){return std::make_unique<Output>(target,std::move(signal));}}};
    std::vector<AudioResult> events;
    ~Harness(){audio.requestStop();until([&]{state->finishCleanup();return audio.stopped();},"audio shutdown did not finish");}
    void drain(){while(auto event=audio.takeResult())events.push_back(std::move(*event));}
    bool event(AudioPlaybackHandle handle,AudioResultKind kind) {
        drain();return std::any_of(events.begin(),events.end(),[&](const auto& value){return value.handle==handle && value.kind==kind;});
    }
    unsigned terminalCount(AudioPlaybackHandle handle) {
        drain();return static_cast<unsigned>(std::count_if(events.begin(),events.end(),[&](const auto& value){return value.handle==handle && value.kind!=AudioResultKind::Started;}));
    }
    AudioSubmitResult play(unsigned object,const wchar_t* name,AudioPlayOptions options={}) {
        return audio.play({"scene",7,object,1},std::filesystem::current_path()/L"out"/name,std::move(options));
    }
    std::optional<AudioPlaybackView> playback(AudioPlaybackHandle handle) const {
        const auto snapshot=audio.snapshot();
        for(const auto& view:snapshot.playbacks)if(view.handle==handle)return view;
        return {};
    }
    void started(AudioPlaybackHandle handle) {until([&]{return event(handle,AudioResultKind::Started);},"play did not start");}
};
void completionWaitsForStreamEnd() {
    Harness h;h.state->delayStreamEnd=true;
    const auto submitted=h.play(1,L"short.wav");require(bool(submitted),"tail play admission failed");
    h.started(submitted.handle);h.state->advance(9600);
    until([&]{
        if(h.event(submitted.handle,AudioResultKind::Completed))return true;
        const auto snapshot=h.audio.snapshot();
        return !snapshot.playbacks.empty() && snapshot.playbacks.front().positionSeconds>=0.199;
    },"final source buffer was not consumed");
    require(!h.event(submitted.handle,AudioResultKind::Completed),"source buffer completion discarded the output tail before stream end");
    require(h.audio.snapshot().sourceVoices==1,"voice was destroyed before output drain acknowledgement");
    {
        std::lock_guard lock(h.state->mutex);
        for(auto& weak:h.state->voices)if(auto voice=weak.lock()) {
            voice->signal->ended=true;if(voice->signal->wake)SetEvent(voice->signal->wake);
        }
    }
    until([&]{return h.event(submitted.handle,AudioResultKind::Completed);},"stream end did not complete playback");
    require(h.terminalCount(submitted.handle)==1,"drain published duplicate completion");
}
void emptyEofFinishesPreparedStream() {
    Harness h;const auto submitted=h.play(1,L"long-empty-end.wav");require(bool(submitted),"stream admission failed");
    h.started(submitted.handle);h.state->advance(2400);
    until([&]{return h.event(submitted.handle,AudioResultKind::Completed);},"empty EOF did not finish prepared streaming voice");
    require(h.terminalCount(submitted.handle)==1,"empty EOF published duplicate completion");
}
void mixedAndReplace() {
    Harness h;h.audio.setMuted(true);
    require(h.audio.stopped() && h.state->initializations==0,"constructor eagerly initialized output");
    const auto a=h.play(1,L"짧은-😶.wav"),b=h.play(2,L"짧은-😶.wav");require(bool(a)&&bool(b),"play admission failed");
    h.started(a.handle);h.started(b.handle);
    require(h.state->master==0,"mute was not applied to new output");
    until([&]{return h.audio.snapshot().sourceVoices==2;},"distinct owners did not mix");
    h.state->advance(20000);
    until([&]{return h.event(a.handle,AudioResultKind::Completed)&&h.event(b.handle,AudioResultKind::Completed);},"mixed plays did not complete");
    require(h.terminalCount(a.handle)==1 && h.terminalCount(b.handle)==1,"duplicate terminal result");

    AudioPlayOptions loop;loop.loop=true;
    const auto old=h.play(3,L"short.wav",loop);h.started(old.handle);
    const auto bad=h.play(3,L"bad.wav");
    until([&]{return h.event(bad.handle,AudioResultKind::Failed);},"bad replacement did not fail");
    require(!h.event(old.handle,AudioResultKind::Replaced),"failed replacement stopped current play");
    const auto pending=h.play(3,L"held-one.wav"),latest=h.play(3,L"held-two.wav");
    until([&]{return h.event(pending.handle,AudioResultKind::Replaced);},"superseded preparation remained live");
    h.state->releaseHeld();h.started(latest.handle);
    until([&]{return h.event(old.handle,AudioResultKind::Replaced);},"prepared replacement did not replace old voice");
    h.audio.stop(latest.handle);
    until([&]{return h.event(latest.handle,AudioResultKind::Stopped);},"stop did not terminate");
    require(h.terminalCount(pending.handle)==1 && h.terminalCount(old.handle)==1,"replacement terminal repeated");
    loop.exclusiveGroup="music";
    const auto groupA=h.play(10,L"short.wav",loop);h.started(groupA.handle);
    const auto groupB=h.play(11,L"short.wav",loop);h.started(groupB.handle);
    until([&]{return h.event(groupA.handle,AudioResultKind::Replaced);},"exclusive group did not replace another owner");
    loop.exclusiveGroup.clear();loop.conflict=AudioConflict::IgnoreWhilePlaying;
    const auto ignored=h.play(11,L"short.wav",loop);
    until([&]{return h.event(ignored.handle,AudioResultKind::Ignored);},"ignore policy admitted a second voice");
    loop.conflict=AudioConflict::Overlap;const auto overlap=h.play(11,L"short.wav",loop);h.started(overlap.handle);
    until([&]{return h.audio.snapshot().sourceVoices==2;},"overlap policy did not keep both voices");
}
void cancelAndControls() {
    Harness h;
    const auto held=h.play(1,L"held-cancel.wav");h.audio.stopObject("scene",7,1);
    until([&]{return h.event(held.handle,AudioResultKind::Stopped);},"pending stop was lost");
    h.state->releaseHeld();std::this_thread::sleep_for(5ms);h.drain();
    require(!h.event(held.handle,AudioResultKind::Started) && h.terminalCount(held.handle)==1,"late decoder resurrected cancelled owner");
    const auto cleanup=h.play(3,L"held-cleanup.wav");
    until([&]{const auto view=h.audio.snapshot();return std::any_of(view.playbacks.begin(),view.playbacks.end(),[&](const auto& value){return value.handle==cleanup.handle;});},"cleanup fixture not admitted");
    h.audio.stop(cleanup.handle);until([&]{return h.event(cleanup.handle,AudioResultKind::Stopped);},"retired decoder stop missing");
    until([&]{return h.audio.snapshot().pcmBytes>=audioDecodeMaxSampleBytes;},"retired decoder reservation released before cleanup");
    h.state->releaseHeld();h.state->finishCleanup();
    until([&]{return h.audio.snapshot().pcmBytes<audioDecodeMaxSampleBytes;},"retired decoder reservation was not released");
    AudioPlayOptions options;options.loop=true;
    const auto loop=h.play(2,L"short.wav",options);h.started(loop.handle);
    require(h.audio.pause(loop.handle),"pause was rejected");
    until([&]{const auto view=h.audio.snapshot();return !view.playbacks.empty() && view.playbacks.front().state==AudioPlaybackState::Paused;},"pause was not applied");
    require(h.audio.seek(loop.handle,0.1),"cached seek rejected");
    until([&]{const auto view=h.audio.snapshot();return !view.playbacks.empty() && view.playbacks.front().positionSeconds>=0.099;},"cached seek failed");
    require(h.audio.resume(loop.handle),"resume rejected");
    require(!h.audio.setVolume(loop.handle,-1) && !h.audio.seek(loop.handle,-1),"invalid audio control admitted");
    for(unsigned i=0;i<1000;++i){h.audio.setMuted(i%2!=0);h.audio.setMasterVolume(0.5f);}
    h.audio.stopAll();until([&]{return h.event(loop.handle,AudioResultKind::Stopped);},"saturated gain changes blocked stop");
    require(!h.audio.pause(loop.handle),"stale handle remained live");
}
void stopAndReplayDiscardsIdleMasteringHistory() {
    Harness h;
    AudioPlayOptions loop;loop.loop=true;
    const auto first=h.play(1,L"short.wav",loop);
    h.started(first.handle);
    require(h.audio.pause(first.handle),"pause rejected");
    until([&]{const auto view=h.audio.snapshot();return !view.playbacks.empty() && view.playbacks.front().state==AudioPlaybackState::Paused;},"pause did not settle");
    require(h.audio.resume(first.handle),"resume rejected");
    until([&]{const auto view=h.audio.snapshot();return !view.playbacks.empty() && view.playbacks.front().state==AudioPlaybackState::Playing;},"resume did not settle");
    require(h.state->masteringDiscards==0,"ordinary pause/resume discarded history");

    h.audio.stopOwner({"scene",7,1,1});
    const auto second=h.play(1,L"short.wav",loop);
    h.started(second.handle);
    require(h.event(first.handle,AudioResultKind::Stopped),"previous voice did not stop before replay");
    require(h.state->masteringDiscards==1,"replay did not discard idle mastering history");

    const auto survivor=h.play(2,L"short.wav",loop);
    h.started(survivor.handle);
    h.audio.stop(second.handle);
    until([&]{return h.event(second.handle,AudioResultKind::Stopped);},"mixed voice did not stop");
    const auto mixed=h.play(1,L"short.wav",loop);
    h.started(mixed.handle);
    require(h.state->masteringDiscards==1,"stop with a surviving voice discarded the shared mix");

    h.audio.stopAll();
    until([&]{return h.audio.snapshot().playbacks.empty();},"voices did not stop before retry");
    h.state->masteringDiscardCode=E_FAIL;
    const auto failed=h.play(1,L"short.wav",loop);
    until([&]{return h.event(failed.handle,AudioResultKind::Failed);},"failed mastering reset was not reported");
    require(!h.event(failed.handle,AudioResultKind::Started),"voice started with stale mastering history");
    h.state->masteringDiscardCode=S_OK;
    const auto retry=h.play(1,L"short.wav",loop);
    h.started(retry.handle);
    require(h.state->masteringDiscards==3,"retry did not replace the stale mastering history");
}
void pausedMasteringHistoryBelongsToItsVoice() {
    Harness h;AudioPlayOptions loop;loop.loop=true;
    const auto first=h.play(1,L"short.wav",loop);
    h.started(first.handle);
    h.state->advance(2400);
    const auto atPosition=[&](AudioPlaybackState state,double seconds) {
        const auto view=h.audio.snapshot();
        return std::any_of(view.playbacks.begin(),view.playbacks.end(),[&](const auto& playback) {
            return playback.handle==first.handle && playback.state==state && playback.positionSeconds==seconds;
        });
    };
    require(h.audio.pause(first.handle),"pause rejected");
    until([&]{return atPosition(AudioPlaybackState::Paused,0.05);},"first voice did not pause at its source position");

    h.state->masteringDiscardCode=E_FAIL;
    const auto failed=h.play(2,L"short.wav",loop);
    until([&]{return h.event(failed.handle,AudioResultKind::Failed);},"failed pause history discard was not reported");
    require(!h.event(failed.handle,AudioResultKind::Started),"another voice started with the paused voice's history");
    h.state->masteringDiscardCode=S_OK;
    const auto other=h.play(2,L"short.wav",loop);
    h.started(other.handle);
    require(h.state->masteringDiscards==2 && atPosition(AudioPlaybackState::Paused,0.05),
        "another voice did not clear the paused history without moving its source position");
    require(h.audio.resume(first.handle),"paused voice resume rejected");
    until([&]{return atPosition(AudioPlaybackState::Playing,0.05);},"resume moved the paused source position");

    require(h.audio.pause(first.handle),"pause with concurrent playback rejected");
    until([&]{return atPosition(AudioPlaybackState::Paused,0.05);},"pause with concurrent playback did not settle");
    const auto third=h.play(3,L"short.wav",loop);
    h.started(third.handle);
    require(h.state->masteringDiscards==2,"pause reset the mix of other playing voices");
    require(h.audio.resume(first.handle),"concurrent resume rejected");
    until([&]{return atPosition(AudioPlaybackState::Playing,0.05);},"concurrent resume did not settle");

    h.audio.stop(other.handle);
    h.audio.stop(third.handle);
    until([&]{return h.event(other.handle,AudioResultKind::Stopped) && h.event(third.handle,AudioResultKind::Stopped);},
        "concurrent voices did not stop");
    require(h.audio.pause(first.handle),"pause before seek rejected");
    until([&]{return atPosition(AudioPlaybackState::Paused,0.05);},"pause before seek did not settle");
    require(h.audio.seek(first.handle,0.1),"seek while paused rejected");
    until([&]{return atPosition(AudioPlaybackState::Paused,0.1);},"seek did not rebuild a paused voice");
    require(h.audio.resume(first.handle),"rebuilt voice resume rejected");
    until([&]{return atPosition(AudioPlaybackState::Playing,0.1);},"rebuilt voice did not resume");
    require(h.state->masteringDiscards==3,"same handle seek kept history from its old source voice");
}
void stoppingAnUnplayedVoiceKeepsThePausedVoiceHistory() {
    Harness h;
    AudioPlayOptions loop;
    loop.loop=true;
    const auto first=h.play(1,L"short.wav",loop);
    h.started(first.handle);
    h.state->advance(2400);
    require(h.audio.pause(first.handle),"first voice pause rejected");
    const auto atState=[&](AudioPlaybackHandle handle,AudioPlaybackState state) {
        const auto view=h.audio.snapshot();
        return std::any_of(view.playbacks.begin(),view.playbacks.end(),[&](const auto& playback) {
            return playback.handle==handle && playback.state==state;
        });
    };
    until([&]{return atState(first.handle,AudioPlaybackState::Paused);},"first voice did not pause");

    const auto other=h.play(2,L"held.wav",loop);
    require(bool(other),"second play rejected");
    until([&]{return atState(other.handle,AudioPlaybackState::Preparing);},"second voice did not enter preparation");
    require(h.audio.pause(other.handle),"second voice pause rejected");
    h.state->releaseHeld();
    until([&]{return atState(other.handle,AudioPlaybackState::Paused) && h.audio.snapshot().sourceVoices==2;},
        "second voice did not prepare while paused");
    h.audio.stop(other.handle);
    until([&]{return h.event(other.handle,AudioResultKind::Stopped);},"second voice did not stop");

    require(h.audio.resume(first.handle),"first voice resume rejected");
    until([&]{return atState(first.handle,AudioPlaybackState::Playing);},"first voice did not resume");
    require(h.state->masteringDiscards==0,"stopping an unplayed voice discarded another paused voice's history");

    require(h.audio.pause(first.handle),"history owner pause rejected");
    until([&]{return atState(first.handle,AudioPlaybackState::Paused);},"history owner did not pause");
    h.audio.stop(first.handle);
    until([&]{return h.event(first.handle,AudioResultKind::Stopped);},"history owner did not stop");
    const auto replay=h.play(1,L"short.wav",loop);
    h.started(replay.handle);
    require(h.state->masteringDiscards==1,"replay retained history from the stopped pause owner");
}
void limits() {
    Harness h;AudioPlayOptions options;options.loop=true;
    std::vector<AudioPlaybackHandle> handles;
    for(unsigned i=1;i<=32;++i){const auto result=h.play(i,L"short.wav",options);require(bool(result),"voice admission failed");handles.push_back(result.handle);}
    for(const auto handle:handles)h.started(handle);
    const auto over=h.play(33,L"short.wav",options);
    until([&]{return h.event(over.handle,AudioResultKind::Failed);},"voice capacity was not enforced");
    const auto replacement=h.play(1,L"replacement.wav",options);h.started(replacement.handle);
    until([&]{return h.event(handles.front(),AudioResultKind::Replaced);},"replacement could not borrow a full voice slot");
    require(h.audio.snapshot().sourceVoices==32,"voice count changed on full-capacity replacement");
    h.audio.stopAll();until([&]{return h.audio.snapshot().playbacks.empty();},"voice limit cleanup failed");

    AudioPlayOptions music;music.usage=AudioUsage::Music;
    for(unsigned i=1;i<=4;++i){const auto result=h.play(i,(L"long-"+std::to_wstring(i)+L".wav").c_str(),music);h.started(result.handle);}
    const auto fifth=h.play(5,L"long-fifth.wav",music);
    until([&]{return h.event(fifth.handle,AudioResultKind::Failed);},"stream capacity was not enforced");
    require(h.audio.snapshot().streams==4,"stream count mismatch");
    require(h.audio.snapshot().pcmBytes<8*1024*1024,"long audio was decoded wholly into memory");
}
void recoverAndSeek() {
    Harness h;AudioPlayOptions music;music.usage=AudioUsage::Music;
    const auto playing=h.play(1,L"long-playing.wav",music),paused=h.play(2,L"long-paused.wav",music),effect=h.play(3,L"short.wav");
    h.started(playing.handle);h.started(paused.handle);h.started(effect.handle);
    h.audio.pause(paused.handle);
    until([&]{const auto view=h.audio.snapshot();return std::any_of(view.playbacks.begin(),view.playbacks.end(),[&](const auto& value){return value.handle==paused.handle && value.state==AudioPlaybackState::Paused;});},"explicit pause not applied");
    h.state->advance(4800);h.state->device(false);
    until([&]{const auto view=h.audio.snapshot();return h.event(effect.handle,AudioResultKind::Failed) && view.playbacks.size()==2 && view.sourceVoices==0;},"device loss was not contained");
    h.state->device(true);
    until([&]{const auto view=h.audio.snapshot();return view.sourceVoices==2 && std::any_of(view.playbacks.begin(),view.playbacks.end(),[&](const auto& value){return value.handle==paused.handle && value.state==AudioPlaybackState::Paused;});},"device recovery lost explicit pause");
    require(h.audio.seek(playing.handle,1.5),"stream seek rejected");
    until([&]{const auto view=h.audio.snapshot();return std::any_of(view.playbacks.begin(),view.playbacks.end(),[&](const auto& value){return value.handle==playing.handle && value.positionSeconds>=1.5 && value.state==AudioPlaybackState::Playing;});},"stream seek did not restore playback");
    h.audio.suspend();until([&]{return h.audio.snapshot().sourceVoices==0;},"suspend did not park output");
    h.audio.resumeFromSuspend();until([&]{return h.audio.snapshot().sourceVoices==2;},"resume did not restore music");
    h.audio.requestStop();until([&]{return h.audio.stopped();},"shutdown did not drain");
    require(h.terminalCount(playing.handle)==1 && h.terminalCount(paused.handle)==1,"recovery duplicated terminal result");
    require(!h.play(4,L"short.wav"),"stopped audio system accepted new play");
}

void suspendEdgesPreservePlaybackIntent(unsigned cycles) {
    Harness h;
    AudioPlayOptions music;music.usage=AudioUsage::Music;
    AudioPlayOptions loop;loop.loop=true;
    const auto playing=h.play(1,L"short-music.wav",music);
    const auto paused=h.play(2,L"long-paused.wav",music);
    const auto effect=h.play(3,L"effect.wav");
    const auto repeating=h.play(4,L"repeating.wav",loop);
    const auto explicitlyStopped=h.play(5,L"explicit-stop.wav");
    for(const auto handle:{playing.handle,paused.handle,effect.handle,repeating.handle,explicitlyStopped.handle})
        h.started(handle);
    h.state->advance(4800);
    require(h.audio.pause(paused.handle),"manual pause rejected");
    until([&]{
        const auto playingView=h.playback(playing.handle),pausedView=h.playback(paused.handle);
        return playingView && playingView->positionSeconds>=0.09 &&
            pausedView && pausedView->state==AudioPlaybackState::Paused;
    },"source progress or manual pause did not settle");
    const auto playingAt=h.playback(playing.handle)->positionSeconds;
    const auto pausedAt=h.playback(paused.handle)->positionSeconds;
    const auto repeatingAt=h.playback(repeating.handle)->positionSeconds;
    std::vector<std::shared_ptr<OutputState::Voice>> oldVoices;
    {
        std::lock_guard lock(h.state->mutex);
        for(const auto& weak:h.state->voices)if(auto voice=weak.lock())oldVoices.push_back(std::move(voice));
    }
    require(oldVoices.size()==5,"power fixture did not establish every source voice");

    auto& gate=h.state->idleGate;
    ReleaseGate release{gate};
    gate.armed=true;
    require(h.audio.setMasterVolume(0.25f),"controller wake failed");
    until([&]{return gate.entered.load();},"controller did not reach the output gate");
    h.audio.stop(explicitlyStopped.handle);
    const auto before=h.play(6,L"queued-before-suspend.wav");
    std::vector<AudioPlaybackHandle> whileSuspended,betweenCycles;
    for(unsigned cycle=0;cycle<cycles;++cycle) {
        h.audio.suspend();
        whileSuspended.push_back(h.play(7+cycle,L"queued-while-suspended.wav").handle);
        if(cycle+1==cycles && cycles>1) {
            require(h.audio.pause(playing.handle),"queued manual pause rejected");
            require(h.audio.resume(paused.handle),"queued manual resume rejected");
        }
        h.audio.resumeFromSuspend();
        if(cycle+1<cycles)betweenCycles.push_back(h.play(12+cycle,L"queued-between-cycles.wav").handle);
    }
    const auto after=h.play(20,L"queued-after-resume.wav");
    require(before && after && std::ranges::all_of(whileSuspended,[](auto handle){return bool(handle);}) &&
        std::ranges::all_of(betweenCycles,[](auto handle){return bool(handle);}),"power fixture admission failed");
    gate.released=true;

    h.started(after.handle);
    until([&]{
        const auto playingView=h.playback(playing.handle),pausedView=h.playback(paused.handle);
        const auto repeatView=h.playback(repeating.handle);
        return playingView && playingView->state==(cycles==1?AudioPlaybackState::Playing:AudioPlaybackState::Paused) &&
            pausedView && pausedView->state==(cycles==1?AudioPlaybackState::Paused:AudioPlaybackState::Playing) &&
            repeatView && repeatView->state==AudioPlaybackState::Playing;
    },"music, repeat or explicit pause/resume did not recover");
    require(std::ranges::all_of(oldVoices,[](const auto& voice){
        std::lock_guard lock(voice->mutex);return voice->destroyed;
    }),"at least one previous voice survived the suspend edge");
    require(h.event(effect.handle,AudioResultKind::Cancelled) && h.terminalCount(effect.handle)==1,
        "effect did not settle once across the suspend edge");
    require(h.event(explicitlyStopped.handle,AudioResultKind::Stopped) && h.terminalCount(explicitlyStopped.handle)==1,
        "power transition changed the explicit Stop result");
    const auto wasCancelled=[&](AudioPlaybackHandle handle) {
        return h.event(handle,AudioResultKind::Cancelled) && h.terminalCount(handle)==1 &&
            !h.event(handle,AudioResultKind::Started);
    };
    require(wasCancelled(before.handle) && std::ranges::all_of(betweenCycles,wasCancelled),
        "pre-suspend input started after resume");
    require(std::ranges::all_of(whileSuspended,[&](auto handle){
        return std::ranges::any_of(h.events,[&](const auto& event){
            return event.handle==handle && event.kind==AudioResultKind::Failed &&
                event.code==HRESULT_FROM_WIN32(ERROR_NOT_READY);
        });
    }),"input submitted during suspension started after resume");
    require(h.playback(playing.handle)->positionSeconds==playingAt &&
        h.playback(paused.handle)->positionSeconds==pausedAt && h.playback(repeating.handle)->positionSeconds==repeatingAt,
        "music or repeat recovered at a different source position");
    require(h.state->initializations==2,"power recovery did not rebuild output exactly once");
}

void resuspendDuringOutputRecovery() {
    Harness h;
    AudioPlayOptions music;music.usage=AudioUsage::Music;
    const auto track=h.play(1,L"long-music.wav",music);
    h.started(track.handle);
    h.state->advance(4800);
    require(h.audio.pause(track.handle),"manual pause rejected");
    until([&]{
        const auto view=h.playback(track.handle);
        return view && view->positionSeconds>=0.09 && view->state==AudioPlaybackState::Paused;
    },"source progress or manual pause did not settle");
    const auto resumeAt=h.playback(track.handle)->positionSeconds;
    const auto readerCount=[&] {
        std::lock_guard lock(h.state->mutex);return h.state->readers.size();
    };
    const auto originalReaders=readerCount();
    h.audio.suspend();
    until([&]{return h.audio.snapshot().sourceVoices==0;},"first suspend did not park output");

    auto& gate=h.state->initializeGate;
    ReleaseGate release{gate};
    gate.armed=true;
    h.audio.resumeFromSuspend();
    until([&]{return gate.entered.load();},"first recovery did not reach the held backend");
    h.audio.suspend();
    const auto effect=h.play(2,L"effect-while-recovery-suspended.wav");
    gate.released=true;
    require(bool(effect),"suspended effect admission failed");
    until([&]{return h.event(effect.handle,AudioResultKind::Failed);},"suspended effect did not reject");
    require(h.audio.snapshot().sourceVoices==0,"recovered audio started before the second resume");
    require(readerCount()==originalReaders,"in-flight recovery started a decoder after re-suspend");
    h.audio.resumeFromSuspend();
    until([&]{
        const auto view=h.playback(track.handle);
        return view && h.audio.snapshot().sourceVoices==1 && view->state==AudioPlaybackState::Paused;
    },"second resume did not restore the owner's manual pause state");
    require(h.playback(track.handle)->positionSeconds==resumeAt && readerCount()==originalReaders+1 &&
        h.terminalCount(track.handle)==0 && h.terminalCount(effect.handle)==1,"re-suspend changed playback position or terminal results");
}

void suspendDuringVoicePreparation() {
    Harness h;
    AudioPlayOptions music;music.usage=AudioUsage::Music;
    const auto started=h.play(1,L"cached-music.wav",music);
    h.started(started.handle);
    h.state->advance(2400);
    until([&]{
        const auto view=h.playback(started.handle);
        return view && view->positionSeconds>=0.049;
    },"cached voice did not advance");
    const auto resumeAt=h.playback(started.handle)->positionSeconds;
    const auto cacheBytes=h.audio.snapshot().cacheBytes;

    auto& gate=h.state->createVoiceGate;
    ReleaseGate release{gate};
    gate.armed=true;
    const auto candidate=h.play(1,L"cached-music.wav");
    require(bool(candidate),"replacement was not admitted");
    until([&]{return gate.entered.load();},"replacement did not reach the held output preparation");
    h.audio.suspend();
    h.audio.resumeFromSuspend();
    gate.released=true;

    until([&]{return h.terminalCount(candidate.handle)>0;},"prepared candidate did not settle");
    require(h.event(candidate.handle,AudioResultKind::Cancelled) && h.terminalCount(candidate.handle)==1 &&
        !h.event(candidate.handle,AudioResultKind::Started),"an obsolete replacement reached the output");
    until([&]{
        const auto view=h.playback(started.handle);
        return view && view->state==AudioPlaybackState::Playing && h.audio.snapshot().sourceVoices==1;
    },"previous music was not recovered");
    require(h.playback(started.handle)->positionSeconds==resumeAt && h.terminalCount(started.handle)==0 &&
        h.audio.snapshot().cacheBytes==cacheBytes,"voice preparation lost the music owner or its decoded clip");
}

void powerTransitions() {
    suspendEdgesPreservePlaybackIntent(1);
    suspendEdgesPreservePlaybackIntent(2);
    resuspendDuringOutputRecovery();
    suspendDuringVoicePreparation();
}
void seekDuringDeviceRecovery() {
    Harness h;AudioPlayOptions music;music.usage=AudioUsage::Music;
    const auto track=h.play(1,L"long-music.wav",music);
    h.started(track.handle);
    h.state->advance(4800);
    until([&]{
        const auto view=h.audio.snapshot();
        return view.playbacks.size()==1 && view.playbacks.front().positionSeconds>=0.09;
    },"initial position did not advance");
    h.state->device(false);
    until([&]{
        const auto view=h.audio.snapshot();
        return !view.outputReady && view.playbacks.size()==1 && view.playbacks.front().state==AudioPlaybackState::Recovering;
    },"device loss was not settled");
    require(h.audio.seek(track.handle,1.5),"seek during recovery rejected");
    h.state->device(true);
    until([&]{
        const auto view=h.audio.snapshot();
        return view.playbacks.size()==1 && view.playbacks.front().state==AudioPlaybackState::Playing;
    },"device did not recover");
    require(h.audio.snapshot().playbacks.front().positionSeconds==1.5,"accepted recovery seek restored the old position");
}
void seekAtStreamingEnd() {
    Harness h;
    const auto first=h.play(1,L"long-music.wav");
    h.started(first.handle);
    require(h.audio.seek(first.handle,20),"seek to stream end rejected");
    until([&]{return h.terminalCount(first.handle)>0;},"stream did not settle");
    require(h.event(first.handle,AudioResultKind::Completed),"seek to stream end did not complete");

    AudioPlayOptions loop;loop.loop=true;
    const auto repeated=h.play(2,L"long-music.wav",loop);
    h.started(repeated.handle);
    h.state->advance(4800);
    until([&]{
        const auto view=h.audio.snapshot();
        return view.playbacks.size()==1 && view.playbacks.front().positionSeconds>=0.09;
    },"looping stream position did not advance");
    require(h.audio.seek(repeated.handle,20),"seek to looping stream end rejected");
    until([&]{
        const auto view=h.audio.snapshot();
        return h.terminalCount(repeated.handle)>0 || (view.playbacks.size()==1 &&
            view.playbacks.front().state==AudioPlaybackState::Playing && view.playbacks.front().positionSeconds==0);
    },"looping stream did not return to its first frame");
    require(h.terminalCount(repeated.handle)==0,"seek to looping stream end terminated playback");

    const auto empty=h.play(3,L"long-initial-empty.wav");
    until([&]{return h.terminalCount(empty.handle)>0;},"initially empty stream did not settle");
    require(h.event(empty.handle,AudioResultKind::Failed) && !h.event(empty.handle,AudioResultKind::Started),
        "initially empty stream was accepted as completed playback");
}
void paceFailedOutputInitialization() {
    Harness h;AudioPlayOptions music;music.usage=AudioUsage::Music;
    const auto track=h.play(1,L"long-music.wav",music);
    h.started(track.handle);
    h.state->masterVolumeCode=E_FAIL;
    h.state->failOutput();
    until([&]{
        const auto view=h.audio.snapshot();
        return !view.outputReady && view.playbacks.size()==1 && view.playbacks.front().state==AudioPlaybackState::Recovering;
    },"output failure was not settled");
    const auto attempts=h.state->initializations.load();
    std::this_thread::sleep_for(180ms);
    require(h.state->initializations==attempts,"failed master volume bypassed recovery retry interval");
    h.state->masterVolumeCode=S_OK;
    h.state->device(true);
    until([&]{
        const auto view=h.audio.snapshot();
        return view.outputReady && view.playbacks.size()==1 && view.playbacks.front().state==AudioPlaybackState::Playing;
    },"device notification did not retry recovered master volume");
}
void memoryBudget() {
    Harness h;AudioPlayOptions options;options.loop=true;
    std::vector<AudioPlaybackHandle> handles;
    for(unsigned i=1;i<=24;++i)handles.push_back(h.play(i,(L"eight-"+std::to_wstring(i)+L".wav").c_str(),options).handle);
    until([&]{h.drain();return std::all_of(handles.begin(),handles.end(),[&](auto handle){return h.event(handle,AudioResultKind::Started)||h.terminalCount(handle)>0;});},"memory budget requests did not resolve");
    require(h.audio.snapshot().peakPcmBytes<=AudioSystem::pcmBudget,"owned PCM exceeded its hard budget");
    require(std::any_of(handles.begin(),handles.end(),[&](auto handle){return h.event(handle,AudioResultKind::Failed);}),"pinned memory pressure did not reject any request");
    h.audio.stopAll();until([&]{return h.audio.snapshot().playbacks.empty();},"memory pressure cleanup failed");
}
void unreadResultPressure() {
    Harness h;std::vector<AudioPlaybackHandle> accepted;unsigned rejected{};
    for(unsigned i=1;i<=1500;++i) {
        const auto result=h.play(i,L"held-pressure.wav");
        if(result)accepted.push_back(result.handle);else ++rejected;
        if(i%32==0)std::this_thread::sleep_for(1ms);
    }
    require(!accepted.empty() && rejected>0,"request/results pressure did not apply backpressure");
    require(h.audio.snapshot().pendingCommands<=AudioSystem::maxCommands,"command queue exceeded bound");
    h.audio.stopAll();h.audio.requestStop();until([&]{return h.audio.stopped();},"unread results blocked shutdown");
    h.drain();require(h.events.size()<=512,"result queue exceeded reserved capacity");
    for(const auto handle:accepted)require(h.terminalCount(handle)==1,"accepted request lost or duplicated its terminal under pressure");
    require(std::none_of(h.events.begin(),h.events.end(),[](const auto& result){return result.kind==AudioResultKind::Started;}),"held decode unexpectedly started");
    Harness other;require(!other.audio.pause(accepted.front()),"cross-system stale handle was accepted");
    // A canceled reader may still deliver a wake after the system acknowledged
    // shutdown; only the shared event is touched, never a destroyed HWND/owner.
    h.state->releaseHeld();
}
}

int nativeSmoke(const std::filesystem::path& directory) {
    std::filesystem::create_directories(directory);
    const auto file=std::filesystem::absolute(directory/L"native-오디오-😶.wav");
    std::ofstream stream(file,std::ios::binary);
    const auto word=[&](std::uint16_t value){stream.put(static_cast<char>(value));stream.put(static_cast<char>(value>>8));};
    const auto dword=[&](std::uint32_t value){word(static_cast<std::uint16_t>(value));word(static_cast<std::uint16_t>(value>>16));};
    constexpr std::uint32_t frames=12000,dataBytes=frames*2*2;
    stream.write("RIFF",4);dword(36+dataBytes);stream.write("WAVEfmt ",8);dword(16);word(1);word(2);
    dword(48000);dword(192000);word(4);word(16);stream.write("data",4);dword(dataBytes);
    for(std::uint32_t frame=0;frame<frames;++frame){const auto sample=static_cast<std::int16_t>((frame/48)%2?8192:-8192);word(static_cast<std::uint16_t>(sample));word(static_cast<std::uint16_t>(sample));}
    stream.close();require(bool(stream),"could not write native WAV fixture");
    AudioSystem audio;audio.setMuted(true);
    const auto submitted=audio.play({"native-smoke",1,1,1},file);require(bool(submitted),"native play admission failed");
    bool started=false,terminal=false;HRESULT code=S_OK;AudioResultKind kind=AudioResultKind::Failed;
    until([&]{while(auto result=audio.takeResult()) {
        if(result->kind==AudioResultKind::Started)started=true;
        else {terminal=true;code=result->code;kind=result->kind;}
    }return terminal;},"native backend did not complete its playback");
    audio.requestStop();until([&]{return audio.stopped();},"native backend did not stop");
    if(code==HRESULT_FROM_WIN32(ERROR_DEVICE_NOT_AVAILABLE) || code==HRESULT_FROM_WIN32(ERROR_NOT_FOUND) ||
        code==HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND) || code==E_NOTIMPL) {
        std::cout<<"AUDIO_NATIVE_SKIP: native media/output unavailable, HRESULT="<<std::hex<<static_cast<unsigned long>(code)<<"; no actual-output pass claimed.\n";return 77;
    }
    require(started && kind==AudioResultKind::Completed && SUCCEEDED(code),"native backend failed decoded output playback");
    std::cout<<"AudioSystem native MF + XAudio2 muted-device buffer consumption and completion passed.\n";return 0;
}

int wmain(int argc,wchar_t** argv) {
    try {
        if(argc==2 && std::wstring_view(argv[1])==L"--power") {powerTransitions();std::cout<<"AudioSystem suspend edges, controls and recovery passed.\n";return 0;}
        if(argc==3 && std::wstring_view(argv[1])==L"--native")return nativeSmoke(std::filesystem::path(argv[2]));
        if(argc==2 && std::wstring_view(argv[1])==L"--tail") {completionWaitsForStreamEnd();emptyEofFinishesPreparedStream();std::cout<<"Natural completion waits for stream-end acknowledgement; empty streaming EOF completes.\n";return 0;}
        completionWaitsForStreamEnd();emptyEofFinishesPreparedStream();mixedAndReplace();cancelAndControls();stopAndReplayDiscardsIdleMasteringHistory();
        pausedMasteringHistoryBelongsToItsVoice();stoppingAnUnplayedVoiceKeepsThePausedVoiceHistory();limits();recoverAndSeek();
        powerTransitions();seekDuringDeviceRecovery();seekAtStreamingEnd();paceFailedOutputInitialization();memoryBudget();unreadResultPressure();
        std::cout<<"AudioSystem deterministic concurrency, lifecycle, recovery and budget checks passed.\n";return 0;
    } catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
}
