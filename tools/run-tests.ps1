<#
.SYNOPSIS
  Runs both offline test programs side by side: pbs_tests, and pbs_soundmap_tests in parts. The tests
  with a tight time limit come after that, alone.

.DESCRIPTION
  Prints every failed check and each program's count; returns 1 when anything failed or a program
  ended without its count. The full output goes to <Build>/<Config>/test-output/.
#>
param(
    [string]$Build = "module\build",
    [string]$Config = "RelWithDebInfo",
    [int]$Parts = 4
)

$ErrorActionPreference = "Stop"
$repo = Resolve-Path (Join-Path $PSScriptRoot "..")
$bin = Join-Path $repo (Join-Path $Build $Config)
$out = Join-Path $bin "test-output"
New-Item -ItemType Directory -Force -Path $out | Out-Null

$jobs = @(@{ Name = "pbs_tests"; Exe = "pbs_tests.exe"; Arguments = "test-output" })
for ($k = 0; $k -lt $Parts; $k++) {
    $jobs += @{ Name = "pbs_soundmap_tests_$k"; Exe = "pbs_soundmap_tests.exe"; Arguments = "part $k $Parts" }
}
$jobs += @{ Name = "pbs_soundmap_tests_alone"; Exe = "pbs_soundmap_tests.exe"; Arguments = "alone" }
foreach ($j in $jobs) {
    if ($j.Arguments -eq "alone") { foreach ($other in $jobs) { if ($other.Process) { $other.Process.WaitForExit() } } }
    $j.Log = Join-Path $out "$($j.Name).txt"
    $j.Process = Start-Process -FilePath (Join-Path $bin $j.Exe) -ArgumentList $j.Arguments -WorkingDirectory $bin -NoNewWindow -PassThru -RedirectStandardOutput $j.Log -RedirectStandardError "$($j.Log).err"
    $null = $j.Process.Handle   # or its exit code is lost
}
$bad = 0
foreach ($j in $jobs) {
    $j.Process.WaitForExit()
    $lines = Get-Content -LiteralPath $j.Log -Encoding UTF8
    $lines | Where-Object { $_ -match "\[FAIL\]|\[fail\]" } | ForEach-Object { Write-Host $_ -ForegroundColor Red }
    $count = $lines | Where-Object { $_ -match "^\d+ checks, \d+ failed" } | Select-Object -Last 1
    if ($j.Process.ExitCode -ne 0 -or -not $count) { $bad++ }
    if (-not $count) { $count = "ended without its count (code $($j.Process.ExitCode))" }
    Write-Host "$($j.Name): $count"
}
if ($bad) { exit 1 }
