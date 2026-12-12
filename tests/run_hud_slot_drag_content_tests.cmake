if(NOT DEFINED HUD_SLOT_DRAG_EXE OR NOT DEFINED HUD_REPOSITORY OR NOT DEFINED HUD_FIXTURE_PARENT)
    message(FATAL_ERROR "The headless native fixture, actual repository and isolated parent are required")
endif()
# The native fixture validates/canonicalizes wide paths before creating its
# isolated directory. CMake REAL_PATH crashes on the supported emoji path.
string(TIMESTAMP _stamp "%Y%m%dT%H%M%SZ" UTC)
string(RANDOM LENGTH 10 ALPHABET 0123456789abcdef _nonce)
set(_root "${HUD_FIXTURE_PARENT}/slot-drag-${_stamp}-${_nonce}")
execute_process(COMMAND "${HUD_SLOT_DRAG_EXE}" "${HUD_REPOSITORY}" "${_root}"
    RESULT_VARIABLE _result)
if(NOT _result EQUAL 0)
    message(FATAL_ERROR "Headless actual-source Item drag fixture failed (${_result}); retained at ${_root}")
endif()
