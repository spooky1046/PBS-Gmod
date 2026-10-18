<#
.SYNOPSIS
  Builds the offline tests with AddressSanitizer into module/build-asan and can run one.

.DESCRIPTION
  AddressSanitizer stops a program at the first bad memory access (use after free, writing past
  a buffer) with the line that did it. Used to hunt heap corruption that only shows up later in
  the game (map-change crashes, 2026-10-18). Example:
    tools/build-asan.ps1 -Run "life", "C:/Program Files (x86)/Steam/steamapps/common/GarrysMod/garrysmod/maps/gm_construct.bsp", "4", "20"
#>
param(
    [string]$Target = "pbs_soundmap_tests",
    [string[]]$Run
)

$ErrorActionPreference = "Stop"
$repo = Resolve-Path (Join-Path $PSScriptRoot "..")
$source = Join-Path $repo "module"
$build = Join-Path $source "build-asan"

$vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw "No Visual Studio installation with the C++ x64 tools was found." }
$cmake = Join-Path $vs "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"

$flags = "/DWIN32 /D_WINDOWS /GR /EHsc /fsanitize=address"
& $cmake -S $source -B $build -G "Visual Studio 17 2022" -A x64 `
    "-DCMAKE_CXX_FLAGS=$flags" "-DCMAKE_C_FLAGS=/DWIN32 /D_WINDOWS /fsanitize=address" `
    "-DCMAKE_EXE_LINKER_FLAGS_RELWITHDEBINFO=/debug /INCREMENTAL:NO" "-DCMAKE_SHARED_LINKER_FLAGS_RELWITHDEBINFO=/debug /INCREMENTAL:NO"
if ($LASTEXITCODE -ne 0) { throw "CMake configure failed." }
& $cmake --build $build --config RelWithDebInfo --target $Target --parallel
if ($LASTEXITCODE -ne 0) { throw "Build failed." }

$exe = Join-Path $build "RelWithDebInfo\$Target.exe"
Write-Host "Built $exe"
if ($Run) {
    # The sanitizer's runtime DLL sits with the compiler.
    $msvc = Get-ChildItem (Join-Path $vs "VC\Tools\MSVC") -Directory | Sort-Object Name -Descending | Select-Object -First 1
    $env:PATH = (Join-Path $msvc.FullName "bin\Hostx64\x64") + ";" + $env:PATH
    $env:ASAN_OPTIONS = "halt_on_error=1:detect_stack_use_after_return=0"
    & $exe @Run
    exit $LASTEXITCODE
}
