#requires -Version 7.2
[CmdletBinding()]
param(
    [switch]$Quick,
    [ValidateRange(-1,63)][int]$Core = -1,
    [string]$SaveBaseline,
    [string]$Compare,
    [switch]$FailOnRegression,
    [string]$Replay,
    [switch]$BuildProfile
)

$ErrorActionPreference = 'Stop'
$argv = @('-B', (Join-Path $PSScriptRoot 'profiling\bench.py'))
if ($Quick) { $argv += '--quick' }
if ($PSBoundParameters.ContainsKey('Core')) { $argv += @('--core', "$Core") }
if ($Compare) { $argv += @('--compare', $Compare) }
if ($SaveBaseline) { $argv += @('--save', $SaveBaseline) }
if ($Replay) { $argv += @('--replay', $Replay) }
if ($FailOnRegression) { $argv += '--strict' }
if ($BuildProfile) { $argv += '--build-profile' }
& python @argv
exit $LASTEXITCODE
