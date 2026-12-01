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

# The sources are UTF-8 without a BOM, as in the main build (see its CMakeLists): several of the
# 2.0 sources and tests hold German literals with umlauts, which MSVC would otherwise read in
# the system code page.
if(MSVC)
  add_compile_options(/utf-8)
endif()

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
# program's own. (The __int32 define GCC once needed here is gone: GameFile.h no longer uses
# the MSVC spelling.)
target_compile_definitions(animtest PRIVATE BUILDING_WOW_DLL)
target_link_libraries(animtest Qt5::Core)
add_test(NAME animation_tracks COMMAND animtest)

# 64-bit columns of the game's tables (engine/Source/games/wow/wdcfield.h) and the race masks
# kept in them (RaceMask.h). Both headers are plain C++, so the test builds a record by hand:
# no Qt, no game data, no engine build.
add_executable(wdctest wdctest/main.cpp)
target_include_directories(wdctest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../engine/Source/games/wow)
add_test(NAME wdc_fields COMMAND wdctest)

# ---- 2.0 ---------------------------------------------------------------------------------------

# The bounds checks the engine's file readers use before they trust an offset from a game file
# (engine/Source/games/wow/FileBounds.h). Header-only: no Qt, no game data.
add_executable(boundstest boundstest/main.cpp)
target_include_directories(boundstest PRIVATE ${WOW_DIR})
add_test(NAME file_bounds COMMAND boundstest)

# The item table's id lookup (engine/Source/games/wow/database.cpp) on hand-built records.
add_executable(itemdbtest itemdbtest/main.cpp ${WOW_DIR}/database.cpp)
target_include_directories(itemdbtest PRIVATE ${WOW_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/../engine/Source/core)
target_compile_definitions(itemdbtest PRIVATE BUILDING_WOW_DLL)
target_link_libraries(itemdbtest Qt5::Core)
add_test(NAME item_database COMMAND itemdbtest)

# The table definitions the set browser depends on, read from the shipped files.
add_executable(schematest schematest/main.cpp)
target_link_libraries(schematest Qt5::Core)
add_test(NAME data_schema COMMAND schematest ${CMAKE_CURRENT_SOURCE_DIR}/../engine/bin_support)

# The set catalogue (Catalog.cpp) against synthetic tables in the in-tree SQLite. sqlite3.c is C,
# so the project keeps C enabled (project() does by default).
add_executable(catalogtest
  catalogtest/main.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../Catalog.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../engine/Source/core/sqlite3.c)
target_include_directories(catalogtest PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/..
  ${CMAKE_CURRENT_SOURCE_DIR}/../engine/Source/core)
target_compile_definitions(catalogtest PRIVATE SQLITE_THREADSAFE=0 SQLITE_OMIT_LOAD_EXTENSION)
target_link_libraries(catalogtest Qt5::Core)
add_test(NAME catalogue COMMAND catalogtest)

# The item browser itself, offscreen, with a stub database.
add_executable(browsertest
  browsertest/main.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../ItemBrowser.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../Catalog.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../Theme.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../UiKit.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../resources/resources.qrc)
target_include_directories(browsertest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(browsertest Qt5::Core Qt5::Gui Qt5::Widgets Qt5::Svg)
add_test(NAME item_browser COMMAND browsertest)
set_tests_properties(item_browser PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# The BLP decoder and the icon cache on hand-built images.
add_executable(icontest
  icontest/main.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../BlpImage.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../IconCache.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../IconCache.h)
target_include_directories(icontest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(icontest Qt5::Core Qt5::Gui)
add_test(NAME item_icons COMMAND icontest)
set_tests_properties(item_icons PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# The STL exporter's mesh library: welding, the 3MF writer and reader.
add_executable(meshtest
  meshtest/main.cpp
  ${STL_DIR}/PrintMesh.cpp
  ${STL_DIR}/MeshOps.cpp
  ${STL_DIR}/ThreeMF.cpp)
target_include_directories(meshtest PRIVATE
  ${STL_DIR}
  ${CMAKE_CURRENT_SOURCE_DIR}/../engine/ThirdParty)
add_test(NAME mesh_basics COMMAND meshtest)

# Smoothing, wall thickness and cutting to the build volume.
add_executable(prepmeshtest
  prepmeshtest/main.cpp
  ${STL_DIR}/PrintRefine.cpp
  ${STL_DIR}/PrintShell.cpp
  ${STL_DIR}/PrintCut.cpp
  ${STL_DIR}/MeshOps.cpp
  ${STL_DIR}/PrintMesh.cpp)
target_include_directories(prepmeshtest PRIVATE
  ${STL_DIR}
  ${CMAKE_CURRENT_SOURCE_DIR}/../engine/ThirdParty)
add_test(NAME mesh_preparation COMMAND prepmeshtest)

# The print recipe, the parts report and the export pipeline on synthetic parts.
add_executable(pipelinetest
  pipelinetest/main.cpp
  ${STL_DIR}/PrintRecipe.cpp ${STL_DIR}/PartsReport.cpp ${STL_DIR}/PrintPipeline.cpp
  ${STL_DIR}/PrintMesh.cpp ${STL_DIR}/MeshOps.cpp ${STL_DIR}/ThreeMF.cpp
  ${STL_DIR}/PrintRefine.cpp ${STL_DIR}/PrintShell.cpp ${STL_DIR}/PrintCut.cpp)
target_include_directories(pipelinetest PRIVATE ${STL_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/../engine/ThirdParty)
target_link_libraries(pipelinetest Qt5::Core)
add_test(NAME print_pipeline COMMAND pipelinetest)

# The print page, offscreen.
add_executable(printpaneltest
  printpaneltest/main.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../PrintPanel.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../Theme.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../UiKit.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../resources/resources.qrc)
target_include_directories(printpaneltest PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/..
  ${CMAKE_CURRENT_SOURCE_DIR}/../engine/Source/games/wow)
target_link_libraries(printpaneltest Qt5::Core Qt5::Gui Qt5::Widgets Qt5::Svg)
add_test(NAME print_panel COMMAND printpaneltest)
set_tests_properties(print_panel PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# The hand-over folder for Formwerk: names, manifest, starting the command-line tool. Starts
# itself as a child process, so it needs a writable temporary folder.
add_executable(handovertest
  handovertest/main.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../Handover.cpp)
target_include_directories(handovertest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(handovertest Qt5::Core)
add_test(NAME handover COMMAND handovertest)

# The start-up guards: working directory, OpenSSL paths, Wowhead addresses, clipboard codes.
add_executable(safestarttest
  safestarttest/main.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../SafeStart.cpp)
target_include_directories(safestarttest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(safestarttest Qt5::Core)
add_test(NAME safe_start COMMAND safestarttest)
