<#
.SYNOPSIS
  Runs the PBS sound coverage audit (milestone M0) in Garry's Mod and collects the logs.

.DESCRIPTION
  1. Links audit/pbs_audit into garrysmod/addons as a directory junction (no copy).
  2. Enables the audit and writes data/pbs_audit/autorun.json with the scenario list.
  3. Launches the 64-bit client as a 2-player listen server (so prediction and bots behave
     like a real peer-to-peer game), with -condebug so console.log can be cross-checked.
  4. Waits for the "done" marker (or the timeout), closes the game, and copies logs to
     reports/raw/<session>/.

  -Disable removes the enable flag so normal play sessions are untouched.
#>
param(
    [string]$GModRoot = "C:\Program Files (x86)\Steam\steamapps\common\GarrysMod",
    [string]$Map = "gm_construct",
    [string[]]$Scenarios = @("idle", "soundplay", "csoundpatch", "steps", "speech", "impacts", "explosions", "combine", "footsteps", "weapons_local", "weapons_bot", "stress", "maptransition", "idle"),
    [int]$PerBase = 3,
    [int]$StressSeconds = 30,
    [int]$TimeoutMinutes = 25,
    [string]$Session = ("m0_" + (Get-Date -Format "yyyyMMdd_HHmmss")),
    [string[]]$ExtraArgs = @(),
    [int]$StressNpcs = 12,
    [double]$StressExplosionInterval = 0.3,
    [switch]$Direct,
    [switch]$NoLaunch,
    [switch]$Disable
)

$ErrorActionPreference = "Stop"
$repo = Resolve-Path (Join-Path $PSScriptRoot "..\..")
$gmod = Join-Path $GModRoot "garrysmod"
$dataDir = Join-Path $gmod "data\pbs_audit"
$enableFlag = Join-Path $dataDir "enable.txt"

if ($Disable) {
    Remove-Item -LiteralPath $enableFlag -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath (Join-Path $dataDir "autorun.json") -ErrorAction SilentlyContinue
    Write-Host "Audit disabled (logs are kept in $dataDir)."
    return
}

# 1. Link the addon.
$link = Join-Path $gmod "addons\pbs_audit"
$source = Join-Path $repo "audit\pbs_audit"
if (Test-Path -LiteralPath $link) {
    $item = Get-Item -LiteralPath $link -Force
    if ($item.LinkType -ne "Junction" -or $item.Target -notcontains $source) {
        throw "$link exists and is not a junction to $source. Remove it by hand first."
    }
} else {
    New-Item -ItemType Junction -Path $link -Target $source | Out-Null
    Write-Host "Linked $link -> $source"
}

# 2. Enable and configure.
New-Item -ItemType Directory -Force -Path $dataDir | Out-Null
Set-Content -LiteralPath $enableFlag -Value "enabled by run-audit.ps1" -Encoding ascii
$config = [ordered]@{
    session       = $Session
    scenarios     = $Scenarios
    perBase       = $PerBase
    stressSeconds = $StressSeconds
    stressNpcs    = $StressNpcs
    stressExplosionInterval = $StressExplosionInterval
    delay         = 15
    quit          = $true
}
$config | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath (Join-Path $dataDir "autorun.json") -Encoding ascii
Write-Host "Session $Session, scenarios: $($Scenarios -join ', ')"

if ($NoLaunch) { return }

# 3. Launch the 64-bit client as a listen server. Through Steam by default: launching
#    gmod.exe directly skips the Steam workshop subscription query, so no workshop addons
#    mount ("Failed to CreateQueryUserUGCRequest").
$exe = Join-Path $GModRoot "bin\win64\gmod.exe"
if (-not (Test-Path -LiteralPath $exe)) { throw "64-bit client not found at $exe" }
$consoleLog = Join-Path $gmod "console.log"
Remove-Item -LiteralPath $consoleLog -ErrorAction SilentlyContinue

$launchArgs = @("-windowed", "-w", "1280", "-h", "720", "-novid", "-condebug", "-allowquit",
          "+maxplayers", "2", "+sv_lan", "1", "+sv_cheats", "1", "+snd_showstart", "1", "+map", $Map) + $ExtraArgs
if ($Direct) {
    Write-Host "Launching directly: $exe $($launchArgs -join ' ')"
    Start-Process -FilePath $exe -ArgumentList (@("-game", "garrysmod") + $launchArgs) -WorkingDirectory $GModRoot | Out-Null
} else {
    $steam = (Get-ItemProperty -Path "HKCU:\Software\Valve\Steam" -Name SteamExe -ErrorAction SilentlyContinue).SteamExe
    if (-not $steam) { $steam = "C:\Program Files (x86)\Steam\steam.exe" }
    Write-Host "Launching via Steam: -applaunch 4000 $($launchArgs -join ' ')"
    Start-Process -FilePath $steam -ArgumentList (@("-applaunch", "4000") + $launchArgs) | Out-Null
}

# Wait for the game process (Steam may show its launch-option dialog first).
$gameNames = @("gmod", "hl2")
$started = $false
$startDeadline = (Get-Date).AddMinutes(3)
while ((Get-Date) -lt $startDeadline) {
    $p = Get-Process -Name $gameNames -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($p) { $started = $true; Write-Host ("Game process: {0} ({1})" -f $p.Path, $p.Id); break }
    Start-Sleep -Seconds 2
}
if (-not $started) { throw "The game did not start within 3 minutes (a Steam launch dialog may be waiting)." }

# 4. Wait for the done marker.
$done = Join-Path $dataDir ($Session + "_done.txt")
$deadline = (Get-Date).AddMinutes($TimeoutMinutes)
while ((Get-Date) -lt $deadline -and -not (Test-Path -LiteralPath $done)) {
    Start-Sleep -Seconds 5
    if (-not (Get-Process -Name $gameNames -ErrorAction SilentlyContinue)) { break }
}
$finished = Test-Path -LiteralPath $done
Start-Sleep -Seconds 5
Get-Process -Name $gameNames -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue

# Collect logs.
$out = Join-Path $repo ("reports\raw\" + $Session)
New-Item -ItemType Directory -Force -Path $out | Out-Null
Get-ChildItem -LiteralPath $dataDir -Filter ($Session + "*") | Copy-Item -Destination $out
if (Test-Path -LiteralPath (Join-Path $dataDir "shots")) {
    Get-ChildItem -LiteralPath (Join-Path $dataDir "shots") -Filter ($Session + "*") | Copy-Item -Destination $out
}
if (Test-Path -LiteralPath $consoleLog) { Copy-Item -LiteralPath $consoleLog -Destination $out }

Write-Host ("Finished: {0}. Logs in {1}" -f $finished, $out)

# Switch the audit off again so normal play sessions are untouched.
Remove-Item -LiteralPath $enableFlag -ErrorAction SilentlyContinue
Remove-Item -LiteralPath (Join-Path $dataDir "autorun.json") -ErrorAction SilentlyContinue
Write-Host "Audit switched off."
