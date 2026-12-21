<#
.SYNOPSIS
  Downloads the pinned third-party dependencies for the PBS module into module/third_party.

.DESCRIPTION
  Every download is pinned to a version and checked against a SHA-256 hash (or a git
  commit). Downloads go to a temporary folder first and only verified files are copied in.
  Binaries are not committed to git; run this script after a fresh clone.
#>
param([switch]$Force)

$ErrorActionPreference = "Stop"
$repo = Resolve-Path (Join-Path $PSScriptRoot "..")
$third = Join-Path $repo "module\third_party"
$tmp = Join-Path ([IO.Path]::GetTempPath()) ("pbs_deps_" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Force -Path $third, $tmp | Out-Null

function Get-Verified([string]$Url, [string]$Sha256, [string]$OutFile) {
    Write-Host "Downloading $Url"
    Invoke-WebRequest -Uri $Url -OutFile $OutFile -UseBasicParsing
    $actual = (Get-FileHash -Algorithm SHA256 -LiteralPath $OutFile).Hash.ToLower()
    if ($actual -ne $Sha256.ToLower()) { throw "Hash mismatch for $Url`n expected $Sha256`n got      $actual" }
}

try {
    # gmod-module-base: Facepunch's headers, development branch as linked from the wiki.
    $gmb = Join-Path $third "gmod-module-base"
    $gmbCommit = "e0156e5f96cd0bad8eed738f0d20e2c9a14b2a0d"
    if ($Force -or -not (Test-Path $gmb)) {
        if (Test-Path $gmb) { Remove-Item -Recurse -Force $gmb }
        git clone --quiet https://github.com/Facepunch/gmod-module-base.git $gmb
        git -C $gmb checkout --quiet $gmbCommit
        Remove-Item -Recurse -Force (Join-Path $gmb ".git")
    }

    # miniaudio 0.11.25 (single header: device output plus WAV/MP3/FLAC decoding).
    $ma = Join-Path $third "miniaudio"
    if ($Force -or -not (Test-Path (Join-Path $ma "miniaudio.h"))) {
        New-Item -ItemType Directory -Force -Path $ma | Out-Null
        $f = Join-Path $tmp "miniaudio.h"
        Get-Verified "https://raw.githubusercontent.com/mackron/miniaudio/0.11.25/miniaudio.h" "ac7af4de748b7e26b777f37e01cee313a308a7296a3eb080e2906b320cc55c89" $f
        Copy-Item $f $ma
        Invoke-WebRequest -Uri "https://raw.githubusercontent.com/mackron/miniaudio/0.11.25/LICENSE" -OutFile (Join-Path $ma "LICENSE") -UseBasicParsing
    }

    # stb_vorbis 1.22 as shipped with miniaudio 0.11.25 (OGG decoding; MW Base uses OGG).
    $vorbis = Join-Path $ma "extras\stb_vorbis.c"
    if ($Force -or -not (Test-Path $vorbis)) {
        New-Item -ItemType Directory -Force -Path (Split-Path $vorbis) | Out-Null
        $f = Join-Path $tmp "stb_vorbis.c"
        Get-Verified "https://raw.githubusercontent.com/mackron/miniaudio/0.11.25/extras/stb_vorbis.c" "4c7cb2ff1f7011e9d67950446b7eb9ca044f2e464d76bfbb0b84dd2e23e65636" $f
        Copy-Item $f $vorbis
    }

    # Steam Audio 4.8.1 SDK: headers and the Windows x64 libraries only. The headers are in git but
    # the libraries are not, so a fresh clone is checked by the DLL, not by phonon.h.
    $sa = Join-Path $third "steamaudio"
    if ($Force -or -not (Test-Path (Join-Path $sa "lib\windows-x64\phonon.dll"))) {
        $zip = Join-Path $tmp "steamaudio_4.8.1.zip"
        Get-Verified "https://github.com/ValveSoftware/steam-audio/releases/download/v4.8.1/steamaudio_4.8.1.zip" "4a0aa5ec1176f38f0b0993a37c2259d9e86f27e22d5e24f83ec4c3cb9a1d5449" $zip
        $extract = Join-Path $tmp "sa"
        Expand-Archive -LiteralPath $zip -DestinationPath $extract
        $root = Get-ChildItem -LiteralPath $extract -Directory | Select-Object -First 1
        if (Test-Path $sa) { Remove-Item -Recurse -Force $sa }
        New-Item -ItemType Directory -Force -Path (Join-Path $sa "lib") | Out-Null
        Copy-Item -Recurse (Join-Path $root.FullName "include") $sa
        Copy-Item -Recurse (Join-Path $root.FullName "lib\windows-x64") (Join-Path $sa "lib")
        Get-ChildItem -LiteralPath $root.FullName -File | Where-Object { $_.Name -match "LICENSE|NOTICE|README|THIRDPARTY" } | Copy-Item -Destination $sa
    }

    Write-Host "Dependencies ready in $third"
}
finally {
    Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue
}
