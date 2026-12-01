#!/usr/bin/env bash
# Fetches Autodesk's FBX SDK 2020.3.9 for Linux and unpacks the part the FBX exporter is built
# with: include/, lib/release/ and License.txt.
#
#   installer/linux/fetch-fbxsdk.sh                 -> engine/ThirdParty/fbx_linux (git-ignored,
#                                                      where the build looks without being told)
#   installer/linux/fetch-fbxsdk.sh <target dir>    then: cmake -DWMV_FBX_SDK=<target dir>
#
# The SDK is not free software and not in the repository; whoever builds with it accepts
# Autodesk's licence (License.txt in the target folder). Autodesk ships it as an installation
# program with an archive inside. Like the Windows build, which opens its installer with
# 7-Zip, this takes the archive out without running the program.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
target="${1:-$here/../../engine/ThirdParty/fbx_linux}"
url="${FBX_URL:-https://damassets.autodesk.net/content/dam/autodesk/www/files/fbx202039_fbxsdk_gcc_linux.tar.gz}"

die() { echo "fetch-fbxsdk: $*" >&2; exit 1; }

tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT

curl -fsSL --retry 5 --retry-delay 5 --retry-all-errors -o "$tmp/sdk.tar.gz" "$url" || die "download failed: $url"
mkdir "$tmp/outer"
tar -xzf "$tmp/sdk.tar.gz" -C "$tmp/outer" || die "the download is not a tar.gz archive"
installer="$(find "$tmp/outer" -maxdepth 1 -type f -name 'fbx*_fbxsdk_linux' | head -n 1)"
[ -n "$installer" ] || die "no fbx*_fbxsdk_linux installation program in the download"

# The embedded archive is a gzip stream somewhere behind the program's code. Every place
# where one could start is tried until one unpacks to an SDK.
mkdir "$tmp/sdk"
found=0
for offset in $(LC_ALL=C grep -abo $'\x1f\x8b\x08' "$installer" | cut -d: -f1); do
  # tar's exit status says nothing here: the program's own data follows the archive, and gzip
  # reports that as an error after unpacking everything.
  tail -c "+$((offset + 1))" "$installer" \
    | tar -xzf - -C "$tmp/sdk" include lib/release License.txt 2> /dev/null || true
  if [ -f "$tmp/sdk/include/fbxsdk.h" ] && [ -f "$tmp/sdk/lib/release/libfbxsdk.so" ] \
     && [ -f "$tmp/sdk/lib/release/libfbxsdk.a" ] && [ -f "$tmp/sdk/License.txt" ]; then
    found=1
    break
  fi
  rm -rf "$tmp/sdk"; mkdir "$tmp/sdk"
done
[ "$found" = 1 ] || die "no SDK archive found inside $(basename "$installer")"

mkdir -p "$target"
target="$(cd "$target" && pwd)"
rm -rf "$target/include" "$target/lib"
cp -r "$tmp/sdk/include" "$tmp/sdk/lib" "$tmp/sdk/License.txt" "$target/"
chmod -R u+w "$target"
echo "FBX SDK unpacked to $target"
