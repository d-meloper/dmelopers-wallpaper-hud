#pragma once
#include "native/asset_particle.hpp"
#include "particle_effect_runtime.hpp"
#include <map>
#include <set>
#include <span>

namespace probe_test { class NativeProbeHost; }

namespace hud {
class Probe;
struct ImageResult;
struct DecodedImage;
struct DetailOpenPlayback {
    std::uint64_t detailId{},revision{};
};
// One application runtime for all registered asset particles. Definitions are
// immutable during playback; native authoring owns their saved source values.
class ParticleSystem {
public:
    void synchronize(Probe& host);
    bool receive(Probe& host,const ImageResult& result);
    void play(Probe& host,std::uint64_t objectId,std::optional<DetailOpenPlayback> opening={});
    void cancelDetailOpenPlayback(Probe& host);
    bool advance(Probe& host,ParticleEffectRuntime::Clock::time_point now,bool commit=false);
    void stop(Probe& host,bool refresh=false,bool cancelPreparation=false);
    void suspend(Probe& host);
    void discardDisplayResources(Probe& host);
    void synchronizeDisplayPlayback(Probe& host);
    bool sameScene(const std::string& scene,std::uint64_t epoch) const noexcept { return registeredScene_==scene && registeredEpoch_==epoch; }
    bool active() const noexcept { return particleEffect_.active(); }
    auto nextDeadline() const noexcept { return particleEffect_.nextDeadline(); }
    unsigned surface() const noexcept { return particleEffectSurface_; }
    const PixelRect& bounds() const noexcept { return particleEffectBounds_; }
    bool maintenanceDirty() const noexcept { return particleMaintenanceDirty_; }
    bool loading() const noexcept { return loadingParticleImageRequest_.has_value(); }
    bool handlesClick(std::uint64_t objectId) const { return clickBindings_.contains(objectId); }
    std::shared_ptr<const AssetParticleDefinition> definition(std::uint64_t objectId) const {
        const auto found=resolved_.find(objectId);return found==resolved_.end()?nullptr:found->second;
    }
    void reset(Probe& host);
private:
    friend class probe_test::NativeProbeHost;
    void registerScene(Probe& host);
    void cancelPendingPreparation(Probe& host);
    ParticleEffectRuntime particleEffect_;
    std::map<std::string,std::shared_ptr<const AssetParticleDefinition>> definitions_;
    std::map<std::uint64_t,std::shared_ptr<const AssetParticleDefinition>> resolved_;
    std::string scopeMetadata_;
    std::map<std::uint64_t,AssetParticleScope> scopes_;
    std::set<std::uint64_t> clickBindings_,detailOpenBindings_;
    std::optional<std::uint64_t> detailOpenWarmup_;
    std::string oversizedDetailOpenClip_;
    std::string registeredScene_;
    std::uint64_t registeredEpoch_{};
    std::shared_ptr<const AssetParticleDefinition> activeDefinition_;
    struct PlayRequest {
        std::uint64_t objectId{};
        std::optional<DetailOpenPlayback> opening;
    };
    std::optional<PlayRequest> pendingPlay_;
    bool playingDetailOpen_{};
    std::map<std::wstring,std::optional<std::shared_ptr<const DecodedImage>>> particleImages_;
    struct ParticleImageRequest { std::wstring path;std::uint64_t generation{};std::string clipKey; };
    std::optional<ParticleImageRequest> loadingParticleImageRequest_;
    struct ParticleClipEntry {
        std::shared_ptr<const ParticleClipSet> clips;
        std::uint64_t used{};
        std::optional<std::size_t> lastVariant;
    };
    std::map<std::string,ParticleClipEntry> particleClips_;
    std::set<std::string> particleClipAttempts_;
    std::string particleClipPriority_;
    std::shared_ptr<const ParticleClipSet> particleEffectClips_;
    std::uint64_t particleClipUse_{};
    std::vector<std::string> particleClipLiveKeys_;
    std::string particleClipProtectedKey_;
    bool particleClipKeysPublished_{},particleMaintenanceDirty_{true};
    std::shared_ptr<const DecodedImage> particleEffectImage_;
    std::string particleEffectScene_;
    std::uint64_t particleEffectEpoch_{},particleEffectSeed_{};
    unsigned particleEffectSurface_{};
    PixelRect particleEffectBounds_{};
    std::wstring particleEffectMonitor_;
    std::size_t particleEffectVariant_{};
};
}
