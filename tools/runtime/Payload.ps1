function Get-IdentityRelease([string]$Path) {
    # Load the framework and, for manager tests, the movies. The observer is a separately verified
    # test plugin and the package cannot contribute presets or extra code.
    $package = Get-Item -LiteralPath $Path -ErrorAction Stop
    $built = Join-Path $repoRoot 'build\windows\x64\releasedbg\OSF Identity.dll'
    $dest = Join-Path $script:Run.path 'OSF Identity.dll'
    $archive = [IO.Compression.ZipFile]::OpenRead($package.FullName)
    try {
        $allowedNonDoc = @(
            'SFSE/Plugins/OSF Identity.dll',
            'Interface/OSFIdentityManagerMenu.swf',
            'Interface/OSFIdentityManagerMenu_LRG.swf',
            'SFSE/Plugins/OSF/Settings/schemas/osf.identity.json'
        )
        $entries = @($archive.Entries | Where-Object Name -ne '' |
            Where-Object { $_.FullName.Replace('\','/') -notlike 'Docs/*' })
        $unexpected = @($entries | Where-Object { $allowedNonDoc -cnotcontains $_.FullName.Replace('\','/') })
        $dllEntries = @($entries | Where-Object { $_.FullName.Replace('\','/') -ceq 'SFSE/Plugins/OSF Identity.dll' })
        if ($unexpected.Count -ne 0 -or $dllEntries.Count -ne 1 -or
            $dllEntries[0].Length -le 0 -or $dllEntries[0].Length -ne (Get-Item -LiteralPath $built).Length) {
            throw '[blocked] Unexpected Identity release payload.'
        }
        [IO.Compression.ZipFileExtensions]::ExtractToFile($dllEntries[0], $dest)
        $sha = (Get-FileHash -LiteralPath $dest).Hash
        if ($sha -cne (Get-FileHash -LiteralPath $built).Hash) { throw '[blocked] Release DLL hash mismatch.' }
        $script:Run.release = @{
            path=$package.FullName; archive=(Get-FileHash -LiteralPath $package.FullName).Hash; dll=$sha
        }
        if ($ManagerSwitch) {
            foreach ($movie in 'OSFIdentityManagerMenu.swf','OSFIdentityManagerMenu_LRG.swf') {
                $entry = @($entries | Where-Object { $_.FullName.Replace('\','/') -ceq "Interface/$movie" })
                $source = Get-Item -LiteralPath (Join-Path (Split-Path $built) $movie)
                if ($entry.Count -ne 1 -or $entry[0].Length -ne $source.Length) { throw "[blocked] Missing or invalid $movie." }
                $target = Join-Path $script:Run.path $movie
                [IO.Compression.ZipFileExtensions]::ExtractToFile($entry[0], $target)
                $hash = (Get-FileHash -LiteralPath $target).Hash
                if ($hash -cne (Get-FileHash -LiteralPath $source.FullName).Hash) { throw "[blocked] Release movie hash mismatch for $movie." }
                $script:Run.release[$movie] = $hash
            }
        }
        Write-JsonFile (Join-Path $script:Run.path 'release.json') $script:Run.release
    } finally { $archive.Dispose() }
    return $dest
}

# Only stage files in the temporary mod. Keep the original packs and inventory
# alongside the observations so the exact input to each phase is recoverable.
function Set-IdentityPayload([ValidateSet('active','fallback','removed','uninstalled')]$Phase) {
    if (@(Get-GameProcess).Count) { throw '[blocked] Payload changes require a stopped game.' }
    Assert-TemporaryMO2Reuse $stagedModDir
    if (-not (Test-Path -LiteralPath (Join-Path $stagedModDir '.osf-temporary-mo2.json'))) {
        throw '[blocked] Missing temporary mod marker.'
    }
    foreach ($entry in $payload) {
        $path = Assert-ChildPath $stagedModDir (Join-Path $stagedModDir $entry.relative)
        $wanted = $Phase -in $entry.phases
        if (Test-Path -LiteralPath $path) {
            if ($Phase -eq 'active' -or (Get-FileHash -LiteralPath $path).Hash -cne $entry.sha256) {
                throw "[blocked] Unowned or modified file: $path"
            }
            if (-not $wanted) { Remove-Item -LiteralPath $path -ErrorAction Stop }
        } elseif ($wanted) {
            $null = [IO.Directory]::CreateDirectory((Split-Path $path -Parent))
            Copy-Item -LiteralPath $entry.source -Destination $path
            if ((Get-FileHash -LiteralPath $path).Hash -cne $entry.sha256) { throw "[blocked] Staged hash mismatch: $path" }
        }
    }
}

function Get-IdentityPayload {
    $root = Join-Path $script:Run.path 'packs'
    Stage-IdentityPacks $root
    $fallbackFile = '00005983.npc'
    $entries = @(
        @{source=$builtDll; relative='SFSE\Plugins\OSF Identity.dll'; phases=@('active','fallback','removed')}
        if ($ManagerSwitch) {
            @{source=$probe; relative='SFSE\Plugins\OSFPortraitProbe.dll'; phases=@('active')}
            foreach ($file in $movies) {
                # Force a font size only in the disposable mod, regardless of the player's preference.
                $movie = switch ($ManagerMovie) { Normal { $movies[0] } Large { $movies[1] } default { $file } }
                @{source=(Join-Path (Split-Path $builtDll) $movie); relative="Interface\$file"; phases=@('active')}
            }
        }
        if ($AlternateSave) {
            @{source=$menuDriver; relative='SFSE\Plugins\OSFIdentityMenuLoad.dll'; phases=@('active')}
        }
        foreach ($file in Get-ChildItem -LiteralPath $root -Recurse -File) {
            $relative = [IO.Path]::GetRelativePath($root, $file.FullName)
            $phases = @('active')
            if ($relative -ceq "$fallbackPack\Starfield.esm\$fallbackFile") { $phases += 'fallback' }
            @{source=$file.FullName; relative="SFSE\Plugins\OSF\Identity\Packs\$relative"; phases=$phases}
        }
        $(
            $cgRoot = Join-Path $script:Run.path 'chargen'
            if (Test-Path -LiteralPath $cgRoot -PathType Container) {
                foreach ($file in Get-ChildItem -LiteralPath $cgRoot -Recurse -File) {
                    $relative = [IO.Path]::GetRelativePath($cgRoot, $file.FullName)
                    @{source=$file.FullName; relative="SFSE\Plugins\Chargen\Presets\$relative"; phases=@('active')}
                }
            }
        )
    )
    foreach ($entry in $entries) {
        $entry.sha256 = (Get-FileHash -LiteralPath $entry.source).Hash
        if (Test-Path -LiteralPath (Join-Path $script:Config.MO2 ('overwrite\' + $entry.relative))) {
            throw "[blocked] Shared overwrite shadows $($entry.relative)"
        }
    }
    Write-JsonFile (Join-Path $script:Run.path 'payload.json') $entries
    return $entries
}
