<#
.SYNOPSIS
  Runs a script block with GWater2's module set aside, and always puts it back.

.DESCRIPTION
  Test helper (round 10: map loads crashed in amd_ags_x64.dll, which NVIDIA Flex loads for
  GWater2). Renames garrysmod/lua/bin/gmcl_gwater2_win64.dll to *.pbs-test-off, so GWater2
  doesn't load (it checks util.IsBinaryModuleInstalled), runs the block, then renames it back,
  also when the block fails. If the game was left open, it waits for it to close first.
#>
param([Parameter(Mandatory = $true)][scriptblock]$Run)

$ErrorActionPreference = "Stop"
$bin = "C:\Program Files (x86)\Steam\steamapps\common\GarrysMod\garrysmod\lua\bin"
$dll = Join-Path $bin "gmcl_gwater2_win64.dll"
$off = "$dll.pbs-test-off"
if (Test-Path -LiteralPath $off) { throw "$off already exists: put it back by hand first." }
if (Get-Process gmod -ErrorAction SilentlyContinue) { throw "Close Garry's Mod first." }
Rename-Item -LiteralPath $dll -NewName (Split-Path $off -Leaf)
try {
    & $Run
}
finally {
    $deadline = (Get-Date).AddMinutes(2)
    while ((Get-Process gmod -ErrorAction SilentlyContinue) -and (Get-Date) -lt $deadline) { Start-Sleep -Seconds 2 }
    Rename-Item -LiteralPath $off -NewName (Split-Path $dll -Leaf)
    Write-Host ("GWater2's module is back: {0}" -f (Test-Path -LiteralPath $dll))
}
