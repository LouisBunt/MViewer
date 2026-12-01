# The engine on Linux: system packages instead of vcpkg, shared objects instead of DLLs.
#
# common.cmake includes this file last on everything that is not Windows, so the use_*()
# macros defined here replace the vcpkg ones above it. Like common.cmake it is included once
# per engine directory; everything below is safe to repeat.
#
# Packages (Debian/Ubuntu names; Arch: qt5-base glew glu):
#   qtbase5-dev libglew-dev libglu1-mesa-dev zlib1g-dev libbz2-dev
# CxImage, libjpeg and libpng are not used here: the one thing CxImage did for the engine,
# writing a TGA texture, is done by core/TgaWriter.h on Linux.

# The use_*() macros below expand in the directory that calls them, where
# CMAKE_CURRENT_LIST_DIR is that directory; the engine's root is recorded here instead.
get_filename_component(WMV_ENGINE_DIR "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)

find_package(OpenGL REQUIRED)
find_package(GLEW REQUIRED)

if(NOT TARGET OpenGL::GLU)
  message(FATAL_ERROR "GLU not found (Debian/Ubuntu: libglu1-mesa-dev, Arch: glu).")
endif()

# CascLib and StormLib are static libraries that end up inside libwow.so.
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# A DLL cannot be linked with a symbol missing; a shared object can, and then fails when it is
# loaded -- for a plugin, silently. Ask for the same check at link time.
string(FIND " ${CMAKE_SHARED_LINKER_FLAGS} " " -Wl,--no-undefined " _wmv_no_undefined)
if(_wmv_no_undefined EQUAL -1)
  set(CMAKE_SHARED_LINKER_FLAGS "${CMAKE_SHARED_LINKER_FLAGS} -Wl,--no-undefined")
endif()

# Where the shared objects land, so the build tree has the layout the program runs in: the
# executable, libcore.so and libwow.so in one folder, the plugins in plugins/ below it. The
# top-level build sets WMV_RUNTIME_DIR to its own bin/ before it adds the engine.
if(NOT DEFINED WMV_RUNTIME_DIR)
  set(WMV_RUNTIME_DIR "${CMAKE_BINARY_DIR}/bin")
endif()
# The same layout below the install prefix: one program folder, as on Windows.
if(NOT DEFINED WMV_INSTALL_DIR)
  set(WMV_INSTALL_DIR "lib/mviewer")
endif()

# The engine's install() rules name only a RUNTIME destination, which is where a DLL goes. A
# shared object is a LIBRARY, and its destination then defaults to CMAKE_INSTALL_LIBDIR -- set
# here per directory, so that the plugins install into plugins/ without touching their rules.
# An executable's dependencies are looked up from its own folder ($ORIGIN), a plugin's from
# the folder above. Build tree and install tree have the same layout, so the same RPATH
# serves both and nothing is rewritten at install time.
set(CMAKE_BUILD_WITH_INSTALL_RPATH ON)
if(CMAKE_CURRENT_SOURCE_DIR MATCHES "/Source/plugins/")
  set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${WMV_RUNTIME_DIR}/plugins")
  set(CMAKE_INSTALL_LIBDIR "${WMV_INSTALL_DIR}/plugins")
  set(CMAKE_INSTALL_RPATH "$ORIGIN/..")
else()
  set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${WMV_RUNTIME_DIR}")
  set(CMAKE_INSTALL_LIBDIR "${WMV_INSTALL_DIR}")
  set(CMAKE_INSTALL_RPATH "$ORIGIN")
endif()

# glm is vendored in ThirdParty/, and so is a copy of the GLEW headers that the Windows build
# only ever reaches after vcpkg's. Here ThirdParty/ on the include path would put that copy in
# front of the system's <GL/glew.h>, which is the one that matches the installed libGLEW. So
# the include path gets a folder that holds glm and nothing else.
set(WMV_THIRDPARTY_INCLUDE "${CMAKE_BINARY_DIR}/engine-include")
if(NOT EXISTS "${WMV_THIRDPARTY_INCLUDE}/glm/glm.hpp")
  file(MAKE_DIRECTORY "${WMV_THIRDPARTY_INCLUDE}")
  file(CREATE_LINK "${WMV_ENGINE_DIR}/ThirdParty/glm"
       "${WMV_THIRDPARTY_INCLUDE}/glm" SYMBOLIC)
endif()

macro(use_glew)
  include_directories(${WMV_THIRDPARTY_INCLUDE})
  list(APPEND extralibs GLEW::GLEW OpenGL::GL OpenGL::GLU)
endmacro()

# Not built on Linux, see above.
macro(use_cximage)
endmacro()

macro(use_wow)
  use_core() # if you use wow lib, you are underneath using core lib
  use_casclib() # if you use wow lib, you are underneath using casc lib
  include_directories(${WMV_ENGINE_DIR}/Source/games/wow)
  list(APPEND extralibs wow)
endmacro()

macro(use_core)
  include_directories(${WMV_ENGINE_DIR}/Source/core)
  list(APPEND extralibs core)
endmacro()

# The headers come with the casc_static target; nothing is installed first.
macro(use_casclib)
  list(APPEND extralibs casc_static)
endmacro()

macro(use_stormlib)
  list(APPEND extralibs storm)
endmacro()

# The FBX exporter needs Autodesk's FBX SDK (2020.3.x), which is neither in the repository nor
# in any distribution. It is looked for once; without it the exporter is left out and
# everything else builds.
#
#   -DWMV_FBX_SDK=<dir>   the unpacked SDK: <dir>/include/fbxsdk.h and
#                         <dir>/lib/release/libfbxsdk.so (or lib/gcc/x64/release/, the layout
#                         of older SDKs). Default: the FBXSDK_ROOT environment variable, then
#                         engine/ThirdParty/fbx_linux.
#   -DWMV_BUILD_FBX=OFF   leave the exporter out even when the SDK is there; ON makes a missing
#                         SDK an error instead of a skipped plugin.
#   -DWMV_FBX_STATIC=ON   link libfbxsdk.a into the plugin instead of shipping libfbxsdk.so.
#                         The shared library asks for libxml2.so.2, which newer distributions
#                         no longer have (Arch: package libxml2-legacy); the static one uses
#                         the system's libxml2, whichever it is.
if(NOT DEFINED WMV_FBX_FOUND)
  set(WMV_BUILD_FBX "AUTO" CACHE STRING "Build the FBX exporter: AUTO (when the SDK is found), ON or OFF")
  set_property(CACHE WMV_BUILD_FBX PROPERTY STRINGS AUTO ON OFF)
  option(WMV_FBX_STATIC "Link the FBX SDK statically into the exporter" OFF)
  if(DEFINED ENV{FBXSDK_ROOT})
    set(WMV_FBX_SDK_DEFAULT "$ENV{FBXSDK_ROOT}")
  else()
    set(WMV_FBX_SDK_DEFAULT "${WMV_ENGINE_DIR}/ThirdParty/fbx_linux")
  endif()
  set(WMV_FBX_SDK "${WMV_FBX_SDK_DEFAULT}" CACHE PATH "Autodesk FBX SDK for Linux (include/, lib/)")

  set(WMV_FBX_FOUND FALSE)
  set(WMV_FBX_INCLUDE_DIR "${WMV_FBX_SDK}/include")
  set(WMV_FBX_LIBRARY "")
  set(WMV_FBX_SHARED_LIBRARY "")
  if(WMV_BUILD_FBX STREQUAL "OFF")
    set(WMV_FBX_REASON "WMV_BUILD_FBX is OFF")
  elseif(NOT EXISTS "${WMV_FBX_INCLUDE_DIR}/fbxsdk.h")
    set(WMV_FBX_REASON "no FBX SDK at ${WMV_FBX_SDK}; pass -DWMV_FBX_SDK=<dir>")
  else()
    if(WMV_FBX_STATIC)
      set(_wmv_fbx_name libfbxsdk.a)
    else()
      set(_wmv_fbx_name libfbxsdk.so)
    endif()
    foreach(_wmv_fbx_dir "${WMV_FBX_SDK}/lib/release" "${WMV_FBX_SDK}/lib/gcc/x64/release" "${WMV_FBX_SDK}/lib")
      if(NOT WMV_FBX_LIBRARY AND EXISTS "${_wmv_fbx_dir}/${_wmv_fbx_name}")
        set(WMV_FBX_LIBRARY "${_wmv_fbx_dir}/${_wmv_fbx_name}")
      endif()
    endforeach()
    if(NOT WMV_FBX_LIBRARY)
      set(WMV_FBX_REASON "no ${_wmv_fbx_name} below ${WMV_FBX_SDK}/lib")
    elseif(WMV_FBX_STATIC)
      # What libfbxsdk.a leaves undefined.
      find_package(LibXml2)
      find_package(ZLIB)
      if(LibXml2_FOUND AND ZLIB_FOUND)
        set(WMV_FBX_FOUND TRUE)
        set(WMV_FBX_LIBRARY "${WMV_FBX_LIBRARY}" LibXml2::LibXml2 ZLIB::ZLIB ${CMAKE_DL_LIBS})
      else()
        set(WMV_FBX_REASON "WMV_FBX_STATIC needs the libxml2 and zlib development files")
      endif()
    else()
      set(WMV_FBX_FOUND TRUE)
      set(WMV_FBX_SHARED_LIBRARY "${WMV_FBX_LIBRARY}")
    endif()
  endif()

  if(WMV_FBX_FOUND)
    message(STATUS "FBX SDK: ${WMV_FBX_SDK}")
  elseif(WMV_BUILD_FBX STREQUAL "ON")
    message(FATAL_ERROR "WMV_BUILD_FBX is ON, but: ${WMV_FBX_REASON}")
  else()
    message(STATUS "FBX exporter left out: ${WMV_FBX_REASON}")
  endif()
endif()
