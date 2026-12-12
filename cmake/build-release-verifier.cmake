if(DEFINED ENV{CARGO_HOME})
    set(cargo_home "$ENV{CARGO_HOME}")
else()
    set(cargo_home "$ENV{USERPROFILE}/.cargo")
endif()

# Build the separator inside this process. MSBuild project XML cannot store the
# control character used by Cargo to preserve arguments containing spaces.
string(ASCII 31 rust_flag_separator)
if(HUD_VERIFY_STATIC_CRT)
    set(rust_flags "-C${rust_flag_separator}target-feature=+crt-static")
else()
    set(rust_flags "-C${rust_flag_separator}target-feature=-crt-static")
endif()
foreach(prefix_root IN ITEMS HUD_RELEASE_SOURCE_ROOT cargo_home)
    string(REPLACE "\\" "/" prefix_forward "${${prefix_root}}")
    string(REPLACE "/" "\\" prefix_native "${prefix_forward}")
    string(APPEND rust_flags
        "${rust_flag_separator}--remap-path-prefix=${prefix_forward}=/${prefix_root}"
        "${rust_flag_separator}--remap-path-prefix=${prefix_native}=/${prefix_root}")
endforeach()

unset(ENV{RUSTFLAGS})
set(ENV{CARGO_ENCODED_RUSTFLAGS} "${rust_flags}")
execute_process(
    COMMAND "${HUD_RELEASE_CARGO}" build --manifest-path "${HUD_RELEASE_SOURCE_ROOT}/src/content/minisign/Cargo.toml"
        --target-dir "${HUD_VERIFY_OUTPUT}" --target x86_64-pc-windows-msvc --release --locked
    RESULT_VARIABLE cargo_status)
if(NOT cargo_status STREQUAL "0")
    message(FATAL_ERROR "Cannot build the pinned Minisign verifier (${cargo_status}).")
endif()
