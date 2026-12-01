# Standalone-configurable on purpose: the main project refuses to configure without
# the engine build tree (its import libraries are checked with FATAL_ERROR), but the
# decoder test needs none of that -- just Qt5Core, the decoder source and the
# header-only wow_enums.h. So CI or a fresh checkout can run
#
#   cmake -S tests -B build-tests && cmake --build build-tests && ctest --test-dir build-tests
#
# without game data, without the FBX SDK, without a compiled engine.
cmake_minimum_required(VERSION 3.16)
project(WMVTests)

set(CMAKE_CXX_STANDARD 17)

if(NOT DEFINED QT_LOCATION)
  set(QT_LOCATION "C:/Qt/Qt5.13.2/5.13.2/msvc2017_64" CACHE PATH "Qt5 installation")
endif()
set(CMAKE_PREFIX_PATH ${QT_LOCATION}/lib/cmake)
find_package(Qt5 5.13 COMPONENTS Core Gui Widgets Svg REQUIRED)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

add_executable(whtest
  whtest/main.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../WowheadDressingRoom.cpp)

target_include_directories(whtest PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/..
  ${CMAKE_CURRENT_SOURCE_DIR}/../engine/Source/games/wow)

target_link_libraries(whtest Qt5::Core)

enable_testing()
add_test(NAME wowhead_corpus
         COMMAND whtest ${CMAKE_CURRENT_SOURCE_DIR}/corpus/corpus1.json)

# The STL exporter's geometry half, compiled straight from the engine's plugin source: pure
# C++ and glm, no Qt, no game data. Proves the height in the file, the plate placement, the
# winding under a mirror and the binary format before any real export is run.
set(STL_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../engine/Source/plugins/exporters/stl)
add_executable(stltest
  stltest/main.cpp
  ${STL_DIR}/PrintMesh.cpp)
target_include_directories(stltest PRIVATE
  ${STL_DIR}
  ${CMAKE_CURRENT_SOURCE_DIR}/../engine/ThirdParty)
add_test(NAME stl_geometry COMMAND stltest)

# The data-source layer: settings, command line, cache folder, the worker that keeps the splash
# alive. QtCore only -- no network, no game data -- so the online mode's bookkeeping is checked
# on any machine, while the download itself needs Blizzard's servers and is not.
add_executable(sourcetest
  sourcetest/main.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../GameSource.cpp)
target_include_directories(sourcetest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(sourcetest Qt5::Core)
add_test(NAME game_source COMMAND sourcetest)

# The interface's building blocks. Compiled from the front-end's own sources, so a change to
# Theme.h or UiKit.cpp is checked here rather than only being looked at in a screenshot.
# Runs offscreen: no display, no game data, no GL.
add_executable(uitest
  uitest/main.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../Theme.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../UiKit.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../resources/resources.qrc)
target_include_directories(uitest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(uitest Qt5::Core Qt5::Gui Qt5::Widgets Qt5::Svg)
add_test(NAME ui_blocks COMMAND uitest)
set_tests_properties(ui_blocks PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# The animation tracks (engine/Source/games/wow/animated.h): which file each sequence's keys are
# read from, the keyframe search, global sequences and aliases. Header-only apart from the clock
# the renderer advances, so the test compiles with that one engine source: no game data, no
# engine build. Each case is a way a real model's animation used to come apart.
set(WOW_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../engine/Source/games/wow)
add_executable(animtest
  animtest/main.cpp
  ${WOW_DIR}/animated.cpp)
target_include_directories(animtest PRIVATE
  ${WOW_DIR}
  ${CMAKE_CURRENT_SOURCE_DIR}/../engine/Source/core
  ${CMAKE_CURRENT_SOURCE_DIR}/../engine/ThirdParty)
# animated.cpp defines that clock as an export of the wow library; built here, it is this
# program's own.
target_compile_definitions(animtest PRIVATE BUILDING_WOW_DLL)
if(NOT MSVC)
  # GameFile.h, which animated.h includes for its file type, spells a 32-bit int the MSVC way.
  target_compile_definitions(animtest PRIVATE __int32=int)
endif()
target_link_libraries(animtest Qt5::Core)
add_test(NAME animation_tracks COMMAND animtest)

# 64-bit columns of the game's tables (engine/Source/games/wow/wdcfield.h) and the race masks
# kept in them (RaceMask.h). Both headers are plain C++, so the test builds a record by hand:
# no Qt, no game data, no engine build.
add_executable(wdctest wdctest/main.cpp)
target_include_directories(wdctest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../engine/Source/games/wow)
add_test(NAME wdc_fields COMMAND wdctest)
