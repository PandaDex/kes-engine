# KES game targets and packaging.
#
#   kes_add_game(<target>
#       CONTENT_DIR <dir>        # game content (maps, meshes, *.slang, ...)
#       [CONFIG_DIR <dir>]       # config/ next to the exe (input maps, ...), or compiled
#                                # into the exe with KES_EMBED_CONFIG (cmake/KesEmbedConfig.cmake)
#       [GDK_DIR <dir>]          # MicrosoftGame.config.in + logos (KES_PLATFORM=GDK)
#       [PROJECT_FILE <file>]    # .kproject; default: the only *.kproject next to CONTENT_DIR.
#                                # Its Name, Company, Version and StartupMap are baked into <target>
#       [ENTITY_SOURCE_DIR <dir>]  # headers with K_ENTITY markup for <target>_dec; default <target dir>/src
#       [EXTRA_CONTENT_DIRS <dir>...]  # copied under CONTENT_DIR first (dev layout only,
#                                      # no shader compile), e.g. to share another game's maps
#       [NO_PACKAGE])            # no kes_package target (samples, extra game targets)
#
# Development builds (every normal build of <target>):
#   <exe dir>/content/              loose game content + compiled game shaders
#   <exe dir>/content/engine/       loose engine assets + compiled engine shaders
#   <exe dir>/config/               CONFIG_DIR (none with KES_EMBED_CONFIG: embedded in the exe)
#   <exe dir>/MicrosoftGame.config  + logos (GDK only; the Gaming Runtime needs them)
#
# Packaging ("kes_package" target, built on demand):
#   cmake --build <build> --config Release --target kes_package
#   -> ${KES_PACKAGE_DIR}/<name>-<platform>/   staged, shippable folder
#        <exe>, runtime libraries, crash handler, config/ (unless embedded), content/game.pak, content/engine.pak
#   -> plus the platform format (KES_PACKAGE_FORMAT_<PLATFORM>):
#        zip     <name>-<platform>-<version>.zip
#        tar.gz  <name>-<platform>-<version>.tar.gz
#        msixvc  msixvc/*.msixvc via makepkg (GDK)
#        folder  staged folder only
#   -> <name>-<platform>-symbols-<version>.zip   PDBs / .debug files for crash reports.
#      Keep one per release and don't ship it.
#   Paks are encrypted when KES_PAK_ENCRYPTION_KEY is set.
#   Any configuration packages (Debug too). The KES_PACKAGE_* options below change
#   what goes in; tools/buildLauncher sets them per profile.

include_guard(GLOBAL)
include("${CMAKE_CURRENT_LIST_DIR}/KesPlatform.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/KesShaders.cmake")

set(KES_PACKAGE_DIR "${CMAKE_SOURCE_DIR}/out/package" CACHE PATH "Where kes_package writes packages")
set(KES_PACKAGE_FORMAT_WINDOWS "zip"    CACHE STRING "Package format for Windows (zip, folder)")
set(KES_PACKAGE_FORMAT_GDK     "msixvc" CACHE STRING "Package format for GDK (msixvc, zip, folder)")
set(KES_PACKAGE_FORMAT_LINUX   "tar.gz" CACHE STRING "Package format for Linux (tar.gz, zip, folder)")
set(KES_PACKAGE_FORMAT_MACOS   "zip"    CACHE STRING "Package format for macOS (zip, folder)")

set(KES_PACKAGE_CONTENT "pak" CACHE STRING "How packages carry content: pak (content/*.pak) or loose (plain files under content/)")
set_property(CACHE KES_PACKAGE_CONTENT PROPERTY STRINGS pak loose)
set(KES_PACKAGE_SYMBOLS "archive" CACHE STRING "Debug symbols: archive (separate zip, not shipped), package (next to the binaries), both, none")
set_property(CACHE KES_PACKAGE_SYMBOLS PROPERTY STRINGS archive package both none)
set(KES_PACKAGE_SUFFIX "" CACHE STRING "Appended to package names: <name>-<platform><suffix>")
option(KES_PACKAGE_STRIP_SOURCES "Leave shader sources (.slang, .slangnodes) and map sources (.fmap) out of packages" ON)
option(KES_PACKAGE_VC_RUNTIME "Copy the MSVC runtime DLLs into Windows packages (the debug runtime for Debug builds, which Microsoft doesn't allow redistributing)" OFF)
if(NOT KES_PACKAGE_CONTENT MATCHES "^(pak|loose)$")
    message(FATAL_ERROR "KES_PACKAGE_CONTENT must be pak or loose, not '${KES_PACKAGE_CONTENT}'")
endif()
if(NOT KES_PACKAGE_SYMBOLS MATCHES "^(archive|package|both|none)$")
    message(FATAL_ERROR "KES_PACKAGE_SYMBOLS must be archive, package, both or none, not '${KES_PACKAGE_SYMBOLS}'")
endif()

# Release and debug MSVC runtime DLL lists, written to a file the staging script reads
# (paths with spaces don't survive the custom command line). Picked per configuration.
function(_kes_write_msvc_runtime_list file)
    set(CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS_SKIP TRUE)
    set(CMAKE_INSTALL_UCRT_LIBRARIES TRUE)
    set(CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS "")
    include(InstallRequiredSystemLibraries)
    set(_release ${CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS})
    set(CMAKE_INSTALL_DEBUG_LIBRARIES TRUE)
    set(CMAKE_INSTALL_DEBUG_LIBRARIES_ONLY TRUE)
    set(CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS "")
    include(InstallRequiredSystemLibraries)
    file(WRITE "${file}"
        "set(VC_RUNTIME_RELEASE [==[${_release}]==])
set(VC_RUNTIME_DEBUG [==[${CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS}]==])
")
endfunction()

# GDK identity (MicrosoftGame.config). Placeholders work for local builds.
set(KES_GDK_IDENTITY_NAME "KES.Game"      CACHE STRING "GDK package identity name (3-50 chars: letters, digits, '.', '-')")
set(KES_GDK_PUBLISHER     "CN=Publisher"  CACHE STRING "GDK publisher (distinguished name from Partner Center)")
set(KES_GDK_MSA_APP_ID    "PleaseChangeMe" CACHE STRING "GDK MSAAppId from Partner Center")
set(KES_GDK_TITLE_ID      "FFFFFFFF"      CACHE STRING "GDK TitleId from Partner Center")

set(_KES_PACKAGE_STAGE_SCRIPT "${CMAKE_CURRENT_LIST_DIR}/KesPackageStage.cmake")
get_filename_component(_KES_LEGAL_NOTICES "${CMAKE_CURRENT_LIST_DIR}/../external/thirdpartylegalnotices.txt" ABSOLUTE)

function(_kes_read_project_value file key out)
    set(_value "")
    file(STRINGS "${file}" _lines REGEX "^[ \t]*${key}[ \t]*=")
    if(_lines)
        list(GET _lines 0 _line)
        string(REGEX REPLACE "^[ \t]*${key}[ \t]*=[ \t]*" "" _value "${_line}")
        string(STRIP "${_value}" _value)
        if(_value MATCHES "^\"(.*)\"$")
            set(_value "${CMAKE_MATCH_1}")
        endif()
    endif()
    if(_value MATCHES "[\"\\]" AND NOT key STREQUAL "StartupMap")
        message(FATAL_ERROR "${key} in ${file} may not contain quotes or backslashes")
    endif()
    set(${out} "${_value}" PARENT_SCOPE)
endfunction()

# Reads Name, Company, Version and StartupMap from the game's .kproject and compiles
# them into <target>. KES_PROJECT_NAME / _PUBLISHER / _VERSION override the file.
# Sets _kes_name, _kes_company and _kes_version in the caller.
# Editing the .kproject re-runs CMake on the next build.
function(_kes_add_project_settings target project_file content_dir)
    if(NOT project_file)
        get_filename_component(_project_dir "${content_dir}" DIRECTORY)
        file(GLOB _project_files "${_project_dir}/*.kproject")
        list(LENGTH _project_files _project_count)
        if(_project_count GREATER 1)
            message(FATAL_ERROR "kes_add_game(${target}): several .kproject files in ${_project_dir}, pick one with PROJECT_FILE")
        endif()
        set(project_file "${_project_files}")
    endif()

    set(_name "")
    set(_company "")
    set(_version "")
    set(_startup_map "")
    set(_entity_defs "")
    if(project_file)
        get_filename_component(project_file "${project_file}" ABSOLUTE)
        if(NOT EXISTS "${project_file}")
            message(FATAL_ERROR "kes_add_game(${target}): PROJECT_FILE ${project_file} does not exist")
        endif()
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${project_file}")
        _kes_read_project_value("${project_file}" Name _name)
        _kes_read_project_value("${project_file}" Company _company)
        _kes_read_project_value("${project_file}" Version _version)
        _kes_read_project_value("${project_file}" StartupMap _startup_map)
        _kes_read_project_value("${project_file}" EntityDefPaths _entity_defs)
        string(REPLACE "\\" "/" _startup_map "${_startup_map}")
        if(_startup_map MATCHES "[\"]")
            message(FATAL_ERROR "kes_add_game(${target}): StartupMap in ${project_file} contains a quote")
        endif()
    endif()

    foreach(_pair "_name;KES_PROJECT_NAME;kes" "_company;KES_PROJECT_PUBLISHER;KES" "_version;KES_PROJECT_VERSION;1.0.0.0")
        list(GET _pair 0 _var)
        list(GET _pair 1 _override)
        list(GET _pair 2 _default)
        if(NOT "${${_override}}" STREQUAL "")
            set(${_var} "${${_override}}")
        elseif("${${_var}}" STREQUAL "")
            set(${_var} "${_default}")
        endif()
    endforeach()
    if(NOT _version MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+\\.[0-9]+$")
        message(FATAL_ERROR "kes_add_game(${target}): Version must look like 1.0.0.0, not '${_version}'")
    endif()
    if(_name STREQUAL "" OR _name MATCHES "[\"\\/:*?<>|]")
        message(FATAL_ERROR "kes_add_game(${target}): Name '${_name}' can't be used in file names")
    endif()

    message(STATUS "KES: ${target}: ${_name} ${_version} by ${_company}, startup map: ${_startup_map}")
    set(_startup_call "")
    if(NOT _startup_map STREQUAL "")
        set(_startup_call "EngineSetProjectStartupMap(\"${_startup_map}\"), ")
    endif()
    set(_generated "${CMAKE_CURRENT_BINARY_DIR}/${target}_project.cpp")
    string(CONCAT _body
        "// Generated by kes_add_game from ${project_file}\n"
        "#include \"engine.h\"\n\n"
        "namespace\n{\n"
        "    [[maybe_unused]] const bool kesProjectSettings =\n"
        "        (${_startup_call}EngineSetProjectInfo(\"${_name}\", \"${_company}\", \"${_version}\"), true);\n"
        "}\n")
    file(CONFIGURE OUTPUT "${_generated}" CONTENT "${_body}" @ONLY)
    target_sources(${target} PRIVATE "${_generated}")
    source_group("Generated" FILES "${_generated}")

    set(_kes_name "${_name}" PARENT_SCOPE)
    set(_kes_company "${_company}" PARENT_SCOPE)
    set(_kes_version "${_version}" PARENT_SCOPE)
    set(_kes_project_file "${project_file}" PARENT_SCOPE)
    # First folder of EntityDefPaths (';'-separated, relative to the .kproject), "editor" when unset
    string(REPLACE "\\" "/" _entity_defs "${_entity_defs}")
    set(_entity_dir "editor")
    if(_entity_defs)
        list(GET _entity_defs 0 _entity_dir)
        string(STRIP "${_entity_dir}" _entity_dir)
        if(_entity_dir STREQUAL "")
            set(_entity_dir "editor")
        endif()
    endif()
    set(_kes_entity_dir "${_entity_dir}" PARENT_SCOPE)
endfunction()

function(kes_add_game target)
    cmake_parse_arguments(ARG "NO_PACKAGE" "CONTENT_DIR;CONFIG_DIR;GDK_DIR;PROJECT_FILE;ENTITY_SOURCE_DIR" "EXTRA_CONTENT_DIRS" ${ARGN})
    if(NOT ARG_CONTENT_DIR)
        message(FATAL_ERROR "kes_add_game(${target}): CONTENT_DIR is required")
    endif()

    _kes_add_project_settings(${target} "${ARG_PROJECT_FILE}" "${ARG_CONTENT_DIR}")
    set(KES_PROJECT_NAME "${_kes_name}")
    set(KES_PROJECT_PUBLISHER "${_kes_company}")
    set(KES_PROJECT_VERSION "${_kes_version}")

    # <target>_dec: <project>/<EntityDefPaths>/<name>.dec; engine headers only resolve base classes
    if(NOT ARG_ENTITY_SOURCE_DIR)
        set(ARG_ENTITY_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src")
    endif()
    if(_kes_project_file AND EXISTS "${ARG_ENTITY_SOURCE_DIR}" AND TARGET dec-gen)
        get_filename_component(_project_dir "${_kes_project_file}" DIRECTORY)
        string(TOLOWER "${_kes_name}" _dec_name)
        set(_dec_file "${_project_dir}/${_kes_entity_dir}/${_dec_name}.dec")
        add_custom_target(${target}_dec
            COMMAND dec-gen --out "${_dec_file}" --group "${_kes_name}" --ref "${CMAKE_SOURCE_DIR}/engine"
                --regenerate "build the ${target}_dec target"
                "${ARG_ENTITY_SOURCE_DIR}"
            COMMENT "Generating ${_kes_name}'s entity definitions (${_dec_name}.dec)"
            VERBATIM)
    endif()

    set(_engine_assets "${CMAKE_SOURCE_DIR}/engine/assets")
    set(_exe_dir "$<TARGET_FILE_DIR:${target}>")
    set(_legal_notices "${_KES_LEGAL_NOTICES}")

    #  Shaders: everything under CONTENT_DIR/**.slang
    kes_add_slang_shaders(${target}_shaders
        SOURCE_DIR "${ARG_CONTENT_DIR}"
        OUTPUT_DIR "${CMAKE_BINARY_DIR}/compiled_shaders/${target}"
        INCLUDE_DIRS "${CMAKE_SOURCE_DIR}/engine/shaders")

    # Development layout next to the exe. A custom target without outputs runs on
    # every build, so content edits show up even when nothing recompiles.
    set(_extra_content_commands "")
    foreach(_extra_dir IN LISTS ARG_EXTRA_CONTENT_DIRS)
        list(APPEND _extra_content_commands
            COMMAND "${CMAKE_COMMAND}" -E copy_directory "${_extra_dir}" "${_exe_dir}/content")
    endforeach()
    set(_config_commands "")
    set(_package_config_dir "${ARG_CONFIG_DIR}")
    if(ARG_CONFIG_DIR AND KES_EMBED_CONFIG)
        # Embedded: no loose config/ next to the exe either, so the build runs like the package.
        kes_embed_config(${target} "${ARG_CONFIG_DIR}")
        set(_config_commands COMMAND "${CMAKE_COMMAND}" -E remove_directory "${_exe_dir}/config")
        set(_package_config_dir "")
    elseif(ARG_CONFIG_DIR)
        set(_config_commands
            COMMAND "${CMAKE_COMMAND}" -E remove_directory "${_exe_dir}/config"
            COMMAND "${CMAKE_COMMAND}" -E copy_directory "${ARG_CONFIG_DIR}" "${_exe_dir}/config")
    endif()
    add_custom_target(${target}_content ALL
        COMMAND "${CMAKE_COMMAND}" -E remove_directory "${_exe_dir}/content"
        ${_extra_content_commands}
        COMMAND "${CMAKE_COMMAND}" -E copy_directory "${ARG_CONTENT_DIR}" "${_exe_dir}/content"
        COMMAND "${CMAKE_COMMAND}" -E copy_directory "${_engine_assets}" "${_exe_dir}/content"
        COMMAND "${CMAKE_COMMAND}" -E copy_directory
            "$<TARGET_PROPERTY:engine_shaders,KES_SHADER_OUTPUT_DIR>" "${_exe_dir}/content/engine/shaders"
        COMMAND "${CMAKE_COMMAND}" -E copy_directory
            "$<TARGET_PROPERTY:${target}_shaders,KES_SHADER_OUTPUT_DIR>" "${_exe_dir}/content"
        ${_config_commands}
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${_legal_notices}" "${_exe_dir}"
        COMMENT "Copying content and config for ${target}"
        VERBATIM)
    add_dependencies(${target}_content engine_shaders ${target}_shaders)
    add_dependencies(${target} ${target}_content)

    kes_deploy_crash_handler(${target})

    # Platform files copied to the package root 
    set(_platform_files "")
    if(KES_PLATFORM STREQUAL "GDK")
        if(NOT ARG_GDK_DIR OR NOT EXISTS "${ARG_GDK_DIR}/MicrosoftGame.config.in")
            message(FATAL_ERROR "kes_add_game(${target}): KES_PLATFORM=GDK needs GDK_DIR with MicrosoftGame.config.in")
        endif()
        if(NOT KES_GDK_IDENTITY_NAME MATCHES "^[A-Za-z0-9.-]+$")
            message(FATAL_ERROR "KES_GDK_IDENTITY_NAME may only contain letters, digits, '.' and '-'.")
        endif()

        get_target_property(_output_name ${target} OUTPUT_NAME)
        if(NOT _output_name)
            set(_output_name "${target}")
        endif()
        set(KES_GDK_EXECUTABLE "${_output_name}.exe")
        set(_gdk_out "${CMAKE_CURRENT_BINARY_DIR}/gdk")
        configure_file("${ARG_GDK_DIR}/MicrosoftGame.config.in" "${_gdk_out}/MicrosoftGame.config" @ONLY)

        file(GLOB _gdk_images "${ARG_GDK_DIR}/*.png")
        list(APPEND _platform_files "${_gdk_out}/MicrosoftGame.config" ${_gdk_images})
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${_platform_files} "${_exe_dir}"
            COMMENT "Copying MicrosoftGame.config and logos"
            VERBATIM)
    endif()

    if(ARG_NO_PACKAGE)
        return()
    endif()
    list(APPEND _platform_files "${_legal_notices}")

    # kes_package 
    set(_format "${KES_PACKAGE_FORMAT_${KES_PLATFORM_ID}}")
    if(_format STREQUAL "msixvc" AND NOT KES_PLATFORM STREQUAL "GDK")
        message(FATAL_ERROR "KES: msixvc packages are only supported for KES_PLATFORM=GDK")
    endif()
    if(_format STREQUAL "msixvc" AND NOT KES_GDK_MAKEPKG)
        message(WARNING "KES: makepkg not found; kes_package will produce a folder instead of msixvc")
        set(_format "folder")
    endif()

    string(REPLACE ";" "|" _platform_files_arg "${_platform_files}")
    string(TOLOWER "${KES_PLATFORM}" _platform_lower)
    string(REPLACE ";" "|" _crash_files_arg "${KES_CRASH_RUNTIME_FILES}")
    set(_symbol_files_arg "")
    if(MSVC)
        set(_symbol_files_arg "$<TARGET_PDB_FILE:${target}>")
        if(KES_ENGINE_SHARED)
            string(APPEND _symbol_files_arg "|$<TARGET_PDB_FILE:engine>")
        endif()
    endif()
    set(_vc_runtime_list "")
    if(MSVC AND KES_PACKAGE_VC_RUNTIME)
        set(_vc_runtime_list "${CMAKE_CURRENT_BINARY_DIR}/kes_msvc_runtime.cmake")
        _kes_write_msvc_runtime_list("${_vc_runtime_list}")
    endif()
    set(_split_libs_arg "")
    if(KES_ENGINE_SHARED AND NOT WIN32)
        set(_split_libs_arg "$<TARGET_FILE_NAME:engine>")
    endif()

    add_custom_target(kes_package
        COMMAND "${CMAKE_COMMAND}"
            "-DPLATFORM=${_platform_lower}"
            "-DCONFIG=$<CONFIG>"
            "-DNAME=${KES_PROJECT_NAME}"
            "-DVERSION=${KES_PROJECT_VERSION}"
            "-DEXE=$<TARGET_FILE:${target}>"
            "-DEXE_DIR=${_exe_dir}"
            "-DRUNTIME_FILES=$<JOIN:$<TARGET_RUNTIME_DLLS:${target}>,|>"
            "-DCRASH_FILES=${_crash_files_arg}"
            "-DSYMBOL_FILES=${_symbol_files_arg}"
            "-DSPLIT_LIBS=${_split_libs_arg}"
            "-DOBJCOPY=${CMAKE_OBJCOPY}"
            "-DPAK_TOOL=$<TARGET_FILE:pak-tool>"
            "-DPAK_KEY=${KES_PAK_ENCRYPTION_KEY}"
            "-DGAME_CONTENT_DIR=${ARG_CONTENT_DIR}"
            "-DGAME_SHADERS_DIR=${CMAKE_BINARY_DIR}/compiled_shaders/${target}"
            "-DENGINE_ASSETS_DIR=${_engine_assets}"
            "-DENGINE_SHADERS_DIR=$<TARGET_PROPERTY:engine_shaders,KES_SHADER_OUTPUT_DIR>"
            "-DCONFIG_DIR=${_package_config_dir}"
            "-DPLATFORM_FILES=${_platform_files_arg}"
            "-DFORMAT=${_format}"
            "-DCONTENT_MODE=${KES_PACKAGE_CONTENT}"
            "-DSYMBOLS_MODE=${KES_PACKAGE_SYMBOLS}"
            "-DSUFFIX=${KES_PACKAGE_SUFFIX}"
            "-DSTRIP_SOURCES=${KES_PACKAGE_STRIP_SOURCES}"
            "-DVC_RUNTIME_LIST=${_vc_runtime_list}"
            "-DOUTPUT_DIR=${KES_PACKAGE_DIR}"
            "-DMAKEPKG=${KES_GDK_MAKEPKG}"
            -P "${_KES_PACKAGE_STAGE_SCRIPT}"
        DEPENDS "${_KES_PACKAGE_STAGE_SCRIPT}"
        COMMENT "Packaging ${KES_PROJECT_NAME} for ${KES_PLATFORM} ($<CONFIG>, ${_format}, ${KES_PACKAGE_CONTENT} content)"
        VERBATIM)
    set(KES_PACKAGE_NAME "${KES_PROJECT_NAME}" CACHE INTERNAL "Package name of the kes_package game")
    add_dependencies(kes_package ${target} pak-tool ${target}_shaders engine_shaders ${KES_CRASH_RUNTIME_TARGETS})
endfunction()
