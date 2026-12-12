#pragma once

#include <windows.h>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <stop_token>
#include <vector>

namespace hud {
inline constexpr std::uint32_t audioPcmSampleRate=48000;
inline constexpr std::uint32_t audioPcmChannels=2;
inline constexpr std::size_t audioDecodeChunkFrames=4800;
inline constexpr std::size_t audioDecodeMaxSampleBytes=1024*1024;

struct AudioMetadata {
    double durationSeconds{-1};
    bool seekable{};
    std::uint32_t sampleRate{audioPcmSampleRate},channels{audioPcmChannels};
    std::shared_ptr<void> storageLease;
};
struct AudioPcmChunk {
    std::vector<float> samples;
    std::uint64_t firstFrame{};
    bool endOfStream{};
    std::size_t frames() const noexcept { return samples.size()/audioPcmChannels; }
};
enum class AudioDecodeEventKind { Opened,Chunk,Seeked };
struct AudioDecodeEvent {
    AudioDecodeEventKind kind{AudioDecodeEventKind::Opened};
    HRESULT code{S_OK};
    std::uint64_t generation{};
    AudioMetadata metadata;
    std::shared_ptr<const AudioPcmChunk> chunk;
};
using AudioDecodeWake=std::function<void()>;

// All methods are nonblocking with respect to file I/O. One read may be pending
// per decoder. Seek invalidates pending read results; its acknowledgement must
// be consumed before another read. Cancellation and destruction never join.
class IAudioDecoder {
public:
    virtual ~IAudioDecoder()=default;
    virtual bool read(std::uint64_t generation)=0;
    virtual bool seek(std::uint64_t frame,std::uint64_t generation)=0;
    virtual void cancel() noexcept=0;
    virtual bool stopped() const noexcept=0;
    virtual std::optional<AudioDecodeEvent> take()=0;
};
using AudioDecoderFactory=std::function<std::shared_ptr<IAudioDecoder>(const std::filesystem::path&,AudioDecodeWake)>;

// One service owns two MTA workers, shared by every active source. Destroy the
// service on the audio controller's teardown path, before reporting it stopped:
// service destruction joins outstanding I/O; individual decoders never do so.
class AudioDecodeService final {
public:
    AudioDecodeService();
    ~AudioDecodeService();
    AudioDecodeService(const AudioDecodeService&)=delete;
    AudioDecodeService& operator=(const AudioDecodeService&)=delete;
    std::shared_ptr<IAudioDecoder> make(const std::filesystem::path&,AudioDecodeWake);
    void stop() noexcept;
private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};

// Library-worker import probe: validates native input type and decodes the
// first nonempty PCM chunk. It never opens an audio output device.
AudioMetadata probeAudioFile(const std::filesystem::path&,std::stop_token stop={});
} // namespace hud
