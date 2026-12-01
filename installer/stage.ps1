# Assemble the release payload for MViewer.
#
# Every file is copied from the place that produces it -- build output, the Qt
# installation, the VC redist folder, the tracked engine\bin_support tree -- so the payload
# can be rebuilt from scratch instead of being maintained by hand. The previous
# release folders were hand-copied, which is how they ended up carrying wxWidgets
# leftovers and a zero-byte database cache.
#
# The DLL list is not inherited from the wx package. It is the dependency closure of
# the Qt executable, core.dll, wow.dll and the five plugins, as reported by dumpbin.
# jpeg62.dll and libpng16.dll were in the old package because wxWidgets needed them;
# nothing in this build imports them, so they are gone.
#
#   .\installer\stage.ps1
#   .\installer\stage.ps1 -StageDir D:\tmp\bmv -SkipListfile

[CmdletBinding()]
param(
  # Resolved below rather than here: $PSScriptRoot is not reliably populated during
  # parameter binding under Windows PowerShell 5.1.
  [string] $Root       = "",
  [string] $StageDir   = "",
  # Which engine build tree core.dll, wow.dll and the plugins come from, under engine\.
  # Named rather than hardcoded because a CMake cache records the absolute path it was
  # created at: a tree configured on another machine cannot be reconfigured in place, so a
  # working build often lives BESIDE the stale one instead of replacing it.
  [string] $EngineBuild = "build-x64",
  [string] $QtDir      = "C:/Qt/Qt5.13.2/5.13.2/msvc2017_64",
  [string] $FbxDir     = "C:/Program Files/Autodesk/FBX/FBX SDK/2020.3.9/lib/x64/release",
  [string] $VcRedist   = "C:/Program Files (x86)/Microsoft Visual Studio/2022/BuildTools/VC/Redist/MSVC/14.44.35112/x64/Microsoft.VC143.CRT",
  # Qt5Network loads OpenSSL lazily. Without these two next to the exe every HTTPS
  # request fails with a generic transport error -- which breaks the armory, wowhead
  # and NPC importers. Empty means the pair tracked in engine\bin_support\openssl. Any
  # other folder must hold exactly that build: the SHA-256 of both files is checked below.
  [string] $OpenSslDir = "",
  [string] $Listfile   = "",
  # The listfile is ~148 MB and dominates both staging time and installer size.
  # Skip it while iterating on the package layout.
  [switch] $SkipListfile
)

$ErrorActionPreference = "Stop"

$here = Split-Path $MyInvocation.MyCommand.Path -Parent
if (-not $Root)     { $Root     = Split-Path $here -Parent }
if (-not $StageDir) { $StageDir = Join-Path $here "stage" }

$build    = Join-Path $Root "build\Release"
$engine   = Join-Path $Root "engine"
$ebuild   = Join-Path $engine "$EngineBuild\Source"
$support  = Join-Path $engine "bin_support"
if (-not $Listfile) { $Listfile = Join-Path $support "wow\listfile.csv" }

$copied = 0

function Stage {
  param([string] $From, [string] $RelTarget)

  if (-not (Test-Path $From)) {
    throw "missing source: $From`n  (build the engine and the project first, or point the matching -* parameter somewhere else)"
  }
  $to = Join-Path $StageDir $RelTarget
  $dir = Split-Path $to -Parent
  if (-not (Test-Path $dir)) { New-Item -ItemType Directory -Path $dir -Force | Out-Null }
  Copy-Item $From $to -Force
  $script:copied++
}

function StageTree {
  # Flat by default, which is what the Blender add-on wants: it is a single __init__.py next
  # to a __pycache__ folder that must NOT travel. -Recurse is opt-in, for trees whose
  # subfolders are part of the payload -- the MVLink add-on loads db\slots.lua first, and
  # without it the whole add-on fails to load.
  param([string] $From, [string] $RelTarget, [string] $Filter = "*", [switch] $Recurse)

  if (-not (Test-Path $From)) { throw "missing source tree: $From" }
  if ($Recurse) {
    $root = (Resolve-Path $From).Path
    foreach ($f in Get-ChildItem $From -File -Filter $Filter -Recurse) {
      # Relative path preserved, so db\slots.lua lands as db\slots.lua and not next to the toc.
      $rel = $f.FullName.Substring($root.Length).TrimStart('\', '/')
      Stage $f.FullName (Join-Path $RelTarget $rel)
    }
    return
  }
  foreach ($f in Get-ChildItem $From -File -Filter $Filter) {
    Stage $f.FullName (Join-Path $RelTarget $f.Name)
  }
}

if (Test-Path $StageDir) { Remove-Item $StageDir -Recurse -Force }
New-Item -ItemType Directory -Path $StageDir -Force | Out-Null

Write-Host "staging into $StageDir"

# --- the application ---------------------------------------------------------
Stage (Join-Path $build "MViewer.exe") "MViewer.exe"
Stage (Join-Path $ebuild "core\Release\core.dll")     "core.dll"
Stage (Join-Path $ebuild "games\wow\Release\wow.dll") "wow.dll"

# --- exporter and importer plugins -------------------------------------------
# PLUGINMANAGER scans .\plugins relative to the working directory. Without these the
# Export button finds no formats -- which is exactly what the previous zip shipped.
foreach ($p in @("exporters\fbx\Release\fbxexporter.dll",
                 "exporters\obj\Release\objexporter.dll",
                 "exporters\stl\Release\stlexporter.dll",
                 "importers\armory\Release\armory.dll",
                 "importers\wowhead\Release\wowhead.dll")) {
  Stage (Join-Path $ebuild "plugins\$p") "plugins\$(Split-Path $p -Leaf)"
}
Stage (Join-Path $FbxDir "libfbxsdk.dll") "libfbxsdk.dll"   # fbxexporter.dll imports it

# --- Qt ----------------------------------------------------------------------
foreach ($m in @("Core", "Gui", "Widgets", "Network", "Xml", "Svg")) {
  Stage (Join-Path $QtDir "bin\Qt5$m.dll") "Qt5$m.dll"
}
# Without platforms\qwindows.dll Qt aborts at startup with "could not find or load
# the Qt platform plugin windows" and no window ever appears.
Stage (Join-Path $QtDir "plugins\platforms\qwindows.dll") "platforms\qwindows.dll"
foreach ($f in @("qjpeg.dll", "qtga.dll")) {
  Stage (Join-Path $QtDir "plugins\imageformats\$f") "imageformats\$f"
}
# The interface's icons are SVG. Without this plugin every icon renders blank -- and blank
# is not obviously wrong at a glance, which is why it is worth naming here.
Stage (Join-Path $QtDir "plugins\iconengines\qsvgicon.dll") "iconengines\qsvgicon.dll"

# --- Visual C++ runtime, app-local -------------------------------------------
# Shipped next to the exe so the installer needs no admin rights and no redist step.
foreach ($f in @("msvcp140.dll", "msvcp140_1.dll", "msvcp140_2.dll",
                 "concrt140.dll", "vcruntime140.dll", "vcruntime140_1.dll")) {
  Stage (Join-Path $VcRedist $f) $f
}

# --- OpenSSL, for the importers ----------------------------------------------
# Not optional any more: the armory, wowhead and NPC imports all make HTTPS requests.
#
# The two DLLs are a private build of OpenSSL 1.1.1w; there is no download to compare them
# against. What can be pinned is the pair tracked in engine\bin_support\openssl, and these are
# its SHA-256 values. A DLL that differs -- swapped in the tree, or another build picked up
# from another folder -- stops the staging here instead of travelling into the setup.
# Replacing the build on purpose means new values here and in THIRD-PARTY-NOTICES.txt.
$openSslSha256 = @{
  "libssl-1_1-x64.dll"    = "6a6c3ff2d3e46522ee3f8e83bf7bd98a17e3a5efc1731215e9a214a663da6617"
  "libcrypto-1_1-x64.dll" = "bb8113ca69026935eba6a5752955c3f8863ba7f109218d8f1c87ae8fed2c7927"
}
# Empty means the tracked pair and nothing else. A vcpkg folder used to be tried as well; an
# OpenSSL built there is another build by definition and could only end in the refusal below.
if (-not $OpenSslDir) { $OpenSslDir = Join-Path $support "openssl" }
if (Test-Path (Join-Path $OpenSslDir "libssl-1_1-x64.dll")) {
  foreach ($f in @("libssl-1_1-x64.dll", "libcrypto-1_1-x64.dll")) {
    $dll = Join-Path $OpenSslDir $f
    # Checked before the copy, so a refused file never reaches the stage folder. A missing
    # one is left to Stage, which reports it.
    if (Test-Path $dll) {
      $want = $openSslSha256[$f]
      $have = (Get-FileHash $dll -Algorithm SHA256).Hash.ToLower()
      if ($have -ne $want) {
        throw ("OpenSSL not staged -- $dll is not the build this package was checked with.`n" +
               "  SHA-256 expected  $want`n" +
               "  SHA-256 found     $have`n" +
               "  (pass -OpenSslDir with the tracked pair, or update the values in stage.ps1)")
      }
    }
    Stage $dll $f
  }
  # Those DLLs look for their configuration in C:\ssl, a folder any account on the machine may
  # create, and such a file can name a DLL for OpenSSL to load. SafeStart.cpp points them at
  # openssl.cnf next to the exe instead. This is that file; it configures nothing.
  Stage (Join-Path $Root "installer\openssl.cnf") "openssl.cnf"
} else {
  # A hard stop now: the online mode asks Blizzard's version service over HTTPS on every start,
  # and without these two DLLs a machine without WoW cannot start the program at all.
  throw ("OpenSSL not staged -- no libssl-1_1-x64.dll in $OpenSslDir. Without it the online " +
         "mode cannot start, and armory and Wowhead imports fail. Restore the tracked pair in " +
         "engine\bin_support\openssl, or pass -OpenSslDir.")
}

# --- game data definitions ---------------------------------------------------
# database.xml and the CSVs come from the tracked engine\bin_support tree, never from a
# build-staging copy: a stale database.xml silently breaks races and customization.
#
# EVERY bundled version, not just the newest. The application derives the folder from the
# client's major version and falls back to the newest one at or below it; shipping only 12.0
# meant anyone on an older client got an empty database and a viewer that started but could
# not equip, texture or import anything.
$wowData = Get-ChildItem (Join-Path $support "wow") -Directory |
           Where-Object { Test-Path (Join-Path $_.FullName "database.xml") }
if (-not $wowData) {
  throw "No game data definitions under $support\wow -- the package would start with an empty database."
}
foreach ($d in $wowData) { StageTree $d.FullName "games\wow\$($d.Name)" }
Write-Host ("  data definitions staged: " + (($wowData | ForEach-Object { $_.Name }) -join ", "))

StageTree (Join-Path $support "dbd") "dbd"
Stage (Join-Path $support "Encryption\extraEncryptionKeys.csv") "extraEncryptionKeys.csv"

if ($SkipListfile) {
  Write-Warning "listfile.csv skipped -- the staged package will not resolve any model names"
} else {
  Stage $Listfile "listfile.csv"
}

# --- Blender add-on ----------------------------------------------------------
# Shipped next to the exe so the in-app installer button (BlenderAddonInstaller) has a
# source to copy from. Without this the button only worked from a development checkout.
StageTree (Join-Path $engine "blender_addon\io_import_wmv_fbx") "blender_addon\io_import_wmv_fbx"

# --- WoW add-on (MVLink) -----------------------------------------------------
# Same arrangement, same reason: the setup cannot place this, because the game folder is
# not known until the application asks for it. It travels next to the exe and the button in
# the Import & Export tab copies it into <WoW>\_retail_\Interface\AddOns. Without this the
# package shipped the MViewer half of MVLink and none of the game half.
StageTree (Join-Path $Root "addon\MVLink") "addon\MVLink" -Recurse

# --- documentation -----------------------------------------------------------
# GPLv3: the licence travels with the binary, not just with the source.
Stage (Join-Path $Root "LICENSE") "LICENSE.txt"
Stage (Join-Path $Root "installer\LIESMICH.txt") "LIESMICH.txt"
# Attribution the bundled third-party binaries and data require -- Autodesk's FBX notice,
# LGPL notice plus replaceability for Qt, the GPL source offer, and where listfile.csv and
# the TACT keys come from. Shipping the binaries without this is not licence-compliant.
Stage (Join-Path $Root "installer\THIRD-PARTY-NOTICES.txt") "THIRD-PARTY-NOTICES.txt"

# --- report ------------------------------------------------------------------
$bytes = (Get-ChildItem $StageDir -Recurse -File | Measure-Object Length -Sum).Sum
Write-Host ""
Write-Host ("staged {0} files, {1:N1} MB" -f $copied, ($bytes / 1MB))

# Deliberately absent, and why:
#   jpeg62.dll, libpng16.dll   wxWidgets needed these; nothing here imports them
#   wowdb.sqlite               a cache the application builds on first run from dbd\.
#                              Shipping one only risks serving a stale schema.
