# Motion-cache identity follows its implementation as well as its settings.
# Add future baker implementation dependencies here when splitting the baker.
function(hud_configure_particle_baker source_root)
    set(_hud_particle_baker_inputs
        src/native/particle_clip_cache.cpp
        src/native/particle_clip.hpp
        src/native/particle_clip_tuning.hpp
        src/native/particle_emitter_component.hpp)
    set(_hud_particle_baker_hashes "")
    foreach(_hud_particle_baker_input IN LISTS _hud_particle_baker_inputs)
        set(_hud_particle_baker_path "${source_root}/${_hud_particle_baker_input}")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_hud_particle_baker_path}")
        file(SHA256 "${_hud_particle_baker_path}" _hud_particle_baker_hash)
        string(APPEND _hud_particle_baker_hashes "${_hud_particle_baker_input}:${_hud_particle_baker_hash}\n")
    endforeach()
    string(SHA256 _hud_particle_baker_signature "${_hud_particle_baker_hashes}")
    set_source_files_properties("${source_root}/src/native/particle_clip_cache.cpp" PROPERTIES
        COMPILE_DEFINITIONS "HUD_PARTICLE_BAKER_SIGNATURE=\"${_hud_particle_baker_signature}\"")
endfunction()
