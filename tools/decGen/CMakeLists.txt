# On demand: engine_dec -> tools/forgeMapEditor/entities/kes.dec, <game>_dec via kes_add_game.

add_library(dec-gen-core STATIC "dec_gen.h" "dec_gen.cpp")
target_include_directories(dec-gen-core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
set_property(TARGET dec-gen-core PROPERTY CXX_STANDARD 20)
kes_target_warnings(dec-gen-core)

add_executable(dec-gen "main.cpp")
target_link_libraries(dec-gen PRIVATE dec-gen-core)
set_property(TARGET dec-gen PROPERTY CXX_STANDARD 20)
kes_target_warnings(dec-gen)

set(KES_ENGINE_DEC_FILE "${CMAKE_SOURCE_DIR}/tools/forgeMapEditor/entities/kes.dec"
    CACHE FILEPATH "Where engine_dec writes the engine's entity definitions")
add_custom_target(engine_dec
    COMMAND dec-gen --out "${KES_ENGINE_DEC_FILE}" --group Engine --include base.dec
        --note "Class names are the names the engine registers (World::RegisterBuiltInEntityClasses) and"
        --note "keys the ones Entity::ApplyProperty() reads, so compiled maps need no translation."
        --note "Colours are 0..1 floats, distances in meters; positions, angles and brushes are"
        --note "converted from editor space by the engine (1 unit = ENGINE_MAP_UNIT_SCALE m)."
        --regenerate "build the engine_dec target"
        "${CMAKE_SOURCE_DIR}/engine"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    COMMENT "Generating the engine's entity definitions (kes.dec)"
    VERBATIM)
