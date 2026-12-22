# Deliberately has no game, desktop, process management or real profile functions.
# runtime_runner_tests.py copies this as the fake harness's scripts/Common.ps1.
$script:Config = @{MO2="$HarnessRoot\mo"; Executable='mock'; SourceProfile='source'}
$script:StateRoot = "$HarnessRoot\state"
$script:FixtureRoot = "$HarnessRoot\seed"
$script:GameDocuments = "$HarnessRoot\documents"
$script:SaveRoot = "$script:GameDocuments\OSFTestingFixture"
$script:ModRoot = "$HarnessRoot\mo\mods"
$script:Run = $null
$script:Session = $null
$script:cell = 42
$script:mode = (Get-Content -LiteralPath "$HarnessRoot\mode" -Raw).Trim()

function Get-GameProcess { if ($script:mode -eq 'busy') { 'unrelated' } }
function Get-Process { if ($script:mode -eq 'other-mo2') { @{Path='C:\OtherGame\MO2\ModOrganizer.exe'} } }
function Start-Sleep { }
function Set-IniValue { }
function Save-Capture($Name) { }
function Assert-TemporaryMO2Reuse { }
function Assert-ChildPath($Root,$Path) {
    $path = [IO.Path]::GetFullPath($Path)
    if (-not $path.StartsWith("$Root\")) { throw "Outside mock root $Root" }
    $path
}
function Read-JsonFile($Path) { Get-Content -Raw -LiteralPath $Path | ConvertFrom-Json -AsHashtable }
function Write-JsonFile($Path,$Value) { $Value | ConvertTo-Json -Depth 30 | Set-Content -LiteralPath $Path }
function Copy-Tree($Source,$Destination) {
    $null = [IO.Directory]::CreateDirectory($Destination)
    Get-ChildItem -LiteralPath $Source | Copy-Item -Destination $Destination -Recurse
}
function New-TemporaryMO2Directory($Kind,$Path) {
    $null = New-Item -ItemType Directory -Path $Path
    Write-JsonFile "$Path\.osf-temporary-mo2.json" @{}
}
function Start-RunArtifacts {
    $script:Run = @{id='test-run'; path=$script:ArtifactRoot; logs=$script:ArtifactRoot}
}
function Finish-RunArtifacts($Outcome,$Message) {
    $script:Run.outcome=$Outcome
    $script:Run.message=$Message
    $script:Run.temporaryCleanup=@{status='removed'}
    if ($script:mode -eq 'cleanup') { $script:Run.temporaryCleanup=@{status='deferred'} }
    Write-JsonFile "$script:ArtifactRoot\result.json" $script:Run
    "**$Outcome** — $Message" | Set-Content "$script:ArtifactRoot\report.md"
}
function Assert-Test($Condition,$Message,$Data) { if (-not $Condition) { throw "[failed] $Message" } }
function Wait-Observed($Description,$Read,$Predicate,$Timeout) {
    $sample = & $Read
    if (-not (& $Predicate $sample)) { throw "[failed] $Description" }
    $sample
}
function Get-OwnedGame {
    $modules = @(Get-ChildItem -LiteralPath $pluginsDir -Filter '*.dll' | ForEach-Object {
        [pscustomobject]@{ ModuleName=$_.Name; FileName=$_.FullName }
    })
    @{ Id=$script:Session.pid; Modules=$modules }
}
function Get-GameState {
    @{loaded=$true; snapshotStale=$false; cellFormId=$script:cell; menus=@(); pauseRequestCount=0; position=@{x=0;y=0;z=0}}
}
function Start-TestGame {
    $script:cell = 42
    $script:Session = @{sessionId=$CaptureName; pid=[int]$env:IDENTITY_FAKE_PID; processStartFileTime=$CaptureName; gameVersion='mock'}
    $script:currentPhase = $Phase
    $count = @(Get-ChildItem -LiteralPath $pluginsDir -Recurse -File | Where-Object Extension -in @('.json','.npc')).Count
    $activeCount = if ($ManagerSwitch) { 8 } elseif ($portraits) { $portraitTargets.Count } else { 11 }
    if ($count -ne @{baseline=0;active=$activeCount;fallback=1;removed=0;uninstalled=0;control=0;controlReload=0}[$Phase]) { throw "Wrong $Phase payload count $count" }
    if ($Phase -eq 'fallback' -and !(Test-Path "$pluginsDir\OSF\Identity\Packs\$fallbackPack\Starfield.esm\00005983.*")) {
        throw 'Expected Sarah fallback missing'
    }
    if ($Phase -eq 'active' -and $ManagerConfigCase -eq 'Missing' -and (Test-Path -LiteralPath "$script:GameDocuments\SFSE\OSFIdentity\manager.json")) {
        throw 'User manager.json leaked into active test session'
    }
    if ($Phase -eq 'active' -and (Test-Path -LiteralPath "$script:GameDocuments\SFSE\OSFIdentity\Studio")) {
        throw 'User Studio directory leaked into active test session'
    }
    if ($ManagerSwitch) {
        if (!(Test-Path -LiteralPath "$pluginsDir\OSF\Identity\Packs\00Problems\Starfield.esm\59A7.ref")) {
            throw 'Missing duplicate reference fixture'
        }
        $configFile = Join-Path $script:GameDocuments 'SFSE\OSFIdentity\manager.json'
        if ($ManagerConfigCase -eq 'Missing') {
            $null = New-Item -ItemType Directory -Force (Split-Path $configFile)
            Set-Content -LiteralPath $configFile -Value '{"schemaVersion":1}'
        } elseif ($ManagerConfigCase -eq 'Locked') {
            if (!$managerFixture.lock.CanRead) { throw 'Startup lock missing' }
        } elseif ((Get-FileHash -LiteralPath $configFile).Hash -cne $managerFixture.hash) {
            throw 'Expected temporary manager config'
        }
        throw '[failed] Interrupted manager switch'
    }
    $phaseFile = if ($Phase -eq 'baseline') { 'fresh' } else { $Phase }
    [IO.File]::WriteAllText("$HarnessRoot\phase", $phaseFile)
    if ($Phase -in @('active','fallback','removed')) {
        Copy-Item -LiteralPath "$HarnessRoot\$Phase.log" -Destination "$script:ArtifactRoot\OSF Identity.log" -Force
    }
}
function Stop-TestGame {
    if ($script:mode -eq 'shutdown') { throw 'Injected shutdown failure' }
    if ($script:mode -eq 'foreign') {
        Write-JsonFile "$script:SaveRoot\.osf-test-harness.json" @{token='foreign'}
        $script:Session=$null
        throw 'Injected marker change'
    }
    $script:Session=$null
}
function Invoke-ConsoleCommand($Text) {
    if ($portraits -and $Text -match '^player\.placeatme ([0-9A-F]{8}) 1 1$') {
        $target = $Matches[1]
        [IO.File]::WriteAllText("$HarnessRoot\phase", "$script:currentPhase-$target")
        if ($script:currentPhase -eq 'baseline') { return }
        $actor = 'FF' + $target.Substring(2)
        $runtime = 'FF1' + $target.Substring(3)
        $path = "$script:ArtifactRoot\OSF Identity.log"
        Add-Content $path "face-texture publication barrier cleared for base=0x$target pack='$portraitPack'"
        Add-Content $path "leveled actor inherited preset: ref=0x$actor configuredBase=0x$target runtimeBase=0x$runtime"
        if ($script:mode -eq 'wrong-ref') { $actor = 'FF000001' }
        Add-Content $path "refreshed actor ref=0x$actor base=0x$runtime pack='$portraitPack'"
        if ($script:mode -ne 'no-material') { Add-Content $path "queued face material ref=0x$actor configuredBase=0x$target layers=4" }
    }
    if ($Lifecycle -and $script:currentPhase -eq 'active') {
        if ($Text -in @('qload','load identitypair','savequit')) {
            $mail = [IO.MemoryMappedFiles.MemoryMappedFile]::OpenExisting("Local\OSFIdentityObserver-$($script:Session.pid)")
            $view = $mail.CreateViewAccessor()
            try {
                if ($Text -eq 'savequit') {
                    $view.Write(1MB-8, [int]1)
                    $view.Write(1MB-4, [int]1)
                } elseif (!(Test-Path "$script:SaveRoot\Quicksave0_123.sfs")) {
                    $view.Write(1MB-12, [int]1)
                } else {
                    $view.Write(1MB-16, [int]($view.ReadInt32(1MB-16) + 1))
                    $sample = if ($Text -eq 'qload') { 'active' } else { 'pair' }
                    if ($Text -eq 'qload' -and $script:mode -eq 'lost-after-quickload') { $sample = 'lost' }
                    [IO.File]::WriteAllText("$HarnessRoot\phase", $sample)
                }
            } finally { $view.Dispose(); $mail.Dispose() }
        }
        if ($Text -eq 'player.placeatme 000124AD 1 1') { [IO.File]::WriteAllText("$HarnessRoot\phase", 'unmarked') }
        if ($Text -like '*.setscale 1.35') { [IO.File]::WriteAllText("$HarnessRoot\phase", 'pair') }
    }
    if ($Text -like '*.setscale 1.25') { [IO.File]::WriteAllText("$HarnessRoot\phase", 'baseline') }
    if ($Text -match '^save (\w+)$') { $Text | Set-Content "$script:SaveRoot\$($Matches[1]).sfs" }
    if ($Text -eq 'qsave') { $Text | Set-Content "$script:SaveRoot\Quicksave0_123.sfs" }
    if ($Text -eq 'cgf "Game.RequestAutoSave"') { $Text | Set-Content "$script:SaveRoot\Autosave2_456.sfs" }
    if ($Text -eq 'save osfidentitytest' -and $script:mode -eq 'lost-face-flag') {
        [IO.File]::WriteAllText("$HarnessRoot\phase", 'after-save')
    }
    if ($portraits -and $Text -eq 'coc CityNewAtlantisLodgeInt') {
        if ($script:mode -ne 'missed-lodge') { $script:cell=0x6BB29 }
        return
    }
    if ($Text -like 'coc *') { $script:cell=80 }
    if ($script:cell -eq 80 -and $Text -like 'player.placeatme*') {
        if ($optimized -or $Lifecycle) { [IO.File]::WriteAllText("$HarnessRoot\phase", 'lodge') }
        if ($Text -eq 'player.placeatme 000124AD 8') { [IO.File]::WriteAllText("$HarnessRoot\phase", 'burst') }
        Get-Content "$HarnessRoot\lodge.log" | Add-Content "$script:ArtifactRoot\OSF Identity.log"
    }
}
