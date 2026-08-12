cmake_minimum_required(VERSION 3.24)

project(DiamondRushPort LANGUAGES CXX)

include(CTest)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
  add_compile_options(/W4 /permissive- /EHsc)
else()
  add_compile_options(-Wall -Wextra -Wpedantic)
endif()

add_executable(diamond_rush_win WIN32
  src/audio/audio_system.cpp
  src/core/asset_report.cpp
  src/core/gameplay_session.cpp
  src/core/resource_locator.cpp
  src/core/runtime.cpp
  src/core/sprite_decoder.cpp
  src/core/world_archive.cpp
  src/core/world_map.cpp
  src/input/input_state.cpp
  src/render/frame_state.cpp
  src/save/save_system.cpp
  src/skel/win/win_main.cpp
  src/skel/win/win_shell.cpp
)

target_include_directories(diamond_rush_win PRIVATE src)

target_compile_definitions(diamond_rush_win PRIVATE
  UNICODE
  _UNICODE
  NOMINMAX
  WIN32_LEAN_AND_MEAN
)

target_link_libraries(diamond_rush_win PRIVATE Shell32)

add_executable(diamond_rush_asset_probe
  src/core/asset_report.cpp
  src/core/gameplay_session.cpp
  src/core/resource_locator.cpp
  src/core/sprite_decoder.cpp
  src/core/world_archive.cpp
  src/core/world_map.cpp
  src/save/save_system.cpp
  src/tools/asset_probe.cpp
)

target_include_directories(diamond_rush_asset_probe PRIVATE src)

add_executable(diamond_rush_asset_exporter
  src/core/asset_report.cpp
  src/core/resource_locator.cpp
  src/core/sprite_decoder.cpp
  src/tools/asset_exporter.cpp
)

target_include_directories(diamond_rush_asset_exporter PRIVATE src)

add_executable(diamond_rush_runtime_probe
  src/audio/audio_system.cpp
  src/core/asset_report.cpp
  src/core/gameplay_session.cpp
  src/core/resource_locator.cpp
  src/core/runtime.cpp
  src/core/sprite_decoder.cpp
  src/core/world_archive.cpp
  src/core/world_map.cpp
  src/input/input_state.cpp
  src/render/frame_state.cpp
  src/save/save_system.cpp
  src/tools/runtime_probe.cpp
)

target_include_directories(diamond_rush_runtime_probe PRIVATE src)

add_executable(diamond_rush_gameplay_probe
  src/core/gameplay_session.cpp
  src/core/resource_locator.cpp
  src/core/world_archive.cpp
  src/tools/gameplay_probe.cpp
)

target_include_directories(diamond_rush_gameplay_probe PRIVATE src)

add_executable(diamond_rush_gameplay_solver
  src/core/gameplay_session.cpp
  src/core/resource_locator.cpp
  src/core/world_archive.cpp
  src/tools/gameplay_solver.cpp
)

target_include_directories(diamond_rush_gameplay_solver PRIVATE src)

add_executable(diamond_rush_resource_locator_probe
  src/core/resource_locator.cpp
  src/tools/resource_locator_probe.cpp
)

target_include_directories(diamond_rush_resource_locator_probe PRIVATE src)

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
  add_test(NAME diamond_rush_assets COMMAND diamond_rush_asset_probe)
  set_tests_properties(diamond_rush_assets PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
  add_test(NAME diamond_rush_runtime COMMAND diamond_rush_runtime_probe)
  set_tests_properties(diamond_rush_runtime PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
  add_test(NAME diamond_rush_gameplay COMMAND diamond_rush_gameplay_probe)
  set_tests_properties(diamond_rush_gameplay PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
endif()
