# Packs the release zip: one folder with StrikeCollection.exe (built here without any ROM; launchers set
# its games up with --prepare), builder.exe and everything needed to build it with the games' code in
# it. Python and TinyCC for --prepare are downloaded once to release\downloads and checked against the
# hashes below. Nothing made from the ROMs is included (no ROMs, gen\, build\,
# executables built from them, save states, settings or test dumps).
# usage: powershell -ExecutionPolicy Bypass -File tools\make_release.ps1 [version]
param([string]$Version = "1.0")
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$name = "StrikeSeriesSNESCollection-v$Version"
$stage = Join-Path $root "release\$name"
$zip = Join-Path $root "release\$name.zip"
if (Test-Path $stage) { Remove-Item -Recurse -Force $stage }
if (Test-Path $zip) { Remove-Item -Force $zip }
New-Item -ItemType Directory -Force $stage | Out-Null

function Copy-Files($rel, [string[]]$include = @("*")) {
    $from = Join-Path $root $rel
    $to = Join-Path $stage $rel
    New-Item -ItemType Directory -Force $to | Out-Null
    foreach ($pat in $include) {
        $items = Get-ChildItem -Path $from -Filter $pat -File -ErrorAction SilentlyContinue
        foreach ($i in $items) { Copy-Item $i.FullName $to -Force }
    }
}
function Copy-Tree($rel) {
    Copy-Item (Join-Path $root $rel) (Join-Path $stage (Split-Path -Parent $rel)) -Recurse -Force
}

# top level: build scripts, readme, the launcher's art and logo
foreach ($f in "CMakeLists.txt", "build.bat", "recomplauncher.json", "README.md", "LICENSE", ".gitignore", ".gitattributes",
               "logo.png", "desertstrike1.png", "junglestrike1.png", "urbanstrike1.png") {
    Copy-Item (Join-Path $root $f) $stage
}
Copy-Files "src" @("*.c", "*.h", "*.rc")
Copy-Files "config" @("*.txt")
Copy-Files "tools" @("*.py", "*.ps1", "*.bat")
Copy-Files "tools\builder" @("Builder.cs", "build_builder.bat")
Copy-Files "res" @("*.png", "*.ico")
Copy-Files "altcovers" @("*.png")
# the 3D viewers' pictures and cartridge model (staged from "box art\" by tools\prepare_extras.py)
Copy-Files "extras" @("*.jpg", "*.mesh")
foreach ($g in "desertstrike", "junglestrike", "urbanstrike") { Copy-Files "extras\$g" @("*.jpg") }
# SDL2 development files (no debug symbols / test library)
Copy-Files "third_party\SDL2" @("COPYING.txt", "README-SDL.txt")
Copy-Tree "third_party\SDL2\include"
Copy-Files "third_party\SDL2\lib\x64" @("SDL2.dll", "SDL2.lib", "SDL2main.lib")

# StrikeCollection.exe without any game's code
$ready = Join-Path $root "release\ready"
if (Test-Path $ready) { Remove-Item -Recurse -Force $ready }
& cmd.exe /d /c "`"$root\tools\build_ready_exe.bat`" `"$ready`"" | Out-Host
if ($LASTEXITCODE -ne 0) { throw "StrikeCollection.exe was not built" }
if (Get-ChildItem "$ready\gen" -Filter "*_gen_*") { throw "recompiled game code found in $ready\gen" }
Copy-Item "$ready\build\StrikeCollection.exe", "$ready\build\SDL2.dll" $stage

# what --prepare runs: Python (its LICENSE.txt is in the zip) and TinyCC (LGPL 2.1: with its license and source)
$downloads = Join-Path $root "release\downloads"
New-Item -ItemType Directory -Force $downloads | Out-Null
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
function Get-Pinned($url, $sha256) {
    $file = Join-Path $downloads (Split-Path -Leaf $url)
    if (-not (Test-Path $file)) { Invoke-WebRequest -UseBasicParsing $url -OutFile $file }
    if ((Get-FileHash $file -Algorithm SHA256).Hash -ne $sha256) { Remove-Item $file; throw "wrong SHA-256: $url" }
    $file
}
$ProgressPreference = "SilentlyContinue"
$python = Get-Pinned "https://www.python.org/ftp/python/3.14.11/python-3.14.11-embed-amd64.zip" "52b9775fe08eb7344068fb2ea161482cd78fdccbbe921603271cd60aaaec5964"
$tcc = Get-Pinned "https://download.savannah.gnu.org/releases/tinycc/tcc-0.9.27-win64-bin.zip" "34a721949a2583fdff725312da092fa0f5f1f284b702e6f811c6954714faabb2"
$tccSource = Get-Pinned "https://download.savannah.gnu.org/releases/tinycc/tcc-0.9.27.tar.bz2" "de23af78fca90ce32dff2dd45b3432b2334740bb9bb7b05bf60fdbfc396ceb9c"
Expand-Archive $python (Join-Path $stage "tools\python")
Expand-Archive $tcc (Join-Path $stage "tools")   # its files are in a folder named tcc
Copy-Item $tccSource (Join-Path $stage "tools\tcc")
& "$env:WINDIR\System32\tar.exe" -xf $tccSource -C (Join-Path $stage "tools\tcc") --strip-components 1 "tcc-0.9.27/COPYING" "tcc-0.9.27/RELICENSING"
if (-not (Test-Path (Join-Path $stage "tools\tcc\COPYING"))) { throw "TinyCC's license was not unpacked" }

# builder.exe at the top, built fresh
& cmd.exe /d /c "`"$root\tools\builder\build_builder.bat`" `"$stage`"" | Out-Host
if (-not (Test-Path (Join-Path $stage "builder.exe"))) { throw "builder.exe was not built" }

# safety net: nothing ROM-derived may be packed (strike_ui.bin holds the font / click from the ROMs)
$bad = Get-ChildItem $stage -Recurse -File -Force | Where-Object {
    $_.Extension -in ".sfc", ".smc", ".swc", ".fig", ".state", ".bmp", ".ini", ".wav", ".bin", ".mem" -or
    $_.Name -in "roms.txt", "dsfont.h", "clicksnd.h", "builder_log.txt" -or $_.Name -like "entries_found_*" -or
    $_.Name -like "*_gen_*" -or $_.Name -like "*_table.c" -or $_.Name -like "*_log.txt"
}
if ($bad) { throw "ROM-derived files found: $($bad.FullName -join ', ')" }

# zip entries with "/" separators, all under one top folder
Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
$za = [System.IO.Compression.ZipFile]::Open($zip, [System.IO.Compression.ZipArchiveMode]::Create)
try {
    foreach ($f in Get-ChildItem $stage -Recurse -File -Force) {
        $rel = "$name/" + $f.FullName.Substring($stage.Length + 1).Replace('\', '/')
        [void][System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile($za, $f.FullName, $rel, [System.IO.Compression.CompressionLevel]::Optimal)
    }
} finally { $za.Dispose() }
$size = [math]::Round((Get-Item $zip).Length / 1MB, 1)
$count = (Get-ChildItem $stage -Recurse -File -Force).Count
"wrote $zip ($count files, $size MB)"
