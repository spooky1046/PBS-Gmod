<#
.SYNOPSIS
  M1 acceptance test: load and unload gmcl_pbs_win64.dll across repeated map changes.

.DESCRIPTION
  Installs the dev build (tools/install-dev.ps1), writes data/pbs_test/m1.json, launches the
  64-bit client through Steam, lets the addon's test change map -MapChanges times, then
  collects data/pbs_test/m1_results.txt into reports/raw/<session>/.
  The test config is removed afterwards so normal play is untouched.
#>
param(
    [string]$GModRoot = "C:\Program Files (x86)\Steam\steamapps\common\GarrysMod",
    [int]$MapChanges = 20,
    [int]$ContextCycles = 100,
    [int]$TimeoutMinutes = 30,
    [string]$Session = ("m1_" + (Get-Date -Format "yyyyMMdd_HHmmss")),
    [switch]$NoWorkshop,
    [switch]$WithoutModule
)

$ErrorActionPreference = "Stop"
$repo = Resolve-Path (Join-Path $PSScriptRoot "..")
$gmod = Join-Path $GModRoot "garrysmod"
$testDir = Join-Path $gmod "data\pbs_test"

& (Join-Path $PSScriptRoot "install-dev.ps1") -GModRoot $GModRoot
if ($WithoutModule) {
    # Control run: same addon and test, but the DLL is absent, so only GMod itself changes maps.
    Remove-Item -LiteralPath (Join-Path $gmod "lua\bin\gmcl_pbs_win64.dll") -ErrorAction SilentlyContinue
}

New-Item -ItemType Directory -Force -Path $testDir | Out-Null
Remove-Item -LiteralPath (Join-Path $testDir "m1_results.txt"), (Join-Path $testDir "m1_state.json"), (Join-Path $testDir "m1_done.txt") -ErrorAction SilentlyContinue
[ordered]@{ mapChanges = $MapChanges; contextCycles = $ContextCycles; secondsPerMap = 12; maps = @("gm_construct", "gm_flatgrass") } |
    ConvertTo-Json | Set-Content -LiteralPath (Join-Path $testDir "m1.json") -Encoding ascii

$consoleLog = Join-Path $gmod "console.log"
Remove-Item -LiteralPath $consoleLog -ErrorAction SilentlyContinue
$steam = (Get-ItemProperty -Path "HKCU:\Software\Valve\Steam" -Name SteamExe -ErrorAction SilentlyContinue).SteamExe
if (-not $steam) { $steam = "C:\Program Files (x86)\Steam\steam.exe" }
$launchArgs = @("-applaunch", "4000", "-windowed", "-w", "1280", "-h", "720", "-novid", "-condebug", "-allowquit", "+maxplayers", "2", "+sv_lan", "1", "+map", "gm_flatgrass")
if ($NoWorkshop) { $launchArgs += "-noworkshop" }
Start-Process -FilePath $steam -ArgumentList $launchArgs | Out-Null

$done = Join-Path $testDir "m1_done.txt"
$deadline = (Get-Date).AddMinutes($TimeoutMinutes)
$seen = $false
$samples = New-Object System.Collections.Generic.List[string]
$samples.Add("time,private_mb")
while ((Get-Date) -lt $deadline -and -not (Test-Path -LiteralPath $done)) {
    Start-Sleep -Seconds 5
    $running = Get-Process -Name gmod -ErrorAction SilentlyContinue
    if ($running) {
        # gmod.exe also runs Chromium helper processes; the game is the one using the most memory.
        $main = $running | Sort-Object PrivateMemorySize64 -Descending | Select-Object -First 1
        $samples.Add(("{0},{1:F1}" -f [DateTimeOffset]::Now.ToUnixTimeSeconds(), ($main.PrivateMemorySize64 / 1MB)))
    }
    if ($running) { $seen = $true } elseif ($seen) { break }
}
$finished = Test-Path -LiteralPath $done
Start-Sleep -Seconds 5
Get-Process -Name gmod -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue

$out = Join-Path $repo ("reports\raw\" + $Session)
New-Item -ItemType Directory -Force -Path $out | Out-Null
foreach ($f in @("m1_results.txt", "m1_done.txt")) {
    $p = Join-Path $testDir $f
    if (Test-Path -LiteralPath $p) { Copy-Item -LiteralPath $p -Destination $out }
}
if (Test-Path -LiteralPath $consoleLog) { Copy-Item -LiteralPath $consoleLog -Destination $out }
$samples | Set-Content -LiteralPath (Join-Path $out "memory.csv") -Encoding ascii
if ($WithoutModule) { & (Join-Path $PSScriptRoot "install-dev.ps1") -GModRoot $GModRoot }
Remove-Item -LiteralPath (Join-Path $testDir "m1.json") -ErrorAction SilentlyContinue

Write-Host ("Finished: {0}. Results in {1}" -f $finished, $out)
