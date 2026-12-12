#pragma once

#include "audio_decode.hpp"
#include <windows.h>
#include <atomic>
#include <compare>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace hud {

struct AudioOwner {
    std::string sceneId;
    std::uint64_t sceneEpoch{},objectId{},bindingGeneration{};
    auto operator<=>(const AudioOwner&) const = default;
};
struct AudioPlaybackHandle {
    std::uint64_t value{},system{};
    explicit operator bool() const noexcept { return value!=0 && system!=0; }
    auto operator<=>(const AudioPlaybackHandle&) const = default;
};
enum class AudioUsage { Effect,Music };
enum class AudioConflict { Replace,Overlap,IgnoreWhilePlaying };
struct AudioPlayOptions {
    AudioUsage usage{AudioUsage::Effect};
    AudioConflict conflict{AudioConflict::Replace};
    bool loop{};
    float volume{1.0f};
    std::string exclusiveGroup; // Nonempty groups require Replace policy.
};
enum class AudioPlaybackState { Preparing,Playing,Paused,Recovering };
enum class AudioResultKind { Started,Completed,Stopped,Replaced,Cancelled,Failed,Ignored };
struct AudioResult {
    AudioPlaybackHandle handle;
    AudioOwner owner;
    AudioResultKind kind{AudioResultKind::Failed};
    HRESULT code{E_FAIL};
    std::wstring message;
};
struct AudioSubmitResult {
    HRESULT code{E_FAIL};
    AudioPlaybackHandle handle;
    explicit operator bool() const noexcept { return SUCCEEDED(code) && bool(handle); }
};
struct AudioPlaybackView {
    AudioPlaybackHandle handle;
    AudioOwner owner;
    AudioPlaybackState state{AudioPlaybackState::Preparing};
    double positionSeconds{},durationSeconds{-1};
    bool loop{},streaming{},seekable{};
};
struct AudioRuntimeSnapshot {
    std::vector<AudioPlaybackView> playbacks;
    std::size_t pcmBytes{},cacheBytes{},peakPcmBytes{},pendingCommands{};
    unsigned streams{},sourceVoices{};
    HRESULT backendCode{S_OK};
    bool outputReady{},stopped{true};
};

// These notification records are also the small injectable backend boundary.
// Realtime callbacks only change atomics and SetEvent(wake); their owners remain
// alive until the corresponding voice/device has been destroyed.
struct AudioVoiceSignal {
    std::atomic<std::uint64_t> completedBuffers{};
    std::atomic<bool> ended{};
    std::atomic<HRESULT> error{S_OK};
    HANDLE wake{};
};
struct AudioOutputSignal {
    std::atomic<bool> deviceChanged{};
    std::atomic<HRESULT> error{S_OK};
    HANDLE wake{};
};
class IAudioOutputVoice {
public:
    virtual ~IAudioOutputVoice()=default;
    virtual HRESULT submit(const float* samples,std::size_t frames,bool endOfStream,bool loop)=0;
    virtual HRESULT start()=0;
    virtual HRESULT pause()=0;
    virtual HRESULT finish()=0;
    virtual HRESULT volume(float value)=0;
    virtual std::uint64_t consumedFrames() const noexcept=0;
};
class IAudioOutput {
public:
    virtual ~IAudioOutput()=default;
    virtual HRESULT initialize()=0;
    virtual bool defaultDeviceAvailable() const noexcept=0;
    virtual std::unique_ptr<IAudioOutputVoice> createVoice(std::shared_ptr<AudioVoiceSignal> signal,HRESULT& code)=0;
    virtual HRESULT masterVolume(float value)=0;
    virtual HRESULT discardMasteringHistory()=0;
    virtual void idle(bool value)=0;
};
using AudioOutputFactory=std::function<std::unique_ptr<IAudioOutput>(std::shared_ptr<AudioOutputSignal>)>;

// One app-owned runtime. Public commands do no disk/decoder/output work. The
// controller is lazy and output creation starts only after an explicit play.
// A stopped system is terminal; construct a new owner for a new app lifetime.
class AudioSystem {
public:
    struct Dependencies {
        AudioDecoderFactory decoder;
        AudioOutputFactory output;
    };
    static constexpr unsigned maxPlaybacks=32,maxStreams=4,maxCommands=128;
    static constexpr std::size_t pcmBudget=64ull*1024*1024,clipBudget=4ull*1024*1024;
    static constexpr double clipSeconds=10.0;

    AudioSystem();
    explicit AudioSystem(Dependencies dependencies);
    ~AudioSystem();
    AudioSystem(const AudioSystem&)=delete;
    AudioSystem& operator=(const AudioSystem&)=delete;

    // Notifications are hints; takeResult/snapshot remain authoritative. Bind
    // before first play and retain the HWND until stopped() is acknowledged.
    void bind(HWND window,UINT resultMessage,UINT stoppedMessage);
    AudioSubmitResult play(AudioOwner owner,std::filesystem::path source,AudioPlayOptions options={});
    AudioSubmitResult playPlaylist(AudioOwner owner,std::span<const std::wstring> tracks,AudioPlayOptions options={});
    bool pause(AudioPlaybackHandle handle);
    bool resume(AudioPlaybackHandle handle);
    bool seek(AudioPlaybackHandle handle,double seconds);
    bool setVolume(AudioPlaybackHandle handle,float volume);
    bool setMasterVolume(float volume);
    void setMuted(bool muted);
    void stop(AudioPlaybackHandle handle);
    void stopOwner(const AudioOwner& owner);
    void stopObject(const std::string& sceneId,std::uint64_t sceneEpoch,std::uint64_t objectId);
    void stopAll();
    void suspend();
    void resumeFromSuspend();
    void requestStop() noexcept;
    bool stopped() const noexcept;
    std::optional<AudioResult> takeResult();
    AudioRuntimeSnapshot snapshot() const;

private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};

} // namespace hud
