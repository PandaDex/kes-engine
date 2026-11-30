# KES spatial audio: Steam Audio (external/steamaudio, the prebuilt SDK with
# include/ and lib/<platform>/). HRTF, occlusion and transmission through
# physics materials, real-time reflections (engine/spatial_audio.cpp).
# Without it, 3D sounds use the built-in stereo panner.
#
#   KES_STEAM_AUDIO   ON by default when the SDK for this platform is present
#
# Provides the imported target SteamAudio::phonon and the global property
# KES_STEAM_AUDIO_LIBRARY_DIR (bundle_runtime_libs on Linux).

include_guard(GLOBAL)

set(_kes_steamaudio_dir "${CMAKE_SOURCE_DIR}/external/steamaudio")
set(_kes_steamaudio_platform "")
if(KES_PLATFORM STREQUAL "Windows" OR KES_PLATFORM STREQUAL "GDK")
    if(CMAKE_SIZEOF_VOID_P EQUAL 8)
        set(_kes_steamaudio_platform "windows-x64")
    else()
        set(_kes_steamaudio_platform "windows-x86")
    endif()
elseif(KES_PLATFORM STREQUAL "Linux")
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
        set(_kes_steamaudio_platform "linux-x64")
    elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(i.86|x86)$")
        set(_kes_steamaudio_platform "linux-x86")
    endif()
endif()

set(_kes_steamaudio_lib_dir "${_kes_steamaudio_dir}/lib/${_kes_steamaudio_platform}")
set(_kes_steamaudio_found OFF)
if(_kes_steamaudio_platform AND EXISTS "${_kes_steamaudio_dir}/include/phonon.h")
    if(WIN32 AND EXISTS "${_kes_steamaudio_lib_dir}/phonon.dll" AND EXISTS "${_kes_steamaudio_lib_dir}/phonon.lib")
        set(_kes_steamaudio_found ON)
    elseif(UNIX AND EXISTS "${_kes_steamaudio_lib_dir}/libphonon.so")
        set(_kes_steamaudio_found ON)
    endif()
endif()

option(KES_STEAM_AUDIO "Spatial audio with Steam Audio (HRTF, occlusion, reflections)" ${_kes_steamaudio_found})

if(KES_STEAM_AUDIO AND NOT _kes_steamaudio_found)
    message(FATAL_ERROR "KES: KES_STEAM_AUDIO is ON but the Steam Audio SDK for ${KES_PLATFORM} is missing.\n"
        "Unpack steamaudio_<version>.zip so external/steamaudio/include/phonon.h and "
        "external/steamaudio/lib/${_kes_steamaudio_platform}/ exist, or configure with -DKES_STEAM_AUDIO=OFF")
endif()

if(KES_STEAM_AUDIO)
    add_library(SteamAudio::phonon SHARED IMPORTED GLOBAL)
    set_target_properties(SteamAudio::phonon PROPERTIES
        INTERFACE_INCLUDE_DIRECTORIES "${_kes_steamaudio_dir}/include")
    if(WIN32)
        set_target_properties(SteamAudio::phonon PROPERTIES
            IMPORTED_LOCATION "${_kes_steamaudio_lib_dir}/phonon.dll"
            IMPORTED_IMPLIB "${_kes_steamaudio_lib_dir}/phonon.lib")
    else()
        set_target_properties(SteamAudio::phonon PROPERTIES
            IMPORTED_LOCATION "${_kes_steamaudio_lib_dir}/libphonon.so"
            IMPORTED_SONAME "libphonon.so")
        set_property(GLOBAL PROPERTY KES_STEAM_AUDIO_LIBRARY_DIR "${_kes_steamaudio_lib_dir}")
    endif()
    message(STATUS "KES: Steam Audio (${_kes_steamaudio_platform})")
else()
    message(STATUS "KES: Steam Audio off, 3D sounds use stereo panning")
endif()
