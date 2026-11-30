# Linux: the program folder -- in the build tree, so the program runs from there, and below
# the install prefix. Included at the end of the top-level CMakeLists.txt.
#
#   <program folder>/          build/bin, or <prefix>/lib/mviewer
#     MViewer  libcore.so  libwow.so  [libfbxsdk.so]
#     plugins/                 the importers and exporters
#     games/wow/<version>/     data definitions (database.xml and its tables)
#     dbd/                     table layouts
#     extraEncryptionKeys.csv
#     listfile.csv             fetched by the build, see below
#     blender_addon/  addon/   what the two "install add-on" buttons copy from
#
# installer/stage.ps1 builds the same folder for the Windows setup. What the program writes
# does not go here on Linux but into the per-user folder (LinuxPlatform.h).

set(_wmv_support "${WMV_SRC}/bin_support")

# In the build tree the data is linked, not copied: an edited database.xml is live at once.
# Links are (re)made at configure time; they point into the source tree and need no rebuild.
file(MAKE_DIRECTORY "${WMV_RUNTIME_DIR}/games/wow" "${WMV_RUNTIME_DIR}/blender_addon"
                    "${WMV_RUNTIME_DIR}/addon")
file(GLOB _wmv_versions RELATIVE "${_wmv_support}/wow" "${_wmv_support}/wow/*")
set(_wmv_data_versions "")
foreach(_v ${_wmv_versions})
  # Every bundled version, as stage.ps1 does: the program picks the newest one at or below the
  # client's.
  if(EXISTS "${_wmv_support}/wow/${_v}/database.xml")
    list(APPEND _wmv_data_versions "${_v}")
    file(CREATE_LINK "${_wmv_support}/wow/${_v}" "${WMV_RUNTIME_DIR}/games/wow/${_v}" SYMBOLIC)
  endif()
endforeach()
if(NOT _wmv_data_versions)
  message(FATAL_ERROR "No data definitions under ${_wmv_support}/wow -- the program would "
                      "start with an empty database.")
endif()
file(CREATE_LINK "${_wmv_support}/dbd" "${WMV_RUNTIME_DIR}/dbd" SYMBOLIC)
file(CREATE_LINK "${_wmv_support}/Encryption/extraEncryptionKeys.csv"
     "${WMV_RUNTIME_DIR}/extraEncryptionKeys.csv" SYMBOLIC)
file(CREATE_LINK "${WMV_SRC}/blender_addon/io_import_wmv_fbx"
     "${WMV_RUNTIME_DIR}/blender_addon/io_import_wmv_fbx" SYMBOLIC)
file(CREATE_LINK "${CMAKE_CURRENT_SOURCE_DIR}/addon/MVLink"
     "${WMV_RUNTIME_DIR}/addon/MVLink" SYMBOLIC)

# The community listfile maps file names to the ids the game data is stored under; without it
# the file tree is empty. About 150 MB, not in the repository. The build fetches it once into
# the build tree's program folder, and an install carries it from there.
#   -DWMV_FETCH_LISTFILE=OFF          no download during the build (packaging, no network);
#                                     a failed download only warns, the build goes on
#   cmake --build build --target listfile   fetches the current one again
# Without a bundled one the program also takes ~/.local/share/MViewer/listfile.csv, and a copy
# at engine/bin_support/wow/listfile.csv, where the Windows packaging keeps it, is linked in.
option(WMV_FETCH_LISTFILE "Download listfile.csv (about 150 MB) during the build when it is missing" ON)
set(WMV_LISTFILE_URL
    "https://github.com/wowdev/wow-listfile/releases/latest/download/community-listfile.csv"
    CACHE STRING "Where listfile.csv is downloaded from")
set(_wmv_listfile "${WMV_RUNTIME_DIR}/listfile.csv")
if(EXISTS "${_wmv_support}/wow/listfile.csv" AND NOT EXISTS "${_wmv_listfile}")
  file(CREATE_LINK "${_wmv_support}/wow/listfile.csv" "${_wmv_listfile}" SYMBOLIC)
endif()
# -DREQUIRED=1: a failed download is an error. Written to a temporary name first, so an
# interrupted download never passes for the file.
file(WRITE "${CMAKE_BINARY_DIR}/fetch-listfile.cmake" "
message(STATUS \"Fetching listfile.csv (about 150 MB) from ${WMV_LISTFILE_URL}\")
file(DOWNLOAD \"${WMV_LISTFILE_URL}\" \"${_wmv_listfile}.part\" STATUS status TLS_VERIFY ON)
list(GET status 0 code)
file(SIZE \"${_wmv_listfile}.part\" size)
if(NOT code EQUAL 0 OR size LESS 1000000)
  file(REMOVE \"${_wmv_listfile}.part\")
  if(REQUIRED)
    message(FATAL_ERROR \"listfile download failed: \${status}\")
  endif()
  message(WARNING \"listfile.csv could not be downloaded (\${status}). The program starts \"
                  \"without it, but its file tree stays empty.\")
  return()
endif()
file(REMOVE \"${_wmv_listfile}\")
file(RENAME \"${_wmv_listfile}.part\" \"${_wmv_listfile}\")
")
add_custom_target(listfile
  COMMAND ${CMAKE_COMMAND} -DREQUIRED=1 -P "${CMAKE_BINARY_DIR}/fetch-listfile.cmake"
  VERBATIM)
if(WMV_FETCH_LISTFILE)
  add_custom_command(OUTPUT "${_wmv_listfile}"
    COMMAND ${CMAKE_COMMAND} -DREQUIRED=0 -P "${CMAKE_BINARY_DIR}/fetch-listfile.cmake"
    VERBATIM)
  add_custom_target(listfile-if-missing ALL DEPENDS "${_wmv_listfile}")
elseif(NOT EXISTS "${_wmv_listfile}")
  message(STATUS "listfile.csv is not fetched (WMV_FETCH_LISTFILE is OFF): "
                 "the file tree stays empty until one is provided")
endif()

# --- install ----------------------------------------------------------------------------------
# One program folder, <prefix>/${WMV_INSTALL_DIR}, with the layout above, and the things a
# desktop expects around it. The engine's own install() rules put libcore.so, libwow.so and
# the plugins there (engine/cmake/linux.cmake).
install(TARGETS MViewer RUNTIME DESTINATION "${WMV_INSTALL_DIR}")

foreach(_v ${_wmv_data_versions})
  install(DIRECTORY "${_wmv_support}/wow/${_v}" DESTINATION "${WMV_INSTALL_DIR}/games/wow")
endforeach()
install(DIRECTORY "${_wmv_support}/dbd" DESTINATION "${WMV_INSTALL_DIR}")
install(FILES "${_wmv_support}/Encryption/extraEncryptionKeys.csv" DESTINATION "${WMV_INSTALL_DIR}")
install(FILES "${_wmv_listfile}" DESTINATION "${WMV_INSTALL_DIR}" OPTIONAL)
# The add-on is a single __init__.py; its __pycache__ must not travel.
install(DIRECTORY "${WMV_SRC}/blender_addon/io_import_wmv_fbx"
        DESTINATION "${WMV_INSTALL_DIR}/blender_addon"
        PATTERN "__pycache__" EXCLUDE)
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/addon/MVLink" DESTINATION "${WMV_INSTALL_DIR}/addon")

# GPLv3: the licence travels with the binary. The notices cover the FBX SDK, Qt and the data.
install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE"
              "${CMAKE_CURRENT_SOURCE_DIR}/installer/THIRD-PARTY-NOTICES.txt"
        DESTINATION "${WMV_INSTALL_DIR}")

# <prefix>/bin/mviewer -> the executable. The program finds its folder through the link.
file(RELATIVE_PATH _wmv_from_bin "/bin" "/${WMV_INSTALL_DIR}/MViewer")
install(CODE "
  set(_bin \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/bin\")
  file(MAKE_DIRECTORY \"\${_bin}\")
  file(CREATE_LINK \"${_wmv_from_bin}\" \"\${_bin}/mviewer\" SYMBOLIC)
  message(STATUS \"Installing: \${_bin}/mviewer -> ${_wmv_from_bin}\")
")

install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/resources/linux/mviewer.desktop"
        DESTINATION share/applications)
foreach(_size 16 24 32 48)
  install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/resources/appicon-${_size}.png"
          DESTINATION "share/icons/hicolor/${_size}x${_size}/apps" RENAME mviewer.png)
endforeach()
install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/resources/appicon.png"
        DESTINATION "share/icons/hicolor/512x512/apps" RENAME mviewer.png)
