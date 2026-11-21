cmake_minimum_required(VERSION 3.24)

if(NOT CMAKE_HOST_WIN32)
  message(FATAL_ERROR "DiamondRushPort must be configured from Windows.")
endif()

if(NOT CMAKE_GENERATOR MATCHES "^Visual Studio [0-9]+ [0-9][0-9][0-9][0-9]$")
  message(FATAL_ERROR "DiamondRushPort requires a Visual Studio generator; Ninja and other generators are not supported.")
endif()

if(NOT CMAKE_GENERATOR_PLATFORM STREQUAL "x64")
  message(FATAL_ERROR "DiamondRushPort requires the Visual Studio x64 platform.")
endif()

project(DiamondRushPort LANGUAGES CXX)

if(NOT WIN32)
  message(FATAL_ERROR "DiamondRushPort requires a Windows target platform.")
endif()

if(NOT MSVC OR NOT CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
  message(FATAL_ERROR "DiamondRushPort requires the Microsoft MSVC C++ compiler.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_compile_options(/W4 /permissive- /EHsc /FS)

add_executable(diamond_rush_win WIN32
  src/audio/audio_system.cpp
  src/audio/soundfont_midi_renderer.cpp
  src/core/asset_report.cpp
  src/core/ending.cpp
  src/core/game_frame.cpp
  src/core/level_flow.cpp
  src/core/menu_flow.cpp
  src/core/resource_locator.cpp
  src/core/runtime.cpp
  src/core/sprite_decoder.cpp
  src/core/story_script.cpp
  src/text/text_catalog.cpp
  src/enemies/angkor_boss.cpp
  src/enemies/bavaria_boss.cpp
  src/enemies/bosses.cpp
  src/enemies/enemies.cpp
  src/enemies/tibet_boss.cpp
  src/input/input_state.cpp
  src/player/player.cpp
  src/player/player_control.cpp
  src/player/tools.cpp
  src/text/bitmap_font.cpp
  src/render/frame_state.cpp
  src/render/win_board.cpp
  src/render/win_board_bosses.cpp
  src/render/win_board_objects.cpp
  src/render/win_board_triggers.cpp
  src/render/win_ending_renderer.cpp
  src/render/win_game_renderer.cpp
  src/render/win_level_overview.cpp
  src/render/win_renderer.cpp
  src/render/win_story_renderer.cpp
  src/save/save_system.cpp
  src/skel/win/win_main.cpp
  src/skel/win/win_midi_backend.cpp
  src/skel/win/win_replay.cpp
  src/skel/win/win_shell.cpp
  src/world/angkor_pillars.cpp
  src/world/checkpoints.cpp
  src/world/chests.cpp
  src/world/collision.cpp
  src/world/combat_gates.cpp
  src/world/doors.cpp
  src/world/effects.cpp
  src/world/falling_objects.cpp
  src/world/level_events.cpp
  src/world/level_session.cpp
  src/world/level_setup.cpp
  src/world/scripted_level.cpp
  src/world/tick.cpp
  src/world/tile_actors.cpp
  src/world/traps.cpp
  src/world/water.cpp
  src/world/world_archive.cpp
  src/world/world_map.cpp
)

target_include_directories(diamond_rush_win PRIVATE src third_party/tinysoundfont)

target_compile_definitions(diamond_rush_win PRIVATE
  UNICODE
  _UNICODE
  NOMINMAX
  WIN32_LEAN_AND_MEAN
)

target_link_libraries(diamond_rush_win PRIVATE Ole32 Shell32 Windowscodecs Winmm Msimg32 Dwrite)


if(EXISTS "${CMAKE_SOURCE_DIR}/resources")
  add_custom_command(TARGET diamond_rush_win POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
      "${CMAKE_SOURCE_DIR}/resources"
      "$<TARGET_FILE_DIR:diamond_rush_win>/resources"
    COMMENT "Copying local game resources beside the executable"
  )
endif()
