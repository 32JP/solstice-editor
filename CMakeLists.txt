cmake_minimum_required(VERSION 3.20)
project(SolsticeEditor LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(MSVC)
    add_compile_options(/W4 /permissive-)
else()
    add_compile_options(-Wall -Wextra -Wpedantic)
endif()

# Installed, or else downloaded (MSYS2's deprecated MINGW64 environment has no package of it any more).
find_package(nlohmann_json 3.10 QUIET)
if(NOT nlohmann_json_FOUND)
    include(FetchContent)
    set(JSON_SystemInclude ON CACHE INTERNAL "")
    FetchContent_Declare(nlohmann_json
        URL https://github.com/nlohmann/json/releases/download/v3.12.0/json.tar.xz
        URL_HASH SHA256=42f6e95cad6ec532fd372391373363b62a14af6d771056dbfc86160e6dfff7aa)
    FetchContent_MakeAvailable(nlohmann_json)
endif()

# MinGW: link the GCC/C++/pthread runtimes statically so the executables run without
# MSYS2's bin folder on PATH (otherwise libgcc_s_seh-1.dll / libstdc++-6.dll are required).
option(SOLSTICE_STATIC_RUNTIME "Link runtime libraries (and SDL2) statically on MinGW" ON)
if(MINGW AND SOLSTICE_STATIC_RUNTIME)
    add_link_options(-static)
endif()

# ---------------------------------------------------------------------------
# solcore: ROM access + room data codec (no UI dependencies)
# ---------------------------------------------------------------------------
add_library(solcore STATIC
    src/core/rom.cpp
    src/core/expand.cpp
    src/core/asm_export.cpp
    src/core/asm_build.cpp
    src/core/asm_project.cpp
    src/core/layout.cpp
    src/core/room.cpp
    src/core/roombank.cpp
    src/core/room_json.cpp
    src/core/png.cpp
    src/core/names.cpp
    src/core/objects.cpp
    src/core/object_edits.cpp
    src/core/credits.cpp
    src/core/teleporters.cpp
    src/core/climber_routes.cpp
    src/core/triggers.cpp
    src/core/lint.cpp
    src/core/patches.cpp
    src/core/demos.cpp
    src/core/texts.cpp
    src/core/extras.cpp
    src/core/completion.cpp
    src/core/fm2.cpp
    src/core/worldmap.cpp
    src/core/worldmap_edit.cpp
    src/core/world_layout.cpp
    src/core/original_defaults.cpp
)
target_include_directories(solcore PUBLIC src)
if(MINGW AND SOLSTICE_STATIC_RUNTIME)
    set(ZLIB_USE_STATIC_LIBS ON)  # libz.a: no zlib1.dll needed next to the executables
endif()
find_package(ZLIB REQUIRED)
target_link_libraries(solcore PUBLIC nlohmann_json::nlohmann_json ZLIB::ZLIB)

# ---------------------------------------------------------------------------
# solemu: headless NES emulator (CPU/PPU/mapper 7)
# ---------------------------------------------------------------------------
add_library(solemu STATIC
    src/emu/cpu.cpp
    src/emu/ppu.cpp
    src/emu/nes.cpp
)
target_include_directories(solemu PUBLIC src)

# ---------------------------------------------------------------------------
# solrender: renders rooms by running the game's own loader in solemu
# ---------------------------------------------------------------------------
add_library(solrender STATIC src/render/room_renderer.cpp src/render/screen_renderer.cpp src/render/tile_solver.cpp src/render/demo_runner.cpp)
target_link_libraries(solrender PUBLIC solcore solemu)

# ---------------------------------------------------------------------------
# soldoc: editable document (undo/redo, rebuild, save) shared by the app and tests
# ---------------------------------------------------------------------------
add_library(soldoc STATIC src/app/document.cpp)
target_link_libraries(soldoc PUBLIC solcore)

# ---------------------------------------------------------------------------
# soltool: command-line utility (round-trip test, dump, stats)
# ---------------------------------------------------------------------------
add_executable(soltool src/tools/soltool.cpp)
target_link_libraries(soltool PRIVATE solrender)

# ---------------------------------------------------------------------------
# soledit: the SDL2 + Dear ImGui editor application
# ---------------------------------------------------------------------------
option(SOLSTICE_BUILD_EDITOR "Build the SDL2/ImGui editor" ON)
if(SOLSTICE_BUILD_EDITOR)
    find_package(SDL2 REQUIRED)
    include(FetchContent)
    FetchContent_Declare(imgui
        URL https://github.com/ocornut/imgui/archive/refs/tags/v1.91.8.tar.gz
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
    FetchContent_MakeAvailable(imgui)

    add_library(imgui STATIC
        ${imgui_SOURCE_DIR}/imgui.cpp
        ${imgui_SOURCE_DIR}/imgui_draw.cpp
        ${imgui_SOURCE_DIR}/imgui_tables.cpp
        ${imgui_SOURCE_DIR}/imgui_widgets.cpp
        ${imgui_SOURCE_DIR}/imgui_demo.cpp
        ${imgui_SOURCE_DIR}/backends/imgui_impl_sdl2.cpp
        ${imgui_SOURCE_DIR}/backends/imgui_impl_sdlrenderer2.cpp)
    target_include_directories(imgui PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends)
    if(MINGW AND SOLSTICE_STATIC_RUNTIME AND TARGET SDL2::SDL2-static)
        target_link_libraries(imgui PUBLIC SDL2::SDL2-static)  # no SDL2.dll needed
    else()
        target_link_libraries(imgui PUBLIC SDL2::SDL2)
    endif()
    target_compile_options(imgui PRIVATE $<IF:$<CXX_COMPILER_ID:MSVC>,/w,-w>)

    add_executable(soledit
        src/app/main.cpp
        src/app/editor_app.cpp
        src/app/editor_panels.cpp
        src/app/editor_objects.cpp
        src/app/editor_objedit.cpp
        src/app/editor_project.cpp
        src/app/editor_routes.cpp
        src/app/editor_triggers.cpp
        src/app/editor_teleporters.cpp
        src/app/editor_demos.cpp
        src/app/editor_files.cpp
        src/app/editor_text.cpp
        src/app/editor_extras.cpp
        src/app/editor_select.cpp
        src/app/editor_worldmap.cpp
        src/app/editor_mapedit.cpp
        src/app/editor_mapimage.cpp
        src/app/widgets.cpp
        src/app/iso.cpp)
    target_link_libraries(soledit PRIVATE soldoc solrender imgui)
    if(TARGET SDL2::SDL2main)
        target_link_libraries(soledit PRIVATE SDL2::SDL2main)
    endif()
    if(WIN32)
        # Debug too: a console program opens an empty command prompt next to the editor.
        set_target_properties(soledit PROPERTIES WIN32_EXECUTABLE ON)
    endif()
endif()

# ---------------------------------------------------------------------------
# Tests (ctest) — need the ROM built from the disassembly
# ---------------------------------------------------------------------------
enable_testing()
set(SOLSTICE_ROM "${CMAKE_CURRENT_SOURCE_DIR}/../_solstice.nes" CACHE FILEPATH "Path to the Solstice ROM")
add_test(NAME roundtrip_identical COMMAND soltool roundtrip "${SOLSTICE_ROM}")
add_test(NAME roundtrip_compact   COMMAND soltool roundtrip "${SOLSTICE_ROM}" --compact)
add_test(NAME json_roundtrip      COMMAND soltool jsontest  "${SOLSTICE_ROM}")
add_test(NAME render_all_rooms    COMMAND soltool render "${SOLSTICE_ROM}" all "${CMAKE_CURRENT_BINARY_DIR}/renders")
add_executable(document_test tests/document_test.cpp)
target_link_libraries(document_test PRIVATE soldoc solrender)
add_test(NAME document_edit_save   COMMAND document_test "${SOLSTICE_ROM}" "${CMAKE_CURRENT_BINARY_DIR}")
add_executable(cutscene_test tests/cutscene_test.cpp)
target_link_libraries(cutscene_test PRIVATE soldoc solrender)
add_test(NAME cutscene_rooms COMMAND cutscene_test "${SOLSTICE_ROM}" "${CMAKE_CURRENT_BINARY_DIR}")
add_executable(moved_code_test tests/moved_code_test.cpp)
target_link_libraries(moved_code_test PRIVATE soldoc solrender)
add_test(NAME moved_code_plain_rom COMMAND moved_code_test "${SOLSTICE_ROM}" "${CMAKE_CURRENT_BINARY_DIR}")
add_executable(tile_solver_test tests/tile_solver_test.cpp)
target_link_libraries(tile_solver_test PRIVATE solrender)
add_test(NAME tile_solver          COMMAND tile_solver_test "${SOLSTICE_ROM}" "${CMAKE_CURRENT_BINARY_DIR}")
add_executable(objects_test tests/objects_test.cpp src/app/iso.cpp)
target_link_libraries(objects_test PRIVATE soldoc solrender)
add_test(NAME objects             COMMAND objects_test "${SOLSTICE_ROM}")
add_executable(object_edits_test tests/object_edits_test.cpp src/app/iso.cpp)
target_link_libraries(object_edits_test PRIVATE soldoc solrender)
add_test(NAME object_edits        COMMAND object_edits_test "${SOLSTICE_ROM}" "${CMAKE_CURRENT_BINARY_DIR}")
add_executable(worldmap_test tests/worldmap_test.cpp)
target_link_libraries(worldmap_test PRIVATE soldoc)
add_test(NAME world_map           COMMAND worldmap_test "${SOLSTICE_ROM}")
add_executable(teleporter_test tests/teleporter_test.cpp)
target_link_libraries(teleporter_test PRIVATE soldoc solrender)
add_test(NAME teleporters_match_game COMMAND teleporter_test "${SOLSTICE_ROM}")

add_executable(start_room_test tests/start_room_test.cpp)
target_link_libraries(start_room_test PRIVATE soldoc solrender)
add_test(NAME start_room_shadax COMMAND start_room_test "${SOLSTICE_ROM}")

add_executable(special_limits_test tests/special_limits_test.cpp)
target_link_libraries(special_limits_test PRIVATE soldoc solrender)
add_test(NAME special_block_limits COMMAND special_limits_test "${SOLSTICE_ROM}")

add_test(NAME climbers_match_game COMMAND soltool climbcheck "${SOLSTICE_ROM}" 1200)
add_executable(climber_route_test tests/climber_route_test.cpp)
target_link_libraries(climber_route_test PRIVATE soldoc solrender)
add_test(NAME climber_route_points COMMAND climber_route_test "${SOLSTICE_ROM}")
add_test(NAME render_edited_room  COMMAND soltool edittest "${SOLSTICE_ROM}" "${CMAKE_CURRENT_BINARY_DIR}/renders")
add_executable(screens_test tests/screens_test.cpp)
target_link_libraries(screens_test PRIVATE soldoc solrender)
add_test(NAME game_screens COMMAND screens_test "${SOLSTICE_ROM}" "${CMAKE_CURRENT_BINARY_DIR}")

add_executable(text_test tests/text_test.cpp)
target_link_libraries(text_test PRIVATE solcore solemu)
add_test(NAME texts_round_trip COMMAND text_test "${SOLSTICE_ROM}")
add_executable(extras_test tests/extras_test.cpp)
target_link_libraries(extras_test PRIVATE solcore solemu)
add_test(NAME extras_round_trip COMMAND extras_test "${SOLSTICE_ROM}")
add_executable(completion_test tests/completion_test.cpp)
target_link_libraries(completion_test PRIVATE soldoc solrender)
add_test(NAME completion_rate COMMAND completion_test "${SOLSTICE_ROM}" "${CMAKE_CURRENT_BINARY_DIR}")
add_executable(continue_items_test tests/continue_items_test.cpp)
target_link_libraries(continue_items_test PRIVATE soldoc solrender)
add_test(NAME continue_keeps_items COMMAND continue_items_test "${SOLSTICE_ROM}" "${CMAKE_CURRENT_BINARY_DIR}")
set(SOLSTICE_DISASM "${CMAKE_CURRENT_SOURCE_DIR}/.." CACHE PATH "Folder of the Solstice disassembly (bank_*.asm)")
add_executable(asm_export_test tests/asm_export_test.cpp)
target_link_libraries(asm_export_test PRIVATE solcore)
add_test(NAME asm_export_assembles COMMAND asm_export_test "${SOLSTICE_ROM}" "${SOLSTICE_DISASM}" "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(asm_export_assembles PROPERTIES SKIP_RETURN_CODE 77)
add_executable(expanded_rom_test tests/expanded_rom_test.cpp)
target_link_libraries(expanded_rom_test PRIVATE soldoc solrender)
add_test(NAME expanded_rom COMMAND expanded_rom_test "${SOLSTICE_ROM}" "${SOLSTICE_DISASM}" "${CMAKE_CURRENT_BINARY_DIR}")
# The main tests again on the test ROM expanded to 256 KB (soltool expand).
set(SOLSTICE_ROM_256K "${CMAKE_CURRENT_BINARY_DIR}/solstice_256k.nes")
add_test(NAME expand_test_rom COMMAND soltool expand "${SOLSTICE_ROM}" "${SOLSTICE_ROM_256K}")
set_tests_properties(expand_test_rom PROPERTIES FIXTURES_SETUP rom_256k)
add_test(NAME roundtrip_identical_256k COMMAND soltool roundtrip "${SOLSTICE_ROM_256K}")
add_test(NAME document_edit_save_256k COMMAND document_test "${SOLSTICE_ROM_256K}" "${CMAKE_CURRENT_BINARY_DIR}")
add_test(NAME objects_256k COMMAND objects_test "${SOLSTICE_ROM_256K}")
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/256k")
add_test(NAME object_edits_256k COMMAND object_edits_test "${SOLSTICE_ROM_256K}" "${CMAKE_CURRENT_BINARY_DIR}/256k")
add_test(NAME continue_keeps_items_256k COMMAND continue_items_test "${SOLSTICE_ROM_256K}" "${CMAKE_CURRENT_BINARY_DIR}/256k")
add_test(NAME completion_rate_256k COMMAND completion_test "${SOLSTICE_ROM_256K}" "${CMAKE_CURRENT_BINARY_DIR}/256k")
add_test(NAME teleporters_match_game_256k COMMAND teleporter_test "${SOLSTICE_ROM_256K}")
add_test(NAME cutscene_rooms_256k COMMAND cutscene_test "${SOLSTICE_ROM_256K}" "${CMAKE_CURRENT_BINARY_DIR}/renders")
add_test(NAME game_screens_256k COMMAND screens_test "${SOLSTICE_ROM_256K}" "${CMAKE_CURRENT_BINARY_DIR}/256k")
set_tests_properties(game_screens_256k roundtrip_identical_256k document_edit_save_256k objects_256k object_edits_256k continue_keeps_items_256k completion_rate_256k teleporters_match_game_256k cutscene_rooms_256k
                     PROPERTIES FIXTURES_REQUIRED rom_256k)
add_executable(visible_build_test tests/visible_build_test.cpp)
target_link_libraries(visible_build_test PRIVATE soldoc solrender)
add_test(NAME visible_room_build COMMAND visible_build_test game "${SOLSTICE_ROM}" "${SOLSTICE_ROM_256K}" "${CMAKE_CURRENT_BINARY_DIR}")
add_test(NAME visible_room_build_disasm COMMAND visible_build_test disasm "${SOLSTICE_ROM_256K}" "${SOLSTICE_DISASM}" "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(visible_room_build visible_room_build_disasm PROPERTIES FIXTURES_REQUIRED rom_256k)
set_tests_properties(visible_room_build_disasm PROPERTIES SKIP_RETURN_CODE 77)

add_executable(asm_project_test tests/asm_project_test.cpp)
target_link_libraries(asm_project_test PRIVATE solcore)
add_test(NAME asm_project_opens COMMAND asm_project_test "${SOLSTICE_ROM}" "${SOLSTICE_DISASM}" "${CMAKE_CURRENT_BINARY_DIR}")

add_executable(layout_test tests/layout_test.cpp)
target_link_libraries(layout_test PRIVATE soldoc solrender)
add_test(NAME layout_follows_moved_code COMMAND layout_test "${SOLSTICE_ROM}" "${SOLSTICE_DISASM}" "${CMAKE_CURRENT_BINARY_DIR}")
add_executable(rule_tables_test tests/rule_tables_test.cpp)
target_link_libraries(rule_tables_test PRIVATE soldoc solrender)
add_test(NAME rule_tables_longer COMMAND rule_tables_test "${SOLSTICE_ROM}" "${SOLSTICE_DISASM}" "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(asm_project_opens layout_follows_moved_code rule_tables_longer PROPERTIES SKIP_RETURN_CODE 77)
add_executable(demo_test tests/demo_test.cpp)
target_link_libraries(demo_test PRIVATE soldoc solrender)
add_test(NAME demos_match_game COMMAND demo_test "${SOLSTICE_ROM}"
    "${CMAKE_CURRENT_SOURCE_DIR}/../FCEUX/movies/gameplaydemotest1.fm2" 0D 2
    "${CMAKE_CURRENT_SOURCE_DIR}/../FCEUX/movies/gameplaydemotest2.fm2" 01 8
    "${CMAKE_CURRENT_SOURCE_DIR}/../FCEUX/movies/test2unoptimized.fm2" 0D 8
    "${CMAKE_CURRENT_SOURCE_DIR}/../FCEUX/movies/test4unoptimized.fm2" 0A 4)
add_test(NAME demos_match_game_256k COMMAND demo_test "${SOLSTICE_ROM_256K}"
    "${CMAKE_CURRENT_SOURCE_DIR}/../FCEUX/movies/gameplaydemotest1.fm2" 0D 2
    "${CMAKE_CURRENT_SOURCE_DIR}/../FCEUX/movies/gameplaydemotest2.fm2" 01 8
    "${CMAKE_CURRENT_SOURCE_DIR}/../FCEUX/movies/test2unoptimized.fm2" 0D 8
    "${CMAKE_CURRENT_SOURCE_DIR}/../FCEUX/movies/test4unoptimized.fm2" 0A 4)
set_tests_properties(demos_match_game_256k PROPERTIES FIXTURES_REQUIRED rom_256k)
