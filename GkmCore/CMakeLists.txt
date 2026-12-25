cmake_minimum_required(VERSION 3.15)
project(gakumas_minimal LANGUAGES C CXX ASM_MASM RC)

# Output directory settings
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

# Release config → project-root/Release
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_SOURCE_DIR}/Release")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY_RELEASE "${CMAKE_SOURCE_DIR}/Release")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY_RELEASE "${CMAKE_SOURCE_DIR}/Release")

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Single source of truth for the mod's data directory name (see CONFIG_DIR and
# record::kDataDirName). Passed as a bare token so no quoting is involved.
set(GKMHOOK_DATA_DIR_NAME "_GkmSuite" CACHE STRING "Mod data directory name next to the proxy DLL")
set(GKMHOOK_VERSION "" CACHE STRING "Build version string (YYYY.MM.DD; empty = current build date)")
if(NOT GKMHOOK_VERSION)
    string(TIMESTAMP GKMHOOK_EFFECTIVE_VERSION "%Y.%m.%d")
else()
    set(GKMHOOK_EFFECTIVE_VERSION "${GKMHOOK_VERSION}")
endif()
add_compile_definitions(
    GKMHOOK_DATA_DIR_NAME=${GKMHOOK_DATA_DIR_NAME}
    GKMHOOK_VERSION=${GKMHOOK_EFFECTIVE_VERSION}
)

if(MSVC)
    add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:/utf-8>)
    add_compile_options($<$<COMPILE_LANGUAGE:CXX>:/std:c++latest>)
    # Parallel compilation within each project (MSBuild /m only parallelizes projects)
    add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:/MP>)
    add_compile_definitions(
        NOMINMAX
        _WIN32_WINNT=0x0A00
    )
endif()


# MinHook source (managed via tools/fetch_deps.py, tracked in git)
set(MINHOOK_SOURCES
    deps/minhook/src/buffer.c
    deps/minhook/src/hook.c
    deps/minhook/src/trampoline.c
)
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    list(APPEND MINHOOK_SOURCES deps/minhook/src/hde/hde64.c)
else()
    list(APPEND MINHOOK_SOURCES deps/minhook/src/hde/hde32.c)
endif()

# Common hook sources shared by all proxy DLL targets
set(HOOK_SOURCES
    # Core
    src/core/bootstrap.cpp
    src/core/hook_installer.cpp
    src/core/hook_engine.cpp
    src/core/plugin/plugin_manager.cpp
    src/core/plugin/plugin_updater.cpp
    src/core/util/startup_probe.cpp
    src/core/util/version.cpp
    # IL2CPP
    src/il2cpp/api.cpp
    src/il2cpp/resolve.cpp
    # State
    src/state/state_core.cpp
    src/state/lifecycle_state.cpp
    src/state/lifecycle_events.cpp
    src/state/scene_events.cpp
    src/state/adv_scene_probe.cpp
    # Config
    src/core/config/base.cpp
    src/view/config/view.cpp
    src/view/config/host.cpp
    # Render subsystem
    src/render/camera.cpp
    src/render/vlsrp.cpp
    src/render/coordinator.cpp
    src/render/quality_tuner.cpp
    src/render/uber_hdr.cpp
    src/render/live_photo.cpp
    # Landscape adaptation
    src/landscape/window/controller.cpp
    src/landscape/window/hooks.cpp
    src/landscape/window/snapshot.cpp
    src/landscape/layout/adv_vertical.cpp
    src/landscape/layout/adv_horizontal.cpp
    src/landscape/layout/live.cpp
    src/landscape/anim/anim_utils.cpp
    src/landscape/anim/adv_transition.cpp
    src/landscape/anim/produce_effects.cpp
    src/landscape/anim/common_loading.cpp
    src/landscape/anim/hif_loading.cpp
    src/landscape/ui/sheet_scale.cpp
    src/landscape/ui/sheet_tips.cpp
    src/landscape/ui/outgame_footer.cpp
    src/landscape/ui/touch_coord.cpp
    # Features
    src/features/camera/flight_input.cpp
    src/features/live/metadata.cpp
    src/features/live/playback.cpp
    src/features/live/hud_bridge.cpp
    src/features/live/sweat.cpp
    src/features/live/lyrics.cpp
    src/features/live_panorama/panorama.cpp
    src/features/live_panorama/drone_controller.cpp
    src/features/live_audio/fsb_unpack.cpp
    src/features/live_audio/capture.cpp
    src/features/photography/camera.cpp
    src/features/hdr_photo/capture.cpp
    # Views (Direct2D + DirectComposition)
    src/view/splash_screen.cpp
    src/view/common/overlay_runtime.cpp
    src/view/common/overlay_window.cpp
    src/view/live_bar/view.cpp
    src/view/live_bar/host.cpp
    src/view/camera/hud_view.cpp
    src/view/camera/controls_view.cpp
    src/view/camera/host.cpp
    src/view/footer/view.cpp
    src/view/footer/host.cpp
    src/view/plugin_panel/view.cpp
    src/view/plugin_panel/host.cpp
    src/view/dialog/dcomp_overlay.cpp
    src/view/dialog/prompt_dialog.cpp
    src/view/dialog/notify_dialog.cpp
    src/view/toast/toast_overlay.cpp
    # System patches
    src/patches/gc_guard.cpp
    src/patches/html_dump.cpp
    src/patches/dmm_bypass.cpp
    src/patches/dmm_shortcut.cpp
    src/patches/d3d12_compute_compat.cpp
    src/patches/swing_physics_fix.cpp
    src/patches/cloth_null_guard.cpp
    src/patches/safe_area.cpp
)

option(GKMHOOK_ENABLE_RECORDER "Build Live Recorder subsystem" ON)
set(GKMHOOK_RECORDER_ENABLED OFF)
if (GKMHOOK_ENABLE_RECORDER AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/packages/recorder/CMakeLists.txt")
    set(GKMHOOK_RECORDER_ENABLED ON)
    list(APPEND HOOK_SOURCES
        src/features/live_record/controller.cpp       # Session state machine, hook, telemetry, look state
        src/features/live_record/game_device.cpp      # D3D11CreateDevice adapter capture
        src/features/live_record/scene_bridge.cpp     # VLSRP / HDR target, timeline & look bridge
        src/features/live_record/look_guard.cpp       # Temporary viewport/supersample/sweat override
        src/features/live_record/ipc_server.cpp       # Named-pipe control API for the standalone CLI/TUI
        src/features/live_record/time_lock.cpp        # captureDelta time lock
        src/features/live_record/hdr_target.cpp       # Post-UberPost double-buffered HDR video target
    )
endif()

# Proxy DLL sources (auto-generated when missing; run target `update_dll_proxies` to refresh)
set(DLL_PROXY_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src/core/dllproxy")
set(DLL_PROXY_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_dll_proxy.py")
if(DEFINED ENV{SystemRoot} AND NOT "$ENV{SystemRoot}" STREQUAL "")
    file(TO_CMAKE_PATH "$ENV{SystemRoot}/System32" DLL_PROXY_SYSTEM32)
else()
    set(DLL_PROXY_SYSTEM32 "C:/Windows/System32")
endif()

find_package(Python3 COMPONENTS Interpreter QUIET)

set(DLL_PROXY_SPECS
    "version.dll|proxy.cpp|version.asm|version.def"
    "winmm.dll|proxy_winmm.cpp|winmm.asm|winmm.def"
)
set(DLL_PROXY_UPDATE_COMMANDS)

foreach(_spec IN LISTS DLL_PROXY_SPECS)
    string(REPLACE "|" ";" _parts "${_spec}")
    list(GET _parts 0 _dll_name)
    list(GET _parts 1 _cpp_name)
    list(GET _parts 2 _asm_name)
    list(GET _parts 3 _def_name)

    set(_proxy_args
        "${DLL_PROXY_SCRIPT}"
        "${DLL_PROXY_SYSTEM32}/${_dll_name}"
        --out-dir "${DLL_PROXY_DIR}"
        --cpp "${_cpp_name}"
        --asm "${_asm_name}"
        --def "${_def_name}"
    )

    if(NOT EXISTS "${DLL_PROXY_DIR}/${_cpp_name}" OR
       NOT EXISTS "${DLL_PROXY_DIR}/${_asm_name}" OR
       NOT EXISTS "${DLL_PROXY_DIR}/${_def_name}")
        if(NOT Python3_Interpreter_FOUND)
            message(FATAL_ERROR "Missing DLL proxy files for ${_dll_name} and Python3 was not found to generate them.")
        endif()
        if(NOT EXISTS "${DLL_PROXY_SCRIPT}")
            message(FATAL_ERROR "Missing DLL proxy files for ${_dll_name} and generator script not found: ${DLL_PROXY_SCRIPT}")
        endif()
        message(STATUS "Generating missing DLL proxy files for ${_dll_name}...")
        execute_process(
            COMMAND "${Python3_EXECUTABLE}" ${_proxy_args}
            RESULT_VARIABLE _proxy_rc
        )
        if(NOT _proxy_rc EQUAL 0)
            message(FATAL_ERROR "Failed to generate DLL proxy files for ${_dll_name} (exit ${_proxy_rc}).")
        endif()
    endif()

    if(Python3_Interpreter_FOUND AND EXISTS "${DLL_PROXY_SCRIPT}")
        list(APPEND DLL_PROXY_UPDATE_COMMANDS COMMAND "${Python3_EXECUTABLE}" ${_proxy_args})
    endif()
endforeach()

if(DLL_PROXY_UPDATE_COMMANDS)
    add_custom_target(update_dll_proxies
        ${DLL_PROXY_UPDATE_COMMANDS}
        COMMENT "Regenerating DLL proxy sources from ${DLL_PROXY_SYSTEM32}"
        VERBATIM
    )
endif()

# version.dll proxy sources
set(VERSION_PROXY_SOURCES
    src/core/dllproxy/proxy.cpp
    src/core/dllproxy/version.asm
    src/core/dllproxy/version.def
)

# winmm.dll proxy sources
set(WINMM_PROXY_SOURCES
    src/core/dllproxy/proxy_winmm.cpp
    src/core/dllproxy/winmm.asm
    src/core/dllproxy/winmm.def
)

# Include dirs
set(INCLUDE_DIRS
    include
    src
    deps/minhook/include
    deps/miniz
    deps/nlohmann/include
    deps
)

# Third-party miniz (MIT) for safe plugin package extraction
add_library(gkm_miniz STATIC
    deps/miniz/miniz.c
)
target_include_directories(gkm_miniz PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/deps/miniz"
)
if(MSVC)
    target_compile_options(gkm_miniz PRIVATE /W0)
endif()

enable_testing()
option(GKMHOOK_BUILD_TESTS "Build standalone C++ tests and harnesses" ON)
if (GKMHOOK_RECORDER_ENABLED)
    add_subdirectory(packages/recorder)
endif()
if (GKMHOOK_BUILD_TESTS AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/CMakeLists.txt")
    add_subdirectory(tests)
endif()

# Hook code compiled once into an object library, linked into both proxy DLLs
add_library(hook_core OBJECT ${HOOK_SOURCES} ${MINHOOK_SOURCES})
target_include_directories(hook_core PRIVATE ${INCLUDE_DIRS})
if(MSVC)
    # Allow MSBuild to parallelize per-file <ObjectFileName> batches (duplicate basenames)
    set_target_properties(hook_core PROPERTIES
        VS_GLOBAL_UseMultiToolTask "true"
        VS_GLOBAL_EnforceProcessCountAcrossBuilds "true"
    )
endif()
if (GKMHOOK_RECORDER_ENABLED)
    target_link_libraries(hook_core PRIVATE record record_ipc)
endif()

# DebugView (OutputDebugStringW) output — disable for silent release builds
option(GKMHOOK_ENABLE_DBG "OutputDebugStringW debug output (DebugView)" ON)
target_compile_definitions(hook_core PUBLIC
    GKMHOOK_DBG=$<BOOL:${GKMHOOK_ENABLE_DBG}>
)

set(HOOK_LIBS
    gkm_miniz
    Ole32.lib
    Imm32.lib
    windowscodecs.lib
    Shell32.lib
    Shlwapi.lib
    Dwmapi.lib
    d3d11.lib
    d2d1.lib
    dcomp.lib
    dxgi.lib
    avrt.lib
    Bcrypt.lib
    Winhttp.lib
)

# Define shared library version.dll
add_library(version SHARED
    $<TARGET_OBJECTS:hook_core>
    ${VERSION_PROXY_SOURCES}
)
set_target_properties(version PROPERTIES PREFIX "" SUFFIX ".dll")
target_link_libraries(version PRIVATE Version.lib ${HOOK_LIBS})
target_link_options(version PRIVATE "/DEF:${CMAKE_CURRENT_SOURCE_DIR}/src/core/dllproxy/version.def")

# Define shared library winmm.dll (Windows Multimedia proxy)
add_library(winmm SHARED
    $<TARGET_OBJECTS:hook_core>
    ${WINMM_PROXY_SOURCES}
)
set_target_properties(winmm PROPERTIES PREFIX "" SUFFIX ".dll")
target_link_libraries(winmm PRIVATE ${HOOK_LIBS})
target_link_options(winmm PRIVATE "/DEF:${CMAKE_CURRENT_SOURCE_DIR}/src/core/dllproxy/winmm.def")

if (GKMHOOK_RECORDER_ENABLED)
    target_link_libraries(version PRIVATE record record_ipc)
    target_link_libraries(winmm PRIVATE record record_ipc)
endif()

