function Invoke-IdentityCompatibility {
    $plugins = Join-Path $script:ProfileRoot 'plugins.txt'
    foreach ($file in 'IdentityMedium.esm', 'IdentitySmall.esm') {
        $src = Join-Path $script:Run.path $file
        $dest = Join-Path $stagedModDir $file
        if ((Test-Path $dest) -or (Test-Path (Join-Path $script:Config.MO2 "overwrite\$file")) -or
            (Select-String -Path $plugins -SimpleMatch $file -Quiet)) {
            throw "[blocked] Fixture name collision for $file"
        }
        [IO.File]::Copy($src, $dest, $false)
        Assert-Test ((Get-FileHash $dest).Hash -ceq (Get-FileHash $src).Hash) "Staged private $file"
    }
    [IO.File]::AppendAllText($plugins, "`r`n*IdentityMedium.esm`r`n*IdentitySmall.esm`r`n")
    foreach ($phase in 'baseline','active') {
        $enabled = $phase -eq 'active'
        if ($enabled) { Set-IdentityPayload active }
        Start-IdentitySession $phase $enabled
        if ($enabled) {
            $log = Read-SharedText (Join-Path $script:Run.logs 'OSF Identity.log')
            Assert-IdentityLog $log
            Assert-Test (Test-IdentityRejection $log '000143A0.json' 'texture_not_found') 'Bad texture rejected'
        }
        $before = Read-IdentitySnapshot 0x5638
        Write-JsonFile "$snapshotDir\$phase-initial.json" $before
        if ($before.actors.Count -ne 3) { throw "[blocked] Expected medium, small and vanilla records in $phase." }
        $pos = (Get-GameState).position
        $inv = [Globalization.CultureInfo]::InvariantCulture
        # The fixture's third-person camera stays facing north even if the
        # player turns. Spawn at separate positions across that view.
        foreach ($key in 'medium','small') {
            $id = $before.actors[$key].base
            $dx = if ($key -eq 'medium') { 0.75 } else { 2.25 }
            $null = Invoke-ConsoleCommand "player.setpos x $(([double]$pos.x + $dx).ToString('F3', $inv))"
            $null = Invoke-ConsoleCommand "player.setpos y $(([double]$pos.y + 1.7).ToString('F3', $inv))"
            $null = Invoke-ConsoleCommand ('player.placeatme {0:X8} 1 1' -f $id)
        }
        foreach ($axis in 'x','y','z') {
            $null = Invoke-ConsoleCommand "player.setpos $axis $(([double]$pos.$axis).ToString('F3', $inv))"
        }
        $spawn = Wait-Observed 'Both compact NPCs loaded with expected face flags' {
            Read-IdentitySnapshot 0x5638
        } {
            param($s)
            $s.actors.medium.loaded -and $s.actors.small.loaded -and
                (!$enabled -or ($s.actors.medium.appearance.generatedFace -and $s.actors.small.appearance.generatedFace))
        } 25
        $null = Invoke-ConsoleCommand 'tai'
        $null = Invoke-ConsoleCommand 'player.setangle x 0'
        $null = Invoke-ConsoleCommand 'player.setangle z 0'
        foreach ($key in 'medium','small') {
            $ref = '{0:X8}' -f $spawn.actors[$key].ref
            if ($ref -notmatch '^FF[0-9A-F]{6}$') { throw '[blocked] Unexpected spawned actor ID.' }
            $null = Invoke-ConsoleCommand "$ref.setangle z 180"
        }
        Start-Sleep -Seconds 3
        $script:Capture.snapshot = Read-IdentitySnapshot 0x5638
        Write-JsonFile "$snapshotDir\$phase.json" $script:Capture
        $null = Save-Capture "compatibility-$phase"
        if ($enabled) { Assert-IdentityLog (Read-SharedText (Join-Path $script:Run.logs 'OSF Identity.log')) }
        Stop-TestGame
    }
    $summary = & python -B (Join-Path $script:Run.path 'runtime\compatibility.py') --score $script:Run.path
    if ($LASTEXITCODE -notin 0,1 -or !$summary) { throw '[blocked] Missing or invalid compatibility evidence.' }
    $checks = $summary | ConvertFrom-Json -AsHashtable
    Write-JsonFile (Join-Path $script:Run.path 'compatibility.json') $checks
    $script:Run.compatibility = $checks
    foreach ($check in $checks.Keys) { Assert-Test $checks[$check] $check }
}
