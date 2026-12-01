## Building on Linux

The Linux build is one CMake run for the engine, the application and the tests. It uses the
distribution's Qt 5.15 and compiler; nothing is fetched except the two things the repository
does not carry, the community listfile and (optionally) Autodesk's FBX SDK.

Packages, Ubuntu 22.04 / 24.04 (Debian names):

```
sudo apt-get install build-essential cmake \
     qtbase5-dev libqt5svg5-dev qt5-image-formats-plugins \
     libglew-dev libglu1-mesa-dev zlib1g-dev libbz2-dev
```

Packages, Arch / CachyOS:

```
sudo pacman -S --needed base-devel cmake qt5-base qt5-svg qt5-imageformats glew glu
```

Both lists are what the build was run with: Ubuntu 22.04 (GCC 11, Qt 5.15.3, CMake 3.22),
Ubuntu 24.04 (GCC 13, Qt 5.15.13) and Arch Linux as of November 2026 (GCC 16, Qt 5.15.19,
CMake 4.5).

Build and test:

```
cmake -S . -B build
cmake --build build --parallel
QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure
```

The build type defaults to Release. The first build downloads `listfile.csv` (about 150 MB)
into `build/bin`; `-DWMV_FETCH_LISTFILE=OFF` switches that off, and a copy at
`engine/bin_support/wow/listfile.csv` — where the Windows packaging keeps it — is used instead
when it is there at configure time.

The FBX exporter needs the FBX SDK 2020.3.9, which is not free software and not in the
repository. Without it the build leaves that one plugin out and says so. To build with it:

```
installer/linux/fetch-fbxsdk.sh          # unpacks it to engine/ThirdParty/fbx_linux (git-ignored)
cmake -S . -B build -DWMV_BUILD_FBX=ON   # ON: a missing SDK is an error rather than a skipped plugin
```

The script downloads Autodesk's package and takes `include/`, `lib/release/` and `License.txt`
out of the installation program inside it without running that program; using the SDK means
accepting that licence. An SDK that is already unpacked elsewhere is passed with
`-DWMV_FBX_SDK=<dir>`. The exporter was built and run on Ubuntu only. The SDK's
`libfbxsdk.so` asks for `libxml2.so.2`, which Arch's `libxml2` package no longer provides, so
on Arch the build above was done without it; the AppImage carries its own copy of that
library and exports FBX there.

### Running from the build tree

`build/bin` is a complete program folder (the data definitions are linked in from the source
tree), so the program runs from there:

```
build/bin/MViewer                                  # asks for the game data source on first start
build/bin/MViewer 917116 --online eu --locale deDE # no WoW installation needed; first start downloads ~400 MB
xvfb-run -a -s "-screen 0 1600x900x24" build/bin/MViewer 917116 --online eu --shot orc.png
xvfb-run -a -s "-screen 0 1600x900x24" build/bin/MViewer 1011653 --online eu \
         --transmog-set 761 --body-height 180 --print-export set.3mf     # ends by itself
```

Unlike on Windows, nothing is written next to the executable. Settings, the log, the database
cache and looks go to `$XDG_DATA_HOME/MViewer` (normally `~/.local/share/MViewer`;
`MVIEWER_DATA_HOME` overrides it), the online mode's download cache to
`$XDG_CACHE_HOME/MViewer/cdn-cache`. Relative `--shot`, `--export`, `--cache`,
`--print-export` and `--handover` paths are taken from the directory the command was typed
in. The hand-over to Formwerk writes under the desktop's documents folder
(`QStandardPaths::DocumentsLocation`, usually `~/Documents` or `~/Dokumente`), and finds
`formwerk-cli` on `PATH`, in `~/.local/bin` or in `/opt/Formwerk/resources/fern` unless
`[formwerk] cli=` in `userSettings/qt-frontend.ini` names it.

`cmake --install build --prefix <prefix>` installs the same program folder to
`<prefix>/lib/mviewer`, with a link `<prefix>/bin/mviewer`, a desktop entry and icons.

### Packaging: the AppImage

`installer/linux/build-appimage.sh` packs a finished build tree into one file,
`installer/dist/MViewer-<version>-x86_64.AppImage`. It additionally needs `patchelf`,
`squashfs-tools` and `curl` (and uses `desktop-file-validate` when it is there):

```
sudo apt-get install patchelf squashfs-tools desktop-file-utils
installer/linux/build-appimage.sh
installer/linux/build-appimage.sh --build-dir <tree> --out <folder> --listfile <listfile.csv>
```

What it does, in the order of the script:

- `cmake --install` into an AppDir, which gives the program folder `usr/lib/mviewer` — the
  same set of files `installer/stage.ps1` stages for Windows, without the Windows DLLs.
- Qt's plugins for X11 (`xcb` and its GLX/EGL integrations, JPEG and TGA, the SVG icon
  engine, the two input-context plugins) go to `usr/lib/mviewer/qt/plugins`, and a `qt.conf`
  next to the executable points Qt there, so a Qt installed on the system is never mixed in.
- Every shared library the program, the engine, the plugins and Qt's plugins name is copied
  next to the executable and given the run path `$ORIGIN` — except the ones on the AppImage
  project's excludelist (`installer/linux/excludelist`, an unchanged copy of
  <https://github.com/AppImageCommunity/pkg2appimage/blob/master/excludelist>): glibc,
  libstdc++, libGL and the graphics drivers, libX11, libxcb, fontconfig, FreeType, HarfBuzz,
  zlib and a few more stay with the system. Dependencies are followed from one library to the
  next and never through an excluded one. Nothing is put on `LD_LIBRARY_PATH`.
- OpenSSL is bundled although no library names it: Qt opens it by name at the first HTTPS
  request, and the online mode cannot start without it. Qt 5.15 asks for the unversioned
  names `libssl.so` / `libcrypto.so` first, so the script adds those two as links to the
  bundled pair. Without the links Qt was seen to take the system's files of those names
  instead (Ubuntu's development links; on Arch OpenSSL 4, which this Qt was not built for,
  though the one start tried that way did get its HTTPS answer). With them the program uses
  the OpenSSL it was built and tested with on every system. The price is that security
  fixes to OpenSSL reach users only with a newly built AppImage; removing the two `ln -s`
  lines in the script goes back to preferring the system's.
- On a Debian or Ubuntu build machine the script records which package each bundled library
  came from (`usr/share/doc/mviewer/BIBLIOTHEKEN.txt`) and copies those packages' copyright
  files next to it.
- The AppDir is compressed with `mksquashfs` (zstd) and appended to the AppImage runtime, a
  fixed release of <https://github.com/AppImage/type2-runtime> that the script downloads and
  checks against a SHA-256 written in the script. No other downloaded program runs during
  packaging; linuxdeploy and appimagetool are not used.

`installer/linux/AppRun` is the entry point inside the image. It starts the program and
answers two options itself: `--install-menu-entry` and `--remove-menu-entry` add or remove an
application-menu entry for the current user that points at the AppImage file.

The AppImage needs a glibc at least as new as the build machine's, which is why the release
is built on Ubuntu 22.04 (glibc 2.35). A package built on a current rolling distribution runs
on that distribution and newer ones only. The script has been run on Ubuntu 22.04 and 24.04;
the result of the 22.04 build was started on Ubuntu 22.04, Ubuntu 24.04 and Arch Linux
(glibc 2.44, OpenSSL 4 only), each time under Xvfb with Mesa's software renderer.

GitHub Actions builds the AppImage for every push to `master` and every pull request
(`.github/workflows/linux-build.yml`, runner `ubuntu-22.04`): it installs the packages above,
fetches the FBX SDK and the listfile, builds, packs, runs the tests and starts the packed
program once under Xvfb. The same steps were rehearsed by hand in an Ubuntu 22.04 tree. On
GitHub the workflow has run once, on the 2.0 branch before its integration, and stopped at
`main.cpp`, which that commit had not adapted yet; a complete run there is still
outstanding. The file is attached to the run as the artifact `MViewer-Linux`. For
a tag `v<version>` a second job adds it to that tag's GitHub release. The release itself is
created by the Windows workflow (or by hand); the Linux job only waits for it to exist and
uploads its file, so the two workflows never both try to create it. If the Windows build
fails there is no release, the Linux job gives up after 140 minutes, and the AppImage can be
taken from the artifact and attached by hand.
