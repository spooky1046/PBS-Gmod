<#
.SYNOPSIS
  Packages a PBS release: dist/PhysicallyBasedSound-<version>/ and a .zip of it.

.DESCRIPTION
  The installer (installer/), the addon, the module with phonon.dll and pbs_baker.exe, the
  license notes, version.txt and SHA256SUMS.txt (the installer checks every file against it).
  Build the module first (tools/build-module.ps1).
#>
param(
    [ValidateSet("Release", "Debug", "RelWithDebInfo")]
    [string]$Config = "RelWithDebInfo"
)

$ErrorActionPreference = "Stop"
$repo = Resolve-Path (Join-Path $PSScriptRoot "..")
$init = Get-Content -LiteralPath (Join-Path $repo "addon\physically_based_sound\lua\autorun\pbs_init.lua") -Raw
if ($init -notmatch 'PBS\.VERSION\s*=\s*"([^"]+)"') { throw "No PBS.VERSION in pbs_init.lua" }
$version = $matches[1]
$moduleVersion = Get-Content -LiteralPath (Join-Path $repo "module\src\version.h") -Raw
if ($moduleVersion -notmatch [regex]::Escape("""$version""")) { throw "module/src/version.h doesn't say $version" }
# ... and the DLL was built after it was changed (the addon refuses one of another version). Asked before
# anything of an earlier release is deleted.
$dll = Join-Path $repo "module\build\$Config\gmcl_pbs_win64.dll"
if (-not (Test-Path -LiteralPath $dll)) { throw "Missing $dll (build the module first)" }
if (-not [Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes($dll)).Contains($version)) { throw "The built DLL isn't ${version}: build the module first (tools/build-module.ps1 or cmake)" }

$dist = Join-Path $repo "dist"
$name = "PhysicallyBasedSound-$version"
$out = Join-Path $dist $name
if (Test-Path -LiteralPath $out) { Remove-Item -LiteralPath $out -Recurse -Force }
New-Item -ItemType Directory -Force -Path (Join-Path $out "bin"), (Join-Path $out "addon"), (Join-Path $out "licenses") | Out-Null

Copy-Item -Path (Join-Path $repo "installer\*") -Destination $out
# Windows line endings for the files people open or run (the repository keeps LF).
foreach ($f in @("Install.bat", "README.txt")) {
    $p = Join-Path $out $f
    $text = [IO.File]::ReadAllText($p) -replace "`r?`n", "`r`n"
    [IO.File]::WriteAllText($p, $text, (New-Object System.Text.UTF8Encoding $false))
}
Copy-Item -LiteralPath (Join-Path $repo "addon\physically_based_sound") -Destination (Join-Path $out "addon") -Recurse
# The in-game tests are for tools/run-ingame-test.ps1 (which uses the repositorys addon), not for players:
# out go pbs/tests and the parts of pbs_init.lua between "-- <tests>" and "-- </tests>".
$lua = Join-Path $out "addon\physically_based_sound\lua"
Remove-Item -LiteralPath (Join-Path $lua "pbs\tests") -Recurse -Force
$init = Join-Path $lua "autorun\pbs_init.lua"
$text = [IO.File]::ReadAllText($init) -replace "(?ms)^[ \t]*-- <tests>.*?-- </tests>[^\n]*\n", ""
if ($text -match "pbs/tests|<tests>|</tests>") { throw "pbs_init.lua still names the tests after leaving them out" }
[IO.File]::WriteAllText($init, $text, (New-Object System.Text.UTF8Encoding $false))
$build = Join-Path $repo "module\build\$Config"
foreach ($f in @("gmcl_pbs_win64.dll", "pbs_baker.exe")) {
    $p = Join-Path $build $f
    if (-not (Test-Path -LiteralPath $p)) { throw "Missing $p (build the module first)" }
    Copy-Item -LiteralPath $p -Destination (Join-Path $out "bin")
}
Copy-Item -LiteralPath (Join-Path $repo "module\third_party\steamaudio\lib\windows-x64\phonon.dll") -Destination (Join-Path $out "bin")
Copy-Item -LiteralPath (Join-Path $repo "module\third_party\steamaudio\THIRDPARTY.md") -Destination (Join-Path $out "licenses\STEAMAUDIO-THIRDPARTY.md")
Copy-Item -LiteralPath (Join-Path $repo "module\third_party\miniaudio\LICENSE") -Destination (Join-Path $out "licenses\MINIAUDIO-LICENSE")
Set-Content -LiteralPath (Join-Path $out "version.txt") -Value $version -Encoding ascii

# Checksums of everything the installer copies.
$lines = New-Object System.Collections.Generic.List[string]
foreach ($file in Get-ChildItem -LiteralPath (Join-Path $out "bin"), (Join-Path $out "addon") -Recurse -File) {
    $relative = $file.FullName.Substring($out.Length + 1).Replace("\", "/")
    $lines.Add((Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash.ToLower() + "  " + $relative)
}
Set-Content -LiteralPath (Join-Path $out "SHA256SUMS.txt") -Value $lines -Encoding ascii

$zip = Join-Path $dist "$name.zip"
if (Test-Path -LiteralPath $zip) { Remove-Item -LiteralPath $zip -Force }
# Python's zipfile at deflate level 9 makes a smaller zip than Compress-Archive (19.9 against 20.1 MiB
# at beta8, and the owner's project chat takes at most 20 MiB), with forward-slash paths.
# Compress-Archive is the fallback when Python can't run.
$zipped = $false
$python = Get-Command python -ErrorAction SilentlyContinue
if ($python) {
    $zipCode = "import os, sys, zipfile`n" +
        "src, dst = sys.argv[1], sys.argv[2]`n" +
        "base = os.path.dirname(src)`n" +
        "with zipfile.ZipFile(dst, 'w', zipfile.ZIP_DEFLATED, compresslevel=9) as z:`n" +
        "    for root, dirs, files in os.walk(src):`n" +
        "        dirs.sort()`n" +
        "        for f in sorted(files):`n" +
        "            p = os.path.join(root, f)`n" +
        "            z.write(p, os.path.relpath(p, base).replace(os.sep, '/'))`n"
    & $python.Source -I -c $zipCode $out $zip
    $zipped = ($LASTEXITCODE -eq 0) -and (Test-Path -LiteralPath $zip)
    if (-not $zipped -and (Test-Path -LiteralPath $zip)) { Remove-Item -LiteralPath $zip -Force }
}
if (-not $zipped) { Compress-Archive -Path $out -DestinationPath $zip }
Write-Host "Release $version`: $out ($($lines.Count) files checked), $zip ($([math]::Round((Get-Item $zip).Length / 1MB, 1)) MB)"
