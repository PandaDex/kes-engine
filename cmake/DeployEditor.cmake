# cmake -DSRC_DIR=<kes-editor build folder> -DDST_DIR=<tools/bin> -P DeployEditor.cmake
# Copies the editor and what it runs with (engine libraries, Qt plugins, shaders, .dec files),
# leaving out build leftovers that single-config generators put in the same folder.
if(NOT SRC_DIR OR NOT DST_DIR)
    message(FATAL_ERROR "DeployEditor.cmake needs SRC_DIR and DST_DIR")
endif()

file(MAKE_DIRECTORY "${DST_DIR}")
file(GLOB entries LIST_DIRECTORIES true "${SRC_DIR}/*")
foreach(entry IN LISTS entries)
    get_filename_component(name "${entry}" NAME)
    if(IS_DIRECTORY "${entry}")
        if(name STREQUAL "CMakeFiles" OR name MATCHES "_autogen$" OR name MATCHES "\\.dir$" OR name STREQUAL "Testing")
            continue()
        endif()
        file(COPY "${entry}" DESTINATION "${DST_DIR}")
    else()
        if(name MATCHES "^forge_" OR name MATCHES "\\.(a|lib|exp|ilk|cmake|ninja|txt|vcxproj.*|sln)$" OR name STREQUAL "Makefile")
            continue()
        endif()
        file(COPY "${entry}" DESTINATION "${DST_DIR}")
    endif()
endforeach()
