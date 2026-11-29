# Intel Masked Occlusion Culling (submodule). x86-64 only; elsewhere KES_HAS_MOC is 0.

set(KES_HAS_MOC 0)
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(AMD64|amd64|x86_64|X86_64|x64)$")
    set(_kes_moc_dir "${CMAKE_SOURCE_DIR}/external/MaskedOcclusionCulling")
    if(NOT EXISTS "${_kes_moc_dir}/MaskedOcclusionCulling.h")
        message(FATAL_ERROR "KES: external/MaskedOcclusionCulling is missing. Fetch it: git submodule update --init external/MaskedOcclusionCulling")
    endif()

    add_library(MaskedOcclusionCulling STATIC
        "${_kes_moc_dir}/MaskedOcclusionCulling.cpp"
        "${_kes_moc_dir}/MaskedOcclusionCullingAVX2.cpp"
        "${_kes_moc_dir}/MaskedOcclusionCullingAVX512.cpp")
    target_include_directories(MaskedOcclusionCulling SYSTEM PUBLIC "${_kes_moc_dir}")
    set_target_properties(MaskedOcclusionCulling PROPERTIES POSITION_INDEPENDENT_CODE ON FOLDER "external")
    # Base file stays non-VEX: it runs the CPU detection.
    set_source_files_properties("${_kes_moc_dir}/MaskedOcclusionCullingAVX512.cpp" PROPERTIES COMPILE_DEFINITIONS "USE_AVX512=1")
    if(MSVC)
        target_compile_options(MaskedOcclusionCulling PRIVATE /W0)
        set_source_files_properties("${_kes_moc_dir}/MaskedOcclusionCullingAVX2.cpp" PROPERTIES COMPILE_OPTIONS "/arch:AVX2")
        set_source_files_properties("${_kes_moc_dir}/MaskedOcclusionCullingAVX512.cpp" PROPERTIES COMPILE_OPTIONS "/arch:AVX512")
    else()
        target_compile_options(MaskedOcclusionCulling PRIVATE -w "SHELL:-include ${CMAKE_CURRENT_LIST_DIR}/moc_gcc_compat.h")
        set_source_files_properties("${_kes_moc_dir}/MaskedOcclusionCulling.cpp" PROPERTIES COMPILE_OPTIONS "-msse4.1")
        set_source_files_properties("${_kes_moc_dir}/MaskedOcclusionCullingAVX2.cpp" PROPERTIES COMPILE_OPTIONS "-mavx2;-mfma;-msse4.1")
        set_source_files_properties("${_kes_moc_dir}/MaskedOcclusionCullingAVX512.cpp" PROPERTIES COMPILE_OPTIONS "-mavx512f;-mavx512bw;-mavx512dq;-mavx2;-mfma;-msse4.1")
    endif()
    set(KES_HAS_MOC 1)
endif()
