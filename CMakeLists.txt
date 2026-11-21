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
  src/core/gameplay_boss.cpp
  src/core/gameplay_chests.cpp
  src/core/gameplay_checkpoint.cpp
  src/core/gameplay_combat.cpp
  src/core/gameplay_effects.cpp
  src/core/gameplay_enemies.cpp
  src/core/gameplay_events.cpp
  src/core/gameplay_level.cpp
  src/core/gameplay_mechanisms.cpp
  src/core/gameplay_objects.cpp
  src/core/gameplay_physics.cpp
  src/core/gameplay_tibet_boss.cpp
  src/core/gameplay_player.cpp
  src/core/gameplay_session.cpp
  src/core/gameplay_tick.cpp
  src/core/gameplay_tools.cpp
  src/core/gameplay_traps.cpp
  src/core/gameplay_water.cpp
  src/core/resource_locator.cpp
  src/core/runtime.cpp
  src/core/menu_flow.cpp
  src/core/level_flow.cpp
  src/core/player_control.cpp
  src/core/game_frame.cpp
  src/core/sprite_decoder.cpp
  src/core/story_script.cpp
  src/core/gameplay_story.cpp
  src/core/text_catalog.cpp
  src/core/world_archive.cpp
  src/core/world_map.cpp
  src/input/input_state.cpp
  src/render/bitmap_font.cpp
  src/render/frame_state.cpp
  src/render/win_game_renderer.cpp
  src/render/win_board.cpp
  src/render/win_board_bosses.cpp
  src/render/win_board_objects.cpp
  src/render/win_board_triggers.cpp
  src/render/win_story_renderer.cpp
  src/render/win_renderer.cpp
  src/save/save_system.cpp
  src/skel/win/win_main.cpp
  src/skel/win/win_midi_backend.cpp
  src/skel/win/win_replay.cpp
  src/skel/win/win_shell.cpp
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
