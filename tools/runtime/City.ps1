# Private Neon Core scene. Never send desktop input or change the source profile.
function Get-CityState {
    $s = Get-GameState
    if ($s.snapshotStale -or !$s.loaded -or $s.cellFormId -ne 0x71D5A -or $s.menus.Count -or
        $s.sessionId -ne $script:Session.sessionId) { throw '[blocked] Lost live Neon Core gameplay.' }
    return $s
}

function Read-CityFrames {
    $game = Get-OwnedGame
    if (!$game -or $game.Id -ne $script:Session.pid) { throw '[blocked] Game changed.' }
    $map = [IO.MemoryMappedFiles.MemoryMappedFile]::OpenExisting(
        "Local\OSFIdentityFrames-$($game.Id)", [IO.MemoryMappedFiles.MemoryMappedFileRights]::Read)
    try {
        $view = $map.CreateViewAccessor(0, 32 + 16 * 131072, [IO.MemoryMappedFiles.MemoryMappedFileAccess]::Read)
        try {
            $n = $view.ReadInt32(4)
            $problem = $view.ReadInt32(8)
            $installed = $view.ReadInt32(12)
            if ($problem -or $installed -ne 1 -or $n -lt 2 -or $n -gt 131072 -or
                $view.ReadInt32(0) -ne $game.Id -or $view.ReadInt64(16) -ne [Diagnostics.Stopwatch]::Frequency -or
                $view.ReadInt64(24) -ne [long]$script:Session.processStartFileTime) {
                throw "[blocked] Invalid frame observer count=$n error=$problem installed=$installed"
            }
            [Threading.Thread]::MemoryBarrier()
            $bytes = [byte[]]::new(16 * $n)
            if ($view.ReadArray(32,$bytes,0,$bytes.Length) -ne $bytes.Length) { throw '[blocked] Short frame capture.' }
            return ,$bytes
        } finally { $view.Dispose() }
    } finally { $map.Dispose() }
}

function Measure-CityWindow([string]$Name, [int]$Seconds) {
    $before = Get-CityState
    $freq = [Diagnostics.Stopwatch]::Frequency
    $start = [Diagnostics.Stopwatch]::GetTimestamp()
    if ($Name -eq 'spawn') {
        if ($scale) { $null = Invoke-ConsoleCommand "bat $batch" }
        else { $null = Invoke-ConsoleCommand "player.placeatme $cityTemplate 24" }
    }
    $end = $start + $freq * $Seconds
    $delay = ($end - [Diagnostics.Stopwatch]::GetTimestamp()) * 1000 / $freq
    if ($delay -lt 0) { throw '[blocked] Command overran capture.' }
    Start-Sleep -Milliseconds ([int]$delay + 100)
    $after = Get-CityState
    if ($after.tickCount -le $before.tickCount) { throw '[blocked] Gameplay did not advance.' }
    $window = @{name=$Name; start=$start; end=$end; before=$before; after=$after}
    Add-Evidence 'frames' $Name $window
    return $window
}

function Invoke-IdentityCity {
    $enabled = $CityFrames -in 'On','Vanilla','ScaleActive','ScaleTrace'
    $ids = @()
    $hasDll = $CityFrames -ne 'Off'
    Set-IniValue $prefsIni 'Display' 'bDynamicResolutionEnabled' '0'
    Set-IniValue $prefsIni 'Display' 'bEnableVsync' '0'
    $prefs = (Get-FileHash -LiteralPath $prefsIni).Hash
    # Keep the same input archive for replay. The removed phase stages only the DLL.
    if (!$hasDll) { $payload = @($payload | Where-Object relative -NotLike '*.dll') }
    if ($CityFrames -in 'Empty','ScaleEmpty') {
        Set-IdentityPayload removed
        if (Test-Path -LiteralPath (Join-Path $pluginsDir 'OSFIdentity\Packs')) {
            throw '[blocked] Unexpected preset directory in the empty test mod.'
        }
    } else { Set-IdentityPayload active }
    if ($scale) {
        $ids = @(Get-Content (Join-Path $PSScriptRoot 'scale_ids.txt'))
        if ($ids.Count -ne 16 -or ($ids -cnotmatch '^00[0-9A-F]{6}$') -or
            @($ids | Sort-Object -Unique).Count -ne $ids.Count) { throw '[blocked] Bad scale manifest.' }
        $batch = 'osfi' + [guid]::NewGuid().ToString('N').Substring(0,10)
        $commands = @($ids | ForEach-Object { "player.placeatme $_ 1" })
        $commands | Set-Content -Encoding ascii -LiteralPath (Join-Path $stagedModDir "$batch.txt")
        $commands | Set-Content -Encoding ascii -LiteralPath (Join-Path $script:Run.path 'spawn.txt')
    }
    Start-IdentitySession city $hasDll
    $loaded = @((Get-OwnedGame).Modules | Where-Object ModuleName -eq 'OSFIdentityFrames.dll')
    if ($loaded.Count -ne 1 -or (Get-FileHash -LiteralPath $loaded[0].FileName).Hash -cne $FrameHash) {
        throw '[blocked] Wrong frame observer.'
    }
    $null = Read-CityFrames
    if ($hasDll) {
        $log = Read-SharedText (Join-Path $script:Run.logs 'OSF Identity.log')
        Assert-IdentityLog $log
        if ($enabled -and $scale) {
            Assert-Test ($log.Contains('startup apply complete: ready=0 awaitingAVM=16 failed=0') -and
                $log.Contains('overlay runtime armed')) '16 independent texture assignments armed'
        } elseif ($enabled) {
            Assert-Test ($log.Contains('startup apply complete: ready=1 awaitingAVM=6 failed=0') -and
                $log.Contains("shadowed by alphabetically earlier pack='01-stella'")) 'Seven winning assignments including Stella'
        } else {
            Assert-Test ($log.Contains('preset selection overview: 0 valid, 0 winning, 0 shadowed') -and
                $log.Contains('startup scan found no valid assignments') -and
                !$log.Contains('overlay runtime armed')) 'Zero assignments and inactive overlay runtime'
        }
    }
    $null = Invoke-ConsoleCommand 'coc CityNeonCore'
    $null = Wait-Observed 'Neon Core loaded' { Get-GameState } {
        param($s) $s -and !$s.snapshotStale -and $s.loaded -and $s.cellFormId -eq 0x71D5A -and !$s.menus.Count
    } 60
    Start-Sleep -Seconds 12
    $templateID = [Convert]::ToInt32($cityTemplate, 16)
    $empty = Read-IdentitySnapshot $templateID $ids
    if ($scale) {
        Write-JsonFile (Join-Path $snapshotDir 'ambient.json') $empty
        $script:Capture.batch = $batch
        $script:Capture.targets = $ids
        if (@($empty.actors.Keys | Where-Object { $_.Split('/')[0] -in $ids }).Count) {
            throw '[blocked] A target was already present in Neon.'
        }
    } else { Assert-Test ($empty.actors.template.base -eq $templateID) 'Observer selected the requested template' }
    Assert-Test ($empty.cell -eq 0x71D5A -and !$empty.clones.Count) 'No stress clones in initial crowd'
    $null = Save-Capture 'neon'
    Start-Sleep -Seconds 3
    $windows = @()
    $windows += Measure-CityWindow ambient 15
    $windows += Measure-CityWindow spawn $(if ($scale) { 10 } else { 5 })
    $crowd = Read-IdentitySnapshot $templateID $ids
    Write-JsonFile (Join-Path $snapshotDir 'spawn.json') $crowd
    if ($scale) { Assert-ScaleActors $crowd $enabled }
    $null = Save-Capture 'crowd'
    Start-Sleep -Seconds 5
    $windows += Measure-CityWindow crowded 25
    $final = Read-IdentitySnapshot $templateID $ids
    Write-JsonFile (Join-Path $snapshotDir 'crowded.json') $final
    $null = Save-Capture 'crowded'
    $frames = Read-CityFrames
    $path = Join-Path $script:Run.path 'frames.bin'
    [IO.File]::WriteAllBytes($path,$frames)
    $machine = [Text.Encoding]::UTF8.GetBytes("$env:COMPUTERNAME|$env:PROCESSOR_IDENTIFIER|$([Environment]::OSVersion.Version)")
    $script:Capture.city = $CityFrames
    $script:Capture.crowdTemplate = $cityTemplate
    $script:Capture.frequency = [Diagnostics.Stopwatch]::Frequency
    $script:Capture.windows = $windows
    $script:Capture.frameDll = $FrameHash
    $script:Capture.prefs = $prefs
    $script:Capture.machine = [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($machine))
    $script:Capture.sha256 = (Get-FileHash -LiteralPath $path).Hash
    if ($scale -and $ProfileHash) {
        $path = Join-Path $script:Run.path 'profile.bin'
        [IO.File]::WriteAllBytes($path, (Read-IdentityTrace $script:Session.pid))
        $script:Capture.traceEnd = [Diagnostics.Stopwatch]::GetTimestamp()
        $script:Capture.profile = (Get-FileHash -LiteralPath $path).Hash
    }
    Write-JsonFile (Join-Path $script:Run.path 'city.json') $script:Capture
    if ($CityFrames -eq 'Vanilla') {
        $problem = & python -B (Join-Path $PSScriptRoot 'city_preset.py') $CityBaseline $snapshotDir $cityTemplate --check 2>&1
        Assert-Test ($LASTEXITCODE -eq 0) 'Generated faces match the vanilla reference' "$problem"
    }
    if ($scale) {
        Assert-ScaleActors $final $enabled
    } else {
        foreach ($snapshot in @($crowd,$final)) {
            $actors = @($snapshot.clones | Where-Object loaded)
            $applied = @($actors | Where-Object { $_.appearance.generatedFace -and $_.appearance.faceSource -eq $templateID })
            Assert-Test ($actors.Count -eq 24 -and @($actors.ref | Sort-Object -Unique).Count -eq 24) '24 distinct loaded clones'
            Assert-Test ($applied.Count -eq $(if ($enabled) {24} else {0})) 'Expected Identity faces on the crowd'
        }
    }
    if ($hasDll) { Assert-IdentityLog (Read-SharedText (Join-Path $script:Run.logs 'OSF Identity.log')) }
    Stop-TestGame
}

function Assert-ScaleActors($snapshot, [bool]$enabled) {
    foreach ($id in $ids) {
        $keys = @($snapshot.actors.Keys | Where-Object { $_ -like "$id/*" })
        if ($keys.Count -ne 1) { throw "[failed] Expected one actor for $id, found $($keys.Count)" }
        $a = $snapshot.actors[$keys[0]]
        if (!$a.loaded -or $a.appearance.generatedFace -ne $enabled -or
            $a.appearance.faceSource -ne [Convert]::ToInt32($id,16)) { throw "[failed] Incorrect face or unloaded actor for $id" }
    }
}
