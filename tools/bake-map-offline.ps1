<#
.SYNOPSIS
  Runs PBS's map processing on BSP files without the game: parse, build the sound geometry and
  bake the sound map (pbs_soundmap_tests map), reporting time, peak memory and how it ended.
  For maps that crash or hang the game while PBS processes them (round 10: big maps).

.EXAMPLE
  tools/bake-map-offline.ps1 -Bsp C:\maps\gm_nihility.bsp, C:\maps\gm_cloak.bsp -Voxel 24
#>
param(
    [Parameter(Mandatory = $true)][string[]]$Bsp,
    [int]$Voxel = 24,
    [int]$TimeoutMinutes = 15,
    [string]$Exe = (Join-Path $PSScriptRoot "..\module\build\RelWithDebInfo\pbs_soundmap_tests.exe")
)

$ErrorActionPreference = "Stop"
foreach ($map in $Bsp) {
    $log = [IO.Path]::ChangeExtension($map, ".pbs.txt")
    $t0 = Get-Date
    $p = Start-Process -FilePath $Exe -ArgumentList @("map", "`"$map`"", "$Voxel") -NoNewWindow -PassThru -RedirectStandardOutput $log -RedirectStandardError "$log.err"
    $p.PriorityClass = "BelowNormal"
    $peak = 0
    while (-not $p.HasExited) {
        Start-Sleep -Milliseconds 500
        try { $p.Refresh(); $peak = [math]::Max($peak, $p.PeakPagedMemorySize64) } catch {}
        if (((Get-Date) - $t0).TotalMinutes -gt $TimeoutMinutes) { $p.Kill(); break }
    }
    $p.WaitForExit()
    $code = if ($p.HasExited) { $p.ExitCode } else { "killed" }
    $bake = (Select-String -LiteralPath $log -Pattern "^bake " -ErrorAction SilentlyContinue | Select-Object -Last 1).Line
    "{0,-34} exit {1,-11} {2,6:N0} s  peak {3,6:N0} MB  {4}" -f (Split-Path $map -Leaf), $code, ((Get-Date) - $t0).TotalSeconds, ($peak / 1MB), $bake
}
