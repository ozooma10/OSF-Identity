#requires -Version 7.2
# Local controller. Only the single-session runner goes through the desktop watcher.
[CmdletBinding(DefaultParameterSetName='Offline')]
param(
    [Parameter(Mandatory, ParameterSetName='Live')][switch]$Live,
    [Parameter(Mandatory, ParameterSetName='Live')][string]$ReleasePackage,
    [Parameter(ParameterSetName='Live')][ValidateRange(2,12)][int]$Pairs=3,
    [Parameter(ParameterSetName='Live')][switch]$IncludeEmpty,
    [Parameter(ParameterSetName='Live')][switch]$IncludeVanilla,
    [Parameter(ParameterSetName='Live')][switch]$StellaCrowd,
    [Parameter(ParameterSetName='Live')][ValidatePattern('^[0-9A-F]{64}$')][string]$ScaleProfileHash,
    [Parameter(Mandatory, ParameterSetName='Replay')][string]$Replay,
    [Parameter(ParameterSetName='Replay')][string]$Output
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$repo = Split-Path $PSScriptRoot -Parent
Push-Location $repo
try {
    if ($PSCmdlet.ParameterSetName -eq 'Offline') {
        python -B -m unittest tools.tests.city_frame_tests
        exit $LASTEXITCODE
    }
    if ($Live) {
        if ($ScaleProfileHash) {
            if ($StellaCrowd -or $IncludeEmpty -or $IncludeVanilla) { throw 'Scale trials have their own controls.' }
            if ((Get-FileHash -LiteralPath 'build\identity-profile\OSF Identity.dll').Hash -cne $ScaleProfileHash) {
                throw 'Rebuild or check the private profiling DLL.'
            }
        }
        $submit = '..\OSF Test Harness\Submit-StarfieldTest.ps1'
        $queue = '..\OSF Test Harness\artifacts\desktop-queue'
        $zip = (Resolve-Path -LiteralPath $ReleasePackage).Path
        $zipHash = (Get-FileHash -LiteralPath $zip).Hash
        & $submit -CheckStatus
        if ($LASTEXITCODE) { throw 'Desktop watcher unavailable.' }
        # The observer has no install target. Select the same mode as verify.ps1.
        xmake f -m debug -y --test_fixtures=n --recovery_tests=n
        if ($LASTEXITCODE) { throw 'Observer configuration failed.' }
        xmake build OSFIdentityFrames
        if ($LASTEXITCODE) { throw 'Frame observer build failed.' }
        $dll = 'build\windows\x64\debug\OSFIdentityFrames.dll'
        $frameHash = (Get-FileHash -LiteralPath $dll).Hash
        $dir = Join-Path $repo ('build\profiling\neon-' + [DateTime]::UtcNow.ToString('yyyyMMdd-HHmmss-fff'))
        $null = New-Item -ItemType Directory -Path $dir
        $Replay = Join-Path $dir 'runs.txt'
        Write-Host "Series directory $dir"
        $runner = Join-Path $PSScriptRoot 'test-runtime.ps1'
        $baseline = $null
        $conditions = if ($ScaleProfileHash) { 'ScaleEmpty','ScaleActive','ScaleTrace' }
                      elseif ($StellaCrowd) { 'Empty','Vanilla','On' }
                      elseif ($IncludeVanilla) { 'Off','Empty','Vanilla','On' }
                      elseif ($IncludeEmpty) { 'Off','Empty','On' }
                      else { 'Off','On' }
        for ($i=1; $i -le $Pairs; $i++) {
            # Rotate launch order. Build Vanilla from the first verified inactive trial.
            $order = for ($j=0; $j -lt $conditions.Count; $j++) { $conditions[($i-1+$j) % $conditions.Count] }
            foreach ($mode in $order) {
                if ((Get-FileHash -LiteralPath $zip).Hash -cne $zipHash -or
                    (Get-FileHash -LiteralPath $dll).Hash -cne $frameHash) { throw 'Build changed.' }
                $watcher = Get-Content "$queue\watcher-status.json" -Raw | ConvertFrom-Json
                if ($watcher.state -eq 'idle' -and (Get-Process Starfield,sfse_loader,ModOrganizer -ErrorAction SilentlyContinue)) {
                    throw 'Existing game or MO2 session.'
                }
                if (Get-ChildItem "$queue\requests" -Filter '*.json' | Select-String 'OSF Identity') {
                    throw 'Identity already queued.'
                }
                $out = Join-Path $dir "$i-$mode"
                $arguments = @('-CityFrames',$mode,'-FrameHash',$frameHash,'-OutputDirectory',$out,'-SkipBuild')
                if ($mode -eq 'ScaleTrace') { $arguments += @('-ProfileHash',$ScaleProfileHash) }
                else { $arguments += @('-ReleasePackage',$zip) }
                if (!$ScaleProfileHash) { $arguments += @('-SarahPreset','Stella') }
                if ($StellaCrowd) { $arguments += '-StellaCrowd' }
                if ($mode -in 'Vanilla','ScaleActive','ScaleTrace') { $arguments += @('-CityBaseline',$baseline) }
                & $submit -Action script -ScriptPath $runner -ScriptArgs $arguments -TimeoutSeconds 1800 |
                    Tee-Object -FilePath "$out.log"
                if ($LASTEXITCODE) { throw "Inspect watcher result for trial $i $mode before retrying." }
                $run = @(Get-ChildItem -LiteralPath $out -Directory -Filter '*-IdentityNeon')
                if ($run.Count -ne 1) { throw "Expected one Neon trial in $out." }
                $result = Get-Content (Join-Path $run[0].FullName 'result.json') -Raw | ConvertFrom-Json
                if ($result.outcome -ne 'passed' -or $result.saveCleanup -ne 'removed' -or
                    $result.temporaryCleanup.status -ne 'removed') { throw 'Incomplete trial or cleanup.' }
                $run[0].FullName | Add-Content -LiteralPath $Replay
                if (!$baseline -and $mode -in 'Empty','Off','ScaleEmpty') { $baseline = $run[0].FullName }
            }
        }
    }
    if (!$Output) { $Output = Join-Path (Split-Path (Resolve-Path -LiteralPath $Replay).Path -Parent) 'results' }
    $runs = @(Get-Content -LiteralPath $Replay)
    $first = Get-Content -LiteralPath (Join-Path $runs[0] 'city.json') -Raw | ConvertFrom-Json
    $scorer = if ($first.city -like 'Scale*') { 'tools.profiling.scale' } else { 'tools.profiling.city_frames' }
    python -B -m $scorer @runs --output $Output
    exit $LASTEXITCODE
} finally {
    Pop-Location
}
