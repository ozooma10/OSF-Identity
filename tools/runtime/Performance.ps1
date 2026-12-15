# Only the private profiling DLL exposes this mapping. The active game is still
# owned by the fixture runner. Read one committed prefix without pausing writers.
function Read-IdentityTrace([int]$GameId) {
    $map = [IO.MemoryMappedFiles.MemoryMappedFile]::OpenExisting(
        "Local\OSFIdentityPerf-$GameId", [IO.MemoryMappedFiles.MemoryMappedFileRights]::Read)
    try {
        $view = $map.CreateViewAccessor(0, 40 + 80 * 131072, [IO.MemoryMappedFiles.MemoryMappedFileAccess]::Read)
        try {
            $count = $view.ReadInt32(32)
            if ($count -le 0 -or $count -gt 131072 -or $view.ReadInt32(36) -ne 0) {
                throw '[blocked] Empty or overflowing trace buffer.'
            }
            $data = [byte[]]::new(40 + 80 * $count)
            # A writer reserves an index before committing it. Keep the same
            # prefix even if other events arrive during a retry.
            for ($attempt=0; $attempt -lt 5; $attempt++) {
                if ($view.ReadArray(0, $data, 0, $data.Length) -ne $data.Length) { break }
                if ($view.ReadInt32(36) -ne 0) { break }
                $complete = $true
                for ($i=0; $i -lt $count; $i++) {
                    if ([BitConverter]::ToInt32($data, 40 + 80 * $i) -ne $i + 1) { $complete=$false; break }
                }
                if ($complete) {
                    [BitConverter]::GetBytes([int]$count).CopyTo($data,32)
                    return ,$data
                }
                Start-Sleep -Milliseconds 20
            }
            throw '[blocked] Incomplete or overflowing trace buffer.'
        } finally { $view.Dispose() }
    } finally { $map.Dispose() }
}

function Save-IdentityProfile {
    # Stress the existing ready template after all saves and standard screenshots.
    $start = [Diagnostics.Stopwatch]::GetTimestamp()
    $null = Invoke-ConsoleCommand 'player.placeatme 000124AD 8'
    $burst = Wait-Observed 'Eight more loaded clones with generated faces in the Lodge' {
        $snap = Read-IdentitySnapshot
        if ($snap.cell -ne $lodgeState.cellFormId -or $snap.clones.Count -ne 9) { return }
        foreach ($actor in $snap.clones) {
            if (!$actor.loaded -or !$actor.appearance.generatedFace -or $actor.appearance.faceSource -ne 0x124AD) { return }
        }
        return $snap
    } { param($s) $null -ne $s } 60
    $observed = [Diagnostics.Stopwatch]::GetTimestamp()
    Write-JsonFile (Join-Path $snapshotDir 'burst.json') $burst
    Start-Sleep -Milliseconds 500
    $game = Get-OwnedGame
    if (!$game -or $game.Id -ne $script:Session.pid -or $script:Capture.identity -cne $ProfileHash) {
        throw '[blocked] Profiling process or DLL changed.'
    }
    $bytes = Read-IdentityTrace $game.Id
    $path = Join-Path $script:Run.path 'profile.bin'
    [IO.File]::WriteAllBytes($path, $bytes)
    $machine = [Text.Encoding]::UTF8.GetBytes("$env:COMPUTERNAME|$env:PROCESSOR_IDENTIFIER|$([Environment]::OSVersion.Version)")
    Write-JsonFile (Join-Path $script:Run.path 'profile.json') @{
        schema=1; pid=$game.Id; session=$script:Session.sessionId; processStart=$script:Session.processStartFileTime
        burstStart=$start; observed=$observed; frequency=[Diagnostics.Stopwatch]::Frequency
        end=[Diagnostics.Stopwatch]::GetTimestamp(); machine=[Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($machine))
        sha256=(Get-FileHash -LiteralPath $path).Hash
    }
}
