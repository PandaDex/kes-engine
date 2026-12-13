add_executable(kes_tests
    "test_main.cpp"
    "test_audio.cpp"
    "test_collision.cpp"
    "test_water.cpp"
    "test_command_line.cpp"
    "test_entity_manager.cpp"
    "test_file_formats.cpp"
    "test_ini_file.cpp"
    "test_input.cpp"
    "test_localization.cpp"
    "test_logger.cpp"
    "test_map_file.cpp"
    "test_map_script.cpp"
    "test_anim_blend_tree.cpp"
    "test_pak.cpp"
    "test_physics_world.cpp"
    "test_scene.cpp"
    "test_particles.cpp"
    "test_lod.cpp"
    "test_lights.cpp"
    "test_decals.cpp"
    "test_environment.cpp"
    "test_occlusion.cpp"
    "test_dec_gen.cpp"
    "test_physics_material.cpp"
    "test_spatial_audio.cpp"
    "test_text_parse.cpp"
    "test_on_screen_debug.cpp"
    "test_console.cpp"
)
set_property(TARGET kes_tests PROPERTY CXX_STANDARD 20)
target_link_libraries(kes_tests PRIVATE engine dec-gen-core)
kes_target_warnings(kes_tests)
kes_target_utf8(kes_tests)
target_compile_definitions(kes_tests PRIVATE KES_TEST_CONTENT_DIRS="${CMAKE_SOURCE_DIR}/game/content|${CMAKE_SOURCE_DIR}/engine/assets")
bundle_runtime_libs(kes_tests)

add_test(NAME kes_tests COMMAND kes_tests)

if(TARGET sentry::sentry)
    add_executable(kes_crash_smoke "crash_smoke.cpp")
    set_property(TARGET kes_crash_smoke PROPERTY CXX_STANDARD 20)
    target_link_libraries(kes_crash_smoke PRIVATE engine)
    kes_target_warnings(kes_crash_smoke)
    bundle_runtime_libs(kes_crash_smoke)
    kes_deploy_crash_handler(kes_crash_smoke)
    add_test(NAME kes_crash_smoke COMMAND kes_crash_smoke)
endif()

# GPU smoke test of the embedded-window renderer path (InitEmbedded,
# RenderDebug, capture). Needs a GPU, so it is not registered with ctest.
if(WIN32)
    add_executable(kes_render_embedded_smoke "render_embedded_smoke.cpp")
    set_property(TARGET kes_render_embedded_smoke PROPERTY CXX_STANDARD 20)
    target_link_libraries(kes_render_embedded_smoke PRIVATE engine)
    target_compile_definitions(kes_render_embedded_smoke PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
    kes_target_warnings(kes_render_embedded_smoke)
    bundle_runtime_libs(kes_render_embedded_smoke)
    kes_deploy_shaders(kes_render_embedded_smoke engine_shaders content/engine/shaders)
endif()
