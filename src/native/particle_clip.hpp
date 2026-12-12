#pragma once
#include "particle_emitter_component.hpp"
#include "particle_clip_tuning.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace hud {
struct DecodedImage;
// Seconds from one shared playback start. Cubic coefficients use local time;
// sine uses bias + amplitude*sin(frequency*localTime + phase), in radians.
enum class ParticleCurveKind : std::uint32_t { Cubic, Sine };
struct ParticleCurveSegment {
    double begin{};
    ParticleCurveKind kind{};
    float a{},b{},c{},d{};
};
struct ParticleCurve { std::vector<ParticleCurveSegment> segments; float endValue{}; };
struct ParticleClipTrack { ParticleCurve x,y,size,opacity; };
struct ParticleClip { double duration{}; std::vector<ParticleClipTrack> tracks; };
struct ParticleClipSet {
    // Generous admission ceiling; storage grows only for actual baked tracks.
    static constexpr std::size_t variants=4,memoryLimit=64u*1024u*1024u;
    std::string key;
    std::array<ParticleClip,variants> clips;
    std::size_t bytes() const noexcept;
    static bool trackCountFitsBudget(std::size_t count) noexcept;
};
inline bool ParticleClipSet::trackCountFitsBudget(std::size_t count) noexcept {
    // Four curves with at least one segment each, in every cached variant.
    constexpr auto perParticle=variants*(sizeof(ParticleClipTrack)+4*sizeof(ParticleCurveSegment));
    return count && count<=(memoryLimit-sizeof(ParticleClipSet)-64)/perParticle;
}
struct ParticleClipRequest {
    ParticleEmitterComponent config;
    std::uint32_t width{},height{};
    double dpi{96};
    std::string key;
    std::shared_ptr<const DecodedImage> image;
    std::vector<std::string> protectedKeys;
    ParticleClipTuning tuning;
};
// Pure descriptor key: managed content identity, settings, baker version and
// physical monitor dimensions/DPI. Monitor origin deliberately does not enter it.
std::string particleClipKey(const ParticleEmitterComponent&,std::uint32_t width,
    std::uint32_t height,double dpi,std::wstring_view imageIdentity,const ParticleClipTuning& tuning={});
}
