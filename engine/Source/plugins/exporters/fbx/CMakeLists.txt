# fbx exporter lib
include(${MViewerEngine_SOURCE_DIR}/cmake/common.cmake)

# On Linux the SDK is optional: cmake/linux.cmake looks for it and says so when it is missing.
if(NOT WIN32 AND NOT WMV_FBX_FOUND)
  return()
endif()

message(STATUS "Building FBX exporter")

add_definitions(-DQT_PLUGIN)

# The FBX SDK 2020.3 (x64), staged under ThirdParty/fbx_x64 -- it is not in the repository; the
# build workflow and README say where it comes from.
if(WIN32)
include_directories(BEFORE ${CMAKE_SOURCE_DIR}/ThirdParty/fbx_x64/include)
else()
include_directories(BEFORE ${WMV_FBX_INCLUDE_DIR})
endif()

set(src FBXExporter.cpp
  FBXAnimExporter.cpp
  FBXHeaders.cpp)

set(headers FBXExporter.h
  FBXAnimExporter.h
  FBXHeaders.h)

source_group("Header Files" FILES ${headers})

set(useful_files fbxexporter.json)
set_source_files_properties(${useful_files} PROPERTIES HEADER_FILE_ONLY TRUE)

use_glew()
use_core()
use_wow()

set(NAME fbxexporter)
add_library(${NAME} SHARED ${src} ${headers} ${useful_files})
set_property(TARGET ${NAME} PROPERTY FOLDER "plugins")

if(WIN32)
set(FBX_SDK_LIB ${CMAKE_SOURCE_DIR}/ThirdParty/fbx_x64/lib/libfbxsdk.lib)
set(FBX_SDK_DLL ${CMAKE_SOURCE_DIR}/ThirdParty/fbx_x64/lib/libfbxsdk.dll)
else()
set(FBX_SDK_LIB ${WMV_FBX_LIBRARY})
endif()

target_link_libraries(${NAME} Qt5::Core ${extralibs} ${FBX_SDK_LIB})

set(BIN_DIR "${CMAKE_SOURCE_DIR}/bin/plugins/")

if(WIN32)
  install(TARGETS ${NAME} RUNTIME DESTINATION ${BIN_DIR})
  install(FILES "${FBX_SDK_DLL}" DESTINATION "${CMAKE_SOURCE_DIR}/bin")
else()
  install(TARGETS ${NAME})
  # libfbxsdk.so travels with the program, like libfbxsdk.dll: next to libcore.so, where the
  # plugin's RPATH ($ORIGIN/..) finds it, in the build tree and in the installed one.
  if(WMV_FBX_SHARED_LIBRARY)
    add_custom_command(TARGET ${NAME} POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different "${WMV_FBX_SHARED_LIBRARY}" "${WMV_RUNTIME_DIR}/libfbxsdk.so")
    install(FILES "${WMV_FBX_SHARED_LIBRARY}" DESTINATION "${WMV_INSTALL_DIR}")
  endif()
endif(WIN32)
