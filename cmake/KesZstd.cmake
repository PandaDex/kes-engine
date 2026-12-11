set(_kes_zstd_dir "${CMAKE_SOURCE_DIR}/external/zstd/lib")
if(NOT EXISTS "${_kes_zstd_dir}/zstd.h")
    message(FATAL_ERROR "KES: external/zstd is missing. Fetch it: git submodule update --init external/zstd")
endif()

file(GLOB _kes_zstd_sources CONFIGURE_DEPENDS
    "${_kes_zstd_dir}/common/*.c"
    "${_kes_zstd_dir}/compress/*.c"
    "${_kes_zstd_dir}/decompress/*.c")
add_library(kes_zstd STATIC ${_kes_zstd_sources})
target_include_directories(kes_zstd SYSTEM PUBLIC "${_kes_zstd_dir}")
target_compile_definitions(kes_zstd PRIVATE ZSTD_DISABLE_ASM)
set_target_properties(kes_zstd PROPERTIES POSITION_INDEPENDENT_CODE ON FOLDER "external")
if(MSVC)
    target_compile_options(kes_zstd PRIVATE /W0)
else()
    target_compile_options(kes_zstd PRIVATE -w)
endif()
