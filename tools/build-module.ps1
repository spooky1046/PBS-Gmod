<#
.SYNOPSIS
  Configures and builds module/ (gmcl_pbs_win64.dll) with the Visual Studio 2022 toolchain.

.DESCRIPTION
  Finds Visual Studio (or Build Tools) with vswhere, uses the CMake that ships with it, and
  builds into module/build. Output: module/build/<Config>/gmcl_pbs_win64.dll
#>
param(
    [ValidateSet("Release", "Debug", "RelWithDebInfo")]
    [string]$Config = "RelWithDebInfo",
    [switch]$Clean,
    # Another build folder (e.g. while an in-game test uses module/build).
    [string]$BuildDir = "build"
)

$ErrorActionPreference = "Stop"
$repo = Resolve-Path (Join-Path $PSScriptRoot "..")
$source = Join-Path $repo "module"
$build = Join-Path $source $BuildDir

$vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $vswhere)) { throw "vswhere not found: install Visual Studio 2022 Build Tools first." }
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw "No Visual Studio installation with the C++ x64 tools was found." }

$cmake = Join-Path $vs "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
if (-not (Test-Path $cmake)) {
    $cmake = (Get-Command cmake -ErrorAction SilentlyContinue).Source
    if (-not $cmake) { throw "CMake not found (neither bundled with Visual Studio nor on PATH)." }
}

if ($Clean -and (Test-Path $build)) { Remove-Item -Recurse -Force $build }

& $cmake -S $source -B $build -G "Visual Studio 17 2022" -A x64
if ($LASTEXITCODE -ne 0) { throw "CMake configure failed." }
& $cmake --build $build --config $Config --parallel
if ($LASTEXITCODE -ne 0) { throw "Build failed." }

$dll = Join-Path $build "$Config\gmcl_pbs_win64.dll"
if (-not (Test-Path $dll)) { throw "Build finished but $dll is missing." }
Write-Host "Built $dll"
