#pragma once
#include "particle_clip.hpp"
#include <filesystem>
#include <stop_token>
#include <span>

namespace hud {
// Runs only on the image worker. Disk failure does not discard a baked set.
std::shared_ptr<const ParticleClipSet> prepareParticleClips(const ParticleClipRequest&,
    const std::filesystem::path& cacheRoot,std::stop_token stop={});
// Authoritative current keys; only active keys are protected from disk LRU.
// False leaves collection pending for a later event, without an idle timer.
bool collectParticleClips(const std::filesystem::path&,std::span<const std::string> retainedKeys,
    std::span<const std::string> protectedKeys={},std::stop_token stop={});
}
