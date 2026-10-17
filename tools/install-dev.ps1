<#
.SYNOPSIS
  Development install of PBS into the local Garry's Mod.

.DESCRIPTION
  - Copies addon/physically_based_sound into garrysmod/addons (a mirror, refreshed on every
    install). It used to be a directory junction; on 2026-10-17 the addon's files were found
    deleted from the repository, most likely by deleting the addon in GMod through the link, so
    the game now gets its own copy. An old junction is replaced (the link only, never its target).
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

function Remove-AddonFolder {
    if (-not (Test-Path -LiteralPath $link)) { return }
    $item = Get-Item -LiteralPath $link -Force
    if ($item.LinkType) { $item.Delete() }   # a junction: remove the link, not what it points to
    else { Remove-Item -LiteralPath $link -Recurse -Force }
}

if ($Uninstall) {
    Remove-AddonFolder
    foreach ($f in $files) { Remove-Item -LiteralPath (Join-Path $bin $f) -ErrorAction SilentlyContinue }
    Write-Host "PBS removed from $gmod"
    return
}

if ((Test-Path -LiteralPath $link) -and (Get-Item -LiteralPath $link -Force).LinkType) {
    (Get-Item -LiteralPath $link -Force).Delete()
    Write-Host "Removed the old link $link"
}
& robocopy $addonSource $link /MIR /NFL /NDL /NJH /NJS /NP | Out-Null
if ($LASTEXITCODE -ge 8) { throw "Copying the addon failed (robocopy $LASTEXITCODE)." }
Write-Host "Copied the addon to $link"

New-Item -ItemType Directory -Force -Path $bin | Out-Null
$dll = Join-Path $repo "module\build\$Config\gmcl_pbs_win64.dll"
$phonon = Join-Path $repo "module\third_party\steamaudio\lib\windows-x64\phonon.dll"
$baker = Join-Path $repo "module\build\$Config\pbs_baker.exe"
foreach ($src in @($dll, $phonon, $baker)) {
    if (-not (Test-Path -LiteralPath $src)) { throw "Missing $src (build the module / run fetch-deps first)." }
    Copy-Item -LiteralPath $src -Destination $bin -Force
}
Write-Host "Installed $($files -join ', ') into $bin"
