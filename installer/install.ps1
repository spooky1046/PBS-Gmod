<#
.SYNOPSIS
  Installs Physically Based Sound (PBS) into Garry's Mod.

.DESCRIPTION
  Full       the addon and the module: for whoever hosts the game (or plays alone).
  ModuleOnly only the module (three files in garrysmod/lua/bin): for friends who join a host
             that has the full install; the server sends them the addon's Lua. An addon
             already installed here is updated too, so the two always come from one release.
  Uninstall  removes both.

  It finds Garry's Mod in your Steam libraries, refuses to run while the game is open (it locks
  the module), checks that the 64-bit client is there (PBS only runs in it), and checks every
  copied file against the release's checksums. Nothing else in your game is changed.
#>
param(
    [ValidateSet("", "Full", "ModuleOnly", "Uninstall")][string]$Mode = "",
    [string]$GModRoot = "",
    [switch]$NoPause   # for scripted runs: never wait for Enter
)

$ErrorActionPreference = "Stop"
$here = $PSScriptRoot
$moduleFiles = @("gmcl_pbs_win64.dll", "phonon.dll", "pbs_baker.exe")
$addonName = "physically_based_sound"

# Everything shown is also written to install_log.txt next to this file (or in TEMP), so a
# friend can send it when something goes wrong.
$logPath = Join-Path $here "install_log.txt"
try { Start-Transcript -LiteralPath $logPath -Force | Out-Null }
catch { $logPath = Join-Path $env:TEMP "pbs_install_log.txt"; try { Start-Transcript -LiteralPath $logPath -Force | Out-Null } catch { $logPath = $null } }

function Say($text, $color = "Gray") { Write-Host $text -ForegroundColor $color }
function Pause() { if (-not $NoPause) { Read-Host "Press Enter to close" | Out-Null } }
# Exit code 3: the reason was shown and the window waited (Install.bat explains any other code).
function Fail($text) {
    Say $text "Red"
    if ($logPath) { Say "(This is also in $logPath)" "DarkGray" }
    Say ""
    try { Stop-Transcript | Out-Null } catch {}
    Pause
    exit 3
}
# Anything unexpected: say what and where, and keep the window open.
trap {
    Fail ("Something went wrong: " + $_.Exception.Message + "`n  at line " + $_.InvocationInfo.ScriptLineNumber + ": " + $_.InvocationInfo.Line.Trim())
}

# Garry's Mod: the folder given, else the Steam library the game is installed in (Steam keeps
# appmanifest_4000.acf there). A library can still hold an old garrysmod folder after the game
# was moved or uninstalled (Steam leaves data, cfg and cache behind), so that comes last.
function Find-GMod {
    $libraries = New-Object System.Collections.Generic.List[string]
    $steam = (Get-ItemProperty -Path "HKCU:\Software\Valve\Steam" -Name SteamPath -ErrorAction SilentlyContinue).SteamPath
    if ($steam) {
        $steam = $steam -replace "/", "\"
        $libraries.Add($steam)
        $vdf = Join-Path $steam "steamapps\libraryfolders.vdf"
        if (Test-Path -LiteralPath $vdf) {
            foreach ($m in [regex]::Matches((Get-Content -LiteralPath $vdf -Raw), '"path"\s+"([^"]+)"')) { $libraries.Add(($m.Groups[1].Value -replace "\\\\", "\")) }
        }
    }
    $libraries.Add("C:\Program Files (x86)\Steam")
    $libraries = @($libraries | ForEach-Object { $_.TrimEnd("\") } | Select-Object -Unique)
    foreach ($test in @(
        { param($lib, $root) (Test-Path -LiteralPath (Join-Path $lib "steamapps\appmanifest_4000.acf")) -and (Test-Path -LiteralPath (Join-Path $root "garrysmod")) },
        { param($lib, $root) (Test-Path -LiteralPath (Join-Path $root "bin\win64\gmod.exe")) -or (Test-Path -LiteralPath (Join-Path $root "gmod.exe")) -or (Test-Path -LiteralPath (Join-Path $root "hl2.exe")) },
        { param($lib, $root) Test-Path -LiteralPath (Join-Path $root "garrysmod") })) {
        foreach ($lib in $libraries) {
            $root = Join-Path $lib "steamapps\common\GarrysMod"
            if (& $test $lib $root) { return $root }
        }
    }
    return $null
}

$version = "$(Get-Content -LiteralPath (Join-Path $here 'version.txt') -ErrorAction SilentlyContinue)".Trim()
Say "Physically Based Sound $version" "Cyan"
Say ""
if (-not (Test-Path -LiteralPath (Join-Path $here "SHA256SUMS.txt"))) { Fail "The installer's files aren't all here. Extract the whole zip first, then run Install.bat from the extracted folder." }

if (-not $GModRoot) { $GModRoot = Find-GMod }
if (-not $GModRoot) {
    $GModRoot = Read-Host "Garry's Mod wasn't found in your Steam libraries. Paste its folder (the one with gmod.exe)"
}
$GModRoot = $GModRoot.Trim().Trim('"').TrimEnd("\")   # "Copy as path" adds quotes
if (-not (Test-Path -LiteralPath (Join-Path $GModRoot "garrysmod"))) { Fail "That isn't a Garry's Mod folder: $GModRoot" }
$gmod = Join-Path $GModRoot "garrysmod"
$bin = Join-Path $gmod "lua\bin"
$addon = Join-Path $gmod "addons\$addonName"
Say "Garry's Mod: $GModRoot"
# What's there now (the addon says its version; the module alone doesn't, without loading it).
$installedAddon = $null
$initFile = Join-Path $addon "lua\autorun\pbs_init.lua"
if ((Test-Path -LiteralPath $initFile) -and ((Get-Content -LiteralPath $initFile -Raw) -match 'PBS\.VERSION\s*=\s*"([^"]+)"')) { $installedAddon = $matches[1] }
if ($installedAddon) { Say "Installed now: $installedAddon (full install)" }
elseif (Test-Path -LiteralPath (Join-Path $bin "gmcl_pbs_win64.dll")) { Say "Installed now: the module only" }

if (-not $Mode) {
    Say ""
    Say "  1  Full install (you host games or play alone)"
    Say "  2  Module only (you join a friend who has the full install)"
    Say "  3  Uninstall"
    Say ""
    switch ((Read-Host "Choose 1, 2 or 3").Trim()) {
        "1" { $Mode = "Full" }
        "2" { $Mode = "ModuleOnly" }
        "3" { $Mode = "Uninstall" }
        default { Fail "Nothing done." }
    }
}

# The game locks the module while it runs. Its leftover browser helpers don't.
foreach ($proc in Get-CimInstance Win32_Process -Filter "Name='gmod.exe' OR Name='hl2.exe'" -ErrorAction SilentlyContinue) {
    if ($proc.CommandLine -notmatch "--type=") { Fail "Close Garry's Mod first, then run this again." }
}

if ($Mode -eq "Uninstall") {
    if (Test-Path -LiteralPath $addon) { Remove-Item -LiteralPath $addon -Recurse -Force; Say "Removed the addon." }
    foreach ($f in $moduleFiles) {
        $p = Join-Path $bin $f
        if (Test-Path -LiteralPath $p) { Remove-Item -LiteralPath $p -Force; Say "Removed lua\bin\$f." }
    }
    Say "Your saved map data stays in garrysmod\data\pbs; delete that folder too if you want it gone. Your PBS settings stay with the game's own." "DarkGray"
    Say "Uninstalled." "Green"
    try { Stop-Transcript | Out-Null } catch {}
    Pause
    exit 0
}

# The 64-bit client: PBS's module is 64-bit only.
if (-not (Test-Path -LiteralPath (Join-Path $GModRoot "bin\win64\gmod.exe"))) {
    Say "Warning: the 64-bit Garry's Mod isn't installed here. PBS only runs in it; the game plays with normal sound otherwise." "Yellow"
    Say "Let Steam update Garry's Mod, then start it with its 64-bit option." "Yellow"
}

# Every file in the release is checked against SHA256SUMS.txt before and after copying.
$sums = @{}
foreach ($line in Get-Content -LiteralPath (Join-Path $here "SHA256SUMS.txt")) {
    if ($line -match "^([0-9a-f]{64})\s+(.+)$") { $sums[$matches[2]] = $matches[1] }
}
function Check-Copy($source, $target, $relative) {
    $want = $sums[$relative]
    if (-not $want) { Fail "The release is incomplete ($relative isn't listed). Download it again." }
    if ((Get-FileHash -LiteralPath $source -Algorithm SHA256).Hash.ToLower() -ne $want) { Fail "$relative is damaged in the download. Download the release again." }
    New-Item -ItemType Directory -Force -Path (Split-Path $target) | Out-Null
    Copy-Item -LiteralPath $source -Destination $target -Force
    # Downloaded files carry Windows' "from the internet" mark; the installed ones don't need it.
    Unblock-File -LiteralPath $target -ErrorAction SilentlyContinue
    if ((Get-FileHash -LiteralPath $target -Algorithm SHA256).Hash.ToLower() -ne $want) { Fail "Copying $relative failed (the copy doesn't match). Is the disk full?" }
}

New-Item -ItemType Directory -Force -Path $bin | Out-Null
foreach ($f in $moduleFiles) { Check-Copy (Join-Path $here "bin\$f") (Join-Path $bin $f) "bin/$f" }
Say "Installed the module into garrysmod\lua\bin." "Green"

# The module and the addon must come from one release: an addon already here is updated too.
if ($Mode -eq "ModuleOnly" -and (Test-Path -LiteralPath $addon)) {
    Say "The full install was here before: updating its addon too, so both match."
    $Mode = "Full"
}

if ($Mode -eq "Full") {
    # A development install is a link to a work folder: replace it, never delete through it.
    if (Test-Path -LiteralPath $addon) {
        $item = Get-Item -LiteralPath $addon -Force
        if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) { $item.Delete() } else { Remove-Item -LiteralPath $addon -Recurse -Force }
    }
    $source = Join-Path $here "addon\$addonName"
    $count = 0
    foreach ($file in Get-ChildItem -LiteralPath $source -Recurse -File) {
        $relative = "addon/$addonName/" + $file.FullName.Substring($source.Length + 1).Replace("\", "/")
        Check-Copy $file.FullName (Join-Path $addon $file.FullName.Substring($source.Length + 1)) $relative
        $count++
    }
    Say "Installed the addon ($count files) into garrysmod\addons\$addonName." "Green"
}

Say ""
Say "Done: PBS $version. Start Garry's Mod (64-bit); F10 in game opens the settings." "Cyan"
if ($Mode -eq "ModuleOnly") {
    Say "Module only: PBS runs when you join a game hosted by someone with the full install. On your own, the game sounds as before." "Cyan"
}
Say "Playing together: everyone needs this same release. The host needs the full install." "DarkGray"
try { Stop-Transcript | Out-Null } catch {}
Pause
exit 0
