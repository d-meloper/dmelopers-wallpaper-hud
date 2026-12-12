// Native host adapters; the centralized system owns all playback state.
#include "native/domains/particles/particle_system_controller.inl"
void Probe::synchronizeParticleImages() { particleSystem_.synchronize(*this); }
bool Probe::receiveParticleImage(const ImageResult& result) {
    return particleSystem_.receive(*this,result);
}
void Probe::startParticleEffect(ObjectId id) { particleSystem_.play(*this,id); }
bool Probe::advanceParticleEffect(ParticleEffectRuntime::Clock::time_point now,bool commit) { return particleSystem_.advance(*this,now,commit); }
void Probe::cancelParticleEffect(bool refresh) { particleSystem_.stop(*this,refresh); }
