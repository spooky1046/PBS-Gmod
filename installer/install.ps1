<#
.SYNOPSIS
  Installs Physically Based Sound (PBS) into Garry's Mod.

.DESCRIPTION
  Full       the addon and the module: for whoever hosts the game (or plays alone).
  ModuleOnly only the module (three files in garrysmod/lua/bin): for friends who join a host
             that has the full install; the server sends them the addon's Lua.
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

function Say($text, $color = "Gray") { Write-Host $text -ForegroundColor $color }
function Pause() { if (-not $NoPause) { Read-Host "Press Enter to close" | Out-Null } }
function Fail($text) { Say $text "Red"; Say ""; Pause; exit 1 }

# Garry's Mod: the folder given, else every Steam library.
function Find-GMod {
    $candidates = New-Object System.Collections.Generic.List[string]
    $steam = (Get-ItemProperty -Path "HKCU:\Software\Valve\Steam" -Name SteamPath -ErrorAction SilentlyContinue).SteamPath
    if ($steam) {
        $steam = $steam -replace "/", "\"
        $candidates.Add($steam)
        $vdf = Join-Path $steam "steamapps\libraryfolders.vdf"
        if (Test-Path -LiteralPath $vdf) {
            foreach ($m in [regex]::Matches((Get-Content -LiteralPath $vdf -Raw), '"path"\s+"([^"]+)"')) { $candidates.Add(($m.Groups[1].Value -replace "\\\\", "\")) }
        }
    }
    $candidates.Add("C:\Program Files (x86)\Steam")
    foreach ($lib in $candidates | Select-Object -Unique) {
        $root = Join-Path $lib "steamapps\common\GarrysMod"
        if (Test-Path -LiteralPath (Join-Path $root "garrysmod")) { return $root }
    }
    return $null
}

Say "Physically Based Sound $(Get-Content -LiteralPath (Join-Path $here 'version.txt') -ErrorAction SilentlyContinue)" "Cyan"
Say ""

if (-not $GModRoot) { $GModRoot = Find-GMod }
if (-not $GModRoot) {
    $GModRoot = Read-Host "Garry's Mod wasn't found in your Steam libraries. Paste its folder (the one with gmod.exe)"
}
if (-not (Test-Path -LiteralPath (Join-Path $GModRoot "garrysmod"))) { Fail "That isn't a Garry's Mod folder: $GModRoot" }
$gmod = Join-Path $GModRoot "garrysmod"
$bin = Join-Path $gmod "lua\bin"
$addon = Join-Path $gmod "addons\$addonName"
Say "Garry's Mod: $GModRoot"

if (-not $Mode) {
    Say ""
    Say "  1  Full install (you host games or play alone)"
    Say "  2  Module only (you join a friend who has the full install)"
    Say "  3  Uninstall"
    Say ""
    switch (Read-Host "Choose 1, 2 or 3") {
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
    Say "Your PBS settings and saved map data stay in garrysmod\data\pbs; delete that folder too if you want them gone." "DarkGray"
    Say "Uninstalled." "Green"
    Pause
    exit 0
}

# The 64-bit client: PBS's module is 64-bit only.
if (-not (Test-Path -LiteralPath (Join-Path $GModRoot "bin\win64\gmod.exe"))) {
    Say "Warning: the 64-bit Garry's Mod client isn't installed here. PBS only runs in it; the game plays with normal sound otherwise." "Yellow"
    Say "In Steam, start Garry's Mod with its 64-bit option (Play > choose the 64-bit version, or the launch options)." "Yellow"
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
    if ((Get-FileHash -LiteralPath $target -Algorithm SHA256).Hash.ToLower() -ne $want) { Fail "Copying $relative failed (the copy doesn't match). Is the disk full?" }
}

New-Item -ItemType Directory -Force -Path $bin | Out-Null
foreach ($f in $moduleFiles) { Check-Copy (Join-Path $here "bin\$f") (Join-Path $bin $f) "bin/$f" }
Say "Installed the module into garrysmod\lua\bin." "Green"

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
Say "Done. Start Garry's Mod (64-bit) and press F10 in game for the settings." "Cyan"
Pause
