// Included by the native scene codec after Writer/Reader, inside its private
// namespace. These are the only records of saved central particle definitions.
std::wstring particleWideId(const std::string& value) {
    return std::wstring(value.begin(),value.end());
}
std::string particleNarrowId(const std::wstring& value) {
    auto id=narrowParticleId(value);
    if (!id) throw E_INVALIDARG;
    return std::move(*id);
}
void writeAssetParticleState(Writer& writer,const ProbeState& state) {
    if (state.particleDefinitions.empty() && state.eventBindings.empty()) return;
    const bool typed=hasDetailSceneOpenEvents(state.eventBindings);
    writer.pod(assetParticleStateTag);writer.pod<std::uint32_t>(typed?2:1);
    writer.pod(static_cast<std::uint32_t>(state.particleDefinitions.size()));
    for (const auto& definition:state.particleDefinitions) {
        writer.string(particleWideId(definition.assetId));writer.string(particleWideId(definition.revisionHash));
        writer.string(particleWideId(definition.id));writer.string(particleWideId(definition.scriptId));writer.string(definition.name);
        const auto& config=definition.config;
        writer.string(config.imagePath);
        writer.pod(config.count);writer.pod(config.emissionMs);writer.pod(config.lifeMinMs);writer.pod(config.lifeMaxMs);
        writer.pod(config.sizeMinDip);writer.pod(config.sizeMaxDip);
        writer.pod(static_cast<std::uint32_t>(config.sortingLayer));writer.pod(config.orderInLayer);
        writer.pod(static_cast<std::uint32_t>(config.tuning.values.size()));
        for (const auto value:config.tuning.values) writer.pod(value);
    }
    writer.pod(static_cast<std::uint32_t>(state.eventBindings.size()));
    for (const auto& binding:state.eventBindings) {
        writer.pod(binding.objectId);
        if (typed) writer.pod(binding.event);
    }
}
void readAssetParticleState(Reader& reader,ProbeState& state) {
    if (reader.pod<std::uint32_t>()!=assetParticleStateTag) throw HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    const auto version=reader.pod<std::uint32_t>();
    if (version!=1 && version!=2) throw HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    const auto count=reader.pod<std::uint32_t>();if (count>stateLimits::objects) throw E_INVALIDARG;
    state.particleDefinitions.reserve(count);
    for (std::uint32_t index=0;index<count;++index) {
        AssetParticleDefinition definition;
        definition.assetId=particleNarrowId(reader.string());definition.revisionHash=particleNarrowId(reader.string());
        definition.id=particleNarrowId(reader.string());definition.scriptId=particleNarrowId(reader.string());definition.name=reader.string();
        auto& config=definition.config;config.imagePath=reader.string();
        config.count=reader.pod<std::uint32_t>();config.emissionMs=reader.pod<std::uint32_t>();
        config.lifeMinMs=reader.pod<std::uint32_t>();config.lifeMaxMs=reader.pod<std::uint32_t>();
        config.sizeMinDip=reader.pod<double>();config.sizeMaxDip=reader.pod<double>();
        config.sortingLayer=static_cast<SortingLayer>(reader.pod<std::uint32_t>());config.orderInLayer=reader.pod<std::int64_t>();
        const auto values=reader.pod<std::uint32_t>();if (values>config.tuning.values.size()) throw E_INVALIDARG;
        for (std::uint32_t at=0;at<values;++at) config.tuning.values[at]=reader.pod<double>();
        if (!definition.valid()) throw E_INVALIDARG;
        state.particleDefinitions.push_back(std::move(definition));
    }
    const auto bindings=reader.pod<std::uint32_t>();if (bindings>stateLimits::objects) throw E_INVALIDARG;
    state.eventBindings.reserve(bindings);
    for (std::uint32_t index=0;index<bindings;++index) {
        const auto object=reader.pod<std::uint64_t>();
        const auto event=version==1?PlaybackEvent::Click:reader.pod<PlaybackEvent>();
        state.eventBindings.push_back({object,event});
    }
    if (!validAssetParticleState(state.particleDefinitions,state.eventBindings,stateLimits::objects)) throw E_INVALIDARG;
}
