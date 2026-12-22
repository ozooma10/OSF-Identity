# Dot-sourced after OSF Test Harness/scripts/Common.ps1. No work at import time.
function New-IdentitySaveFolder([string]$Parent, [string]$RunId) {
    if ($RunId -notmatch '^[A-Za-z0-9_-]+$') { throw '[blocked] Invalid run ID.' }
    $path = Assert-ChildPath $Parent (Join-Path $Parent $RunId)
    $owner = @{ path=$path; runId=$RunId; token=[guid]::NewGuid().ToString('N'); harnessRoot=$script:HarnessRoot }
    # Never adopt a previous directory, even one marked by this harness.
    $null = New-Item -ItemType Directory -Path $path -ErrorAction Stop
    Write-JsonFile (Join-Path $path '.osf-test-harness.json') $owner
    return $owner
}

function Assert-IdentitySaveFolder($Owner) {
    $parent = Join-Path $script:GameDocuments 'OSFTestingFixture'
    $expected = Assert-ChildPath $parent (Join-Path $parent $script:Run.id)
    if (-not $Owner -or $Owner.runId -cne $script:Run.id -or $Owner.path -cne $expected -or
        (Split-Path $expected -Parent) -ine $parent -or $Owner.token -cnotmatch '^[0-9a-f]{32}$') {
        throw '[blocked] Refusing a save path outside this run.'
    }
    $marker = Read-JsonFile (Assert-ChildPath $expected (Join-Path $expected '.osf-test-harness.json'))
    if (-not $marker -or $marker.token -cne $Owner.token -or $marker.runId -cne $Owner.runId -or
        $marker.path -cne $expected -or $marker.harnessRoot -cne $script:HarnessRoot) {
        throw '[blocked] Private save ownership changed.'
    }
    foreach ($entry in Get-ChildItem -LiteralPath $expected -Recurse -Force) {
        if ($entry.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw '[blocked] Redirected save content.' }
    }
}

function Remove-IdentitySaveFolder($Owner) {
    if (-not $Owner) { return }
    Assert-IdentitySaveFolder $Owner
    if (@(Get-GameProcess).Count) { throw '[blocked] A game is running. Retaining private saves.' }
    Remove-Item -LiteralPath $Owner.path -Recurse -Force -ErrorAction Stop
}

function Stash-IdentityManagerConfig {
    $configPath = Assert-ChildPath $script:GameDocuments (Join-Path $script:GameDocuments 'SFSE\OSFIdentity\manager.json')
    $siblingBackup = $configPath + '.osf-test-backup'
    if (Test-Path -LiteralPath $siblingBackup) {
        throw "[blocked] Stale manager config backup exists from an interrupted run: $siblingBackup"
    }
    if (-not (Test-Path -LiteralPath $configPath -PathType Leaf)) {
        return $null
    }
    $item = Get-Item -LiteralPath $configPath -Force
    if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) {
        throw "[blocked] Refusing to isolate redirected manager config: $configPath"
    }
    $hash = (Get-FileHash -LiteralPath $configPath).Hash
    $runCopy = Assert-ChildPath $script:Run.path (Join-Path $script:Run.path 'user-manager-config.backup.json')
    [IO.File]::Copy($configPath, $runCopy, $false)
    if ((Get-FileHash -LiteralPath $runCopy).Hash -cne $hash) {
        throw '[blocked] Manager config backup hash mismatch.'
    }
    [IO.File]::Move($configPath, $siblingBackup)
    if ((Test-Path -LiteralPath $configPath) -or (Get-FileHash -LiteralPath $siblingBackup).Hash -cne $hash) {
        throw '[blocked] Failed to isolate manager config cleanly.'
    }
    return @{ original=$configPath; sibling=$siblingBackup; runCopy=$runCopy; sha256=$hash }
}

function Restore-IdentityManagerConfig($Backup) {
    if (-not $Backup) { return }
    if (@(Get-GameProcess).Count) { throw '[blocked] A game is running. Retaining manager config backup.' }
    $source = if (Test-Path -LiteralPath $Backup.sibling -PathType Leaf) { $Backup.sibling }
        elseif (Test-Path -LiteralPath $Backup.runCopy -PathType Leaf) { $Backup.runCopy }
        else { throw "[blocked] Manager config backup missing: $($Backup.sibling)" }
    if ((Get-FileHash -LiteralPath $source).Hash -cne $Backup.sha256) {
        throw "[blocked] Manager config backup was modified: $source"
    }
    if (Test-Path -LiteralPath $Backup.original -PathType Leaf) {
        Remove-Item -LiteralPath $Backup.original -Force -ErrorAction Stop
    }
    if ($source -ceq $Backup.sibling) {
        [IO.File]::Move($source, $Backup.original)
    } else {
        [IO.File]::Copy($source, $Backup.original, $false)
    }
    if ((Get-FileHash -LiteralPath $Backup.original).Hash -cne $Backup.sha256) {
        throw '[blocked] Restored manager config hash mismatch.'
    }
}

function Get-DirectoryManifest([string]$Root) {
    $manifest = [ordered]@{}
    foreach ($entry in @(Get-ChildItem -LiteralPath $Root -Recurse -Force | Sort-Object FullName)) {
        if ($entry.Attributes -band [IO.FileAttributes]::ReparsePoint) {
            throw "[blocked] Refusing to isolate redirected Studio entry: $($entry.FullName)"
        }
        if (-not $entry.PSIsContainer) {
            $rel = [IO.Path]::GetRelativePath($Root, $entry.FullName).Replace('\', '/')
            $manifest[$rel] = (Get-FileHash -LiteralPath $entry.FullName).Hash
        }
    }
    return $manifest
}

function Stash-IdentityStudioDir {
    $studioPath = Assert-ChildPath $script:GameDocuments (Join-Path $script:GameDocuments 'SFSE\OSFIdentity\Studio')
    $siblingBackup = $studioPath + '.osf-test-backup'
    if (Test-Path -LiteralPath $siblingBackup) {
        throw "[blocked] Stale Studio backup exists from an interrupted run: $siblingBackup"
    }
    if (-not (Test-Path -LiteralPath $studioPath -PathType Container)) {
        return $null
    }
    $item = Get-Item -LiteralPath $studioPath -Force
    if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) {
        throw "[blocked] Refusing to isolate redirected Studio directory: $studioPath"
    }
    $manifest = Get-DirectoryManifest $studioPath
    [IO.Directory]::Move($studioPath, $siblingBackup)
    if (Test-Path -LiteralPath $studioPath) {
        throw '[blocked] Failed to isolate Studio directory cleanly.'
    }
    return @{ original=$studioPath; sibling=$siblingBackup; manifest=$manifest }
}

function Restore-IdentityStudioDir($Backup) {
    if (-not $Backup) { return }
    if (@(Get-GameProcess).Count) { throw '[blocked] A game is running. Retaining Studio backup.' }
    if (-not (Test-Path -LiteralPath $Backup.sibling -PathType Container)) {
        throw "[blocked] Studio backup missing: $($Backup.sibling)"
    }
    $current = Get-DirectoryManifest $Backup.sibling
    if (($current | ConvertTo-Json -Compress) -cne ($Backup.manifest | ConvertTo-Json -Compress)) {
        throw "[blocked] Studio backup was modified: $($Backup.sibling)"
    }
    if (Test-Path -LiteralPath $Backup.original) {
        Remove-Item -LiteralPath $Backup.original -Recurse -Force -ErrorAction Stop
    }
    [IO.Directory]::Move($Backup.sibling, $Backup.original)
    $restored = Get-DirectoryManifest $Backup.original
    if (($restored | ConvertTo-Json -Compress) -cne ($Backup.manifest | ConvertTo-Json -Compress)) {
        throw '[blocked] Restored Studio directory manifest mismatch.'
    }
}

function Assert-IdentityLog([string]$Text) {
    if ($Text -match '(?m)^\s*\[[^\]]+\]\s*\[[^\]]+\]\s*\[(C|E|critical|error)\]') {
        throw "[failed] Error or critical message in Identity log: $($Matches[0])"
    }
}

function Test-IdentityRejection([string]$Text, [string]$File, [string]$Code, [string]$Plugin='') {
    $fileName = [regex]::Escape($File.Replace('/','\'))
    $reason = [regex]::Escape($Code)
    $value = if ($Plugin) { " value='$([regex]::Escape($Plugin))'" } else { '' }
    return $Text.Replace('/','\') -match "(?im)\[PackScanner\] preset rejected: preset='(?:[^'\r\n]*\\)?$fileName'[^\r\n]*$value code='$reason'"
}

function Get-IdentityClonePairs([string]$Text) {
    $seen = @{}
    foreach ($m in [regex]::Matches($Text, 'leveled actor inherited preset: ref=(0x[0-9A-F]+) configuredBase=0x000124AD runtimeBase=(0xFF[0-9A-F]+)')) {
        $ref = $m.Groups[1].Value
        $base = $m.Groups[2].Value
        if ($Text.Contains("refreshed actor ref=$ref base=$base pack='03-leveled-npc'")) {
            $seen[$ref] = $base
        }
    }
    return $seen
}

function Start-IdentitySession([string]$Phase, [bool]$WithIdentity, [string]$CaptureName=$Phase) {
    Assert-IdentitySaveFolder $saveOwner
    $script:Session = $null
    $null = Start-TestGame -RequiredTestMods @($testName)
    $game = Get-OwnedGame
    $hashes = @{}
    $modules = @('OSFIdentityObserver.dll','OSF Identity.dll')
    if ($ManagerSwitch) { $modules += 'OSFPortraitProbe.dll' }
    if ($AlternateSave -and $Phase -eq 'active') { $modules += 'OSFIdentityMenuLoad.dll' }
    foreach ($dll in $modules) {
        $loaded = @($game.Modules | Where-Object ModuleName -IEQ $dll)
        if ($dll -eq 'OSF Identity.dll' -and -not $WithIdentity) {
            Assert-Test ($loaded.Count -eq 0) "$Phase has no Identity framework loaded"
            continue
        }
        Assert-Test ($loaded.Count -eq 1) "$Phase loaded one $dll"
        $hashes[$dll] = (Get-FileHash -LiteralPath $loaded[0].FileName).Hash
        Assert-Test ($hashes[$dll] -ceq $expectedHashes[$dll]) "$Phase loaded the verified $dll" $hashes[$dll]
    }
    $fixture = Read-JsonFile (Join-Path $script:FixtureRoot 'fixture.json')
    $seed = @($fixture.files | Where-Object name -Like '*.sfs')
    if ($seed.Count -ne 1) { throw '[blocked] Expected one pinned save.' }
    $script:Capture = @{
        schema=1; phase=$CaptureName; run=$script:Run.id; session=$script:Session.sessionId; sarahPreset='Smoke'
        processStart=$script:Session.processStartFileTime; fixture=$seed[0].sha256
        identity=$hashes['OSF Identity.dll']; observer=$hashes['OSFIdentityObserver.dll']
    }
    if ($ControlForRun) { $script:Capture.sourceRun = $ControlForRun }
    if ($Phase -eq 'active' -and $Lifecycle) {
        $script:Capture.lifecycle = $true
        $script:Capture.recovery = [bool]$RecoveryHash
        $script:Capture.alternate = $AlternateHash
        $script:Capture.driver = $hashes['OSFIdentityMenuLoad.dll']
    }
    Write-JsonFile (Join-Path $script:Run.path "$CaptureName-session.json") $script:Session
}

function Invoke-IdentityControl {
    # Reuse the exact pre-Identity save. Resolve only fixed paths under the
    # selected run, never sourceSave or another path from its manifest.
    $source = Assert-ChildPath $OutputDirectory (Join-Path $OutputDirectory $ControlForRun)
    $before = Assert-ChildPath $source (Join-Path $source 'appearances\baseline.json')
    $file = Assert-ChildPath $source (Join-Path $source 'fixture-identitybaseline\saves\identitybaseline.sfs')
    $script:Capture = Read-JsonFile $before
    if ($script:Capture.run -cne $ControlForRun -or $script:Capture.phase -cne 'baseline' -or
        $script:Capture.identity -or $script:Capture.observer -cne $expectedHashes['OSFIdentityObserver.dll'] -or
        $script:Capture.saved -cne (Get-FileHash -LiteralPath $file).Hash) {
        throw '[blocked] Unverified baseline for control.'
    }
    $script:Run.controlForRun = $ControlForRun
    Copy-Item -LiteralPath $before -Destination $snapshotDir
    Assert-IdentitySaveFolder $saveOwner
    Copy-Item -LiteralPath $file -Destination $saveOwner.path
    Set-IdentityFixture 'identitybaseline'
    Start-IdentitySession control $false
    $null = Invoke-ConsoleCommand 'tai'
    $null = Invoke-ConsoleCommand 'player.placeatme 000143A0 1'
    $null = Invoke-ConsoleCommand 'player.placeatme 00005638 1'
    Save-IdentitySnapshot
    Save-IdentityGame 'osfidentitytest'
    Stop-TestGame
    Set-IdentityFixture 'osfidentitytest'
    Start-IdentitySession controlReload $false
    $null = Invoke-ConsoleCommand 'tai'
    Save-IdentitySnapshot
    Stop-TestGame
}

function Read-IdentitySnapshot([int]$TemplateID=0x124AD, [string[]]$Targets) {
    $game = Get-OwnedGame
    if (-not $game -or $game.Id -ne $script:Session.pid) { throw '[blocked] Observer session changed.' }
    $map = [IO.MemoryMappedFiles.MemoryMappedFile]::OpenExisting("Local\OSFIdentityObserver-$($game.Id)")
    try {
        $view = $map.CreateViewAccessor()
        try {
            if ($view.Capacity -ne 1MB -or $view.ReadInt32(0) -notin @(0,3)) { throw '[blocked] Observer unavailable.' }
            $deadline = [Environment]::TickCount64 + 5000
            $view.Write(4, $TemplateID)
            if (!$TemplateID -and $Targets.Count -ne 16) { throw '[blocked] Missing mixed crowd targets.' }
            if ($Targets) {
                if ($Targets.Count -gt 16) { throw '[blocked] The observer accepts 16 targets.' }
                for ($i=0; $i -lt 16; $i++) {
                    $view.Write(16+4*$i, $(if ($i -lt $Targets.Count) { [Convert]::ToInt32($Targets[$i],16) } else { 0 }))
                }
            }
            $view.Write(8, [long]$deadline)
            [Threading.Thread]::MemoryBarrier()
            $view.Write(0, [int]1)
            do {
                Start-Sleep -Milliseconds 25
                $state = $view.ReadInt32(0)
            } while ($state -in @(1,2) -and [Environment]::TickCount64 -lt $deadline)
            [Threading.Thread]::MemoryBarrier()
            $length = $view.ReadInt32(4)
            if ($state -ne 3 -or $length -le 0 -or $length -gt 1MB - 32) { throw "[blocked] Missing or incomplete observer response. State=$state length=$length" }
            $data = [byte[]]::new($length)
            if ($view.ReadArray(16,$data,0,$length) -ne $length) { throw '[blocked] Truncated observer response.' }
            return [Text.Encoding]::UTF8.GetString($data) | ConvertFrom-Json -AsHashtable
        } finally { $view.Dispose() }
    } finally { $map.Dispose() }
}

function Get-IdentitySnapshot([int]$Marker=125) {
    $timer = [Diagnostics.Stopwatch]::StartNew()
    $last = ''
    do {
        $state = Get-GameState
        if ($state.loaded -and -not $state.snapshotStale) {
            $sample = Read-IdentitySnapshot
            if ($sample.clones.Count -gt 1) { throw '[blocked] Ambiguous leveled clone.' }
            if ($sample.cell -eq $state.cellFormId -and $sample.actors.Count -eq 5 -and
                $sample.actors.sarah.loaded -and $sample.actors.andreja.loaded -and
                $sample.clones.Count -eq 1 -and $sample.clones[0].loaded -and
                (-not $Marker -or $sample.clones[0].scale -eq $Marker)) {
                $current = $sample | ConvertTo-Json -Depth 20 -Compress
                if ($last -ceq $current) { return $sample }
                $last = $current
            } else { $last = '' }
        }
        Start-Sleep -Milliseconds 300
    } while ($timer.Elapsed.TotalSeconds -lt 30)
    throw '[blocked] Missing or unstable appearance, loaded actor or saved clone marker.'
}

# Release builds omit per-NPC debug logs. Wait for the independent observer
# before taking the two stable samples that the offline scorer compares.
function Wait-IdentityFaces([switch]$SarahOnly) {
    $null = Wait-Observed 'Generated faces ready on live bases' {
        $sample = Read-IdentitySnapshot
        if ($SarahOnly) {
            return $sample.actors.ContainsKey('sarah') -and $sample.actors.sarah.appearance.generatedFace
        }
        if ($sample.actors.Count -ne 5 -or $sample.clones.Count -ne 1) { return $false }
        foreach ($actor in @($sample.actors.Values) + @($sample.clones)) {
            if (-not $actor.appearance.generatedFace) { return $false }
        }
        return $true
    } { param($ready) $ready -eq $true } 60
}

function Assert-IdentityLodgeClone([string]$FirstRef, [string]$FirstBase) {
    $second = Wait-Observed 'Second loaded clone uses the same generated face in the Lodge' {
        $sample = Read-IdentitySnapshot
        if ($sample.cell -ne $lodgeState.cellFormId) { return }
        $matchesFound = @($sample.clones | Where-Object {
            $_.loaded -and ('0x{0:X8}' -f $_.ref) -ne $FirstRef -and ('0x{0:X8}' -f $_.base) -ne $FirstBase
        })
        if ($matchesFound.Count -eq 1 -and $matchesFound[0].appearance.generatedFace) { $matchesFound[0] }
    } { param($s) $null -ne $s } 30
    Write-JsonFile (Join-Path $snapshotDir 'lodge-clone.json') $second
    Assert-Test (($second.appearance | ConvertTo-Json -Depth 20 -Compress) -ceq
        ($script:Capture.snapshot.clones[0].appearance | ConvertTo-Json -Depth 20 -Compress)) 'Second clone matches active clone'
}

function Save-IdentitySnapshot {
    $phase = $script:Capture.phase
    $script:Capture.snapshot = Get-IdentitySnapshot
    Write-JsonFile (Join-Path $snapshotDir "$phase.json") $script:Capture
    $null = Save-Capture "appearance-$phase"
}

function Save-IdentityGame([string]$Name) {
    Assert-IdentitySaveFolder $saveOwner
    $file = Join-Path $saveOwner.path "$Name.sfs"
    if (Test-Path -LiteralPath $file) { throw '[blocked] Save name already exists.' }
    $null = Invoke-ConsoleCommand "save $Name"
    $size = Wait-Observed "Write $Name.sfs" {
        if (Test-Path -LiteralPath $file) { (Get-Item -LiteralPath $file).Length }
    } { param($n) $n -gt 0 } 30
    Start-Sleep -Milliseconds 800
    Assert-Test ((Get-Item -LiteralPath $file).Length -eq $size) "Save $Name stabilized" $size
    $script:Capture.saved = (Get-FileHash -LiteralPath $file).Hash
    Write-JsonFile (Join-Path $snapshotDir "$($script:Capture.phase).json") $script:Capture
}

function Save-IdentitySlot([ValidateSet('quick','auto','exit')][string]$Kind, [switch]$AfterSwitch) {
    Assert-IdentitySaveFolder $saveOwner
    $pattern = "$($Kind)save*.sfs"
    $existing = @(Get-ChildItem -LiteralPath $saveOwner.path -Filter $pattern -File | ForEach-Object Name)
    if ($existing.Count -and !$AfterSwitch) {
        throw "[blocked] Existing $Kind slot in private directory."
    }
    $null = Wait-Observed "Unpaused before $Kind save" { Get-GameState } {
        param($s) $s.loaded -and -not $s.snapshotStale -and $s.menus.Count -eq 0 -and $s.pauseRequestCount -eq 0
    } 15
    $command = @{ quick='qsave'; auto='cgf "Game.RequestAutoSave"'; exit='savequit' }[$Kind]
    # Only accept a new filename. Allow for file timestamp granularity
    # when comparing a new entry with the higher precision request clock.
    $earliest = [datetime]::UtcNow.AddSeconds(-1)
    $null = Invoke-ConsoleCommand $command
    $slot = Wait-Observed "New private $Kind save" {
        $files = @(Get-ChildItem -LiteralPath $saveOwner.path -Filter $pattern -File |
            Where-Object { $_.LastWriteTimeUtc -ge $earliest -and $_.Name -notin $existing })
        if ($files.Count -gt 1) { throw "[blocked] Ambiguous $Kind save." }
        if ($files.Count) { @{path=$files[0].FullName; name=$files[0].BaseName; size=$files[0].Length} }
    } { param($s) $s -and $s.size -gt 0 } 30
    Start-Sleep -Milliseconds 800
    Assert-IdentitySaveFolder $saveOwner
    Assert-Test ((Get-Item -LiteralPath $slot.path).Length -eq $slot.size) "$Kind save stabilized" $slot
    return @{name=$slot.name; sha256=(Get-FileHash -LiteralPath $slot.path).Hash; command=$command}
}

function Assert-IdentityResumed([string]$Kind) {
    $resumed = Get-IdentitySnapshot
    Write-JsonFile (Join-Path $snapshotDir "after-$Kind.json") $resumed
    $message = if ($Kind -eq 'refusal') { 'All live appearances survived a refused load' }
        else { "All live appearances survived the save ($Kind)" }
    Assert-Test (($resumed | ConvertTo-Json -Depth 20 -Compress) -ceq
        ($script:Capture.snapshot | ConvertTo-Json -Depth 20 -Compress)) $message
}

function Set-IdentityFixture([string]$Name, [string]$Expected=$script:Capture.saved, [string]$Label=$Name) {
    if (@(Get-GameProcess).Count) { throw '[blocked] Cannot promote save while game is running.' }
    Assert-IdentitySaveFolder $saveOwner
    $dir = Assert-ChildPath $script:Run.path (Join-Path $script:Run.path "fixture-$Label")
    $null = New-Item -ItemType Directory -Path $dir
    $null = New-Item -ItemType Directory -Path "$dir\saves","$dir\settings-values"
    $files = @(
        foreach ($sf in Get-ChildItem -LiteralPath $saveOwner.path -File) {
            if ($sf.BaseName -ne $Name -and -not $sf.Name.StartsWith("$Name.sfs.")) { continue }
            $dest = Join-Path "$dir\saves" $sf.Name
            Copy-Item -LiteralPath $sf.FullName -Destination $dest
            @{name=$sf.Name; sha256=(Get-FileHash -LiteralPath $dest).Hash}
        }
    )
    $sfs = @($files | Where-Object name -EQ "$Name.sfs")
    if ($sfs.Count -ne 1 -or $sfs[0].sha256 -cne $Expected) { throw '[blocked] Save changed after capture.' }
    Write-JsonFile (Join-Path $dir 'fixture.json') @{
        files=$files; sourceSave=(Join-Path $saveOwner.path "$Name.sfs"); sourceProfile=$script:Config.TestProfile
        validated=$true; cellFormId=$script:Capture.snapshot.cell; playerFormId=20
    }
    $script:FixtureRoot = $dir
}
