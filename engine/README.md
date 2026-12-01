# Engine

The model, render and data layer under the application: `core.dll`, `wow.dll` and the five
plugins (FBX, OBJ and STL export, Armory and Wowhead import), together with the libraries they
are built from, the data definitions they read and the Blender add-on that goes with the FBX
export.

## Where it comes from

This is code from [WoW Model Viewer](https://github.com/wowmodelviewer/wowmodelviewer),
© WoW Model Viewer Community, under the GPLv3. It was brought into this repository on
2026-10-18 from the fork it had been developed in until then, at commit `62f94f3`
(2026-09-26): WoW Model Viewer's `develop` branch at `adb2cb1` (2026-07-23), plus the 19
commits listed below. Since then it is developed here, as part of this repository, and is no
longer kept in step with WoW Model Viewer; a fix from there is ported by hand when it is worth
having.

The licence stays the GPLv3, WoW Model Viewer's and this repository's ([LICENSE](../LICENSE)).
The libraries under `ThirdParty/` keep their own licences, which travel with them.

## What was left out

Only what the application builds and ships came across:

- `Source/wowmodelviewer`, the wxWidgets program. Its one toolkit-free class, `OrbitCamera`,
  now lives with the application (`../OrbitCamera.cpp`).
- With it wxWidgets, the 32-bit configuration and its prebuilt libraries (`ThirdParty/include`,
  `lib`, `libs`), the NSIS installer, `ListFileGenerator`, the AppVeyor and batch build scripts,
  the Linux and macOS CMake files and the documentation folders.
- From `bin_support`: the wx program's splash screens, icons and translations, and the 32-bit
  Visual C++ runtime.
- CascLib's bundled `listfile` (90 MB). The build fetches the current community listfile
  instead.
- WoW Model Viewer's `CHANGELOG.md`, which describes the wx program.

## What changed compared to WoW Model Viewer

The 19 commits between `adb2cb1` and `62f94f3`, by area:

| Where | Change |
|---|---|
| `CASCFolder::initOnline` / `setConfig` / `errorText`, `WoWFolder::setOnline` | online mode: `versions` and `cdns` come from Blizzard's version service over HTTPS and stay in the cache, so a start without network opens the cached build; the region's CDN hosts get four Blizzard fallbacks; the storage opens from the cache with `CascOpenStorageEx` and never touches port 1119 |
| `onlineRefreshed` / `cancelOnlineOpen` / progress callback in `CASCFolder`, `WoWFolder` | the application can tell an offline start from a fresh one, show the whole online open as one progress bar, and cancel a first download |
| `CASCFolder::addExtraEncryptionKeys` | online, wowdev's TACT key list is refreshed over HTTPS (a conditional request, cached for offline starts) and added to the shipped `extraEncryptionKeys.csv` |
| `CDNPrefetch` (new) | before the open, the build and CDN configs, the archive indexes and the encoding table are fetched over parallel HTTPS, verified and written into CascLib's cache layout, instead of one after another over a single connection |
| `ThirdParty/casclib` | one patch set on the vendored CascLib: an archived file is fetched with an HTTP range request instead of its whole archive, every download is verified before it enters the cache and written under a temporary name, sockets time out, online opens skip the download manifest — file by file in `ThirdParty/casclib/LOCAL-CHANGES.md` |
| `GameDatabase::initFromXML` | the database cache is keyed by build **and** data language (`build\|locale\|schemaN`), so a change of the online language rebuilds it |
| `WoWModel::initAnimated` | a variant skeleton's own animations were discarded in favour of the base skeleton's, so the upright orc behaved exactly like the model it varies |
| `wdc3file` | sparse DB2 fields are read |
| `WoWModel::setItemFocus` / `applyItemFocus` / `visibleBounds` / `mergedGeosetRanges`, `WoWItem::mergedModel()` | the item view: hiding everything but one worn piece, and reporting what is left for the camera |
| `RaceInfos`, `CharDetails` | the Armory import finds races that share their M2 with another race |
| `TextureGroup.h`, `SceneLighting.h` (new) | lifted out of the wx program's headers, so the FBX exporter and the application need none of them |
| `FBXHeaders::createMesh`, `FBXExporter` | vertex remapping, so an export writes only the vertices a visible pass uses; texture paths fixed; hidden items and a hidden character stay out of the file |
| `FBXExporter` sidecar | bone names, attachments, animation metadata, UV-scroll tracks |
| `plugins/exporters/stl` (new) | STL export for the 3D printer: the figure as posed, in millimetres, standing on the plate |
| `blender_addon` | one-click import, material node graphs rebuilt from the sidecar, effect planes, UV scrolling, the print pipeline and its tests |
| `bin_support/wow/12.0/database.xml`, `bin_support/dbd/ItemBonus.dbd` | the sparse fields, and `ItemBonus`, so a dressing-room import can resolve its colour variants |
| `bin_support/openssl` (new) | OpenSSL 1.1 for Qt's HTTPS, shipped with the package |
| `Source/games/wow/CMakeLists.txt` | `wow.dll` builds `CDNPrefetch.cpp` and links `Qt5::Network` |

And with the move into this repository:

| Where | Change |
|---|---|
| `CMakeLists.txt`, `cmake/common.cmake`, `ThirdParty/CxImage`, `plugins/exporters/fbx` | x64 only; no wxWidgets, no 32-bit branches, no NSIS target; vcpkg is found from `VCPKG_ROOT` |
| `Source/CMakeLists.txt` | `Source/wowmodelviewer` is no longer built |
| `core/GlobalSettings`, the exporters | the application sets the name and version the exporters write into their files (FBX scene info and sidecar, OBJ and STL headers), which said "WoW Model Viewer Midnight 0.11.0" before |
| `plugins/importers/armory` | the "no proxy" message names the setting the application reads, not the wx program's dialog |
| `blender_addon` | shown as "MViewer FBX"; the module, its operators and the handshake folder keep their names, so an installed copy updates in place |

Since then, the animation. Each of these took a real model apart or held it still; the cases are
checked by `tests/animtest` without game data:

| Where | Change |
|---|---|
| `WoWModel::readAnimsFromFile`, `modelAnimData`, `Animated::init` | a sequence's keys are read from that sequence's own `.anim` file. The files were keyed by animation id, so every variation of an animation but the last (Stand 0, Stand 1, ...) and every sequence stored in the model read another sequence's file, and the bones flew apart: 78 of the 416 sequences of the human male. A sequence whose `.anim` file is missing has no keys instead of reading the model at the file's offsets, a track on a global sequence never reads an `.anim` file, and the limit of 500 sequences is gone |
| `animated.h`: `animtrack::findSegment`, `animtrack::trackTime` | the keyframe search holds the end keys instead of extrapolating -- before the first key, `time - t1` underflowed into a ratio near 1.8e19 -- and two keys on one time no longer divide by zero. A global sequence of length 0 holds its first key instead of a zero value, which collapsed a scaled bone onto its pivot. Array counts are clamped to the file |
| `WoWModel::dataSequence`, `animate`, `calcBones` | an alias sequence (flag 0x40) plays the sequence it stands for instead of the bind pose |
| `Bone::calcMatrix`, `Bone::billboardMatrix` | billboards face the camera. The spherical kind had been ported with its matrix transposed and for a Y-up space, so it tipped over and flattened into a line seen from the side; the cylindrical kinds (0x10, 0x20, 0x40) are new. The bone's rotation reaches normals, light directions and particle emission again: `mrot` was built from an identity, so every emitter sprayed straight up |
| `WoWModel::isAnimated` | a model whose only moving parts are cylindrical billboards counts as animated |
| `ModelRenderPass`, `FBXExporter` | read the tracks' new storage (one array per declared sequence instead of 500) |

For 2.0, files read from the game data or the network are no longer trusted. A broken or
hostile file is refused with a log line ("appears to be corrupted") instead of being read
past its end; `tests/boundstest` builds such files by hand:

| Where | Change |
|---|---|
| `games/wow/FileBounds.h` (new) | `inRange` (an offset and a count against a size, without overflow) and the BLP header arithmetic (`blpbounds`) |
| `Texture.cpp` | the BLP header, sides, mip levels, the first level and the palette are checked; the buffer is sized for what the loops read and freed with `delete[]` |
| `CASCFile.cpp` | the chunk walk stops at a broken chunk header or a chunk that runs past the file; earlier chunks are kept |
| `WoWModel.cpp` | about 50 table checks, the model header inside `MD21` among them; the bone check in `isAnimated`; lookups and indices in `setLOD`, whose skin count came from `sizeof` of a vector; a missing or unopenable skeleton file, or one without `SKS1`, gets the model rejected |
| `ThirdParty/casclib` `Sockets.cpp` | a response without `Content-Length` is cut off at 1 GiB (`LOCAL-CHANGES.md`) |
| `plugins/importers/armory` | the address is parsed with `QUrl`; the proxy must be `https://` (plain `http://` only to localhost); 15 s timeout; the proxy's key is no longer logged, only the host |
| `plugins/importers/wowhead` | only `https` and `wowhead.com` or a subdomain, no user info, no port but 443; at most 5 MiB per page; 15 s timeout |

The wardrobe sets of the item browser, which reads them through the application's own
`Catalog.cpp`:

| Where | Change |
|---|---|
| `bin_support/wow/12.0/database.xml`, `bin_support/dbd/` | `TransmogSet`, `TransmogSetItem`, `TransmogSetGroup` and `ItemNameDescription` (with their `.dbd` files from WoWDBDefs), `ItemAppearance.DefaultIconFileDataID`, `ChrClasses.Name_Lang`; `ChrClasses.ID` is read by position |
| `WoWDatabase::createIndices` | indices on `TransmogSetItem(TransmogSetID)` and `TransmogSet(ParentTransmogSetID)`, created only when the table exists, so the 9.2 and 10.x definitions log no error |
| `database.cpp/.h`, `getById` | a hit counts only if it lies inside the table and the record there carries the id; otherwise the index is rebuilt (a table cleared and refilled kept serving the old positions). Tested by `tests/itemdbtest`; `tests/schematest` holds `database.xml` and the `.dbd` files together |
| `GameDatabase::initFromXML` | schema 16, so every older cache is rebuilt once |

From the Linux port, the table readers and the customisation choices. These change what
Windows reads as well; [installer/linux/STATUS.md](../installer/linux/STATUS.md) has the
measurements, `tests/wdctest` the cases:

| Where | Change |
|---|---|
| `wdcfield.h` (new), `wdc1file`, `wdc2file`, `wdc3file` | a field is read in place at its own width instead of four bytes from a heap copy of its size (which leaked and read past the copy; `ChrClasses.ID` came out different at every start); 64-bit columns are read whole; a field, pallet index or copy-table row that points outside its block reads as 0; texts of records in a table's further sections are read from that section's string block (some `Mount` and `Creature` names were empty or picked up another record's text) |
| `WoWDatabase::refreshStructures`, `database.xml` `formerName` | a renamed field is found under its former name (`ChrCustomizationReq.RaceMasks` is `RaceMask` up to 12.0.1) |
| `RaceMask.h` (new), `CharDetails` | the race mask is read whole and a race's bit comes from `ChrRaces.PlayableRaceBit`; looks the game keeps for creatures (requirement without flag 1 in `ReqType`) are not offered to playable races unless `setShowCreatureLooks(true)`; a choice that only acts with choices not offered is not offered; an option's list always holds its current choice; an option without a choice is neither saved nor loaded as choice 0; `chooseForOptionsWithoutChoice` |
| `CharDetails::dropCreatureLooks` | the counterpart for switching creature looks off: every option wearing one gets its first offered choice, an option offered none goes back to no choice, a collectible look from an import is kept; one refresh |
| `WoWItem::setId` | forgets the previous item's tints, so an import naming a tint the new item lacks cannot show the old item's look |
| Linux build (`cmake/linux.cmake`, `core/TgaWriter.h`, `RenderTexture`, `video`, `MemoryUtils`, `CascFiles.cpp` and others) | everything else the port changed sits in `#ifdef _WIN32` branches or their `else`; listed file by file in STATUS.md |

The STL exporter became the print exporter. Its new half is Qt-free C++17 and glm, tested
without game data (`tests/meshtest`, `prepmeshtest`, `pipelinetest`):

| Where | Change |
|---|---|
| `PrintRecipe` (new) | the 13 parameters `print.height_mm`, `fit.*`, `parts.*`, `prep.*` and `out.dry_run`, checked, with German refusals |
| `PrintPipeline`, `PartsReport` (new) | one run per export: collect the pieces, scale, weld, refine, wall, cut, write, report; the report `<name>.teile.json` (format `mviewer-teile` 1) is written beside every print export, the legacy one included |
| `MeshOps`, `ThreeMF` (new) | weld, components, open edges, volume, watertightness; a 3MF writer (millimetres, one named object per piece, stored ZIP) and reader |
| `PrintRefine`, `PrintShell`, `PrintCut` (new) | smoothing subdivision; an inward wall for open sheets; planar cuts to the build volume with capped, flat faces |
| `STLExporter`, `PrintMesh` | a `.3mf` target or `parts.mode=teile` takes the new path; without the new parameters the old export writes the same triangles as 1.5 (only the version in the file header differs), except for a left-hand item whose display flags carry 0x100, which is now mirrored as the viewport draws it |

NPCs that the game builds from a character model (a `CreatureDisplayInfo` with an
`ExtendedDisplayInfoID`), which the application dresses in `MenuController::showCharacterNpc`:

| Where | Change |
|---|---|
| `bin_support/wow/12.0/database.xml` | `CreatureDisplayInfoExtra` in its 11.1–12.1 layout (race, sex, class, baked texture), `CreatureDisplayInfoOption` (the NPC's customisation choices), `Creature.AlwaysItem` (its weapons) |
| `GameDatabase::initFromXML` | schema 17, so every older cache is rebuilt once |
| `CharDetails::setNpcBake` / `npcBake`, `WoWModel::refresh` | the texture the game baked for the NPC is the base of the body texture; equipment is composed over it; `reset`, any `set` and any item change drop it |
| `WoWItem::displayId`, `WoWModel::isWearingARobe`, helmet geosets in `WoWModel::refresh` | a piece that is only a display (an NPC's) is recognised as a robe and hides hair and ears under a helmet like an item does |
| `WoWItem::setDisplayId`, `WoWItem::load(QString&)` | a display put back on a slot emptied with `setId(0)` loads again (it kept the old display id and counted as unchanged); a saved piece that is only a display is loaded through `setDisplayId`, so it is the same piece as before the save (a character file, the upright orc's model swap) |
| `CharTexture.h` | `LAYOUT_BASE_REGION` moved here from `CharTexture.cpp` |

## Building

On its own, before the application, which links its import libraries:

```
cmake -S engine -B engine/build-x64 -G "Visual Studio 17 2022" -A x64 ^
      -DQT_LOCATION=<qt>/5.13.2/msvc2017_64 -DWMV_VCPKG_ROOT=<vcpkg>
cmake --build engine/build-x64 --config Release
```

The FBX exporter needs the FBX SDK 2020.3 under `ThirdParty/fbx_x64` (`include/`, and
`lib/libfbxsdk.lib` with `libfbxsdk.dll`); it is not in the repository. The top-level README
lists everything else the build needs.
