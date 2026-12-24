cmake_minimum_required(VERSION 3.21)
project(crusader_port LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
  add_compile_options(/W4 /permissive- /utf-8)
  # A test function can hold several Game objects on its stack (each is over
  # 150 KB): test_autosave alone needs 1.5 MB, over the 1 MB default stack of
  # a Windows executable (__chkstk overflows it). Linux tests run on the 8 MB
  # of the main thread; give the executables the same.
  set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} /STACK:8388608")
else()
  add_compile_options(-Wall -Wextra -Wpedantic)
endif()

# SDL2: shared build from third_party/SDL2 on Android; system package or FetchContent elsewhere.
if(ANDROID)
  set(SDL_SHARED ON CACHE BOOL "" FORCE)
  set(SDL_STATIC OFF CACHE BOOL "" FORCE)
  set(SDL_TEST OFF CACHE BOOL "" FORCE)
  add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/third_party/SDL2" "${CMAKE_BINARY_DIR}/SDL2")
  set(SDL2_TARGET SDL2::SDL2)
else()
  find_package(SDL2 CONFIG QUIET)
  if(NOT SDL2_FOUND)
    include(FetchContent)
    set(SDL_SHARED OFF CACHE BOOL "" FORCE)
    set(SDL_STATIC ON CACHE BOOL "" FORCE)
    set(SDL_TEST OFF CACHE BOOL "" FORCE)
    # Two mirrors of the same tarball: GitHub's release CDN sometimes fails (HTTP 618),
    # and the hash makes sure both serve identical bytes.
    FetchContent_Declare(SDL2
      URL https://github.com/libsdl-org/SDL/releases/download/release-2.32.10/SDL2-2.32.10.tar.gz
          https://www.libsdl.org/release/SDL2-2.32.10.tar.gz
      URL_HASH SHA256=5f5993c530f084535c65a6879e9b26ad441169b3e25d789d83287040a9ca5165
      DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
    FetchContent_MakeAvailable(SDL2)
  endif()
  if(TARGET SDL2::SDL2-static)
    set(SDL2_TARGET SDL2::SDL2-static)
  else()
    set(SDL2_TARGET SDL2::SDL2)
  endif()
endif()

# Game data formats, no platform dependency.
add_library(crusader_core
  src/core/flex.cpp
  src/core/palette.cpp
  src/core/shape.cpp
  src/core/xform.cpp
  src/core/weapon_overlay.cpp
  src/core/font.cpp
  src/core/game_config.cpp
  src/core/key_config.cpp
  src/core/data_info.cpp
  src/core/iso_image.cpp
  src/core/dtable.cpp
  src/core/language.cpp
  src/core/translation.cpp
  src/core/data_files.cpp
  src/core/typeflags.cpp
  src/core/trig.cpp
  src/core/random.cpp
  src/core/anim_dat.cpp
  src/core/sound_flex.cpp
  src/core/amf_module.cpp
  src/core/it_module.cpp
  src/core/png_writer.cpp
  src/core/avi_movie.cpp
  src/core/movie_subtitles.cpp
  src/core/json.cpp
  src/core/news.cpp
  src/core/sha256.cpp
  src/core/archive.cpp
  src/core/self_update.cpp
  src/core/no_regret.cpp)
target_include_directories(crusader_core PUBLIC src)
# The self-update (self_update.cpp) downloads on a thread of its own: -pthread on older glibc.
find_package(Threads REQUIRED)
target_link_libraries(crusader_core PUBLIC Threads::Threads)

# Engine core: process kernel (KERNEL.C / PROCESS.C), no platform dependency.
add_library(crusader_engine
  src/engine/kernel.cpp
  src/engine/process.cpp
  src/engine/palette_fader.cpp
  src/engine/usecode/usecode_file.cpp
  src/engine/usecode/uc_heap.cpp
  src/engine/usecode/uc_process.cpp
  src/engine/usecode/uc_machine.cpp
  src/engine/usecode/item_intrinsics.cpp
  src/engine/usecode/world_intrinsics.cpp
  src/engine/usecode/npc_intrinsics.cpp
  src/engine/usecode/audio_intrinsics.cpp
  src/engine/usecode/movie_intrinsics.cpp
  src/engine/usecode/intrinsic_numbering.cpp
  src/engine/audio/asylum_mixer.cpp
  src/engine/audio/asylum_music.cpp
  src/engine/audio/music.cpp
  src/engine/audio/sound_manager.cpp
  src/engine/audio/xmas_bells_data.cpp
  src/engine/audio/xmas_music_data.cpp
  src/engine/audio/minigun_sounds_data.cpp
  src/engine/audio/casing_sounds_data.cpp
  src/engine/audio/it_player.cpp
  src/engine/audio/sound_sources.cpp
  src/engine/world/world.cpp
  src/engine/world/item_search.cpp
  src/engine/world/actor_anim.cpp
  src/engine/world/collision.cpp
  src/engine/world/avatar_mover.cpp
  src/engine/world/gravity.cpp
  src/engine/world/combat_control.cpp
  src/engine/world/projectile.cpp
  src/engine/world/damage_marks.cpp
  src/engine/world/casings.cpp
  src/engine/world/barrel_leaks.cpp
  src/engine/world/debris_physics.cpp
  src/engine/world/glass_debris.cpp
  src/engine/world/scenery_debris.cpp
  src/engine/world/christmas_rockets.cpp
  src/engine/world/christmas_trees.cpp
  src/engine/world/christmas_snow.cpp
  src/engine/world/gun_model.cpp
  src/engine/world/held_gun.cpp
  src/engine/world/minigun.cpp
  src/engine/world/moving_fire.cpp
  src/engine/world/railgun.cpp
  src/engine/world/rail_beam.cpp
  src/engine/world/laser_sight.cpp
  src/engine/world/lighting.cpp
  src/engine/world/no_regret_moves.cpp
  src/engine/world/ceiling_lights.cpp
  src/engine/world/death_loot.cpp
  src/engine/world/attack.cpp
  src/engine/world/activity.cpp
  src/engine/world/actor_create.cpp
  src/engine/world/pathfind.cpp
  src/engine/world/hunt.cpp
  src/engine/world/enemy_moves.cpp
  src/engine/world/player_commands.cpp
  src/engine/world/cheats.cpp
  src/engine/world/item_anim.cpp
  src/engine/world/item_damage.cpp
  src/engine/world/chargers.cpp
  src/engine/world/inventory.cpp
  src/engine/world/item_selection.cpp
  src/engine/world/map_change.cpp
  src/engine/world/teleport.cpp
  src/engine/world/sprite_process.cpp
  src/engine/world/aim_mode.cpp
  src/engine/world/world_mouse.cpp
  src/engine/world/palette_cycle.cpp
  src/engine/world/pickup_list.cpp
  src/engine/world/reach.cpp
  src/engine/input/keyboard.cpp
  src/engine/input/mouse_queue.cpp
  src/engine/ui/status_bar.cpp
  src/engine/ui/pickup_area.cpp
  src/engine/ui/computer_gump.cpp
  src/engine/ui/keypad_gump.cpp
  src/engine/ui/weasel_gump.cpp
  src/engine/ui/mouse_cursor.cpp
  src/engine/ui/main_menu.cpp
  src/engine/ui/menu_lettering.cpp
  src/engine/ui/christmas_hat.cpp
  src/engine/ui/load_screen.cpp
  src/engine/ui/options_screen.cpp
  src/engine/ui/difficulty_screen.cpp
  src/engine/ui/message_gump.cpp
  src/engine/ui/shape_dialog.cpp
  src/engine/ui/help_screen.cpp
  src/engine/ui/credits.cpp
  src/engine/ui/gamepad_screen.cpp
  src/engine/ui/keyboard_screen.cpp
  src/engine/ui/enhancements_screen.cpp
  src/engine/ui/news_screen.cpp
  src/engine/ui/movie_player.cpp
  src/engine/world/auto_firer.cpp
  src/engine/world/render.cpp)
# The lighting (lighting.cpp) runs on worker threads: -pthread on older glibc.
find_package(Threads REQUIRED)
target_link_libraries(crusader_engine PUBLIC crusader_core Threads::Threads)

# Level editor: the model (FIXED.DAT, GLOB.FLX, egg parameters), testable
# without a window, and the editor itself (Dear ImGui over SDL2).
add_library(crusader_editor_core
  src/editor/level.cpp
  src/editor/item_semantics.cpp
  src/editor/level_tools.cpp
  src/editor/project.cpp
  src/editor/generator/biome.cpp
  src/editor/generator/generator.cpp
  src/editor/generator/campaign.cpp
  src/editor/generator/manifest.cpp
  src/editor/generator/pieces.cpp
  src/editor/generator/district.cpp
  src/editor/generator/expedition.cpp
  src/editor/generator/room_kit.cpp
  src/editor/generator/mission.cpp)
target_link_libraries(crusader_editor_core PUBLIC crusader_core)

# Platform layer (replaces SUPERVGA/VPORT/BASEPAL hardware access).
add_library(crusader_platform
  src/platform/sdl_presenter.cpp
  src/platform/sdl_input.cpp
  src/platform/real_shift.cpp
  src/platform/sdl_gamepad.cpp
  src/platform/key_remap.cpp
  src/platform/sdl_audio.cpp
  src/platform/gl_lighting.cpp
  src/platform/http_get.cpp
  src/platform/process.cpp)
target_link_libraries(crusader_platform PUBLIC crusader_engine ${SDL2_TARGET})
# The online news (http_get.cpp): WinHTTP on Windows, libcurl loaded at run time elsewhere.
if(ANDROID)
  target_link_libraries(crusader_platform PRIVATE GLESv3 EGL android log ${CMAKE_DL_LIBS})
elseif(WIN32)
  target_link_libraries(crusader_platform PRIVATE winhttp)
else()
  target_link_libraries(crusader_platform PRIVATE ${CMAKE_DL_LIBS})
endif()

# The game without platform code (testable headless), and its executable.
add_library(crusader_game src/game/game.cpp src/game/voxel_silencer.cpp src/game/voxel_generator.cpp)
# The voxel fit compares single-precision sums to thresholds: no fused multiply-add.
set_source_files_properties(src/game/voxel_generator.cpp PROPERTIES COMPILE_OPTIONS
  "$<$<CXX_COMPILER_ID:GNU>:-ffp-contract=off>")
target_link_libraries(crusader_game PUBLIC crusader_engine crusader_editor_core)

# Set by the release pipeline (semantic version, without the leading "v").
set(CRUSADER_VERSION "0.0.0-dev" CACHE STRING "Version reported by crusader --version")
configure_file(src/game/version.hpp.in ${CMAKE_BINARY_DIR}/generated/crusader_version.hpp @ONLY)

if(ANDROID)
  add_library(main SHARED src/game/main.cpp)
  target_link_libraries(main PRIVATE crusader_game crusader_platform android log)
  if(TARGET SDL2::SDL2main)
    target_link_libraries(main PRIVATE SDL2::SDL2main)
  endif()
  target_include_directories(main PRIVATE ${CMAKE_BINARY_DIR}/generated)
  return()
endif()

if(WIN32)
  # Embed the application icon (Explorer, taskbar, window title bar).
  add_executable(crusader src/game/main.cpp src/game/res/crusader.rc)
else()
  add_executable(crusader src/game/main.cpp)
endif()
target_link_libraries(crusader PRIVATE crusader_game crusader_platform)
# The released executable names the episode (the No Regret port ships crusader-no-regret).
set_target_properties(crusader PROPERTIES OUTPUT_NAME crusader-no-remorse)
target_include_directories(crusader PRIVATE ${CMAKE_BINARY_DIR}/generated)
# The language files (languages/), next to the executable.
add_custom_command(TARGET crusader POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/languages $<TARGET_FILE_DIR:crusader>/languages)
# The ceiling lights (ceiling_lights/: the lamps of each map and their kinds,
# editable JSON), next to the executable.
add_custom_command(TARGET crusader POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/ceiling_lights $<TARGET_FILE_DIR:crusader>/ceiling_lights)

add_executable(shapeview src/tools/shapeview.cpp)
target_link_libraries(shapeview PRIVATE crusader_platform)

add_executable(mapview src/tools/mapview.cpp)
target_link_libraries(mapview PRIVATE crusader_engine crusader_platform)

add_executable(lightview src/tools/lightview.cpp)
target_link_libraries(lightview PRIVATE crusader_engine crusader_platform)

add_executable(sortcheck src/tools/sortcheck.cpp)
target_link_libraries(sortcheck PRIVATE crusader_engine)

add_executable(ucsmoke src/tools/ucsmoke.cpp)
target_link_libraries(ucsmoke PRIVATE crusader_engine)

add_executable(diffcheck src/tools/diffcheck.cpp)
target_link_libraries(diffcheck PRIVATE crusader_engine)

add_executable(useprobe src/tools/useprobe.cpp)
target_link_libraries(useprobe PRIVATE crusader_game)

add_executable(shapedump src/tools/shapedump.cpp)
target_link_libraries(shapedump PRIVATE crusader_core)

option(CRUSADER_BUILD_EDITOR "Build the level editor (fetches Dear ImGui)" ON)
if(CRUSADER_BUILD_EDITOR)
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
    ${imgui_SOURCE_DIR}/misc/cpp/imgui_stdlib.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_sdl2.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_sdlrenderer2.cpp)
  target_include_directories(imgui PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends)
  target_link_libraries(imgui PUBLIC ${SDL2_TARGET})
  # Third-party code: no warnings from it.
  if(MSVC)
    target_compile_options(imgui PRIVATE /W0)
  else()
    target_compile_options(imgui PRIVATE -w)
  endif()

  if(WIN32)
    add_executable(crusader-editor src/editor/editor_main.cpp src/editor/editor_app.cpp src/editor/editor_rooms.cpp src/game/res/crusader.rc)
  else()
    add_executable(crusader-editor src/editor/editor_main.cpp src/editor/editor_app.cpp src/editor/editor_rooms.cpp)
  endif()
  target_link_libraries(crusader-editor PRIVATE crusader_editor_core crusader_engine imgui)
  set_target_properties(crusader-editor PROPERTIES OUTPUT_NAME crusader-no-remorse-editor)
  # F5 (test the level) starts the game executable, next to the editor.
  target_compile_definitions(crusader-editor PRIVATE CRUSADER_GAME_EXE="$<TARGET_FILE_NAME:crusader>")
endif()

enable_testing()
# The tests read the language files of the sources (the French texts).
add_compile_definitions(CRUSADER_LANGUAGES_DIR="${CMAKE_SOURCE_DIR}/languages")
# The tools and tests read the ceiling lights from the sources.
add_compile_definitions(CRUSADER_CEILING_LIGHTS_DIR="${CMAKE_SOURCE_DIR}/ceiling_lights")
# tests/: no game data needed, run by the GitHub CI.
# e2e/: end-to-end tests on the original game data and on saved games, none of
# which is in the repository. They are registered only with
# CRUSADER_GAME_DATA_TESTS=ON, the default when the game data is found.
set(CRUSADER_DATA_DIR "${CMAKE_SOURCE_DIR}/data" CACHE PATH "Original game data used by the e2e tests")
set(CRUSADER_TEST_SAVES_DIR "${CMAKE_SOURCE_DIR}/private/e2e/saves" CACHE PATH "Saved games used by the e2e tests")
if(EXISTS "${CRUSADER_DATA_DIR}/STATIC")
    set(CRUSADER_HAVE_GAME_DATA ON)
else()
    set(CRUSADER_HAVE_GAME_DATA OFF)
endif()
option(CRUSADER_GAME_DATA_TESTS "Register the end-to-end tests (e2e/) that need the game data" ${CRUSADER_HAVE_GAME_DATA})

add_executable(core_tests tests/core_tests.cpp)
target_link_libraries(core_tests PRIVATE crusader_core)
add_test(NAME core_tests COMMAND core_tests)

add_executable(voxel_tests tests/voxel_tests.cpp)
target_link_libraries(voxel_tests PRIVATE crusader_game)
add_test(NAME voxel_tests COMMAND voxel_tests)

# The language files are up to date with the sources (scripts/update_languages.py).
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_FOUND)
  add_test(NAME language_files
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/scripts/update_languages.py --check)
endif()

# The self-update's archives, checksums and install in a scratch folder (core/self_update.hpp).
add_executable(update_tests tests/update_tests.cpp)
target_link_libraries(update_tests PRIVATE crusader_core)
add_test(NAME update_tests COMMAND update_tests)

add_executable(kernel_tests tests/kernel_tests.cpp)
target_link_libraries(kernel_tests PRIVATE crusader_engine)
add_test(NAME kernel_tests COMMAND kernel_tests)

add_executable(input_tests tests/input_tests.cpp)
target_link_libraries(input_tests PRIVATE crusader_platform)
add_test(NAME input_tests COMMAND input_tests)

add_executable(usecode_tests tests/usecode_tests.cpp)
target_link_libraries(usecode_tests PRIVATE crusader_engine)
add_test(NAME usecode_tests COMMAND usecode_tests)

add_executable(world_tests tests/world_tests.cpp)
target_link_libraries(world_tests PRIVATE crusader_engine)
add_test(NAME world_tests COMMAND world_tests)

add_executable(ui_tests tests/ui_tests.cpp)
target_link_libraries(ui_tests PRIVATE crusader_engine)
add_test(NAME ui_tests COMMAND ui_tests)

add_executable(editor_tests tests/editor_tests.cpp)
target_link_libraries(editor_tests PRIVATE crusader_editor_core)
add_test(NAME editor_tests COMMAND editor_tests)

add_executable(audio_tests tests/audio_tests.cpp)
target_link_libraries(audio_tests PRIVATE crusader_engine)
add_test(NAME audio_tests COMMAND audio_tests)

add_executable(core_data_tests e2e/core_data_tests.cpp)
target_link_libraries(core_data_tests PRIVATE crusader_core)

add_executable(world_data_tests e2e/world_data_tests.cpp)
target_link_libraries(world_data_tests PRIVATE crusader_engine)
target_include_directories(world_data_tests PRIVATE e2e)
target_compile_definitions(world_data_tests PRIVATE CRUSADER_TEST_SAVES="${CRUSADER_TEST_SAVES_DIR}")

add_executable(audio_data_tests e2e/audio_data_tests.cpp)
target_link_libraries(audio_data_tests PRIVATE crusader_engine)

add_executable(editor_data_tests e2e/editor_data_tests.cpp)
target_link_libraries(editor_data_tests PRIVATE crusader_editor_core crusader_engine)

add_executable(generator_data_tests e2e/generator_data_tests.cpp)
target_link_libraries(generator_data_tests PRIVATE crusader_game crusader_editor_core)
target_include_directories(generator_data_tests PRIVATE e2e)
target_compile_definitions(generator_data_tests PRIVATE CRUSADER_TEST_SAVES="${CRUSADER_TEST_SAVES_DIR}")

add_executable(game_tests e2e/game_tests.cpp)
target_link_libraries(game_tests PRIVATE crusader_game crusader_editor_core)
# tests/update_fixtures.hpp: the archives of the self-update test.
target_include_directories(game_tests PRIVATE e2e tests)
target_compile_definitions(game_tests PRIVATE CRUSADER_TEST_SAVES="${CRUSADER_TEST_SAVES_DIR}")

if(CRUSADER_GAME_DATA_TESTS)
    foreach(t core_data_tests world_data_tests audio_data_tests editor_data_tests generator_data_tests game_tests)
        add_test(NAME ${t} COMMAND ${t} ${CRUSADER_DATA_DIR})
    endforeach()
    # Crusader: No Limit missions built from the rooms of map 1 (mission.hpp).
    add_test(NAME generator_mission_tests COMMAND generator_data_tests ${CRUSADER_DATA_DIR} 1 3 --mission 1)
    # ... and from the source map that the menu draws from the seed: seeds 6
    # to 10 draw maps 29, 13, 3, 1 and 9, one of each look.
    add_test(NAME generator_mission_source_tests COMMAND generator_data_tests ${CRUSADER_DATA_DIR} 6 5 --mission seed)
    # What the menu plays: expeditions, large zones of the original maps joined
    # by teleporters (expedition.hpp), walked from end to end and fought in.
    add_test(NAME generator_expedition_tests COMMAND generator_data_tests ${CRUSADER_DATA_DIR} 1 20 --expedition)
    # A bot plays missions to their end, on foot (milestone 7): seeds 1 to 10.
    add_test(NAME generator_bot_tests COMMAND generator_data_tests ${CRUSADER_DATA_DIR} 1 10 --mission seed --bot)
    # The Silencer's voxel library generated from the data (game/voxel_generator.hpp).
    add_test(NAME voxel_generation_tests COMMAND voxel_tests --generate ${CRUSADER_DATA_DIR})
endif()

# The US data (v1.23), when found: the same game through the US usecode and texts.
set(CRUSADER_US_DATA_DIR "${CMAKE_SOURCE_DIR}/data_us" CACHE PATH "US game data used by us_data_tests")
add_executable(us_data_tests e2e/us_data_tests.cpp)
target_link_libraries(us_data_tests PRIVATE crusader_game)
if(EXISTS "${CRUSADER_US_DATA_DIR}/STATIC")
    add_test(NAME us_data_tests COMMAND us_data_tests ${CRUSADER_US_DATA_DIR})
endif()

# The German data (v1.07), when found: the French executable translated.
set(CRUSADER_DE_DATA_DIR "${CMAKE_SOURCE_DIR}/data_de" CACHE PATH "German game data used by de_data_tests")
add_executable(de_data_tests e2e/de_data_tests.cpp)
target_link_libraries(de_data_tests PRIVATE crusader_game)
if(EXISTS "${CRUSADER_DE_DATA_DIR}/STATIC")
    add_test(NAME de_data_tests COMMAND de_data_tests ${CRUSADER_DE_DATA_DIR})
endif()

# Optional private workspace (decompilation material and analysis tools, not in
# this repository): it adds its own checks against the original executable.
if(EXISTS ${CMAKE_SOURCE_DIR}/private/CMakeLists.txt)
    add_subdirectory(private)
endif()
