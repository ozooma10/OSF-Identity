function Add-IdentitySelectionConflicts([string]$PacksRoot) {
    # Folder-only packs keep the two preview NPCs unchanged while the list exceeds 17 rows.
    foreach ($i in 1..14) {
        $folder = Join-Path $PacksRoot ('zzWindow{0:D2}' -f $i)
        $null = [IO.Directory]::CreateDirectory($folder)
        Set-Content -LiteralPath "$folder\fixture.txt" -Value 'Navigation fixture'
    }
    $first = Join-Path $PacksRoot '00Problems\Starfield.esm'
    $last = Join-Path $PacksRoot 'zzUnread\Starfield.esm'
    $null = New-Item -ItemType Directory -Path $first,$last -Force
    # Sarah must fall through the first file and never parse the last one.
    Set-Content -LiteralPath "$first\5983.json","$last\5983.json" -Value '{truncated' -Encoding ascii
    # Andreja's duplicate contributes file diagnostics but no failed looks.
    Copy-Item -LiteralPath "$PacksRoot\osf.identity-companion-smoke\Starfield.esm\000059A7.npc" -Destination $first
    Set-Content -LiteralPath "$first\59A7.ref" -Value 'OSFMissingAndrejaFixture.npc' -Encoding ascii

    # Each higher-priority Sarah preset must fail before the companion look is applied.
    foreach ($name in '01NoGroup','02Alias','03Palette') {
        $null = New-Item -ItemType Directory -Path "$PacksRoot\$name\Starfield.esm" -Force
    }
    $ck = Get-Content -LiteralPath "$PacksRoot\osf.identity-companion-smoke\Starfield.esm\00005983.npc" -Raw | ConvertFrom-Json
    $slider = $ck.FacialBoneRegionDataA[0].SlidersA[0]
    $group = $slider.GroupName
    $slider.GroupName = ''
    $ck | ConvertTo-Json -Depth 20 | Set-Content -LiteralPath "$PacksRoot\01NoGroup\Starfield.esm\5983.npc" -Encoding ascii
    $json = Get-Content -LiteralPath "$PSScriptRoot\..\..\fixtures\osf-identity\Packs\osf.identity-chargen-smoke\Starfield.esm\00005638.json" -Raw
    $json.Replace('"2": 0.1', '"02": 0.5, "2": 0.1') | Set-Content -LiteralPath "$PacksRoot\02Alias\Starfield.esm\5983.json" -Encoding ascii

    $slider.GroupName = $group
    $ck.HairColor = 'MissingHairColor'
    $ck.EyeColor = 'MissingEyeColor'
    $ck.FacialHairColor = 'AbsentBeardColor'
    $ck | ConvertTo-Json -Depth 20 | Set-Content -LiteralPath "$PacksRoot\03Palette\Starfield.esm\5983.npc" -Encoding ascii
}

# Called only after Stash-IdentityManagerConfig has isolated the user's preferences.
function New-IdentityManagerFixture([string]$Case) {
    $path = Assert-ChildPath $script:GameDocuments (Join-Path $script:GameDocuments 'SFSE\OSFIdentity\manager.json')
    $fixture = @{ path=$path; case=$Case; warning=''; reason='alphabetical'; lock=$null }
    $json = switch ($Case) {
        Missing   { return $fixture }
        Healthy   { '{"schemaVersion":1,"disabledPacks":["KeepMe"],"npcOverrides":{"Absent.esm:123":{"mode":"pack","pack":"Uninstalled"}}}' }
        Diagnostics { '{"schemaVersion":1,"npcOverrides":{"Starfield.esm:5983":{"mode":"pack","pack":"03Palette"}}}' }
        Limit {
            # Exactly 4 MiB of valid ASCII JSON before the first edit adds an override.
            $prefix = '{"schemaVersion":1,"disabledPacks":["'
            $suffix = '"]}'
            $prefix + ('X' * (4MB - $prefix.Length - $suffix.Length)) + $suffix
        }
        Truncated {
            $fixture.warning = 'Invalid manager.json at byte'
            '{"schemaVersion":1,"packOrder":['
        }
        Locked {
            $fixture.warning = 'Cannot open manager.json.'
            '{"schemaVersion":1,"disabledPacks":["KeepMe"]}'
        }
        Future {
            $fixture.warning = 'Unsupported manager.json schemaVersion 99.'
            '{"schemaVersion":99,"packOrder":[{"name":"KeepMe"}]}'
        }
        Partial {
            $fixture.warning = 'Invalid mode or pack for Absent.esm:00000123.'
            $fixture.reason = 'priority'
            '{"schemaVersion":1,"packOrder":["00Problems","01NoGroup","02Alias","03Palette","osf.identity-companion-smoke"],"npcOverrides":{"Absent.esm:123":{"mode":"pack"}}}'
        }
        Conflict {
            $fixture.warning = 'Duplicate override for Starfield.esm:000059A7.'
            '{"schemaVersion":1,"npcOverrides":{"Starfield.esm:59a7":{"mode":"vanilla"},"STARFIELD.ESM:000059A7":{"mode":"pack","pack":"Uninstalled"}}}'
        }
        default { throw "[blocked] Unknown manager fixture $Case" }
    }
    $null = [IO.Directory]::CreateDirectory((Split-Path $path))
    $stream = [IO.File]::Open($path, [IO.FileMode]::CreateNew)
    try { $stream.Write([Text.Encoding]::UTF8.GetBytes($json)) } finally { $stream.Dispose() }
    $fixture.hash = (Get-FileHash -LiteralPath $path).Hash
    if ($Case -eq 'Locked') {
        $fixture.lock = [IO.File]::Open($path, 'Open', 'Read', 'None')
    }
    return $fixture
}

# The private probe invokes the manager and reads fresh NPCs on the native drain.
function Invoke-IdentityManagerSwitch($Fixture) {
    # Release the startup lock before editing. A stray writer would now succeed.
    if ($Fixture.lock) { $Fixture.lock.Dispose() }
    $feedback = if ($Fixture.warning) { [regex]::Escape('Session only. ' + $Fixture.warning) } else { '' }
    if ($Fixture.case -eq 'Truncated') { $feedback += ' \d+\.' }
    function Assert-ManagerFile([string]$Mode) {
        $hash = (Get-FileHash -LiteralPath $Fixture.path).Hash
        if ($Fixture.warning -or $Fixture.case -eq 'Limit') {
            Assert-Test ($hash -ceq $Fixture.hash) "Preserved $($Fixture.case) manager.json after $Mode" $hash
            return
        }
        $prefs = Get-Content -LiteralPath $Fixture.path -Raw | ConvertFrom-Json -AsHashtable
        $choice = $prefs.npcOverrides['Starfield.esm:000059A7']
        Assert-Test ($choice.mode -eq $Mode -and ($Mode -eq 'vanilla' -or $choice.pack -eq 'osf.identity-companion-smoke')) "Saved $Mode to manager.json" $prefs
        if ($Fixture.case -eq 'Healthy') {
            Assert-Test ($prefs.disabledPacks -contains 'KeepMe' -and
                $prefs.npcOverrides['Absent.esm:00000123'].pack -eq 'Uninstalled') 'Preserved absent pack preferences' $prefs
        }
    }
    $gameProc = Get-OwnedGame
    $runPath = $script:Run.path
    function Send-PortraitRequest([string]$Action) {
        $proc = Get-OwnedGame
        if (-not $proc -or $proc.Id -ne $gameProc.Id) { throw 'Test session lost its game' }
        $signal = [Threading.EventWaitHandle]::OpenExisting("Local\OSFPortraitProbe-$($proc.Id)-$Action")
        try { if (-not $signal.Set()) { throw "Unable to signal $Action" } } finally { $signal.Dispose() }
    }
    $probeLog = Join-Path $script:GameDocuments 'SFSE\Logs\OSFPortraitProbe.log'
    function Get-ProbeText {
        if (Test-Path -LiteralPath $probeLog -PathType Leaf) { return [string](Read-SharedText $probeLog) }
        return ''
    }
    function Test-NavigationStep([string]$Action, [string]$Expected, [bool]$Accepted = $true) {
        $offset = (Get-ProbeText).Length
        Send-PortraitRequest $Action
        for ($attempt = 0; $attempt -lt 20; $attempt++) {
            Start-Sleep -Milliseconds 150
            $reply = (Get-ProbeText).Substring($offset)
            if ($reply -match 'Portrait command .*accepted=') { break }
        }
        Assert-Test ($reply -match "Portrait command .*accepted=$Accepted") "Navigation $Action returned $Accepted" $reply
        Start-Sleep -Milliseconds 60
        Send-PortraitRequest Read
        for ($attempt = 0; $attempt -lt 20; $attempt++) {
            Start-Sleep -Milliseconds 150
            $reply = (Get-ProbeText).Substring($offset)
            if ($reply.Contains('Navigation tab=')) { break }
        }
        Assert-Test ($reply.Contains($Expected)) "Navigation $Action showed $Expected" $reply
        return $reply
    }

    function Open-Andreja {
        # The Nearby group can put Sarah first on some saves.
        Send-PortraitRequest Open
        Start-Sleep -Seconds 1
        $offset = (Get-ProbeText).Length
        for ($i=0; $i -lt 8; $i++) {
            Send-PortraitRequest Read
            Start-Sleep -Milliseconds 500
            $txt = Get-ProbeText
            if ($txt.Length -gt $offset -and $txt.Substring($offset) -match 'count=2 target=true name=\[(Andreja|Sarah Morgan)\]') {
                if ($Matches[1] -eq 'Sarah Morgan') { Send-PortraitRequest Other }
                return
            }
        }
        throw '[failed] Could not identify the selected portrait fixture'
    }
    function Test-PortraitFrame([string]$Step) {
        Start-Sleep -Seconds 4
        $offset = (Get-ProbeText).Length
        $ready = $null
        for ($i=0; $i -lt 6; $i++) {
            Send-PortraitRequest Read
            Start-Sleep -Milliseconds 600
            $txt = Get-ProbeText
            if ($txt.Length -gt $offset -and $txt.Substring($offset) -match 'Portrait probe state=3 count=2 target=true name=\[([^\]]+)\]') {
                $ready = $Matches[1]
                break
            }
        }
        # Keep distinct visual checks within the 8-PNG relay budget even on a 4K runner.
        # Diagnostics adds 3 technical/disabled captures, so it takes 3 key portrait captures (8 total).
        $portraitShots = if ($Fixture.case -eq 'Diagnostics') {
            @('portrait-first', 'active', 'vanilla')
        } else {
            @('portrait-first', 'portrait-rotated', 'portrait-zoom', 'active', 'vanilla', 'portrait-next')
        }
        if ($Step -in $portraitShots) {
            $null = Save-Capture $Step
        }
        Add-Evidence 'portrait' "Observed $Step" @{target=$ready; probe=(Get-ProbeText).Substring($offset)}
        return $ready
    }
    function Close-Portrait {
        Send-PortraitRequest Close
        Start-Sleep -Seconds 2
        Send-PortraitRequest Closed
        Start-Sleep -Seconds 1
    }
    Open-Andreja
    $firstName = Test-PortraitFrame 'portrait-first'
    Assert-Test ($firstName -eq 'Andreja') 'Selected Andreja before switching looks' (Get-ProbeText)
    Send-PortraitRequest Orbit
    $rotated = Test-PortraitFrame 'portrait-rotated'
    Send-PortraitRequest Zoom
    $zoomed = Test-PortraitFrame 'portrait-zoom'
    Assert-Test ($rotated -eq $firstName -and $zoomed -eq $firstName) 'Orbit and zoom retained the portrait target' (Get-ProbeText)
    function Test-IdentitySwitch([string]$Step,[string]$Look,[int]$Pending) {
        $off = (Get-ProbeText).Length
        $target = Test-PortraitFrame $Step
        $fresh = (Get-ProbeText).Substring($off)
        if ($Fixture.case -eq 'Limit' -and $Step -ne 'active') {
            $feedback = [regex]::Escape("Couldn't save manager.json: Settings exceed 4 MiB. Reduce the number of saved choices.")
        }
        Assert-Test ($target -eq $firstName -and $fresh -match "look=\[$Look\] pending=$Pending feedback=\[$feedback\]") "Live selection $Step" $fresh
        $observed = [regex]::Matches($fresh,'Base [0-9A-F]{8} morph=[^\n\r]+') | ForEach-Object Value | Select-Object -Last 2
        Assert-Test (@($observed).Count -eq 2) 'Both NPC bases observed' $fresh
        return ($observed -join '|')
    }
    Send-PortraitRequest Details
    Start-Sleep -Seconds 1
    $active = Test-IdentitySwitch 'active' 'osf\.identity companion smoke' 0
    Send-PortraitRequest Original
    $vanilla = Test-IdentitySwitch 'vanilla' 'Original look' 1
    $before = $active.Split('|')
    $after = $vanilla.Split('|')
    Assert-Test ($before[0] -eq $after[0] -and $before[1] -ne $after[1] -and
        $before[1] -match '000059A7 .*layers=9 hair=\[Blonde\] skin=2' -and
        $after[1] -match '000059A7 .*layers=11 hair=\[Black\] skin=3') 'Preview changed Andreja and left Sarah alone' @($active,$vanilla)
    Send-PortraitRequest Pack
    $undo = Test-IdentitySwitch 'undo' 'osf\.identity companion smoke' 0
    Assert-Test ($active -eq $undo) 'Undo restored the pack on the same base' @($active,$undo)
    Send-PortraitRequest Original
    $again = Test-IdentitySwitch 'vanilla-repeat' 'Original look' 1
    Assert-Test ($again -eq $vanilla) 'Repeated preview restored the same vanilla appearance' @($vanilla,$again)
    Close-Portrait
    Assert-ManagerFile vanilla
    Open-Andreja
    $revert = Test-IdentitySwitch 'vanilla-reopen' 'Original look' 0
    Assert-Test ($revert -eq $vanilla) 'Committed vanilla still matches after reopen' @($vanilla,$revert)
    Send-PortraitRequest Details
    Start-Sleep -Seconds 1
    Send-PortraitRequest Pack
    $reapply = Test-IdentitySwitch 'pack-return' 'osf\.identity companion smoke' 1
    Assert-Test ($reapply -eq $active) 'Pack reapplied after live restore' @($active,$reapply)
    Close-Portrait
    Assert-ManagerFile pack
    Open-Andreja
    $committed = Test-IdentitySwitch 'pack-reopen' 'osf\.identity companion smoke' 0
    Assert-Test ($committed -eq $active) 'Pack matches after close and reopen' @($active,$committed)
    Send-PortraitRequest Other
    $secondName = Test-PortraitFrame 'portrait-next'
    if ($Fixture.case -eq 'Diagnostics') {
        $pin = Test-NavigationStep Details 'detail=[Sarah Morgan] subtitle=[Needs attention] problems=1'
        Assert-Test ($pin.Contains('look=[osf.identity companion smoke]') -and $pin.Contains('Uses a custom hair')) 'Failed palette pin keeps the active fallback' $pin
        $first = Test-NavigationStep Technical 'FAILED PACK|03Palette'
        Assert-Test ($first.Contains('DETAIL|') -and $first.Contains('MissingHairColor') -and $first.Contains('MissingEyeColor')) 'Visible technical details describe the failed palette' $first
        $null = Save-Capture 'technical-first'
        if ($first.Contains('NEXT')) {
            $last = Test-NavigationStep Right 'FIRST'
            $pages = $first + $last
            Assert-Test ($pages.Contains('ACTIVE PACK|osf.identity-companion-smoke') -and $pages.Contains('LAYERS / PARTS') -and
                !$last.Contains('FAILED PACK|')) 'Both pages expose the active fallback and last technical rows' $pages
            $null = Save-Capture 'technical-last'
            $null = Test-NavigationStep Right 'FAILED PACK|03Palette'
        } else {
            Assert-Test ($first.Contains('ACTIVE PACK|osf.identity-companion-smoke') -and $first.Contains('LAYERS / PARTS') -and
                $first.Contains('RUNTIME STATE|Ready')) 'Single technical page exposes all rows without pagination' $first
        }
        $null = Test-NavigationStep Back 'row=[Sarah Morgan]'
    }
    Close-Portrait
    Open-Andreja
    $reopened = Test-PortraitFrame 'portrait-reopen'
    Send-PortraitRequest Packs
    Start-Sleep -Seconds 1
    $offset = (Get-ProbeText).Length
    Send-PortraitRequest Read
    Start-Sleep -Milliseconds 700
    $packs = (Get-ProbeText).Substring($offset)
    $null = Save-Capture 'pack-problems'
    Assert-Test ($packs.Contains("attention=[1 look can't load.]")) 'Pack banner counts failed looks separately from file issues' $packs
    $scroll = Test-NavigationStep Scroll 'tab=1 offset=2 item=2 total=20 highlights=1 row=[02Alias]'
    Assert-Test ($scroll.Contains('name=[Sarah Morgan]')) 'Wheel selection previews Sarah' $scroll
    $null = Save-Capture 'pack-scrolled'
    $opened = Test-NavigationStep Details 'detail=[02Alias] subtitle=[Priority #3 of 20'
    Assert-Test ($opened.Contains('name=[Sarah Morgan]')) 'Accept opens the highlighted pack with the same preview' $opened
    $null = Test-NavigationStep ShowPeople 'total=1 highlights=1 row=[Sarah Morgan] filter=[02Alias]'
    $top = 'tab=1 offset=0 item=0 total=20 highlights=1 row=[00Problems] filter=[]'
    $null = Test-NavigationStep ToggleTab $top
    # The SWF closes when Back returns false. The probe invokes the native command directly.
    $null = Test-NavigationStep Back $top $false
    $null = Test-NavigationStep Details 'detail=[00Problems] subtitle=[Priority #1 of 20'
    $null = Test-NavigationStep MoveUp 'feedback=[Already at the top.]' $false
    $down = Test-NavigationStep MoveDown 'detail=[00Problems] subtitle=[Priority #2 of 20'
    if ($Fixture.case -eq 'Limit') { $feedback = [regex]::Escape("Couldn't save manager.json: Settings exceed 4 MiB. Reduce the number of saved choices.") }
    Assert-Test ($down -match "feedback=\[$feedback\]") 'Successful direct click cleared only the transient error' $down
    $null = Test-NavigationStep Back 'item=1 total=20 highlights=1 row=[00Problems]'
    $null = Test-NavigationStep Details 'detail=[00Problems] subtitle=[Priority #2 of 20'
    $null = Test-NavigationStep ResetOrder 'detail=[00Problems] subtitle=[Priority #1 of 20'
    $null = Test-NavigationStep Back $top

    if ($Fixture.case -eq 'Diagnostics') {
        # Turn off the unread loser before the winner so it stays unread.
        $order = @('00Problems','01NoGroup','02Alias','03Palette','osf.identity companion smoke','zzUnread')
        $current = 0
        foreach ($index in 0,1,2,3,5,4) {
            while ($current -lt $index) { $current++; $null = Test-NavigationStep Next "row=[$($order[$current])]" }
            while ($current -gt $index) { $current--; $null = Test-NavigationStep Previous "row=[$($order[$current])]" }
            $null = Test-NavigationStep Details "detail=[$($order[$index])]"
            $null = Test-NavigationStep Pack 'Turned off'
            $null = Test-NavigationStep Back "row=[$($order[$index])]"
        }
        $off = Test-NavigationStep ToggleTab 'tab=0 offset=0 item=0 total=2'
        if ($off.Contains('row=[Andreja]')) {
            $off = Test-NavigationStep Next 'row=[Sarah Morgan]'
        } else {
            $null = Test-NavigationStep Next 'row=[Andreja]'
            $off = Test-NavigationStep Previous 'row=[Sarah Morgan]'
        }
        Assert-Test ($off.Contains('name=[Sarah Morgan] look=[Original look]') -and $off.Contains('problems=0')) 'No false attention when every pack is off' $off
        $null = Save-Capture 'technical-disabled'
        $null = Test-NavigationStep Packs $top
        foreach ($index in 0..5) {
            if ($index) { $null = Test-NavigationStep Next "row=[$($order[$index])]" }
            $null = Test-NavigationStep Details "detail=[$($order[$index])]"
            $null = Test-NavigationStep Pack ' active]'
            $null = Test-NavigationStep Back "row=[$($order[$index])]"
        }
    }

    Close-Portrait
    Assert-ManagerFile pack
    Send-PortraitRequest End
    $probe = Get-ProbeText
    $probe | Set-Content -LiteralPath (Join-Path $runPath 'portrait.log')
    Assert-Test ($probe -match 'rotation accepted' -and $probe -match 'zoom accepted') 'Portrait accepted camera input' $probe
    Assert-Test ([regex]::Matches($probe, 'accepted=false').Count -eq 2) 'Only unfiltered Back and moving above the top were rejected' $probe
    Assert-Test ($firstName -and $secondName -and $reopened) 'Manager rendered a ready portrait on open, selection and reopen' $probe
    Assert-Test ($secondName -eq 'Sarah Morgan' -and $reopened -eq 'Andreja' -and $probe -match 'Portrait probe moved=true') 'Manager switched the portrait target' @($firstName,$secondName,$reopened)
    Assert-Test ([regex]::Matches($probe,'Portrait probe closed=true').Count -eq 4) 'Manager closed four times' $probe
    $resumed = Get-GameState
    Start-Sleep -Seconds 2
    $current = Get-GameState
    Assert-Test ($current.loaded -and -not $current.snapshotStale -and $current.tickCount -gt $resumed.tickCount) 'Gameplay responsive after closing manager' $current
    $identityLog = Get-Content -LiteralPath (Join-Path $script:Run.logs 'OSF Identity.log') -Raw
    Assert-IdentityLog $identityLog
    if ($Fixture.warning) {
        Assert-Test ($identityLog.Contains('[ManagerConfig] session only') -and
            $identityLog.Contains($Fixture.warning)) 'Logged why the config is protected' $Fixture.warning
    }
    Assert-Test ($identityLog.Contains('referenced_preset_missing') -and
        [regex]::Matches($identityLog,'duplicate_target').Count -eq 2) 'A missing reference still conflicts with its sibling'
    Assert-Test ($identityLog -match 'preset issue: .*00Problems' -and $identityLog -notmatch 'preset issue: .*zzUnread' -and
        $identityLog -match "pack='zzUnread'.*reason=$($Fixture.reason)" -and
        $identityLog.Contains('preset selection overview: 2 winning, 1 unevaluated')) 'Sarah fell back without reading the shadowed file'
    Assert-Test ($identityLog -match 'preset issue: 01NoGroup.*missing_slider_group' -and
        $identityLog -match 'preset issue: 02Alias.*duplicate_numeric_id') 'Rejected missing groups and conflicting IDs at parse time'
    $colors = [regex]::Matches($identityLog, "preset rejected: preset='03Palette.*code='color_catalog_atom_not_found'")
    Assert-Test ($colors.Count -eq 2 -and $colors.Value -match "field='HairColor' value='MissingHairColor'" -and
        $colors.Value -match "field='EyeColor' value='MissingEyeColor'") 'Checked hair and eye palettes and skipped the absent beard'
    Assert-Test ($before[0] -match '00005983 .*layers=9 hair=\[Blonde\] skin=2') 'Applied the valid fallback to Sarah' $before
    $writes = [regex]::Matches($identityLog, "live switched base=0x(000059A7|00005983) to pack='([^']+)'")
    $expected = if ($Fixture.case -eq 'Diagnostics') { 4 } else { 2 }
    Assert-Test ($writes.Count -eq $expected -and
        $writes[0].Groups[1].Value -eq '000059A7' -and $writes[0].Groups[2].Value -eq 'vanilla' -and
        $writes[1].Groups[1].Value -eq '000059A7' -and $writes[1].Groups[2].Value -eq 'osf.identity-companion-smoke') 'Andreja committed Original and then the pack' $writes.Count
    if ($Fixture.case -eq 'Diagnostics') {
        # Both bases were previewed with all packs off. Closing republishes both restored looks.
        $restored = $writes[2,3] | ForEach-Object { $_.Groups[1].Value + '=' + $_.Groups[2].Value } | Sort-Object
        Assert-Test (($restored -join ',') -eq '00005983=osf.identity-companion-smoke,000059A7=osf.identity-companion-smoke') 'Restored both previewed NPCs exactly once' $restored
    }
}
