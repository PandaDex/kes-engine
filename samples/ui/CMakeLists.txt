# See README.md
set(UI_SHOWCASE_SOURCES
    "src/main.cpp"
)

if(WIN32)
    add_executable(ui_showcase WIN32 ${UI_SHOWCASE_SOURCES})
else()
    add_executable(ui_showcase ${UI_SHOWCASE_SOURCES})
endif()

target_link_libraries(ui_showcase PUBLIC engine)
kes_target_warnings(ui_showcase)
set_property(TARGET ui_showcase PROPERTY CXX_STANDARD 20)
if(WIN32)
    target_compile_definitions(ui_showcase PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
endif()
kes_target_utf8(ui_showcase)
bundle_runtime_libs(ui_showcase)

kes_add_game(ui_showcase
    CONTENT_DIR        "${CMAKE_CURRENT_SOURCE_DIR}/content"
    CONFIG_DIR         "${CMAKE_CURRENT_SOURCE_DIR}/config"
    GDK_DIR            "${CMAKE_CURRENT_SOURCE_DIR}/platform/gdk"
    NO_PACKAGE)
