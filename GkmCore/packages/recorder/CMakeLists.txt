# Recorder core libraries: backend engine (`record`) and IPC control plane (`record_ipc`).

get_filename_component(_RECORDER_DEFAULT_PACKAGES_DIR "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
get_filename_component(_RECORDER_DEFAULT_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)

if (NOT DEFINED RECORDER_ROOT)
    set(RECORDER_ROOT "${_RECORDER_DEFAULT_ROOT}")
endif()
if (NOT DEFINED RECORDER_PACKAGES_DIR)
    set(RECORDER_PACKAGES_DIR "${_RECORDER_DEFAULT_PACKAGES_DIR}")
endif()
if (NOT DEFINED RECORDER_DEPS_DIR)
    set(RECORDER_DEPS_DIR "${RECORDER_ROOT}/deps")
endif()

# FFmpeg 9 headers are vendored under deps/ffmpeg9/include, next to the MSVC-style import
# libraries that were regenerated from the package's .def files. Only the runtime DLLs stay
# external: they are delay-loaded from <game>\_GkmSuite\ffmpeg\ (see encode/ffmpeg/ffmpeg_loader.cpp)
# and copied next to standalone bench/probe binaries when the shared dev package is available.
set(FFMPEG_INCLUDE_DIR "${RECORDER_DEPS_DIR}/ffmpeg9/include")
if (NOT EXISTS "${FFMPEG_INCLUDE_DIR}/libavcodec/avcodec.h")
    message(FATAL_ERROR "Vendored FFmpeg headers are missing: ${FFMPEG_INCLUDE_DIR}")
endif()

set(FFMPEG_DIR "${RECORDER_ROOT}/../other/ffmpeg-9.1-full_build-shared" CACHE PATH
    "FFmpeg 9 shared dev package (runtime DLLs only)")
if (NOT EXISTS "${FFMPEG_DIR}/bin/avcodec-63.dll")
    foreach (candidate
            "${RECORDER_ROOT}/../other/ffmpeg-9.1-full_build-shared"
            "${RECORDER_ROOT}/../ffmpeg-9.1-full_build-shared"
            "${RECORDER_ROOT}/../other/ffmpeg-9.1"
            "${RECORDER_ROOT}/../ffmpeg-9.1"
            "${RECORDER_ROOT}/ffmpeg-9.1"
            "${RECORDER_ROOT}/../other/ffmpeg-9.0.2"
            "${RECORDER_ROOT}/ffmpeg-9.0.2"
            "${RECORDER_ROOT}/../ffmpeg-9.0.2")
        if (EXISTS "${candidate}/bin/avcodec-63.dll")
            set(FFMPEG_DIR "${candidate}" CACHE PATH
                "FFmpeg 9 shared dev package (runtime DLLs only)" FORCE)
            break()
        endif()
    endforeach()
endif()
if (EXISTS "${FFMPEG_DIR}/bin/avcodec-63.dll")
    message(STATUS "recorder ffmpeg runtime: ${FFMPEG_DIR}/bin")
else()
    message(STATUS "recorder ffmpeg runtime: not found (standalone DLL copy disabled)")
endif()

# The package ships MinGW (dlltool) style import libraries: MSVC can link them, but /DELAYLOAD
# does not recognize them. These were regenerated from the .def files with
#   lib /def:<name>.def /machine:x64 /out:<name>.lib
set(FFMPEG_IMPORTS
    "${RECORDER_DEPS_DIR}/ffmpeg9/avcodec-63.lib"
    "${RECORDER_DEPS_DIR}/ffmpeg9/avformat-63.lib"
    "${RECORDER_DEPS_DIR}/ffmpeg9/avutil-61.lib"
    "${RECORDER_DEPS_DIR}/ffmpeg9/swscale-10.lib"
)

# FFmpeg DLLs are resolved at first use by a delay-load hook (see encode/ffmpeg/ffmpeg_loader.cpp),
# which lets us keep them in <game>\_GkmSuite\ffmpeg\ instead of the process search path.
set(FFMPEG_DELAYLOAD
    "/DELAYLOAD:avcodec-63.dll"
    "/DELAYLOAD:avformat-63.dll"
    "/DELAYLOAD:avutil-61.dll"
    "/DELAYLOAD:swscale-10.dll"
)

# =============================== Recorder shaders (fxc -> C++ headers) ===============================
# The HLSL lives in engine/gpu/shaders/, is compiled to DXBC C++ byte arrays at build time, and is
# embedded directly into the record library. Build-time compilation means a shader syntax error
# fails the build instead of the first recording, and the runtime needs neither d3dcompiler.dll
# nor Win32 .rc resources.
set(LIVE_RECORD_SHADER_DIR "${CMAKE_CURRENT_SOURCE_DIR}/engine/gpu/shaders")
set(LIVE_RECORD_SHADER_OUT "${CMAKE_CURRENT_BINARY_DIR}/live_record_shaders")
file(MAKE_DIRECTORY "${LIVE_RECORD_SHADER_OUT}/dxbc")

# Prefer the active Windows SDK environment/platform version before falling back to globbing.
set(_fxc_hints "")
if (DEFINED ENV{WindowsSdkVerBinPath} AND NOT "$ENV{WindowsSdkVerBinPath}" STREQUAL "")
    list(APPEND _fxc_hints "$ENV{WindowsSdkVerBinPath}x64" "$ENV{WindowsSdkVerBinPath}/x64")
endif()
if (CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION)
    if (DEFINED ENV{WindowsSdkDir} AND NOT "$ENV{WindowsSdkDir}" STREQUAL "")
        list(APPEND _fxc_hints
            "$ENV{WindowsSdkDir}bin/${CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION}/x64")
    endif()
    list(APPEND _fxc_hints
        "C:/Program Files (x86)/Windows Kits/10/bin/${CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION}/x64")
endif()
find_program(FXC_EXECUTABLE fxc HINTS ${_fxc_hints})
if (NOT FXC_EXECUTABLE)
    file(GLOB _fxc_sdk_candidates "C:/Program Files (x86)/Windows Kits/10/bin/*/x64/fxc.exe")
    if (_fxc_sdk_candidates)
        list(SORT _fxc_sdk_candidates COMPARE NATURAL)
        list(GET _fxc_sdk_candidates -1 FXC_EXECUTABLE)
    endif()
endif()
if (NOT FXC_EXECUTABLE OR NOT EXISTS "${FXC_EXECUTABLE}")
    message(FATAL_ERROR
        "fxc.exe not found. Install the Windows SDK (Visual Studio: 'Windows 11 SDK') — the recorder shaders are compiled at build time.")
endif()
message(STATUS "recorder shaders: fxc = ${FXC_EXECUTABLE}")

# entry:profile:source — each entry compiles to dxbc/<entry>.h defining kShader_<entry>.
set(LIVE_RECORD_SHADER_ENTRIES
    "VSMain:vs_5_0:convert.hlsl"
    "VSMainFlip:vs_5_0:convert.hlsl"
    "PSY:ps_5_0:convert.hlsl"
    "PSUV:ps_5_0:convert.hlsl"
    "PSY10:ps_5_0:convert.hlsl"
    "PSUV10:ps_5_0:convert.hlsl"
    "PSScale:ps_5_0:scale.hlsl"
    "PSMrt:ps_5_0:convert.hlsl"
    "PSMrt10:ps_5_0:convert.hlsl"
    "PSYHdr10:ps_5_0:convert.hlsl"
    "PSUVHdr10:ps_5_0:convert.hlsl"
    "PSMrtHdr10:ps_5_0:convert.hlsl"
    "CSHdr10:cs_5_0:convert.hlsl"
)

set(LIVE_RECORD_SHADER_HEADERS "")
foreach (entry IN LISTS LIVE_RECORD_SHADER_ENTRIES)
    string(REPLACE ":" ";" fields "${entry}")
    list(GET fields 0 entry_name)
    list(GET fields 1 entry_profile)
    list(GET fields 2 entry_source)
    set(out_header "${LIVE_RECORD_SHADER_OUT}/dxbc/${entry_name}.h")
    add_custom_command(
        OUTPUT "${out_header}"
        COMMAND "${FXC_EXECUTABLE}" /nologo /T ${entry_profile} /E ${entry_name} /O3
                /Fh "${out_header}" /Vn "kShader_${entry_name}"
                "${LIVE_RECORD_SHADER_DIR}/${entry_source}"
        DEPENDS "${LIVE_RECORD_SHADER_DIR}/${entry_source}"
                "${LIVE_RECORD_SHADER_DIR}/common.hlsl"
        COMMENT "Compiling recorder shader ${entry_name} (${entry_profile})"
        VERBATIM)
    list(APPEND LIVE_RECORD_SHADER_HEADERS "${out_header}")
endforeach()
set_source_files_properties(${LIVE_RECORD_SHADER_HEADERS} PROPERTIES GENERATED TRUE)

# Backend: GPU copy/convert/scale, FFmpeg encode/mux/probe, session lifecycle.
add_library(record STATIC
        common/util/log.cpp
    engine/probe/avoption_table.cpp
    engine/probe/encoder_probe.cpp
    engine/probe/probe_runner.cpp
    engine/encode/ffmpeg/avlog.cpp
    engine/encode/ffmpeg/cuda_bridge.cpp
    engine/encode/ffmpeg/d3d11_hwcontext.cpp
    engine/encode/ffmpeg/ffmpeg_loader.cpp
    engine/encode/policy/color_metadata.cpp
    engine/encode/policy/format_policy.cpp
    engine/encode/policy/options.cpp
    engine/encode/backends/cuda_backend.cpp
    engine/encode/backends/d3d11_backend.cpp
    engine/encode/backends/software_backend.cpp
    engine/encode/avcodec.cpp
    engine/encode/frame_writer.cpp
    engine/encode/muxer.cpp
    engine/gpu/d3d11_resources.cpp
    engine/gpu/d3d11_state.cpp
    engine/gpu/convert.cpp
    engine/gpu/readback_ring.cpp
    engine/gpu/scale.cpp
    engine/session.cpp
    ${LIVE_RECORD_SHADER_HEADERS}
)
target_include_directories(record PUBLIC
    ${RECORDER_PACKAGES_DIR}
)
target_include_directories(record PRIVATE
    ${FFMPEG_INCLUDE_DIR}
    "${LIVE_RECORD_SHADER_OUT}"
)
target_compile_definitions(record
    PUBLIC
        NOMINMAX
        _WIN32_WINNT=0x0A00
        UNICODE
        _UNICODE
    PRIVATE
        WIN32_LEAN_AND_MEAN
)
target_compile_options(record PRIVATE /utf-8 /W3 /EHsc)
target_link_libraries(record PRIVATE
    ${FFMPEG_IMPORTS}
    d3d11.lib
    dxgi.lib
    delayimp.lib
)
target_link_options(record INTERFACE ${FFMPEG_DELAYLOAD})

# Shared named-pipe framing, protocol, and server used by the game hook.
add_library(record_ipc STATIC
    ipc/pipe_framing.cpp
    ipc/protocol.cpp
    ipc/server.cpp
)
target_include_directories(record_ipc PUBLIC
    ${RECORDER_PACKAGES_DIR}
    ${RECORDER_DEPS_DIR}/nlohmann/include
)
target_link_libraries(record_ipc PUBLIC
    advapi32.lib
)
target_compile_definitions(record_ipc PUBLIC
    NOMINMAX
    WIN32_LEAN_AND_MEAN
    _WIN32_WINNT=0x0A00
    UNICODE
    _UNICODE
)
target_compile_options(record_ipc PRIVATE /utf-8 /W3 /EHsc)
