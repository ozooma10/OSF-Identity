# Read-only observer counters remain available while the gameplay drain is paused.
function Get-IdentityEvents {
    $game = Get-OwnedGame
    if (!$game -or $game.Id -ne $script:Session.pid) { throw '[blocked] Lost lifecycle session.' }
    $map = [IO.MemoryMappedFiles.MemoryMappedFile]::OpenExisting("Local\OSFIdentityObserver-$($game.Id)")
    try {
        $view = $map.CreateViewAccessor()
        try {
            if ($view.Capacity -ne 1MB) { throw '[blocked] Unexpected observer mailbox.' }
            return @{loads=$view.ReadInt32(1MB-16); refusals=$view.ReadInt32(1MB-12)
                menus=$view.ReadInt32(1MB-8); resets=$view.ReadInt32(1MB-4)}
        } finally { $view.Dispose() }
    } finally { $map.Dispose() }
}

function Wait-IdentityGameplay([uint32]$Cell) {
    $null = Wait-Observed 'Gameplay resumed in expected cell' { Get-GameState } {
        param($s) $s.loaded -and !$s.snapshotStale -and !$s.menus.Count -and $s.cellFormId -eq $Cell
    } 60
}

function Read-SophiaSample([string]$Label, [uint32]$Cell) {
    Wait-IdentityGameplay $Cell
    $near = $Cell -eq 0x2BF5F4
    $null = Wait-Observed "Sophia scene ready ($Label)" { Read-IdentitySnapshot 0x147958 } {
        param($s) $s.cell -eq $Cell -and $s.actor.base -eq 0x147958 -and
            (!$near -or ($s.actor.ref -eq 0x147954 -and $s.actor.loaded -and $s.head))
    } 30
    Start-Sleep -Seconds 3
    $sample = Read-IdentitySnapshot 0x147958
    Write-JsonFile "$snapshotDir\$Label.json" $sample
    $face = $sample.actor.appearance
    Write-Host "$Label base=$($face.hair) generated=$($face.generatedFace) tone=$($face.skinTone) updo=$($sample.updo) mohawk=$($sample.mohawk)"
    if (!$near) { return }
    # Frame the placed actor after sampling, without moving or editing her.
    $inv = [Globalization.CultureInfo]::InvariantCulture
    $x = $sample.x + 0.94 * [Math]::Sin($sample.yaw)
    $y = $sample.y + 0.94 * [Math]::Cos($sample.yaw)
    $angle = 180 + $sample.yaw * 180 / [Math]::PI
    # A one-axis move from the entrance can land inside a wall and be rejected.
    # Get close first, then move the player the last metre for the portrait.
    $player = (Get-GameState).position
    if ([Math]::Abs($player.x - $x) -gt 2 -or [Math]::Abs($player.y - $y) -gt 2) {
        $null = Invoke-ConsoleCommand 'player.moveto 00147954'
        Wait-IdentityGameplay $Cell
    }
    foreach ($cmd in 'cgf "Game.ForceFirstPerson"', "player.setpos x $($x.ToString('F3',$inv))",
        "player.setpos y $($y.ToString('F3',$inv))", "player.setpos z $($sample.z.ToString('F3',$inv))",
        'player.setangle x 2', "player.setangle z $($angle.ToString('F3',$inv))") {
        $null = Invoke-ConsoleCommand $cmd
    }
    Start-Sleep -Milliseconds 750
    $player = (Get-GameState).position
    if ([Math]::Abs($player.x - $x) -gt 0.5 -or [Math]::Abs($player.y - $y) -gt 0.5) {
        Write-Warning "Check the $Label screenshot. The player missed the camera position."
    }
    $null = Save-Capture $Label
}

function Invoke-SophiaReload {
    $away = 0x33B76A  # Akila Coe Museum
    $neon = 0x2BF5F4  # Madame Sauvage's Place
    $null = Invoke-ConsoleCommand 'coc CityAkilaCityCoeMuseum'
    Wait-IdentityGameplay $away
    $script:Capture.phase = 'away-save'
    Save-IdentityGame 'sophiaaway'
    $null = Invoke-ConsoleCommand 'coc CityNeonMadameSauvage'
    Read-SophiaSample 'first' $neon
    $script:Capture.phase = 'near-save'
    Save-IdentityGame 'sophianear'
    foreach ($name in 'same','away','return') {
        $before = Get-IdentityEvents
        $slot = if ($name -eq 'away') { 'sophiaaway' } else { 'sophianear' }
        $null = Invoke-ConsoleCommand "load $slot"
        $null = Wait-Observed "Load completed for $name" { Get-IdentityEvents } {
            param($v) $v.loads -gt $before.loads
        } 60
        Read-SophiaSample $name $(if ($name -eq 'away') { $away } else { $neon })
    }
    $null = Invoke-ConsoleCommand 'coc CityAkilaCityCoeMuseum'
    Read-SophiaSample 'left' $away
    $null = Invoke-ConsoleCommand 'coc CityNeonMadameSauvage'
    Read-SophiaSample 'reentry' $neon
    $log = Read-SharedText (Join-Path $script:Run.logs 'OSF Identity.log')
    Assert-IdentityLog $log
    $json = & python @compareArgs --sophia
    $code = $LASTEXITCODE
    $report = $json -join [Environment]::NewLine | ConvertFrom-Json -AsHashtable
    Write-JsonFile (Join-Path $script:Run.path 'comparison.json') $report
    if ($code -eq 2) { throw "[blocked] Sophia capture incomplete: $($report.error)" }
    $failed = @($report.checks.Keys | Where-Object { !$report.checks[$_].passed })
    $message = if ($failed.Count) { "Sophia appearance mismatches [$($failed -join ', ')]" } else { 'Sophia kept her preset and attached meshes' }
    Assert-Test ($code -eq 0 -and $report.outcome -eq 'passed') $message $report
}

function Invoke-IdentityReentry {
    $null = Wait-Observed 'Injected hold during template composition' {
        (Read-SharedText $identityLogPath).Contains('[Recovery] holding clone publication')
    } { param($v) $v } 15
    $first = Get-IdentitySnapshot
    $id = '{0:X8}' -f $first.clones[0].ref
    Write-JsonFile "$snapshotDir\held.json" $first
    $null = Invoke-ConsoleCommand 'coc CityNewAtlantisLodgeInt'
    $away = Wait-Observed 'Left the clone cell during composition' { Get-GameState } {
        param($s) $s.loaded -and !$s.snapshotStale -and !$s.menus.Count -and $s.cellFormId -ne $first.cell
    } 45
    $null = Wait-Observed 'Unloaded clone was skipped at publication' {
        (Read-SharedText $identityLogPath).Contains("waiting ref=0x$id for configuredBase=0x000124AD changed or unloaded")
    } { param($v) $v } 12
    # Moveto can silently fail for unloaded actors. Let the Lodge finish
    # attaching before returning directly to the fixture cell.
    Assert-Test ($first.cell -eq 0x002BE3A9) 'Recovery fixture is QASmoke'
    Start-Sleep -Seconds 5
    Wait-IdentityGameplay $away.cellFormId
    $null = Invoke-ConsoleCommand 'coc QASmoke'
    Wait-IdentityGameplay $first.cell
    $null = Wait-Observed 'Transient application failure retried on re-entry' {
        $text = Read-SharedText $identityLogPath
        $text.Contains("clone application retry ref=0x$id") -and $text.Contains("refreshed actor ref=0x$id")
    } { param($v) $v } 20
    # A companion can return to the Lodge on cell attach. Reunite the
    # baseline group without moving, enabling or replacing the test clone.
    $null = Invoke-ConsoleCommand '00005986.moveto player'
    $null = Invoke-ConsoleCommand '000059A9.moveto player'
    $again = Get-IdentitySnapshot
    Write-JsonFile "$snapshotDir\returned.json" $again
    foreach ($key in 'sarah','andreja') {
        $actor = $again.actors[$key]
        Assert-Test ($actor.loaded -and $actor.ref -eq $first.actors[$key].ref -and
            $actor.appearance.generatedFace) "$key returned with the published face"
    }
    Assert-Test ($again.clones[0].ref -eq $first.clones[0].ref -and $again.clones[0].appearance.generatedFace -and
        $again.clones[0].appearance.faceSource -eq 0x124AD) 'The original clone recovered its configured face'
    $null = Invoke-ConsoleCommand 'player.placeatme 000124A4 1'
    $null = Wait-Observed 'Compositor accepted timeout fixture' {
        (Read-SharedText $identityLogPath).Contains('composition started for base=0x000124A4')
    } { param($v) $v } 15
    $null = Invoke-ConsoleCommand 'player.placeatme 000143A0 1'
    $null = Wait-Observed 'Injected timeout disabled only its base' {
        (Read-SharedText $identityLogPath).Contains('composition timed out for base=0x000124A4, disabling base')
    } { param($v) $v } 42
    $null = Wait-Observed 'Unrelated preset published after timeout' {
        (Read-SharedText $identityLogPath).Contains('publication barrier cleared for base=0x000143A0')
    } { param($v) $v } 15
    $post = Get-IdentitySnapshot
    Assert-Test (!$post.timeoutBaseGenerated -and $post.actors.json.appearance.generatedFace) 'Only the successful base published its face'
    Write-JsonFile "$snapshotDir\timeout.json" $post
    $script:Run.recovery = @{cell=$first.cell; away=$away.cellFormId; ref=$id; timeoutBase=0x124A4}
}

function Test-IdentityRefusedLoad {
    Assert-IdentitySaveFolder $saveOwner
    if (Get-ChildItem -LiteralPath $saveOwner.path -File -Filter 'Quicksave*.sfs') { throw '[blocked] Expected empty quicksave slot.' }
    $before = Get-IdentityEvents
    $null = Invoke-ConsoleCommand 'qload'
    $after = Wait-Observed 'Empty quickload slot refused by the engine' { Get-IdentityEvents } {
        param($v) $v.refusals -gt $before.refusals
    } 25
    Assert-Test ($after.loads -eq $before.loads -and $after.resets -eq $before.resets) 'Refusal preserved the current world'
    Wait-IdentityGameplay $script:Capture.snapshot.cell
    Assert-IdentityResumed 'refusal'
    $script:Run.lifecycle = @{session=$script:Capture.session; start=$before; refused=$after}
    if ($RecoveryHash) { $script:Run.lifecycle.recovery = $script:Run.recovery }
}

function Get-IdentityGroup([int]$Count) {
    $prior = ''
    $watch = [Diagnostics.Stopwatch]::StartNew()
    do {
        $s = Read-IdentitySnapshot
        if ($s.cell -eq $script:Capture.snapshot.cell -and $s.actors.Count -eq 5 -and
            $s.actors.sarah.loaded -and $s.actors.andreja.loaded -and $s.clones.Count -eq $Count -and
            !@($s.clones | Where-Object { !$_.loaded -or !$_.appearance.generatedFace }).Count) {
            $current = $s | ConvertTo-Json -Compress -Depth 20
            if ($prior -ceq $current) { return $s }
            $prior = $current
        } else { $prior = '' }
        Start-Sleep -Milliseconds 250
    } while ($watch.Elapsed.TotalSeconds -lt 20)
    Write-JsonFile "$snapshotDir\unstable.json" $s
    throw "[failed] Expected $Count loaded clones with generated faces after load."
}

function Invoke-IdentityReload([string]$Name, [string]$Command, [int]$Count) {
    $before = Get-IdentityEvents
    $null = Invoke-ConsoleCommand $Command
    $after = Wait-Observed "Load completed for $Name" { Get-IdentityEvents } {
        param($v) $v.loads -gt $before.loads
    } 55
    Wait-IdentityGameplay $script:Capture.snapshot.cell
    $sample = Get-IdentityGroup $Count
    Write-JsonFile "$snapshotDir\$Name.json" $sample
    $script:Run.lifecycle[$Name] = $after
    Assert-Test (@($sample.clones | Where-Object scale -eq 125).Count -eq 1) "Original marked clone in $Name"
    if ($Count -eq 2) { Assert-Test (@($sample.clones | Where-Object scale -eq 135).Count -eq 1) "Second marked clone in $Name" }
    foreach ($row in $sample.clones) {
        Assert-ReloadedFace $row.appearance $script:Capture.snapshot.clones[0].appearance "clone-$($row.scale)" $Name
    }
    foreach ($key in $sample.actors.Keys) {
        Assert-ReloadedFace $sample.actors[$key].appearance $script:Capture.snapshot.actors[$key].appearance $key $Name
    }
}

function Assert-ReloadedFace($Actual, $Expected, [string]$Actor, [string]$Phase) {
    $same = ($Actual | ConvertTo-Json -Depth 20 -Compress) -ceq ($Expected | ConvertTo-Json -Depth 20 -Compress)
    $message = "$Actor face matched in $Phase"
    if (!$same) {
        $changed = @($Expected.Keys | Where-Object {
            !$Actual.ContainsKey($_) -or
                (ConvertTo-Json -InputObject $Actual[$_] -Depth 20 -Compress) -cne
                (ConvertTo-Json -InputObject $Expected[$_] -Depth 20 -Compress)
        })
        $message = "$Actor appearance changed in $Phase [$($changed -join ', ')]"
    }
    Assert-Test $same $message
}

function Invoke-IdentityReloads {
    if (!$AllSaveTypes) { $script:Run.lifecycle.quick = Save-IdentitySlot quick }
    $null = Invoke-ConsoleCommand 'player.placeatme 000124AD 1 1'
    $two = Get-IdentityGroup 2
    $new = @($two.clones | Where-Object scale -ne 125)
    Assert-Test ($new.Count -eq 1) 'Second generated actor created'
    $null = Invoke-ConsoleCommand ('{0:X8}.setscale 1.35' -f $new[0].ref)
    $pair = Get-IdentityGroup 2
    Assert-Test (@($pair.clones | Where-Object scale -eq 135).Count -eq 1) 'Marked second generated actor'
    Write-JsonFile "$snapshotDir\pair.json" $pair
    # Keep the original capture and its named file hash separate from this second save.
    $original = $script:Capture
    try {
        $script:Capture = @{phase='pair-save'; snapshot=$pair}
        Save-IdentityGame 'identitypair'
        $script:Run.lifecycle.pair = $script:Capture.saved
    } finally { $script:Capture = $original }
    Invoke-IdentityReload 'quick-one' 'qload' 1
    Invoke-IdentityReload 'named-pair' 'load identitypair' 2
    Invoke-IdentityReload 'quick-two' 'qload' 1
}

function Invoke-IdentityMenu {
    if ($RecoveryHash) {
        $null = Invoke-ConsoleCommand 'player.placeatme 0029A8EB 1'
        $null = Wait-Observed 'Composition pending before menu reset' {
            (Read-SharedText $identityLogPath).Contains('composition started for base=0x0029A8EB')
        } { param($v) $v } 12
    }
    $before = Get-IdentityEvents
    if ($ExitSave) {
        $script:Capture.extraSaves.exit = Save-IdentitySlot exit
        Write-JsonFile "$snapshotDir\active.json" $script:Capture
    } else { $null = Invoke-ConsoleCommand 'savequit' }
    $after = Wait-Observed 'Engine returned to Main Menu and reset the world' { Get-IdentityEvents } {
        param($v) $v.menus -gt $before.menus -and $v.resets -gt $before.resets
    } 50
    $script:Run.lifecycle.menu = $after
    Write-JsonFile "$snapshotDir\lifecycle.json" $script:Run.lifecycle
    if ($AlternateSave) { Invoke-IdentityAlternate $after }
    if ($RecoveryHash) {
        $text = Read-SharedText $identityLogPath
        Assert-Test (!$text.Contains('timed out for base=0x0029A8EB') -and
            !$text.Contains('publication barrier cleared for base=0x0029A8EB')) 'Reset retired pending composition'
    }
}

function Invoke-IdentityAlternate($Menu) {
    Assert-IdentitySaveFolder $saveOwner
    $dest = Join-Path $saveOwner.path 'identityalternate.sfs'
    [IO.File]::Copy((Resolve-Path -LiteralPath $AlternateSave).Path, $dest, $false)
    if ((Get-FileHash -LiteralPath $dest).Hash -cne $AlternateHash -or $AlternateHash -eq $script:Capture.fixture) {
        throw '[blocked] Alternate save mismatch or reused baseline.'
    }
    $game = Get-OwnedGame
    if (!$game -or $game.Id -ne $script:Session.pid) { throw '[blocked] Lost menu session.' }
    $signal = [Threading.EventWaitHandle]::OpenExisting("Local\OSFIdentityMenuLoad-$($game.Id)")
    try { $null = $signal.Set() } finally { $signal.Dispose() }
    $loaded = Wait-Observed 'Alternate save loaded from Main Menu' { Get-IdentityEvents } {
        param($v) $v.loads -gt $Menu.loads
    } 65
    $state = Wait-Observed 'Alternate character reached gameplay' { Get-GameState } {
        param($s) $s.loaded -and !$s.snapshotStale -and !$s.menus.Count -and $s.cellFormId
    } 45
    $null = Invoke-ConsoleCommand 'player.placeatme 000124AD 1 1'
    $sample = Wait-Observed 'New character has a newly generated clone' { Read-IdentitySnapshot } {
        param($s) $s.cell -eq $state.cellFormId -and $s.clones.Count -eq 1 -and
            $s.clones[0].loaded -and $s.clones[0].appearance.generatedFace
    } 30
    Write-JsonFile "$snapshotDir\alternate.json" $sample
    # currentPlayerID can be zero for both console-named saves. Ask the
    # engine to identify the loaded character in a fresh private save.
    $proof = Save-IdentitySlot auto -AfterSwitch
    $proof.source = [IO.Path]::GetFileNameWithoutExtension($AlternateSave)
    $script:Run.lifecycle.characterSave = $proof
    $script:Run.lifecycle.alternate = $loaded
    Write-JsonFile "$snapshotDir\lifecycle.json" $script:Run.lifecycle
    Assert-Test ((Get-FileHash -LiteralPath $AlternateSave).Hash -ceq $AlternateHash) 'Alternate source unchanged'
}
