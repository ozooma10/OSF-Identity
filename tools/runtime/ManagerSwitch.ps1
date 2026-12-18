function Add-IdentitySelectionConflicts([string]$PacksRoot) {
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

# The private probe invokes the manager and reads fresh NPCs on the native drain.
function Invoke-IdentityManagerSwitch {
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
        if (Test-Path -LiteralPath $probeLog) { return [string](Get-Content -LiteralPath $probeLog -Raw -ErrorAction SilentlyContinue) }
        return ''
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
        # Keep distinct visual checks within the relay budget even on a 4K runner.
        if ($Step -in 'portrait-first','portrait-rotated','portrait-zoom','active','vanilla','portrait-next') {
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
        Assert-Test ($target -eq $firstName -and $fresh -match "look=\[$Look\] pending=$Pending feedback=\[\]") "Live selection $Step" $fresh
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
    Open-Andreja
    $revert = Test-IdentitySwitch 'vanilla-reopen' 'Original look' 0
    Assert-Test ($revert -eq $vanilla) 'Committed vanilla still matches after reopen' @($vanilla,$revert)
    Send-PortraitRequest Details
    Start-Sleep -Seconds 1
    Send-PortraitRequest Pack
    $reapply = Test-IdentitySwitch 'pack-return' 'osf\.identity companion smoke' 1
    Assert-Test ($reapply -eq $active) 'Pack reapplied after live restore' @($active,$reapply)
    Close-Portrait
    Open-Andreja
    $committed = Test-IdentitySwitch 'pack-reopen' 'osf\.identity companion smoke' 0
    Assert-Test ($committed -eq $active) 'Pack matches after close and reopen' @($active,$committed)
    Send-PortraitRequest Other
    $secondName = Test-PortraitFrame 'portrait-next'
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
    Close-Portrait
    Send-PortraitRequest End
    $probe = Get-ProbeText
    $probe | Set-Content -LiteralPath (Join-Path $runPath 'portrait.log')
    Assert-Test ($probe -match 'rotation accepted' -and $probe -match 'zoom accepted') 'Portrait accepted camera input' $probe
    Assert-Test ($probe -notmatch 'accepted=false') 'Manager accepted every requested change' $probe
    Assert-Test ($firstName -and $secondName -and $reopened) 'Manager rendered a ready portrait on open, selection and reopen' $probe
    Assert-Test ($secondName -eq 'Sarah Morgan' -and $reopened -eq 'Andreja' -and $probe -match 'Portrait probe moved=true') 'Manager switched the portrait target' @($firstName,$secondName,$reopened)
    Assert-Test ([regex]::Matches($probe,'Portrait probe closed=true').Count -eq 4) 'Manager closed four times' $probe
    $resumed = Get-GameState
    Start-Sleep -Seconds 2
    $current = Get-GameState
    Assert-Test ($current.loaded -and -not $current.snapshotStale -and $current.tickCount -gt $resumed.tickCount) 'Gameplay responsive after closing manager' $current
    $identityLog = Get-Content -LiteralPath (Join-Path $script:Run.logs 'OSF Identity.log') -Raw
    Assert-IdentityLog $identityLog
    Assert-Test ($identityLog.Contains('referenced_preset_missing') -and
        [regex]::Matches($identityLog,'duplicate_target').Count -eq 2) 'A missing reference still conflicts with its sibling'
    Assert-Test ($identityLog -match 'preset issue: .*00Problems' -and $identityLog -notmatch 'preset issue: .*zzUnread' -and
        $identityLog -match "pack='zzUnread'.*reason=alphabetical" -and
        $identityLog.Contains('preset selection overview: 2 winning, 1 unevaluated')) 'Sarah fell back without reading the shadowed file'
    Assert-Test ($identityLog -match 'preset issue: 01NoGroup.*missing_slider_group' -and
        $identityLog -match 'preset issue: 02Alias.*duplicate_numeric_id') 'Rejected missing groups and conflicting IDs at parse time'
    $colors = [regex]::Matches($identityLog, "preset rejected: preset='03Palette.*code='color_catalog_atom_not_found'")
    Assert-Test ($colors.Count -eq 2 -and $colors.Value -match "field='HairColor' value='MissingHairColor'" -and
        $colors.Value -match "field='EyeColor' value='MissingEyeColor'") 'Checked hair and eye palettes and skipped the absent beard'
    Assert-Test ($before[0] -match '00005983 .*layers=9 hair=\[Blonde\] skin=2') 'Applied the valid fallback to Sarah' $before
    $writes = [regex]::Matches($identityLog, "live switched base=0x000059A7 to pack='([^']+)'")
    Assert-Test ($writes.Count -eq 2 -and $writes[0].Groups[1].Value -eq 'vanilla' -and
        $writes[1].Groups[1].Value -eq 'osf.identity-companion-smoke') 'Only the two committed choices reached the drain'
}
