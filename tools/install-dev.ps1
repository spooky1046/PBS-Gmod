<#
.SYNOPSIS
  Development install of PBS into the local Garry's Mod.

.DESCRIPTION
  - Links addon/physically_based_sound into garrysmod/addons (directory junction, no copy).
  - Copies gmcl_pbs_win64.dll, Steam Audio's phonon.dll and pbs_baker.exe into garrysmod/lua/bin
    (GMod only loads binary modules from there).
  -Uninstall removes both. GMod must be closed, since it locks loaded DLLs.
#>
param(
    [string]$GModRoot = "C:\Program Files (x86)\Steam\steamapps\common\GarrysMod",
    [ValidateSet("Release", "Debug", "RelWithDebInfo")]
    [string]$Config = "RelWithDebInfo",
    [switch]$Uninstall
)

$ErrorActionPreference = "Stop"
$repo = Resolve-Path (Join-Path $PSScriptRoot "..")
$gmod = Join-Path $GModRoot "garrysmod"
$bin = Join-Path $gmod "lua\bin"
$link = Join-Path $gmod "addons\physically_based_sound"
$addonSource = Join-Path $repo "addon\physically_based_sound"
$files = @("gmcl_pbs_win64.dll", "phonon.dll", "pbs_baker.exe")

# Chromium helper processes (gmod.exe --type=...) can outlive a game that was ended; they do
# not hold the DLLs, so end them instead of refusing to install.
foreach ($proc in Get-CimInstance Win32_Process -Filter "Name='gmod.exe' OR Name='hl2.exe'") {
    if ($proc.CommandLine -match "--type=") { Stop-Process -Id $proc.ProcessId -Force -ErrorAction SilentlyContinue }
}
Start-Sleep -Milliseconds 500
if (Get-Process -Name gmod, hl2 -ErrorAction SilentlyContinue) { throw "Close Garry's Mod first (it locks loaded DLLs)." }

if ($Uninstall) {
    if (Test-Path -LiteralPath $link) { (Get-Item -LiteralPath $link -Force).Delete() }
    foreach ($f in $files) { Remove-Item -LiteralPath (Join-Path $bin $f) -ErrorAction SilentlyContinue }
    Write-Host "PBS removed from $gmod"
    return
}

if (-not (Test-Path -LiteralPath $link)) {
    New-Item -ItemType Junction -Path $link -Target $addonSource | Out-Null
    Write-Host "Linked $link -> $addonSource"
}

New-Item -ItemType Directory -Force -Path $bin | Out-Null
$dll = Join-Path $repo "module\build\$Config\gmcl_pbs_win64.dll"
$phonon = Join-Path $repo "module\third_party\steamaudio\lib\windows-x64\phonon.dll"
$baker = Join-Path $repo "module\build\$Config\pbs_baker.exe"
foreach ($src in @($dll, $phonon, $baker)) {
    if (-not (Test-Path -LiteralPath $src)) { throw "Missing $src (build the module / run fetch-deps first)." }
    Copy-Item -LiteralPath $src -Destination $bin -Force
}
Write-Host "Installed $($files -join ', ') into $bin"
