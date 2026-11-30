# Usage: cmake -DTARGET_FILE=<exe> -DOUT_DIR=<dir> [-DEXTRA_DIRS=<dir|dir|...>] -P BundleRuntimeLibs.cmake
string(REPLACE "|" ";" EXTRA_DIRS "${EXTRA_DIRS}")

# $ORIGIN finds the copies already in OUT_DIR first. Refresh them from EXTRA_DIRS,
# or a rebuilt library's new dependencies (e.g. libphonon.so) would be missed.
file(GLOB _bundled "${OUT_DIR}/*.so" "${OUT_DIR}/*.so.*")
foreach(_lib IN LISTS _bundled)
    get_filename_component(_name "${_lib}" NAME)
    foreach(dir IN LISTS EXTRA_DIRS)
        if(dir AND EXISTS "${dir}/${_name}" AND NOT "${dir}" STREQUAL "${OUT_DIR}")
            file(COPY "${dir}/${_name}" DESTINATION "${OUT_DIR}" FOLLOW_SYMLINK_CHAIN)
            break()
        endif()
    endforeach()
endforeach()

file(GET_RUNTIME_DEPENDENCIES
    EXECUTABLES "${TARGET_FILE}"
    RESOLVED_DEPENDENCIES_VAR deps
    UNRESOLVED_DEPENDENCIES_VAR unresolved
    DIRECTORIES ${EXTRA_DIRS}
    PRE_EXCLUDE_REGEXES
        "^libc\\.so" "^libm\\.so" "^libdl\\.so" "^libpthread\\.so" "^librt\\.so"
        "^libresolv\\.so" "^libutil\\.so" "^ld-linux" "^linux-vdso"
        "^libgcc_s\\.so" "^libstdc\\+\\+\\.so"
        "^libvulkan\\.so"
)

foreach(dep IN LISTS deps)
    # $ORIGIN RPATH resolves to the stale copy in OUT_DIR, so take built libs from EXTRA_DIRS.
    get_filename_component(name "${dep}" NAME)
    set(source "${dep}")
    foreach(dir IN LISTS EXTRA_DIRS)
        if(dir AND EXISTS "${dir}/${name}" AND NOT "${dir}" STREQUAL "${OUT_DIR}")
            set(source "${dir}/${name}")
            break()
        endif()
    endforeach()
    file(COPY "${source}" DESTINATION "${OUT_DIR}" FOLLOW_SYMLINK_CHAIN)
endforeach()

if(unresolved)
    message(FATAL_ERROR "Unresolved runtime dependencies: ${unresolved}")
endif()