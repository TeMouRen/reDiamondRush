cmake_minimum_required(VERSION 3.24)

project(DiamondRushPort LANGUAGES CXX)

option(DIAMOND_RUSH_BUILD_TOOLS
  "Build probe/exporter executables and register their tests" OFF)
option(BUILD_TESTING "Build CTest tests" OFF)
include(CTest)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
  add_compile_options(/W4 /permissive- /EHsc /FS)
else()
  add_compile_options(-Wall -Wextra -Wpedantic)
endif()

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
  src/core/gameplay_player.cpp
  src/core/gameplay_session.cpp
  src/core/gameplay_tick.cpp
  src/core/gameplay_tools.cpp
  src/core/gameplay_traps.cpp
  src/core/gameplay_water.cpp
  src/core/resource_locator.cpp
  src/core/runtime.cpp
  src/core/sprite_decoder.cpp
  src/core/text_catalog.cpp
  src/core/world_archive.cpp
  src/core/world_map.cpp
  src/input/input_state.cpp
  src/render/frame_state.cpp
  src/render/win_game_renderer.cpp
  src/render/win_renderer.cpp
  src/save/save_system.cpp
  src/skel/win/win_main.cpp
  src/skel/win/win_midi_backend.cpp
  src/skel/win/win_shell.cpp
)

target_include_directories(diamond_rush_win PRIVATE src third_party/tinysoundfont)

target_compile_definitions(diamond_rush_win PRIVATE
  UNICODE
  _UNICODE
  NOMINMAX
  WIN32_LEAN_AND_MEAN
)

target_link_libraries(diamond_rush_win PRIVATE Ole32 Shell32 Windowscodecs Winmm)

if(DIAMOND_RUSH_BUILD_TOOLS)
add_executable(diamond_rush_asset_probe EXCLUDE_FROM_ALL
  src/core/asset_report.cpp
  src/core/gameplay_events.cpp
  src/core/gameplay_objects.cpp
  src/core/gameplay_session.cpp
  src/core/gameplay_snapshot.cpp
  src/core/gameplay_systems.cpp
  src/core/gameplay_tick.cpp
  src/core/gameplay_water.cpp
  src/core/resource_locator.cpp
  src/core/sprite_decoder.cpp
  src/core/text_catalog.cpp
  src/core/world_archive.cpp
  src/core/world_map.cpp
  src/save/save_system.cpp
  src/tools/asset_probe.cpp
)

target_include_directories(diamond_rush_asset_probe PRIVATE src)

add_executable(diamond_rush_asset_exporter EXCLUDE_FROM_ALL
  src/core/asset_report.cpp
  src/core/resource_locator.cpp
  src/core/sprite_decoder.cpp
  src/core/text_catalog.cpp
  src/tools/asset_exporter.cpp
)

target_include_directories(diamond_rush_asset_exporter PRIVATE src)

add_executable(diamond_rush_runtime_probe EXCLUDE_FROM_ALL
  src/audio/audio_system.cpp
  src/core/asset_report.cpp
  src/core/gameplay_events.cpp
  src/core/gameplay_objects.cpp
  src/core/gameplay_session.cpp
  src/core/gameplay_snapshot.cpp
  src/core/gameplay_systems.cpp
  src/core/gameplay_tick.cpp
  src/core/gameplay_water.cpp
  src/core/resource_locator.cpp
  src/core/runtime.cpp
  src/core/sprite_decoder.cpp
  src/core/text_catalog.cpp
  src/core/world_archive.cpp
  src/core/world_map.cpp
  src/input/input_state.cpp
  src/render/frame_state.cpp
  src/save/save_system.cpp
  src/tools/runtime_probe.cpp
)

target_include_directories(diamond_rush_runtime_probe PRIVATE src)

add_executable(diamond_rush_gameplay_probe EXCLUDE_FROM_ALL
  src/core/asset_report.cpp
  src/core/gameplay_events.cpp
  src/core/gameplay_objects.cpp
  src/core/gameplay_session.cpp
  src/core/gameplay_snapshot.cpp
  src/core/gameplay_systems.cpp
  src/core/gameplay_tick.cpp
  src/core/gameplay_water.cpp
  src/core/resource_locator.cpp
  src/core/sprite_decoder.cpp
  src/core/text_catalog.cpp
  src/core/world_archive.cpp
  src/tools/gameplay_probe.cpp
)

target_include_directories(diamond_rush_gameplay_probe PRIVATE src)
if(MSVC)
  target_link_options(diamond_rush_gameplay_probe PRIVATE /STACK:8388608)
endif()

add_executable(diamond_rush_resource_locator_probe EXCLUDE_FROM_ALL
  src/core/resource_locator.cpp
  src/tools/resource_locator_probe.cpp
)

target_include_directories(diamond_rush_resource_locator_probe PRIVATE src)

add_executable(diamond_rush_audio_probe EXCLUDE_FROM_ALL
  src/audio/audio_system.cpp
  src/audio/soundfont_midi_renderer.cpp
  src/core/asset_report.cpp
  src/core/resource_locator.cpp
  src/core/text_catalog.cpp
  src/tools/audio_probe.cpp
)

target_include_directories(diamond_rush_audio_probe PRIVATE src third_party/tinysoundfont)

add_executable(diamond_rush_win_midi_probe EXCLUDE_FROM_ALL
  src/audio/soundfont_midi_renderer.cpp
  src/core/resource_locator.cpp
  src/skel/win/win_midi_backend.cpp
  src/tools/win_midi_probe.cpp
)

target_include_directories(diamond_rush_win_midi_probe PRIVATE src third_party/tinysoundfont)
target_compile_definitions(diamond_rush_win_midi_probe PRIVATE
  UNICODE
  _UNICODE
  NOMINMAX
  WIN32_LEAN_AND_MEAN
)
target_link_libraries(diamond_rush_win_midi_probe PRIVATE Winmm)

add_executable(diamond_rush_text_catalog_probe EXCLUDE_FROM_ALL
  src/core/text_catalog.cpp
  src/core/resource_locator.cpp
  src/tools/text_catalog_probe.cpp
)

target_include_directories(diamond_rush_text_catalog_probe PRIVATE src)

set(diamond_rush_tool_targets
  diamond_rush_asset_probe
  diamond_rush_asset_exporter
  diamond_rush_runtime_probe
  diamond_rush_gameplay_probe
  diamond_rush_resource_locator_probe
  diamond_rush_audio_probe
  diamond_rush_win_midi_probe
  diamond_rush_text_catalog_probe
)
foreach(tool_target IN LISTS diamond_rush_tool_targets)
  set_target_properties(${tool_target} PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tools/$<CONFIG>"
    PDB_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tools/$<CONFIG>"
  )
  if(EXISTS "${CMAKE_SOURCE_DIR}/resources")
    add_custom_command(TARGET ${tool_target} POST_BUILD
      COMMAND "${CMAKE_COMMAND}" -E copy_directory
        "${CMAKE_SOURCE_DIR}/resources"
        "$<TARGET_FILE_DIR:${tool_target}>/resources"
      COMMENT "Copying local game resources beside ${tool_target}"
    )
  endif()
endforeach()

if(EXISTS "${CMAKE_SOURCE_DIR}/resources")
  add_custom_command(TARGET diamond_rush_win POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
      "${CMAKE_SOURCE_DIR}/resources"
      "$<TARGET_FILE_DIR:diamond_rush_win>/resources"
    COMMENT "Copying local game resources beside the executable"
  )
endif()

if(BUILD_TESTING)
  add_test(NAME diamond_rush_resource_locator COMMAND diamond_rush_resource_locator_probe)
  add_test(NAME diamond_rush_audio COMMAND diamond_rush_audio_probe)
  add_test(NAME diamond_rush_win_midi COMMAND diamond_rush_win_midi_probe)
  add_test(NAME diamond_rush_text_catalog COMMAND diamond_rush_text_catalog_probe)
  add_test(NAME diamond_rush_assets COMMAND diamond_rush_asset_probe)
  set_tests_properties(diamond_rush_assets PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
  add_test(NAME diamond_rush_runtime COMMAND diamond_rush_runtime_probe)
  set_tests_properties(diamond_rush_runtime PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
  add_test(NAME diamond_rush_gameplay COMMAND diamond_rush_gameplay_probe)
  set_tests_properties(diamond_rush_gameplay PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
endif()
endif()
