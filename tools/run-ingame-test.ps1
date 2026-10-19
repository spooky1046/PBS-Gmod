<#
.SYNOPSIS
  Runs one of the addon's in-game tests (pbs/tests/*_<name>_test.lua) and collects results.

.DESCRIPTION
  Installs the dev build, writes data/pbs_test/<name>.json from -Config, launches the 64-bit
  client through Steam as a 2-slot listen server, waits for data/pbs_test/<name>_done.txt
  (the test quits the game itself), samples the game's memory every 5 s, and copies
  <name>_results.txt, console.log and memory.csv to reports/raw/<session>/. The test config is
  removed afterwards so normal play is untouched.

  -AfterDone says what happens once the test reports done:
    kill        (default) close the game;
    watch-alive the game should keep running (e.g. back in the menu after a disconnect):
                wait 15 s, record whether it is still running and responding, then close it;
    watch-exit  the game should quit by itself (e.g. the test ran "quit"): wait up to 30 s.
  Crash dumps GMod writes during the run (GarrysMod\crashes) are listed in lifecycle.txt.
#>
param(
    [Parameter(Mandatory = $true)][string]$Name,
    [hashtable]$Config = @{},
    [string]$Map = "gm_construct",
    [string]$GModRoot = "C:\Program Files (x86)\Steam\steamapps\common\GarrysMod",
    [int]$TimeoutMinutes = 20,
    [string]$Session = "",
    [switch]$NoWorkshop,
    [string[]]$ExtraArgs = @(),
    # Run with whatever is installed now (tests of an install made some other way).
    [switch]$NoInstall,
    [ValidateSet("kill", "watch-alive", "watch-exit")][string]$AfterDone = "kill"
)

$ErrorActionPreference = "Stop"
if (-not $Session) { $Session = $Name + "_" + (Get-Date -Format "yyyyMMdd_HHmmss") }
$repo = Resolve-Path (Join-Path $PSScriptRoot "..")
$gmod = Join-Path $GModRoot "garrysmod"
$testDir = Join-Path $gmod "data\pbs_test"

if (-not $NoInstall) { & (Join-Path $PSScriptRoot "install-dev.ps1") -GModRoot $GModRoot }

New-Item -ItemType Directory -Force -Path $testDir | Out-Null
foreach ($f in @("$Name.json", "${Name}_results.txt", "${Name}_done.txt", "${Name}_state.json")) { Remove-Item -LiteralPath (Join-Path $testDir $f) -ErrorAction SilentlyContinue }
$started = Get-Date
$Config | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath (Join-Path $testDir "$Name.json") -Encoding ascii

$consoleLog = Join-Path $gmod "console.log"
Remove-Item -LiteralPath $consoleLog -ErrorAction SilentlyContinue
$steam = (Get-ItemProperty -Path "HKCU:\Software\Valve\Steam" -Name SteamExe -ErrorAction SilentlyContinue).SteamExe
if (-not $steam) { $steam = "C:\Program Files (x86)\Steam\steam.exe" }
$launchArgs = @("-applaunch", "4000", "-windowed", "-w", "1280", "-h", "720", "-novid", "-condebug", "-allowquit", "+maxplayers", "2", "+sv_lan", "1", "+map", $Map)
if ($NoWorkshop) { $launchArgs += "-noworkshop" }
$launchArgs += $ExtraArgs
Start-Process -FilePath $steam -ArgumentList $launchArgs | Out-Null

$done = Join-Path $testDir "${Name}_done.txt"
$deadline = (Get-Date).AddMinutes($TimeoutMinutes)
$seen = $false
$samples = New-Object System.Collections.Generic.List[string]
$samples.Add("time,private_mb")
while ((Get-Date) -lt $deadline -and -not (Test-Path -LiteralPath $done)) {
    Start-Sleep -Seconds 5
    $running = Get-Process -Name gmod -ErrorAction SilentlyContinue
    if ($running) {
        $seen = $true
        $main = $running | Sort-Object PrivateMemorySize64 -Descending | Select-Object -First 1
        $samples.Add(("{0},{1:F1}" -f [DateTimeOffset]::Now.ToUnixTimeSeconds(), ($main.PrivateMemorySize64 / 1MB)))
    } elseif ($seen) { break }
}
$finished = Test-Path -LiteralPath $done
$lifecycle = New-Object System.Collections.Generic.List[string]
$lifecycle.Add("finished: $finished")
if ($finished -and $AfterDone -eq "watch-alive") {
    Start-Sleep -Seconds 15
    $p = Get-Process -Name gmod -ErrorAction SilentlyContinue | Sort-Object PrivateMemorySize64 -Descending | Select-Object -First 1
    $lifecycle.Add(("alive after 15 s: {0}" -f [bool]$p))
    if ($p) { $lifecycle.Add(("responding: {0}" -f $p.Responding)) }
} elseif ($finished -and $AfterDone -eq "watch-exit") {
    $exitDeadline = (Get-Date).AddSeconds(30)
    while ((Get-Date) -lt $exitDeadline -and (Get-Process -Name gmod -ErrorAction SilentlyContinue | Where-Object { $_.MainWindowHandle -ne 0 })) { Start-Sleep -Seconds 1 }
    $left = Get-Process -Name gmod -ErrorAction SilentlyContinue | Where-Object { $_.MainWindowHandle -ne 0 }
    $lifecycle.Add(("exited by itself within 30 s: {0} ({1:F0} s after done)" -f (-not $left), ((Get-Date) - (Get-Item -LiteralPath $done).LastWriteTime).TotalSeconds))
} else {
    Start-Sleep -Seconds 5
}
Get-Process -Name gmod -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
$crashDir = Join-Path $GModRoot "crashes"
$dumps = @(Get-ChildItem -LiteralPath $crashDir -ErrorAction SilentlyContinue | Where-Object { $_.LastWriteTime -gt $started })
$lifecycle.Add(("crash files written during the run: {0}" -f $dumps.Count))
foreach ($d in $dumps) { $lifecycle.Add("  " + $d.Name) }

$out = Join-Path $repo ("reports\raw\" + $Session)
New-Item -ItemType Directory -Force -Path $out | Out-Null
foreach ($f in @("${Name}_results.txt", "${Name}_done.txt")) {
    $p = Join-Path $testDir $f
    if (Test-Path -LiteralPath $p) { Copy-Item -LiteralPath $p -Destination $out }
}
if (Test-Path -LiteralPath $consoleLog) { Copy-Item -LiteralPath $consoleLog -Destination $out }
$samples | Set-Content -LiteralPath (Join-Path $out "memory.csv") -Encoding ascii
$lifecycle | Set-Content -LiteralPath (Join-Path $out "lifecycle.txt") -Encoding ascii
foreach ($d in $dumps) { Copy-Item -LiteralPath $d.FullName -Destination $out }
Remove-Item -LiteralPath (Join-Path $testDir "$Name.json") -ErrorAction SilentlyContinue

Write-Host ("Finished: {0}. Results in {1}" -f $finished, $out)
