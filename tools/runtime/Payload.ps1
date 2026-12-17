function Get-IdentityHairAssets([string]$Folder) {
    $files = @{
        'IDG_Elegant_HairCollection.esm' = '2EF0E4E97E2E1801312A70DB137EF0D1BB9B3E92D48998C3B96DE6B180389B7C'
        'IDG_Elegant_HairCollection - Main.ba2' = '9DAAB76352D7A62BADD45609440D850D053EC18421CF0E1E7901637BB68E02F8'
    }
    foreach ($name in $files.Keys) {
        $source = Join-Path $Folder $name
        if (!(Test-Path -LiteralPath $source -PathType Leaf) -or (Get-FileHash -LiteralPath $source).Hash -cne $files[$name]) {
            throw "[blocked] Missing or changed ELEGANT 1.4.1 fixture: $name"
        }
    }
    return $files
}

function Add-IdentityHairAssets([string]$Folder, [hashtable]$Files) {
    # Keep the same dependency in every session, including baseline and uninstall.
    $plugins = Join-Path $script:ProfileRoot 'plugins.txt'
    $master = 'IDG_Elegant_HairCollection.esm'
    if ((Test-Path -LiteralPath $plugins) -and (Select-String -LiteralPath $plugins -SimpleMatch $master -Quiet)) {
        throw '[blocked] ELEGANT already listed in source profile. Omit -HanaAssets for an enabled installation.'
    }
    foreach ($name in $Files.Keys) {
        $source = Join-Path $Folder $name
        $dest = Join-Path $stagedModDir $name
        [IO.File]::Copy((Resolve-Path -LiteralPath $source).Path, $dest, $false)
        Assert-Test ((Get-FileHash -LiteralPath $dest).Hash -ceq $files[$name]) "Verified private $name"
    }
    [IO.File]::AppendAllText($plugins, "`r`n*$master`r`n")
    Write-JsonFile (Join-Path $script:Run.path 'elegant.json') $files
}

function Get-IdentityRelease([string]$Path) {
    # Load only the framework binary. The observer remains a separately verified
    # test plugin and the package cannot contribute presets or extra code.
    $package = Get-Item -LiteralPath $Path -ErrorAction Stop
    $built = Join-Path $repoRoot 'build\windows\x64\releasedbg\OSF Identity.dll'
    $dest = Join-Path $script:Run.path 'OSF Identity.dll'
    $archive = [IO.Compression.ZipFile]::OpenRead($package.FullName)
    try {
        $entries = @($archive.Entries | Where-Object Name -ne '' |
            Where-Object { $_.FullName.Replace('\','/') -notlike 'Docs/*' })
        if ($entries.Count -ne 1 -or $entries[0].FullName.Replace('\','/') -cne 'SFSE/Plugins/OSF Identity.dll' -or
            $entries[0].Length -le 0 -or $entries[0].Length -ne (Get-Item -LiteralPath $built).Length) {
            throw '[blocked] Unexpected Identity release payload.'
        }
        [IO.Compression.ZipFileExtensions]::ExtractToFile($entries[0], $dest)
        $sha = (Get-FileHash -LiteralPath $dest).Hash
        if ($sha -cne (Get-FileHash -LiteralPath $built).Hash) { throw '[blocked] Release DLL hash mismatch.' }
        $script:Run.release = @{
            path=$package.FullName; archive=(Get-FileHash -LiteralPath $package.FullName).Hash; dll=$sha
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
    $fallbackFile = if ($SarahPreset -eq 'Hana') { '00005983.json' } else { '00005983.npc' }
    $entries = @(
        @{source=$builtDll; relative='SFSE\Plugins\OSF Identity.dll'; phases=@('active','fallback','removed')}
        if ($AlternateSave) {
            @{source=$menuDriver; relative='SFSE\Plugins\OSFIdentityMenuLoad.dll'; phases=@('active')}
        }
        foreach ($file in Get-ChildItem -LiteralPath $root -Recurse -File) {
            $relative = [IO.Path]::GetRelativePath($root, $file.FullName)
            $phases = @('active')
            if ($relative -ceq "$fallbackPack\Starfield.esm\$fallbackFile") { $phases += 'fallback' }
            @{source=$file.FullName; relative="SFSE\Plugins\OSFIdentity\Packs\$relative"; phases=$phases}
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
