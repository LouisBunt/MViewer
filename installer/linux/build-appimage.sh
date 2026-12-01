#!/usr/bin/env bash
# Packs a finished Linux build of MViewer into one file: MViewer-<version>-x86_64.AppImage.
#
#   cmake -S . -B build && cmake --build build          (see installer/linux/BUILDING.md)
#   installer/linux/build-appimage.sh                   -> installer/dist/MViewer-<version>-x86_64.AppImage
#   installer/linux/build-appimage.sh --build-dir <tree> --out <folder> --listfile <listfile.csv>
#
# What installer/stage.ps1 and the Inno script do for Windows, in one step. The AppDir is
# staged by hand rather than by linuxdeploy, so that nothing but distribution packages runs
# during the build and the result can be read off this file:
#
#   AppRun, mviewer.desktop, mviewer.png        what the AppImage format asks for
#   usr/lib/mviewer/                            the program folder, as `cmake --install` lays it out:
#     MViewer libcore.so libwow.so [libfbxsdk.so] plugins/ games/ dbd/ listfile.csv
#     extraEncryptionKeys.csv blender_addon/ addon/ LICENSE THIRD-PARTY-NOTICES.txt
#     lib*.so.*                                 Qt and every other library the above need
#     qt.conf  qt/plugins/                      Qt's platform, image format and icon plugins
#   usr/bin/mviewer, usr/share/...              link, desktop entry, icons, documentation
#
# Which libraries stay out is decided by the AppImage project's excludelist (glibc, libstdc++,
# libGL, X11, fontconfig, ...: installer/linux/excludelist, an unchanged copy of
# https://github.com/AppImageCommunity/pkg2appimage/blob/master/excludelist). Everything else
# is followed from one library to the ones it names, never through an excluded one.
#
# Needs: cmake, patchelf, mksquashfs (squashfs-tools), curl, sha256sum; and on a Debian or
# Ubuntu build machine it records the licence text of every bundled library's package.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../.." && pwd)"

build="$root/build"
out="$root/installer/dist"
work=""
listfile=""
skip_listfile=0
runtime=""
qt_plugins=""

# The AppImage runtime: the small program at the front of the file that mounts the rest.
# A fixed release, checked against its hash; --runtime takes a file that is already there.
runtime_url="https://github.com/AppImage/type2-runtime/releases/download/20251108/runtime-x86_64"
runtime_sha256="2fca8b443c92510f1483a883f60061ad09b46b978b2631c807cd873a47ec260d"

usage() {
  sed -n '2,7p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
  cat <<'EOF'

  --build-dir <dir>    the build tree (default: build)
  --out <dir>          where the AppImage is written (default: installer/dist)
  --work <dir>         scratch folder for the AppDir (default: <build-dir>/appimage)
  --listfile <file>    listfile.csv to pack, when the build tree has none
  --skip-listfile      pack without one (the file tree of the program stays empty)
  --runtime <file>     AppImage runtime to use instead of downloading the pinned one
  --qt-plugins <dir>   Qt's plugin folder, when it is not found next to libQt5Core
EOF
}

while [ $# -gt 0 ]; do
  case "$1" in
    --build-dir)     build="$2"; shift 2 ;;
    --out)           out="$2"; shift 2 ;;
    --work)          work="$2"; shift 2 ;;
    --listfile)      listfile="$2"; shift 2 ;;
    --skip-listfile) skip_listfile=1; shift ;;
    --runtime)       runtime="$2"; shift 2 ;;
    --qt-plugins)    qt_plugins="$2"; shift 2 ;;
    -h|--help)       usage; exit 0 ;;
    *) echo "unknown option: $1" >&2; usage >&2; exit 2 ;;
  esac
done

die() { echo "build-appimage: $*" >&2; exit 1; }

[ "$(uname -m)" = "x86_64" ] || die "only x86_64 is packaged (this is $(uname -m))"
for tool in cmake patchelf mksquashfs curl sha256sum ldd; do
  command -v "$tool" > /dev/null || die "$tool is not installed"
done

build="$(cd "$build" 2> /dev/null && pwd)" || die "no build tree at $build -- build first"
[ -x "$build/bin/MViewer" ] || die "$build/bin/MViewer is missing -- build first"
[ -n "$work" ] || work="$build/appimage"
mkdir -p "$work" "$out"
work="$(cd "$work" && pwd)"
out="$(cd "$out" && pwd)"

# The version is the one CMake builds into the program; the Windows setup takes the same
# number from MViewer.iss.
version="$(sed -n 's/^project(MViewer VERSION \([0-9.]*\)).*/\1/p' "$root/CMakeLists.txt")"
[ -n "$version" ] || die "no version in $root/CMakeLists.txt"

appdir="$work/AppDir"
prog="$appdir/usr/lib/mviewer"
image="$out/MViewer-$version-x86_64.AppImage"

echo "MViewer $version -> $image"
rm -rf "$appdir"

# --- the program folder -----------------------------------------------------------------------
cmake --install "$build" --prefix "$appdir/usr" --strip > "$work/install.log" \
  || { tail -n 20 "$work/install.log" >&2; die "cmake --install failed"; }
[ -x "$prog/MViewer" ] || die "the install step left no $prog/MViewer"

# A build tree that links listfile.csv in from engine/bin_support/wow installs the link.
if [ -n "$listfile" ]; then
  [ -f "$listfile" ] || die "no listfile at $listfile"
  rm -f "$prog/listfile.csv"
  cp "$listfile" "$prog/listfile.csv"
elif [ -L "$prog/listfile.csv" ]; then
  target="$(readlink -f "$prog/listfile.csv")"
  rm -f "$prog/listfile.csv"
  [ -f "$target" ] && cp "$target" "$prog/listfile.csv"
fi
if [ -f "$prog/listfile.csv" ]; then
  chmod 644 "$prog/listfile.csv"
  [ "$(stat -c %s "$prog/listfile.csv")" -gt 1000000 ] || die "listfile.csv is too small to be the listfile"
elif [ "$skip_listfile" = 1 ]; then
  echo "warning: packed without listfile.csv -- the program's file tree stays empty" >&2
else
  die "no listfile.csv in $build/bin -- build with WMV_FETCH_LISTFILE=ON, pass --listfile, or --skip-listfile"
fi

# --- Qt's plugins -----------------------------------------------------------------------------
# The same choice as stage.ps1, for X11: the platform plugin and its OpenGL integration, JPEG
# and TGA (PNG is built into QtGui), the SVG icon engine without which every icon is blank,
# and the input methods that go with the platform plugin.
qtcore="$(LD_LIBRARY_PATH="$prog" ldd "$prog/MViewer" | awk '$1 == "libQt5Core.so.5" { print $3 }')"
[ -f "$qtcore" ] || die "MViewer does not resolve libQt5Core.so.5"
if [ -z "$qt_plugins" ]; then
  qtlib="$(dirname "$(readlink -f "$qtcore")")"
  for cand in "$qtlib/qt5/plugins" "$qtlib/qt/plugins" "$qtlib/../plugins"; do
    [ -f "$cand/platforms/libqxcb.so" ] && { qt_plugins="$cand"; break; }
  done
fi
[ -f "$qt_plugins/platforms/libqxcb.so" ] || die "Qt's plugins not found (libqxcb.so); pass --qt-plugins"

qt_plugin_list=(
  platforms/libqxcb.so
  xcbglintegrations/libqxcb-glx-integration.so
  xcbglintegrations/libqxcb-egl-integration.so
  imageformats/libqjpeg.so
  imageformats/libqtga.so
  iconengines/libqsvgicon.so
  platforminputcontexts/libcomposeplatforminputcontextplugin.so
  platforminputcontexts/libibusplatforminputcontextplugin.so
)
: > "$work/bundled-plugins.txt"
for p in "${qt_plugin_list[@]}"; do
  [ -f "$qt_plugins/$p" ] || die "Qt plugin $p is missing in $qt_plugins (Debian/Ubuntu: qt5-image-formats-plugins, libqt5svg5)"
  install -D -m 755 "$qt_plugins/$p" "$prog/qt/plugins/$p"
  echo "qt/plugins/$p $(readlink -f "$qt_plugins/$p")" >> "$work/bundled-plugins.txt"
done

# Without this Qt looks in the folder it was built for first (/usr/lib/.../qt5/plugins) and,
# on a system that has one, loads that system's plugins into the bundled libraries.
cat > "$prog/qt.conf" <<'EOF'
[Paths]
Prefix = qt
Plugins = plugins
EOF

# --- libraries --------------------------------------------------------------------------------
mapfile -t excluded < <(sed -e 's/#.*//' -e 's/[[:space:]]//g' "$here/excludelist" | grep -v '^$')
is_excluded() {
  local name
  for name in "${excluded[@]}"; do [ "$name" = "$1" ] && return 0; done
  return 1
}

# Qt opens OpenSSL by name when the first HTTPS request is made, so no library names it. The
# online mode asks Blizzard's version service on every start; both halves travel, in the
# version this Qt was built for. (A bundled libcrypto with the system's libssl would not do.)
queue=()
ssl=""
for v in 3 1.1; do
  cand="$(ldconfig -p | awk -v n="libssl.so.$v" '$1 == n && /x86-64/ { print $NF; exit }')"
  [ -n "$cand" ] && { ssl="$cand"; break; }
done
[ -n "$ssl" ] || die "no libssl.so.3 or libssl.so.1.1 on this machine"
install -m 755 "$(readlink -f "$ssl")" "$prog/$(basename "$ssl")"
queue+=("$prog/$(basename "$ssl")")
crypto="$(patchelf --print-needed "$prog/$(basename "$ssl")" | grep '^libcrypto\.so' | head -n 1)"
[ -n "$crypto" ] || die "$ssl does not name a libcrypto"
# A Qt built for OpenSSL 3 asks for the unversioned names first ("libcrypto.so", "libssl.so")
# and looks in this folder before the system's. With these two links it finds the bundled
# pair there; without them it would take whatever the system has under those names, or go
# searching.
ln -s "$(basename "$ssl")" "$prog/libssl.so"
ln -s "$crypto" "$prog/libcrypto.so"

while IFS= read -r -d '' f; do queue+=("$f"); done < <(
  find "$prog" -maxdepth 1 -type f \( -name 'MViewer' -o -name '*.so' -o -name '*.so.*' \) -print0
  find "$prog/plugins" "$prog/qt/plugins" -type f -name '*.so' -print0)

bundled="$work/bundled-libraries.txt"
: > "$bundled"
declare -A seen=()
i=0
while [ "$i" -lt "${#queue[@]}" ]; do
  elf="${queue[$i]}"; i=$((i + 1))
  # ldd resolves the whole closure of this file; only the names the file itself asks for are
  # taken from it, so nothing is bundled on behalf of a library that stays on the system.
  resolved="$(LD_LIBRARY_PATH="$prog" ldd "$elf")" || die "ldd failed on $elf"
  for name in $(patchelf --print-needed "$elf"); do
    [ -n "${seen[$name]-}" ] && continue
    seen[$name]=1
    is_excluded "$name" && continue
    path="$(awk -v n="$name" '$1 == n && $2 == "=>" { print $3; exit }' <<< "$resolved")"
    [ -n "$path" ] && [ "$path" != "not" ] || die "$name, needed by $elf, is not found on this machine"
    case "$path" in "$prog"/*) continue ;; esac
    install -m 755 "$(readlink -f "$path")" "$prog/$name"
    echo "$name $(readlink -f "$path")" >> "$bundled"
    queue+=("$prog/$name")
  done
done
echo "$(basename "$ssl") $(readlink -f "$ssl")" >> "$bundled"
sort -o "$bundled" "$bundled"

# A library finds what it needs through its own run path, not the program's. The engine's
# binaries have theirs from the build ($ORIGIN, plugins $ORIGIN/..); everything brought in
# gets one here, so nothing has to be put on LD_LIBRARY_PATH.
while read -r name _; do
  patchelf --set-rpath '$ORIGIN' "$prog/$name"
done < "$bundled"
if [ -f "$prog/libfbxsdk.so" ]; then
  chmod u+w "$prog/libfbxsdk.so"
  patchelf --set-rpath '$ORIGIN' "$prog/libfbxsdk.so"
fi
for p in "${qt_plugin_list[@]}"; do
  patchelf --set-rpath '$ORIGIN/../../..' "$prog/qt/plugins/$p"
done

# The check that the folder is complete: every file must find each library it names inside
# the folder, unless the excludelist leaves that library to the system.
check_failed=0
while IFS= read -r -d '' elf; do
  resolved="$(env -u LD_LIBRARY_PATH ldd "$elf")"
  for name in $(patchelf --print-needed "$elf"); do
    is_excluded "$name" && continue
    path="$(awk -v n="$name" '$1 == n && $2 == "=>" { print $3; exit }' <<< "$resolved")"
    case "$path" in
      "$prog"/*) ;;
      *) echo "  ${elf#"$appdir"/}: $name resolves to '${path:-nothing}'" >&2; check_failed=1 ;;
    esac
  done
done < <(find "$prog" -type f \( -name 'MViewer' -o -name '*.so' -o -name '*.so.*' \) -print0)
[ -f "$prog/libssl.so" ] && [ -f "$prog/libcrypto.so" ] || { echo "  the OpenSSL links are broken" >&2; check_failed=1; }
[ "$check_failed" = 0 ] || die "the program folder is not self-contained (see above)"

# --- documentation ----------------------------------------------------------------------------
doc="$appdir/usr/share/doc/mviewer"
install -D -m 644 "$root/LICENSE" "$doc/LICENSE.txt"
install -m 644 "$root/installer/LIESMICH.txt" "$doc/LIESMICH.txt"
install -m 644 "$here/LIESMICH-LINUX.txt" "$doc/LIESMICH-LINUX.txt"
install -m 644 "$root/installer/THIRD-PARTY-NOTICES.txt" "$doc/THIRD-PARTY-NOTICES.txt"
install -m 644 "$here/THIRD-PARTY-NOTICES-LINUX.txt" "$doc/THIRD-PARTY-NOTICES-LINUX.txt"
install -m 644 "$here/LIESMICH-LINUX.txt" "$here/THIRD-PARTY-NOTICES-LINUX.txt" "$prog/"

# Which package each bundled library came from, and that package's copyright file. Only a
# dpkg system can say; elsewhere the list of files is all there is.
{
  echo "Mitgelieferte Bibliotheken dieses Pakets (Datei, Herkunftspaket, Version)."
  echo "Die Lizenztexte der Pakete liegen unter licenses/."
  echo
} > "$doc/BIBLIOTHEKEN.txt"
while read -r name path; do
  pkg=""; ver=""
  if command -v dpkg-query > /dev/null; then
    pkg="$(dpkg-query -S "$path" 2> /dev/null | head -n 1 | cut -d: -f1 || true)"
    [ -n "$pkg" ] || pkg="$(dpkg-query -S "${path#/usr}" 2> /dev/null | head -n 1 | cut -d: -f1 || true)"
    if [ -n "$pkg" ]; then
      ver="$(dpkg-query -W -f '${Version}' "$pkg" 2> /dev/null || true)"
      if [ -f "/usr/share/doc/$pkg/copyright" ] && [ ! -f "$doc/licenses/$pkg.txt" ]; then
        install -D -m 644 "/usr/share/doc/$pkg/copyright" "$doc/licenses/$pkg.txt"
      fi
    fi
  fi
  printf '%-32s %s %s\n' "$name" "${pkg:-?}" "$ver" >> "$doc/BIBLIOTHEKEN.txt"
done < <(cat "$bundled" "$work/bundled-plugins.txt")

# --- what the AppImage format asks for --------------------------------------------------------
install -m 755 "$here/AppRun" "$appdir/AppRun"
sed -e "\$a X-AppImage-Version=$version" "$appdir/usr/share/applications/mviewer.desktop" \
  > "$appdir/mviewer.desktop"
install -m 644 "$root/resources/appicon.png" "$appdir/mviewer.png"
ln -s mviewer.png "$appdir/.DirIcon"
if command -v desktop-file-validate > /dev/null; then
  desktop-file-validate "$appdir/mviewer.desktop" || die "mviewer.desktop is not valid"
fi

# --- the image --------------------------------------------------------------------------------
if [ -z "$runtime" ]; then
  runtime="$work/runtime-x86_64"
  if ! echo "$runtime_sha256  $runtime" | sha256sum -c --status 2> /dev/null; then
    curl -fsSL --retry 5 --retry-delay 5 --retry-all-errors -o "$runtime" "$runtime_url" || die "could not download $runtime_url"
  fi
  echo "$runtime_sha256  $runtime" | sha256sum -c --status \
    || die "$runtime does not have the expected SHA-256 ($runtime_sha256)"
fi
[ -f "$runtime" ] || die "no AppImage runtime at $runtime"

# An AppImage is the runtime followed by a SquashFS image of the AppDir; the runtime finds
# the image at the end of its own ELF data. Files are owned by root inside, whoever built it.
rm -f "$work/AppDir.squashfs" "$image"
mksquashfs "$appdir" "$work/AppDir.squashfs" -root-owned -noappend -no-xattrs \
  -comp zstd -Xcompression-level 19 -b 1M -no-progress > "$work/mksquashfs.log" \
  || { tail -n 20 "$work/mksquashfs.log" >&2; die "mksquashfs failed"; }
cat "$runtime" "$work/AppDir.squashfs" > "$image"
chmod 755 "$image"
rm -f "$work/AppDir.squashfs"

files="$(find "$appdir" -type f | wc -l)"
unpacked="$(du -sm "$appdir" | cut -f1)"
size="$(stat -c %s "$image")"
echo
echo "packed $files files ($unpacked MB), $(wc -l < "$bundled") bundled libraries"
awk -v s="$size" -v f="$(basename "$image")" 'BEGIN { printf "%s  %.1f MB\n", f, s / 1048576 }'
echo "SHA-256  $(sha256sum "$image" | cut -d' ' -f1)"
