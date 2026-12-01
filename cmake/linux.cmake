# MViewer on Linux: one configure builds the engine, the application and the tests.
#
#   cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
#   cmake --build build
#   build/bin/MViewer
#
# The top-level CMakeLists.txt includes this file instead of its Windows prologue (Qt and
# vcpkg paths, the check for a prebuilt engine). Packages, Debian/Ubuntu names:
#   cmake g++ qtbase5-dev libqt5svg5-dev libglew-dev libglu1-mesa-dev zlib1g-dev libbz2-dev
# Arch: cmake gcc qt5-base qt5-svg glew glu
# The FBX exporter additionally needs Autodesk's FBX SDK, see engine/cmake/linux.cmake.

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

set(WMV_SRC "${CMAKE_CURRENT_SOURCE_DIR}/engine")

# The build tree has the layout the program runs in, and the install tree repeats it in one
# program folder: the executable, libcore.so and libwow.so side by side, plugins/ and the
# bundled data below them. So one run path ($ORIGIN) serves both.
set(WMV_RUNTIME_DIR "${CMAKE_BINARY_DIR}/bin")
set(WMV_INSTALL_DIR "lib/mviewer" CACHE STRING "Program folder below the install prefix")

# glm for the application's own sources -- the folder engine/cmake/linux.cmake fills.
set(WMV_THIRDPARTY_INCLUDE "${CMAKE_BINARY_DIR}/engine-include")

# Found here first, so that the engine below sees the same Qt: its own CMakeLists replaces
# CMAKE_PREFIX_PATH with its Windows-style QT_LOCATION before it looks.
find_package(Qt5 5.13 COMPONENTS Core Gui Widgets Network Svg Xml REQUIRED)
find_package(OpenGL REQUIRED)
find_package(GLEW REQUIRED)

add_subdirectory("${WMV_SRC}" engine)
