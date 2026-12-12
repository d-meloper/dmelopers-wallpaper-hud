// Independent, versioned optional scene tail. Existing particle records retain their bytes.
constexpr std::uint32_t audioPlaylistStateTag=0x4c504441;
void writeAudioPlaylistState(Writer& writer,const AudioSceneState& audio) {
    if (audio.empty()) return;
    const bool typed=audio.hasDetailSceneOpenEvents();
    writer.pod(audioPlaylistStateTag);writer.pod<std::uint32_t>(typed?2:1);
    writer.pod(static_cast<std::uint32_t>(audio.playlists.size()));
    for (const auto& value:audio.playlists) {
        writer.string(particleWideId(value.assetId));writer.string(particleWideId(value.revisionHash));
        writer.string(particleWideId(value.id));writer.string(particleWideId(value.scriptId));writer.string(value.name);
        writer.pod(static_cast<std::uint32_t>(value.tracks.size()));
        for (const auto& path:value.tracks) writer.string(path);
    }
    writer.pod(static_cast<std::uint32_t>(audio.events.size()));
    for (const auto& event:audio.events) {
        writer.pod(event.objectId);
        if (typed) writer.pod(event.event);
    }
}
void readAudioPlaylistState(Reader& reader,AudioSceneState& audio) {
    if (reader.pod<std::uint32_t>()!=audioPlaylistStateTag) throw HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    const auto version=reader.pod<std::uint32_t>();
    if (version!=1 && version!=2) throw HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    const auto count=reader.pod<std::uint32_t>();if (count>stateLimits::objects) throw E_INVALIDARG;
    for (std::uint32_t index=0;index<count;++index) {
        AssetAudioPlaylist value;
        value.assetId=particleNarrowId(reader.string());value.revisionHash=particleNarrowId(reader.string());
        value.id=particleNarrowId(reader.string());value.scriptId=particleNarrowId(reader.string());value.name=reader.string();
        const auto tracks=reader.pod<std::uint32_t>();if (!tracks || tracks>256) throw E_INVALIDARG;
        for (std::uint32_t at=0;at<tracks;++at) value.tracks.push_back(reader.string());
        audio.playlists.push_back(std::move(value));
    }
    const auto events=reader.pod<std::uint32_t>();if (events>stateLimits::objects) throw E_INVALIDARG;
    for (std::uint32_t index=0;index<events;++index) {
        const auto object=reader.pod<std::uint64_t>();
        const auto event=version==1?PlaybackEvent::Click:reader.pod<PlaybackEvent>();
        audio.events.push_back({object,event});
    }
    if (!audio.valid(stateLimits::objects)) throw E_INVALIDARG;
}
