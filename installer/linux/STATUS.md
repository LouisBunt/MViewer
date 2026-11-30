# Linux port: status

Branch `linux-port`, based on `463f039`. Written after the closing run of the port; everything
under "Verified" was run on the last commit before this file, on one machine: Ubuntu 24.04
(g++ 13, Qt 5.15.13), no graphics card (Mesa llvmpipe), virtual X screen (Xvfb), game data
from Blizzard's CDN (`--online eu`, build 12.1.5.70961). How to build: `BUILDING.md`. For
users: `LIESMICH-LINUX.txt`.

## Verified

- Configure and build from scratch in an empty folder, `-j2`, one CMake call for engine,
  five plugins (FBX included, with Autodesk's SDK), application and tests. No errors.
- The five tests pass (`ctest`).
- Online mode from an existing download cache: the program starts, loads a character
  (file id 917116, orc male) with two items put on, renders it textured, `--shot` writes
  the picture. The whole window was looked at in a second, interactive start.
- Export to OBJ (with MTL and PNG textures) and STL (binary, scaled to the asked height,
  standing on z = 0). FBX export was run from the AppImage.
- `installer/linux/build-appimage.sh` in an Ubuntu 22.04 tree (GCC 11, Qt 5.15.3) packs
  `MViewer-1.5.0-x86_64.AppImage`, about 43 MB. That file started on Ubuntu 24.04 and in an
  Arch Linux tree (glibc 2.44) and exported OBJ, STL and FBX on both.
- OBJ, STL and the picture are byte for byte the same under a German locale (`de_DE.UTF-8`)
  and under `C`. OBJ and STL from the AppImage are the same on Ubuntu 24.04 and Arch. The
  FBX files differ in size there by 4672 bytes, 4661 of them the absolute paths the format
  stores; the remaining difference was not looked into.

Verified earlier on this branch and not repeated in the closing run: a local installation
(rebuilt from cache files, in a Wine prefix layout, read-only), start without network from
the cache, first-start dialog and the switch of the data source with restart, the installed
tree (`cmake --install`) run by an unprivileged user from a read-only mount, window move and
resize under KWin 5.27 (X11), `--ui-scale`, the Blender add-on installer, the menu entry of
the AppImage, a build on Arch without FBX (GCC 16, Qt 5.15.19).

## Different from Windows on purpose

- The program writes to `$XDG_DATA_HOME/MViewer` (settings, log, trace, `wowdb.sqlite`,
  looks, `last_export.txt` for the Blender add-on) and to `$XDG_CACHE_HOME/MViewer/cdn-cache`.
  `MVIEWER_DATA_HOME` moves the first. The program folder is never written to; its bundled
  data are linked into the data folder at every start (`LinuxPlatform.cpp`, `linkProgramData`).
- It runs on X11; in a Wayland session through XWayland.
- A scripted run (`--shot`, `--export`) that failed ends with exit status 1. On Windows it
  ends with 0, as before.
- Weapons are drawn in the hand: `WoWModel::bSheathe` starts as false outside Windows. On
  Windows the flag is still read uninitialised.
- The race mask of a customisation choice has its upper half zeroed outside Windows
  (`wdc*file.cpp`). On Windows the upper half is still whatever the stack held.
- Frame buffer objects stay on for Intel graphics.
- Numbers are parsed and printed in the `C` locale, whatever the user's locale is.

## Disabled or left out on Linux

- CxImage is not built. Exporters write TGA through `engine/Source/core/TgaWriter.h`.
- The WGL pbuffer path of `RenderTexture`; the frame buffer object path is used.
- Without the FBX SDK the build leaves the FBX exporter out (`-DWMV_BUILD_FBX=ON` makes
  that an error). The SDK is not in the repository; `fetch-fbxsdk.sh` downloads it.
- Native Wayland: the program refuses to start there and says that it needs XWayland.
  `MVIEWER_ALLOW_WAYLAND=1` starts it anyway; the 3D view then stays black.
- No MSAA, no platform theme (file dialogs are Qt's own), no window snapping to screen edges.
- Not made: PKGBUILD, AppStream metadata, a Linux section in `README.md` and `LIESMICH.txt`
  (the texts are in this folder).

## Not tested

- The Windows build. No change was compiled with MSVC; run the Windows workflow on this
  branch before merging.
- `.github/workflows/linux-build.yml` has never run on GitHub. Its steps were done by hand.
- A real graphics card, CachyOS itself, KDE Plasma 6, a HiDPI screen, mouse and keyboard
  use beyond the dialogs named above.
- A full WoW client on disk, several products in one `.build.info`, MPQ clients.
- The TGA writer: no export in any run wrote a `.tga`.
- The search for WoW in Bottles and Steam/Proton prefixes (only `~/.wine` and Lutris were).
- The message box about Wayland was not looked at (no screenshot under the headless
  compositor); that the program stops there and what it prints was checked.
- `-DWMV_FBX_STATIC=ON` against a libxml2 newer than 2.9.

## Known issues

- `libfbxsdk.so` needs `libxml2.so.2`. The AppImage brings it along. A build from source
  on Arch needs `libxml2-legacy`, or the FBX exporter does not load; the program then says
  so once in a message box and in `userSettings/log.txt`.
- Without S3TC texture compression in the driver, textures come out black or as noise:
  `Texture::decompressDXTC` does not handle `GL_COMPRESSED_RGB_S3TC_DXT1_EXT`. Same code on
  Windows; current Mesa and NVIDIA drivers have S3TC.
- A scripted run hangs when an import before the main loop takes longer than about 1.5 s
  (seen with `--armory <url> --shot`). Same code on Windows.
- On a 1280x720 screen the window opens larger than the screen.
- `--appimage-extract-and-run` leaves the unpacked folder (245 MB) in `/tmp`.
- `THIRD-PARTY-NOTICES.txt` in the installed tree is worded for the Windows package.
- `log.txt` holds many `SQL error: table ... already exists` and customisation `ERROR`
  lines on every start. They come from the engine and were there before the port.
- The race mask is still read with the wrong width; see "Different from Windows". The real
  fix (read the pair of 32-bit values, rewrite `isChoiceAvailable`) is for both platforms.
- Uninitialised values were looked for only by filling the heap with different bytes
  (`MALLOC_PERTURB_`) and comparing the exports. Values on the stack are not covered.

## Existing files the port touched

Every change is inside `#ifdef _WIN32` / `Q_OS_LINUX` / `if(WIN32)` or its `else`, or does
not change what MSVC compiles (a forward slash in an include, a header's letter case, a
missing standard include, an equal type). Two exceptions change files that Windows also
uses: `resources/icons/swords.svg` (arc flags written out, same geometry) and the Blender
add-on (one more place to look, only when `LOCALAPPDATA` is not set).

Build files:
`.gitignore`, `CMakeLists.txt`, `engine/CMakeLists.txt`, `engine/cmake/common.cmake`,
`engine/Source/core/CMakeLists.txt`, `engine/Source/games/wow/CMakeLists.txt`,
`engine/Source/plugins/exporters/fbx/CMakeLists.txt`,
`engine/Source/plugins/exporters/obj/CMakeLists.txt`,
`engine/Source/plugins/exporters/stl/CMakeLists.txt`,
`engine/Source/plugins/importers/armory/CMakeLists.txt`,
`engine/Source/plugins/importers/wowhead/CMakeLists.txt`

Application:
`main.cpp`, `GLHost.cpp`, `GameSource.cpp`, `ExportController.cpp`, `MenuController.cpp`,
`SourceDialog.cpp`, `BlenderAddonInstaller.cpp`, `UiKit.cpp`, `resources/icons/swords.svg`

Engine, core:
`ExporterPlugin.cpp`, `GameFile.cpp`, `GameFile.h`, `MemoryUtils.cpp`, `MemoryUtils.h`,
`PluginManager.cpp`, `metaclasses/Container.h`

Engine, games/wow:
`CASCFile.cpp`, `CASCFolder.cpp`, `MpqFile.cpp`, `MpqFileProvider.cpp`, `RenderTexture.cpp`,
`RenderTexture.h`, `Texture.cpp`, `TextureManager.h`, `WoWModel.cpp`, `manager.h`, `types.h`,
`video.cpp`, `video.h`, `wdc1file.cpp`, `wdc2file.cpp`, `wdc3file.cpp`

Engine, plugins and the rest:
`plugins/exporters/fbx/FBXExporter.cpp`, `plugins/exporters/fbx/FBXHeaders.cpp`,
`plugins/exporters/obj/OBJExporter.cpp`, `engine/blender_addon/io_import_wmv_fbx/__init__.py`,
`engine/ThirdParty/casclib/src/CascFiles.cpp`, `engine/ThirdParty/casclib/LOCAL-CHANGES.md`

New files, not part of the Windows build:
`LinuxPlatform.cpp`, `LinuxPlatform.h`, `cmake/linux.cmake`, `cmake/linux-package.cmake`,
`engine/cmake/linux.cmake`, `engine/Source/core/TgaWriter.h`, `resources/linux/mviewer.desktop`,
`.github/workflows/linux-build.yml`, and this folder.

## For the merge

- Three lists exist twice, once per platform: the include directories and the link
  libraries of `MViewer` in `CMakeLists.txt`, and the link libraries in
  `engine/Source/games/wow/CMakeLists.txt`. A library or include path added on the feature
  branch merges without conflict into the Windows half only. Compare the `else()` halves by
  hand, then build both platforms. New source files are not affected; that list is shared.
- A new bundled data file outside `games/` and `dbd/` has to be added to `linkProgramData`
  in `LinuxPlatform.cpp`, or the Linux build will not find it.
- New code that opens a file dialog should go through `linuxplatform::dialogFolder` and
  `saveFileName` on Linux, as `ExportController.cpp` and `MenuController.cpp` do: the
  working directory is the data folder, and Qt's dialog does not add the extension.
- `tests/CMakeLists.txt` still defines `__int32=int` for `animtest` outside MSVC. It is no
  longer needed (`GameFile.h` says `unsigned int` now) and was left alone because the
  feature branch extends that file.
- `ElidedLabel::setFullText` calls `update()` on Linux only (`UiKit.cpp`). Without it the
  path in the title bar kept showing the previous model. The same is to be expected on
  Windows; dropping the `#ifdef` is the fix there.
- `CascFiles.cpp` opens `.build.info` read-only outside Windows only. A WoW folder that
  cannot be written to probably fails on Windows in the same way.
