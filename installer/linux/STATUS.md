# Linux port: status

## Since the merge into 2.0

The port is merged into the 2.0 work (branch `merge-2.0`) and ships with MViewer 2.0.0 as
the second download, `MViewer-2.0.0-x86_64.AppImage`; `build-appimage.sh` and
`linux-build.yml` take the version from `CMakeLists.txt`, so the name follows by itself.
What changed against the sections below, which describe the port branch:

- The tests are 18 now; all pass on Linux (`ctest`, offscreen), from the whole tree and from
  `tests/` alone.
- The 2.0 features run on Linux and were used there in the real program against the CDN:
  the set browser with icons, the "Druck" tab (3MF and STL), the hand-over to Formwerk and
  the "NPC-Aussehen anbieten" switch, which calls `setShowCreatureLooks` and, new,
  `CharDetails::dropCreatureLooks` when switched off.
- Linux only: without an ini line `[formwerk] cli=`, `formwerk-cli` is looked for on `PATH`,
  in `~/.local/bin` and in `/opt/Formwerk/resources/fern`; the tool runs on a thread of its
  own. Windows looks for nothing. A tool that outlives the 20 s wait is handed to the main
  thread, so its log in the temporary folder is removed and the child reaped when it ends.
- Programs MViewer starts (the tool, and the file manager for the hand-over folder via
  `xdg-open`) get the Qt variables back that `prepare()` forced or removed
  (`QT_QPA_PLATFORM`, `QT_AUTO_SCREEN_SCALE_FACTOR`, `QT_ENABLE_HIGHDPI_SCALING`,
  `QT_SCALE_FACTOR`, `QT_SCREEN_SCALE_FACTORS`): `linuxplatform::childEnvironment()`. MViewer
  itself keeps its own values. A Dolphin opened by the hand-over was otherwise started under
  XWayland with scaling off. The restart from the menu still goes through `prepare()` again.
- `--print-export` and `--handover` are made absolute against the launch folder like
  `--shot`, and count as scripted runs (`LinuxPlatform.cpp`).
- `safestart::pin` replaces the old `QDir::setCurrent` on Windows only; on Linux nothing is
  pinned and the system's (or the AppImage's) OpenSSL configuration stays in charge.
- The database schema is 17: the port's 15 and the 2.0 wardrobe tables (14 on that branch)
  meet at 16, and 17 adds the tables for NPCs built from a character model. The 2.0 package's notes about nine sets without a name are void: the port's
  reader fix for texts in further sections gives them their names.
- "For the merge" below: `__int32=int` for `animtest` is gone; the lists of include
  directories and libraries needed no change, because 2.0 adds no library or include
  folder; 2.0 adds no bundled data file outside `games/` and `dbd/`; the print export's file
  dialog goes through the Linux helpers. The `ElidedLabel` and `CascFiles.cpp` points are
  unchanged.
- A Linux section is now in `README.md` and `LIESMICH.txt`.
- On GitHub, the Windows workflow ran on the commit before the integration: MSVC 2022
  built the whole engine with the port's changes, the five plugins and the old tests, and
  stopped only at `main.cpp`, which still used the old item browser. The integrated tree has
  not been built with MSVC yet.

## The port branch

Branch `linux-port`, based on `463f039`. Written after the closing run of the port; everything
under "Verified" was run on the last commit before this file, on one machine: Ubuntu 24.04
(g++ 13, Qt 5.15.13), no graphics card (Mesa llvmpipe), virtual X screen (Xvfb), game data
from Blizzard's CDN (`--online eu`, build 12.1.5.70961). How to build: `BUILDING.md`. For
users: `LIESMICH-LINUX.txt`.

## Verified

- Configure and build from scratch in an empty folder, `-j2`, one CMake call for engine,
  five plugins (FBX included, with Autodesk's SDK), application and tests. No errors.
- The five tests pass (`ctest`). A sixth, `wdc_fields`, came with the race mask change below.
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
- Not made: PKGBUILD, AppStream metadata. (The Linux sections of `README.md` and
  `LIESMICH.txt` came with the merge into 2.0.)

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
- `THIRD-PARTY-NOTICES.txt` in the installed tree is worded for the Windows package. Since
  2.0 it points to `THIRD-PARTY-NOTICES-LINUX.txt`, which the AppImage carries; a tree from
  `cmake --install` has only the Windows text.
- `log.txt` holds many `SQL error: table ... already exists` and customisation `ERROR`
  lines on every start. They come from the engine and were there before the port.
- Uninitialised values were looked for only by filling the heap with different bytes
  (`MALLOC_PERTURB_`) and comparing the exports. Values on the stack are not covered.

## Existing files the port touched

Every change is inside `#ifdef _WIN32` / `Q_OS_LINUX` / `if(WIN32)` or its `else`, or does
not change what MSVC compiles (a forward slash in an include, a header's letter case, a
missing standard include, an equal type). Four exceptions change what Windows also uses:
`resources/icons/swords.svg` (arc flags written out, same geometry), the Blender add-on (one
more place to look, only when `LOCALAPPDATA` is not set), and the two changes to the table
readers described in the next two sections.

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

## The race mask: one implementation for both platforms

Added after the closing run. `ChrCustomizationReq.RaceMasks` decides with the class mask
which customisation choices a character is offered. It was read as half a number from the
wrong place in the table, and its other half came from the stack; the port had only made
that half zero outside Windows. Now:

- A column declared `int64` or `uint64` is read at its full width by all three readers
  (`wdcfield.h`, `wdc1file.cpp`, `wdc2file.cpp`, `wdc3file.cpp`); no `#ifdef` is left there.
  Columns of any other type are read in 32 bits as before, but since the change in the next
  section no longer through the same code (see there for the two cases where the value
  differs). In the bundled definitions the 64-bit columns are
  `ChrCustomizationReq.RaceMasks` (12.0), `ChrCustomizationReq.RaceMask` (10.1) and
  `ItemSparse.AllowableRace` (9.2, 10.0, 10.1). Up to 12.0.1 (layouts 6930BE3A and
  EFC66872) the 12.0 field is still called `RaceMask`; `formerName="RaceMask"` in
  `database.xml` lets `WoWDatabase::refreshStructures` find its position there. Checked only
  against the `.dbd` file, no 12.0.0 or 12.0.1 client was at hand.
- A race's bit in a mask comes from `ChrRaces.PlayableRaceBit`, not from its id
  (`RaceMask.h`, `CharDetails.cpp`). The definitions for 12.0 gain that column, two more of
  `ChrRaces` and `ChrCustomizationReq.ReqType`; the database cache is rebuilt once
  (schema 14; 15 since the reader changes below, so caches from versions in between are
  rebuilt as well).
- Choices whose requirement lacks flag 1 in `ReqType` are no longer offered on a race that
  players can be. Those are looks of creatures on a player model: "Primalist" eye colours,
  the eye shapes "Slit/Star/Glow", 19 of the orc's 35 skin colours, "Skardyn" on the
  Earthen. What the flag means is read off the data, not documented; one `if` in
  `CharDetails::isChoiceAvailable` decides it.
- `CharDetails::setShowCreatureLooks(true)` offers them again, for all characters at once.
  It is off when the program starts, and nothing in the application calls it yet. With it
  on, the orc male is offered 34 skin colours instead of 15, 36 eye colours instead of 16
  and the three eye shapes; over the 25 characters of the run below, 4213 choices instead
  of 3671, the ones offered without it among them in the same order (counted before the
  next point). Whoever switches it on calls `chooseForOptionsWithoutChoice()` on the loaded
  character, or the eye shape stays without a choice and the eye colours that act through
  it change nothing.
- A choice whose elements all wait for choices that are not offered is not offered either:
  three of the male Tauren's six horn colours (1104, 1105, 1106), which belong to the horn
  styles that are looks of creatures. No other choice in 12.1.5.70961 is affected.
- The list of an option always contains the option's current choice. A saved look or an
  Armory, Wowhead or MVLink import sets choices without asking whether they are offered;
  the panel used to show the first entry of the list as chosen while the model wore the
  other. An option without a choice is no longer saved as choice 0, and such lines in looks
  saved in between are passed over when loading.

Run on Linux against build 12.1.5.70961: all 1117 masks equal an independent reading of the
table file; 23 characters and two in Demon Hunter mode keep their skin and every default
choice but the eye shape, which no longer has one, and their pictures are the same as
before (the Dark Iron dwarf's except for the sparks in his beard, which differ between any
two runs). The new test `wdc_fields` needs no game data. Not compiled with MSVC; on Windows
the offered choices change in ways that could not be compared here, because what the stack
held there is not known.

## The table readers no longer read past a field

Added after the race mask change. The readers (`wdc1file.cpp`, `wdc2file.cpp`,
`wdc3file.cpp`) copied a field into a heap block of exactly its size, read four bytes from
that block whatever its size was, and never freed it. Where nothing masked the result the
bytes behind the block came through: `ChrClasses.ID`, an id of one byte, was a different
number above its lowest byte at every start. Fields are now read in place, as many bytes as
they have (`wdcfield.h`), and nothing is allocated for it.

Two kinds of column now read a different value than before, both the right one:

- A bit-packed field that begins inside a byte and reaches into a fifth byte keeps its top
  bits. In 12.1.5.70961 that is `ChrModel` fields 11 and 13 (32 bits from bit 253 and 285;
  0x078CCCCD before, 0x3F8CCCCD, the float 1.1, now). `database.xml` does not read them, so
  the database stays the same.
- A 32-bit column on an uncompressed 64-bit field gives the lower half of the field; before,
  `result & ((1ull << 64) - 1)` gave 0 on x86-64. No such column exists in the 45 non-sparse
  tables of 12.1.5.70961; not checked against the definitions for 9.2 and 10.x.

A second defect made a few `Mount` names differ from one start to the next. Records from the
sections after a table's first have their texts in that section's own buffer, which the
reader did not look into. The address was worked out all the same and compared with the
first section's buffer, and when the two buffers happened to lie that way, a piece of
another record's text came back. The reader now keeps, for each further section, where its
string block lies and how far that is from the place a text field counts from, and reads the
text there: all 15 such rows of 1705 in `Mount` and 26 of the 57 in `Creature` have their
names now, the two `Mount` names an independent decoder had read among them. 31 `Creature`
rows stay empty; whether the file holds names for them was not checked. No other value in
the database changes.

The readers also take the size of a field, its place in the record and its pallet index from
the table file without trusting them: a field that would lie outside its record or its
pallet block, a pallet index whose block would overflow when multiplied, or a copy-table row
that names a record that does not exist reads as 0 (an empty text) instead of being read.
A table that is cut short or lies about the size of a block (a section, a field's share of
the common data) can still make `open()` read too far; that is older and not changed.

Run on Linux against that build: AddressSanitizer reported three reads past a block and
23.7 MB in 9.7 million blocks never freed while the database was built, and afterwards none
of either from the readers. Three databases built one after the other are the same file byte
for byte. Against three databases from before, all 47 tables are equal in every row except
`ChrClasses.ID` (now 1 to 15) and the `Mount` names that had picked up text. Only the WDC3
reader ran; this build has no table in the two older formats. Not compiled with MSVC.

After the texts of further sections and the limits above (schema 15): a clean build, the six
tests, and two runs from an empty data folder (orc male 917116, human male 1011653) build the
same database byte for byte; the human's picture is the same as before, the orc's the default
orc of the earlier runs. The reader sources alone, with AddressSanitizer, on tables with one
member of one field description set to an extreme (ChrCustomizationReq, Mount, ChrModel,
ChrRaces, Creature): no read outside a block from the field reading; what is left
comes from `open()` (an oversized common-data share). WDC1 and WDC2 ran only on hand-built
tables in a review. Not compiled with MSVC.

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
