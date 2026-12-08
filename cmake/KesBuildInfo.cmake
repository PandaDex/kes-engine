# Writes kes_build_info.h on every build; the file only changes when a value does.

set(KES_BUILD_COMMIT "")
if(GIT)
    execute_process(
        COMMAND "${GIT}" -C "${SOURCE_DIR}" describe --always --dirty --abbrev=10
        OUTPUT_VARIABLE KES_BUILD_COMMIT
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET)
endif()
if(NOT KES_BUILD_COMMIT)
    set(KES_BUILD_COMMIT "unknown")
endif()

file(CONFIGURE OUTPUT "${OUT}" @ONLY CONTENT [[
#pragma once
#define KES_BUILD_COMMIT "@KES_BUILD_COMMIT@"
#define KES_BUILD_CONFIG "@CONFIG@"
#define KES_BUILD_PLATFORM "@PLATFORM@"
]])
