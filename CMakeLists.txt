cmake_minimum_required(VERSION 3.21)

project ("kes")

function(bundle_runtime_libs target)
    if(WIN32)
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    $<TARGET_RUNTIME_DLLS:${target}> $<TARGET_FILE_DIR:${target}>
            COMMAND_EXPAND_LISTS)
    elseif(UNIX AND NOT APPLE)
        set_target_properties(${target} PROPERTIES
            BUILD_WITH_INSTALL_RPATH ON
            INSTALL_RPATH "\$ORIGIN")
        target_link_options(${target} PRIVATE -Wl,--disable-new-dtags)
        get_property(_sdl3_dir GLOBAL PROPERTY KES_SDL3_LIBRARY_DIR)
        set(_lib_dirs "${_sdl3_dir}")
        get_property(_steamaudio_dir GLOBAL PROPERTY KES_STEAM_AUDIO_LIBRARY_DIR)
        if(_steamaudio_dir)
            string(APPEND _lib_dirs "|${_steamaudio_dir}")
        endif()
        foreach(_lib IN ITEMS engine rmlui_core rmlui_debugger TracyClient)
            if(TARGET ${_lib})
                get_target_property(_lib_type ${_lib} TYPE)
                if(_lib_type STREQUAL "SHARED_LIBRARY")
                    string(APPEND _lib_dirs "|$<TARGET_FILE_DIR:${_lib}>")
                endif()
            endif()
        endforeach()
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND}
                    -DTARGET_FILE=$<TARGET_FILE:${target}>
                    -DOUT_DIR=$<TARGET_FILE_DIR:${target}>
                    "-DEXTRA_DIRS=${_lib_dirs}"
                    -P "${CMAKE_SOURCE_DIR}/cmake/BundleRuntimeLibs.cmake"
            VERBATIM)
    endif()
endfunction()

enable_testing()

set(KES_PROJECT_NAME "" CACHE STRING "Overrides the .kproject Name")
set(KES_PROJECT_VERSION "" CACHE STRING "Overrides the .kproject Version (four numbers)")
set(KES_PROJECT_PUBLISHER "" CACHE STRING "Overrides the .kproject Company")
set(KES_PAK_ENCRYPTION_KEY "" CACHE STRING "64 hex chars to encrypt packaged .pak files, empty = none (pak-tool --generate-key)")
if(KES_PAK_ENCRYPTION_KEY AND NOT KES_PAK_ENCRYPTION_KEY MATCHES "^[0-9a-fA-F]+$")
    message(FATAL_ERROR "KES: KES_PAK_ENCRYPTION_KEY must be hexadecimal.")
endif()
string(LENGTH "${KES_PAK_ENCRYPTION_KEY}" _kes_key_length)
if(KES_PAK_ENCRYPTION_KEY AND NOT _kes_key_length EQUAL 64)
    message(FATAL_ERROR "KES: KES_PAK_ENCRYPTION_KEY must be 64 hex characters (32 bytes).")
endif()

option(KES_ENGINE_SHARED "Build the engine as a shared library" ON)
if(KES_ENGINE_SHARED)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
endif()

list(APPEND CMAKE_MODULE_PATH "${CMAKE_SOURCE_DIR}/cmake")
include(KesBuildChecks)
include(KesCrash)
include(KesPlatform)
include(KesRenderers)
include(KesShaders)
include(KesEmbedConfig)
include(KesPackage)
include(KesProfiler)
include(KesUi)
include(KesPhysics)
include(KesMeshOptimizer)
include(KesZstd)
include(KesCompressonator)
include(KesOcclusion)
include(KesSteamAudio)

option(KES_DEBUG_TOOLS "Build debug hotkeys and the UI inspector into the engine" ON)

add_subdirectory ("engine")
add_subdirectory ("tools/pakTool")
add_subdirectory ("tools/decGen")
add_subdirectory ("game")

option(KES_BUILD_EDITOR "Build the KES Editor (needs Qt 6.4+)" ON)
if(KES_BUILD_EDITOR)
    find_package(Qt6 6.4 QUIET COMPONENTS Core Gui Widgets OpenGL OpenGLWidgets)
    if(Qt6_FOUND AND EXISTS "${CMAKE_SOURCE_DIR}/tools/kes-editor/CMakeLists.txt")
        add_subdirectory ("tools/kes-editor")
    else()
        message(STATUS "KES: Qt 6 or tools/kes-editor not found, the editor is not built (set Qt6_DIR or CMAKE_PREFIX_PATH)")
    endif()
endif()

option(KES_BUILD_SAMPLES "Build the sample programs in samples/" ON)
if(KES_BUILD_SAMPLES AND EXISTS "${CMAKE_SOURCE_DIR}/samples/CMakeLists.txt")
    add_subdirectory ("samples")
endif()

option(KES_BUILD_TESTS "Build the unit tests in tests/" ON)
if(KES_BUILD_TESTS AND EXISTS "${CMAKE_SOURCE_DIR}/tests/CMakeLists.txt")
    add_subdirectory ("tests")
endif()
