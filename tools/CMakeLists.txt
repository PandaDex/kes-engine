cmake_minimum_required(VERSION 3.21)
project(KesTools LANGUAGES C CXX)

set(KES_TOOLS_BIN_DIR "${CMAKE_CURRENT_SOURCE_DIR}/bin" CACHE PATH "Where built tool executables are collected")

find_package(Qt6 6.4 REQUIRED COMPONENTS Core Gui Widgets OpenGL OpenGLWidgets)

set(KES_ENGINE_BUILT_TOOLS pakTool decGen kes-editor)
# Ported into the KES Editor (kes-editor) as editor modules (kes-editor/src/modules); no longer built on their own
set(KES_RETIRED_TOOLS shaderGraph modelEditor inputMappingEditor localizationEditor)

file(GLOB KES_TOOL_DIRS LIST_DIRECTORIES true "${CMAKE_CURRENT_SOURCE_DIR}/*")
set(KES_TOOL_EXECUTABLES)

foreach(dir IN LISTS KES_TOOL_DIRS)
    if(NOT IS_DIRECTORY "${dir}" OR NOT EXISTS "${dir}/CMakeLists.txt")
        continue()
    endif()
    # Built by the engine build, they link the engine target
    get_filename_component(dir_name "${dir}" NAME)
    if(dir_name IN_LIST KES_ENGINE_BUILT_TOOLS OR dir_name IN_LIST KES_RETIRED_TOOLS)
        continue()
    endif()
    add_subdirectory("${dir}")

    # Collect executables from the tool and its nested directories, skipping tests
    set(pending "${dir}")
    while(pending)
        list(POP_FRONT pending current)
        get_property(targets DIRECTORY "${current}" PROPERTY BUILDSYSTEM_TARGETS)
        foreach(target IN LISTS targets)
            get_target_property(type ${target} TYPE)
            if(type STREQUAL "EXECUTABLE" AND NOT target MATCHES "(^|_)tests?($|_)")
                list(APPEND KES_TOOL_EXECUTABLES ${target})
            endif()
        endforeach()
        get_property(subdirs DIRECTORY "${current}" PROPERTY SUBDIRECTORIES)
        list(APPEND pending ${subdirs})
    endwhile()
endforeach()

message(STATUS "KES tools copied to ${KES_TOOLS_BIN_DIR}: ${KES_TOOL_EXECUTABLES}")

# One target does all copying so parallel builds never race on the same files in bin
set(copy_commands)
set(deployed_files)
foreach(target IN LISTS KES_TOOL_EXECUTABLES)
    list(APPEND copy_commands COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:${target}>" "${KES_TOOLS_BIN_DIR}")
    list(APPEND deployed_files "${KES_TOOLS_BIN_DIR}/$<TARGET_FILE_NAME:${target}>")
endforeach()

if(WIN32)
    find_program(KES_WINDEPLOYQT windeployqt6 windeployqt HINTS "${Qt6_DIR}/../../../bin" NO_DEFAULT_PATH)
    if(KES_WINDEPLOYQT)
        list(APPEND copy_commands COMMAND "${KES_WINDEPLOYQT}" --no-compiler-runtime ${deployed_files})
    else()
        message(WARNING "windeployqt not found next to Qt; Qt DLLs will not be deployed to ${KES_TOOLS_BIN_DIR}")
    endif()
endif()

add_custom_target(kes_tools_bin ALL
    COMMAND ${CMAKE_COMMAND} -E make_directory "${KES_TOOLS_BIN_DIR}"
    ${copy_commands}
    COMMENT "Copying tool executables to ${KES_TOOLS_BIN_DIR}"
    VERBATIM
)
add_dependencies(kes_tools_bin ${KES_TOOL_EXECUTABLES})

# The KES Editor links the engine, so it is built by the engine's own CMake project: configured
# here as an external project with only the editor target, then copied into bin.
option(KES_TOOLS_BUILD_EDITOR "Build the KES Editor into the tools bin folder" ON)
if(KES_TOOLS_BUILD_EDITOR)
    include(ExternalProject)
    get_filename_component(KES_ROOT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
    set(editor_build_dir "${CMAKE_CURRENT_BINARY_DIR}/kes-editor-engine")
    get_property(tools_multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
    if(tools_multi_config)
        set(editor_out_dir "${editor_build_dir}/tools/kes-editor/$<CONFIG>")
        set(editor_build_type_arg)
    else()
        set(editor_out_dir "${editor_build_dir}/tools/kes-editor")
        set(editor_build_type_arg "-DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE}")
    endif()
    string(REPLACE ";" "|" editor_prefix_path "${CMAKE_PREFIX_PATH}")
ExternalProject_Add(kes_editor
        SOURCE_DIR "${KES_ROOT_DIR}"
        BINARY_DIR "${editor_build_dir}"
        LIST_SEPARATOR |
        CMAKE_ARGS
            ${editor_build_type_arg}
            "-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}"
            "-DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}"
            "-DCMAKE_PREFIX_PATH=${editor_prefix_path}"
            "-DQt6_DIR=${Qt6_DIR}"
            -DKES_BUILD_EDITOR=ON
            -DKES_BUILD_SAMPLES=OFF
            -DKES_BUILD_TESTS=OFF
            -DKES_CRASH_REPORTER=OFF
            -DBUILD_TESTING=OFF
        BUILD_COMMAND "${CMAKE_COMMAND}" --build "${editor_build_dir}" --config $<CONFIG> --target forge
        INSTALL_COMMAND "${CMAKE_COMMAND}" -DSRC_DIR=${editor_out_dir} -DDST_DIR=${KES_TOOLS_BIN_DIR}
            -P "${KES_ROOT_DIR}/cmake/DeployEditor.cmake"
        BUILD_ALWAYS ON
        USES_TERMINAL_BUILD ON
        USES_TERMINAL_INSTALL ON)
    if(KES_TOOL_EXECUTABLES)
        # Both write Qt DLLs into bin
        add_dependencies(kes_editor kes_tools_bin)
    endif()
endif()
