# The formal USER target calls this after the shared release transport exists.
set(HUD_APP_UPDATE_CHANNEL "stable" CACHE STRING "DMeloper's Wallpaper HUD app update channel")
set_property(CACHE HUD_APP_UPDATE_CHANNEL PROPERTY STRINGS stable test)
set(HUD_APP_UPDATE_REPOSITORY "" CACHE STRING "GitHub repository for the isolated app update test channel")
set(HUD_APP_UPDATE_REPOSITORY_ID "" CACHE STRING "Pinned GitHub numeric app repository ID")

function(hud_configure_app_update target)
    if(NOT HUD_DISTRIBUTION_BUILD OR NOT target STREQUAL "WallpaperHUD" OR NOT TARGET wallpaper_hud_release_transport)
        message(FATAL_ERROR "App updates require the formal WallpaperHUD target and its release transport")
    endif()

    set(official_repo "d-meloper/dmelopers-wallpaper-hud")
    set(official_repo_id 1488742530)
    set(channel "${HUD_APP_UPDATE_CHANNEL}")
    if(channel STREQUAL "stable")
        set(identity_channel "official")
        set(repository "${official_repo}")
        if(HUD_APP_UPDATE_REPOSITORY AND NOT HUD_APP_UPDATE_REPOSITORY STREQUAL official_repo)
            message(FATAL_ERROR "The stable app update repository is fixed")
        endif()
    elseif(channel STREQUAL "test")
        set(identity_channel "test")
        set(repository "${HUD_APP_UPDATE_REPOSITORY}")
        if(NOT repository MATCHES "^([a-z0-9][a-z0-9-]*)/([a-z0-9][a-z0-9_.-]*)$")
            message(FATAL_ERROR "The test app update channel requires a separate GitHub repository")
        endif()
        string(LENGTH "${CMAKE_MATCH_1}" owner_length)
        string(LENGTH "${CMAKE_MATCH_2}" repository_length)
        if(owner_length GREATER 39 OR repository_length GREATER 100 OR repository MATCHES "\\.$" OR
            repository STREQUAL official_repo OR repository MATCHES "/dmelopers-wallpaper-hud-assets(-downloads)?$")
            message(FATAL_ERROR "Invalid test app update repository")
        endif()
    else()
        message(FATAL_ERROR "The app update channel must be stable or test")
    endif()

    set(repository_id 0)
    if(NOT "${HUD_APP_UPDATE_REPOSITORY_ID}" STREQUAL "")
        if(NOT HUD_APP_UPDATE_REPOSITORY_ID MATCHES "^[1-9][0-9]*$" OR
            HUD_APP_UPDATE_REPOSITORY_ID GREATER 9007199254740991)
            message(FATAL_ERROR "App updates require a positive GitHub repository ID")
        endif()
        if((channel STREQUAL "stable" AND NOT HUD_APP_UPDATE_REPOSITORY_ID STREQUAL official_repo_id) OR
            (channel STREQUAL "test" AND HUD_APP_UPDATE_REPOSITORY_ID STREQUAL official_repo_id))
            message(FATAL_ERROR "The GitHub repository ID does not belong to the app update channel")
        endif()
        set(repository_id "${HUD_APP_UPDATE_REPOSITORY_ID}")
    endif()

    set(app_source "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../src/native/domains/app_update")
    set(identities "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../installer/wix/identities.json")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${identities}")
    file(READ "${identities}" installer_identities)
    string(JSON bundle_code GET "${installer_identities}" "${identity_channel}" bundle)
    string(JSON msi_code GET "${installer_identities}" "${identity_channel}" msi)
    configure_file("${app_source}/installed_policy.hpp.in"
        "${CMAKE_CURRENT_BINARY_DIR}/generated/hud_app_update_policy.hpp" @ONLY)
    target_sources(${target} PRIVATE
        "${app_source}/app_update_feed.cpp"
        "${app_source}/app_update.cpp")
    target_include_directories(${target} PRIVATE
        "${CMAKE_CURRENT_BINARY_DIR}/generated"
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../src")
    target_link_libraries(${target} PRIVATE wallpaper_hud_release_transport bcrypt advapi32)
endfunction()
