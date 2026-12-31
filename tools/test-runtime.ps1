#requires -Version 7.2
[CmdletBinding()]
param(
    [string]$HarnessRoot = '',
    [string]$OutputDirectory = '',
    [ValidatePattern('^\d{8}-\d{6}-\d{3}-IdentityBackgroundSmoke$')][string]$ControlForRun,
    [string]$ReleasePackage,
    [string]$SophiaPreset,
    [string]$CompatibilityMaster,
    [string]$PackPortraits,
    [switch]$LodgePortraits,
    [switch]$ManagerSwitch,
    [ValidateSet('Default','Normal','Large')][string]$ManagerMovie = 'Default',
    [ValidateSet('Missing','Healthy','Diagnostics','Limit','Truncated','Locked','Future','Partial','Conflict')][string]$ManagerConfigCase = 'Missing',
    [ValidateSet('Off','Empty','Vanilla','On','ScaleEmpty','ScaleActive','ScaleTrace', IgnoreCase=$false)][string]$CityFrames,
    [string]$CityBaseline,
    [ValidatePattern('^[0-9A-F]{64}$')][string]$FrameHash,
    [ValidatePattern('^[0-9A-F]{64}$')][string]$ProfileHash,
    [switch]$AllSaveTypes,
    [switch]$ExitSave,
    [switch]$Lifecycle,
    [string]$AlternateSave,
    [ValidatePattern('^[0-9A-F]{64}$')][string]$AlternateHash,
    [ValidatePattern('^[0-9A-F]{64}$')][string]$RecoveryHash,
    [switch]$SkipBuild,
    [switch]$SkipRevertCheck
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$repoRoot = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..')).Path
if (-not $HarnessRoot) {
    $HarnessRoot = Join-Path (Split-Path $repoRoot -Parent) 'OSF Test Harness'
}
$HarnessRoot = [IO.Path]::GetFullPath($HarnessRoot)
if (-not (Test-Path -LiteralPath (Join-Path $HarnessRoot 'scripts\Common.ps1'))) {
    throw "[blocked] OSF Test Harness not found at: $HarnessRoot"
}

if (-not $OutputDirectory) {
    $OutputDirectory = Join-Path $repoRoot 'tmp\runtime-tests'
}
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
[IO.Directory]::CreateDirectory($OutputDirectory) | Out-Null
$builtDll = Join-Path $repoRoot 'build\windows\x64\debug\OSF Identity.dll'
$observer = Join-Path $repoRoot 'build\windows\x64\debug\OSFIdentityObserver.dll'
$menuDriver = Join-Path $repoRoot 'build\windows\x64\debug\OSFIdentityMenuLoad.dll'
$harnessDll = Join-Path $HarnessRoot 'build\bin\OSFTestHarness.dll'

function Read-SharedText([string]$Path) {
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) {
        return ''
    }
    $stream = $null
    $reader = $null
    try {
        $share = [IO.FileShare]::ReadWrite -bor [IO.FileShare]::Delete
        $stream = [IO.FileStream]::new($Path, [IO.FileMode]::Open, [IO.FileAccess]::Read, $share)
        $reader = [IO.StreamReader]::new($stream, [Text.Encoding]::UTF8, $true)
        return $reader.ReadToEnd()
    } finally {
        if ($reader) { $reader.Dispose() }
        if ($stream) { $stream.Dispose() }
    }
}

function Convert-ToVanillaCharGenJson([string]$SourcePath, [string]$DestPath, [bool]$StripAvm) {
    $doc = Get-Content -LiteralPath $SourcePath -Raw | ConvertFrom-Json -AsHashtable
    $doc['Dependencies'] = @('Starfield.esm')
    $doc['HeadParts'] = @($doc['HeadParts'] | Where-Object { $_ -like 'Starfield.esm|*' })
    if ($doc.ContainsKey('AdditionalSliders') -and $doc['AdditionalSliders'] -is [hashtable]) {
        $vanillaSliders = [ordered]@{}
        foreach ($key in @($doc['AdditionalSliders'].Keys)) {
            if ([int]$key -le 89) {
                $vanillaSliders[$key] = $doc['AdditionalSliders'][$key]
            }
        }
        $doc['AdditionalSliders'] = $vanillaSliders
    }
    if ($StripAvm) {
        $doc['HeadPartData'] = @()
        # This target starts with nonzero body regions and extra head parts.
        $doc.Remove('BodyMorphRegionValues')
    }
    [IO.File]::WriteAllText($DestPath, ($doc | ConvertTo-Json -Depth 20), [Text.UTF8Encoding]::new($false))
}

function Add-HighContrastAvmLayers([string]$SourcePath, [string]$DestPath) {
    $doc = Get-Content -LiteralPath $SourcePath -Raw | ConvertFrom-Json -AsHashtable
    # Fix the field order for byte-identical pack hashes across PowerShell processes.
    $boldLayers = @(
        [ordered]@{ Value = @{ Value = 'Blush' }; Intensity = 1.0; Name = 'Cheeks1'; ModulationValue = @{ Value = 'Berry_Dark' } }
        [ordered]@{ Value = @{ Value = 'EyeShadow_Upper_01' }; Intensity = 1.0; Name = 'Eyeshadow1'; ModulationValue = @{ Value = 'Clay' } }
        [ordered]@{ Value = @{ Value = 'Eyeliner_Upper_01' }; Intensity = 1.0; Name = 'Eyeliner1'; ModulationValue = @{ Value = 'Black' } }
        [ordered]@{ Value = @{ Value = 'Lipstick_Soft' }; Intensity = 1.0; Name = 'Lipstick1'; ModulationValue = @{ Value = 'Red' } }
        [ordered]@{ Value = @{ Value = 'LipStain_Bottom' }; Intensity = 1.0; Name = 'Lipstick2'; ModulationValue = @{ Value = 'Red_Dark' } }
        [ordered]@{ Value = @{ Value = 'Veins' }; Intensity = 1.0; Name = 'ComplexionMask1'; ModulationValue = @{ Value = 'Liver_Spots' } }
    )
    $boldNames = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    foreach ($b in $boldLayers) { [void]$boldNames.Add($b.Name) }
    $existing = @($doc['PostBlendFaceCustomization']['LayersA'] | Where-Object { -not $boldNames.Contains($_.Name) })
    $doc['PostBlendFaceCustomization']['LayersA'] = @($existing + $boldLayers)
    [IO.File]::WriteAllText($DestPath, ($doc | ConvertTo-Json -Depth 20), [Text.UTF8Encoding]::new($false))
}

function Stage-IdentityPacks([string]$PacksRoot) {
    [IO.Directory]::CreateDirectory($PacksRoot) | Out-Null
    if ($SophiaPreset) {
        $folder = Join-Path $PacksRoot 'Reload\Starfield.esm'
        $null = [IO.Directory]::CreateDirectory($folder)
        Copy-Item -LiteralPath $SophiaPreset -Destination (Join-Path $folder '00147958.npc')
        return
    }
    if ($ManagerSwitch) {
        $pack = 'osf.identity-companion-smoke\Starfield.esm'
        Copy-Tree (Join-Path $repoRoot "fixtures\osf-identity\Packs\$pack") (Join-Path $PacksRoot $pack)
        Add-IdentitySelectionConflicts $PacksRoot
        return
    }
    if ($portraits) {
        Copy-IdentityPortraits $PacksRoot
        return
    }
    if ($scale) {
        if ($CityFrames -ne 'ScaleEmpty') {
            $problem = & python -B (Join-Path $PSScriptRoot 'runtime\scale_preset.py') $CityBaseline $PacksRoot 2>&1
            if ($LASTEXITCODE) { throw "[blocked] Invalid scale reference: $problem" }
        }
        return
    }

    # Pack 01: CK .npc presets for Sarah (00005983, HeadpartOnly + high-contrast AVM) and Andreja (000059A7, Sarah composite).
    $pack01 = Join-Path $PacksRoot '01-smoke-npc\Starfield.esm'
    [IO.Directory]::CreateDirectory($pack01) | Out-Null
    Add-HighContrastAvmLayers (Join-Path $repoRoot 'fixtures\osf-identity\Packs\osf.identity-companion-smoke\Starfield.esm\00005983.npc') (Join-Path $pack01 '00005983.npc')
    Copy-Item -LiteralPath (Join-Path $repoRoot 'fixtures\osf-identity\Packs\osf.identity-companion-smoke\Starfield.esm\000059A7.npc') -Destination $pack01 -Force

    # Pack 02: Alphabetical shadowing test (Sarah shadowed by 01-smoke-npc) + CharGenMenu v2 .json presets:
    # - 00005638.json (zero-AVM -> exercises immediate startup-ready path)
    # - 000143A0.json (12 AVM -> exercises CharGenMenu v2 .json + AVM compositing path)
    $pack02 = Join-Path $PacksRoot '02-vanilla-json\Starfield.esm'
    [IO.Directory]::CreateDirectory($pack02) | Out-Null
    # The CK fallback has nine ordinary face layers.
    Copy-Item -LiteralPath (Join-Path $repoRoot 'fixtures\osf-identity\Presets\CK\Sarah.npc') -Destination (Join-Path $pack02 '00005983.npc')
    Convert-ToVanillaCharGenJson (Join-Path $repoRoot 'fixtures\osf-identity\Packs\osf.identity-chargen-smoke\Starfield.esm\00005638.json') (Join-Path $pack02 '00005638.json') $true
    Convert-ToVanillaCharGenJson (Join-Path $repoRoot 'fixtures\osf-identity\Packs\osf.identity-chargen-smoke\Starfield.esm\000143A0.json') (Join-Path $pack02 '000143A0.json') $false
    if (!$CityFrames) {
        $broken = Join-Path $PacksRoot '00-missing-texture\Starfield.esm'
        $null = [IO.Directory]::CreateDirectory($broken)
        $invalid = Get-Content (Join-Path $pack02 '000143A0.json') -Raw | ConvertFrom-Json -AsHashtable
        $invalid.HeadPartData[0].Texture = 'textures/osfidentity/absent-compatibility-fixture.dds'
        Write-JsonFile (Join-Path $broken '000143A0.json') $invalid
    }

    if ($CompatibilityMaster) {
        $problem = & python -B (Join-Path $PSScriptRoot 'runtime\compatibility.py') $CompatibilityMaster $script:Run.path 2>&1
        if ($LASTEXITCODE) { throw "[blocked] Could not generate test masters. $problem" }
    }

    # Pack 03: Synthetic multi-layer AVM test presets (crank 000124AD to high-contrast AVM for close-up proof).
    $pack03 = Join-Path $PacksRoot '03-leveled-npc\Starfield.esm'
    [IO.Directory]::CreateDirectory($pack03) | Out-Null
    foreach ($file in Get-ChildItem -LiteralPath (Join-Path $repoRoot 'fixtures\osf-identity\Packs\osf.identity-leveled-smoke\Starfield.esm') -Filter '*.npc' -File) {
        if ($CityFrames -eq 'Vanilla' -and $file.Name -ieq "$cityTemplate.npc") {
            $problem = & python -B (Join-Path $PSScriptRoot 'runtime\city_preset.py') $CityBaseline $pack03 $cityTemplate 2>&1
            if ($LASTEXITCODE) { throw "[blocked] Invalid city reference: $problem" }
        } elseif ($file.Name -ieq '000124AD.npc') {
            Add-HighContrastAvmLayers $file.FullName (Join-Path $pack03 $file.Name)
        } else {
            Copy-Item -LiteralPath $file.FullName -Destination $pack03 -Force
        }
    }

    # Pack 00 (missing-dep): Synthetic modded-dependency preset (ExampleHairMod.esm) ordered ahead of
    # 01-smoke-npc so lazy priority selection evaluates it, rejects it fail-closed, and falls through.
    $pack04 = Join-Path $PacksRoot '00-missing-dep\Starfield.esm'
    [IO.Directory]::CreateDirectory($pack04) | Out-Null
    Copy-Item -LiteralPath (Join-Path $repoRoot 'fixtures\osf-identity\Packs\osf.identity-chargen-smoke\Starfield.esm\00005983.json') -Destination $pack04 -Force
}

$Scenario = if ($CityFrames) { 'IdentityNeon' } else { 'IdentityBackgroundSmoke' }
$Interactive = $false
$TranslationRegistration = $false

. (Join-Path $HarnessRoot 'scripts\Common.ps1')
. (Join-Path $HarnessRoot 'scripts\Environment.ps1')
. (Join-Path $HarnessRoot 'scripts\Reports.ps1')
. (Join-Path $PSScriptRoot 'runtime\Runtime.ps1')
. (Join-Path $PSScriptRoot 'runtime\Payload.ps1')
. (Join-Path $PSScriptRoot 'runtime\Lifecycle.ps1')
. (Join-Path $PSScriptRoot 'runtime\Performance.ps1')
. (Join-Path $PSScriptRoot 'runtime\City.ps1')
. (Join-Path $PSScriptRoot 'runtime\Compatibility.ps1')
$portraits = [bool]$PackPortraits
if ($portraits) { . (Join-Path $PSScriptRoot 'runtime\Portraits.ps1') }

$saveOwner = $null
$managerConfigBackup = $null
$studioDirBackup = $null
$managerFixture = $null
$script:SaveRoot = $null

$lock = $null
$outcome = 'blocked'
$message = 'Setup did not complete'
$exitCode = 2

try {
    [IO.Directory]::CreateDirectory($script:StateRoot) | Out-Null
    $lock = [IO.File]::Open((Join-Path $script:StateRoot 'runner.lock'), [IO.FileMode]::OpenOrCreate, [IO.FileAccess]::ReadWrite, [IO.FileShare]::None)

    $script:ArtifactRoot = $OutputDirectory
    $null = Start-RunArtifacts $Scenario
    $script:Run.sarahPreset = 'Smoke'
    $activePack = '01-smoke-npc'
    $fallbackPack = '02-vanilla-json'
    $script:Run.revertRequested = -not $SkipRevertCheck
    $script:Run.saveCleanup = 'not-created'
    $script:Run.allSaveTypes = [bool]$AllSaveTypes
    if ($ExitSave -and (!$ReleasePackage -or !$AllSaveTypes -or !$Lifecycle)) {
        throw '[blocked] Exit save coverage requires a full release lifecycle run with all save types.'
    }
    $script:Run.exitSaveRequested = [bool]$ExitSave
    $script:Run.lifecycleRequested = [bool]$Lifecycle
    $optimized = [bool]($ReleasePackage -or $ProfileHash)
    $scale = $CityFrames -like 'Scale*'
    if ($SophiaPreset) {
        if ($portraits -or $ManagerSwitch -or $CityFrames -or $CompatibilityMaster -or $ProfileHash -or
            $Lifecycle -or $AllSaveTypes -or $ControlForRun -or $SkipRevertCheck) {
            throw '[blocked] Run the Sophia cross-save scenario independently.'
        }
        $script:Run.revertRequested = $false
        $script:Run.sophiaPreset = (Get-FileHash -LiteralPath $SophiaPreset).Hash
    }
    if (!$ManagerSwitch -and ($ManagerConfigCase -ne 'Missing' -or $ManagerMovie -ne 'Default')) {
        throw '[blocked] ManagerConfigCase and ManagerMovie require ManagerSwitch.'
    }
    if ($ManagerSwitch) {
        if ($portraits -or $CompatibilityMaster -or $CityFrames -or $ControlForRun -or
            $ProfileHash -or $Lifecycle -or $AllSaveTypes -or $SkipRevertCheck -or $AlternateSave) {
            throw '[blocked] Manager switching uses its own two-NPC fixture and verified probe.'
        }
        $script:Run.revertRequested = $false
        $script:Run.managerSwitch = $true
        $script:Run.managerMovie = $ManagerMovie
        . (Join-Path $PSScriptRoot 'runtime\ManagerSwitch.ps1')
    }
    if ($LodgePortraits -and !$portraits) {
        throw '[blocked] Lodge portraits require PackPortraits.'
    }
    if ($portraits) {
        if ($CompatibilityMaster -or $CityFrames -or $ControlForRun -or $ProfileHash -or
            $Lifecycle -or $AllSaveTypes -or $SkipRevertCheck) {
            throw '[blocked] Portraits require a standalone debug or release session.'
        }
        Initialize-PackPortraits $PackPortraits
        $script:Run.revertRequested = $false
    }
    if ($CompatibilityMaster) {
        if (!$ReleasePackage -or $CityFrames -or $ProfileHash -or
            $AllSaveTypes -or $Lifecycle -or $SkipRevertCheck -or
            (Split-Path $CompatibilityMaster -Leaf) -ine 'Starfield.esm') {
            throw '[blocked] Compact plugin testing requires a separate release run with Starfield.esm.'
        }
        $script:Run.revertRequested = $false
    }
    if ($CityFrames -or $FrameHash -or $CityBaseline) {
        $cityTemplate = if ($scale) { '00000000' } else { '000124AD' }
        if (!$CityFrames -or !$FrameHash -or (($CityFrames -eq 'ScaleTrace') -ne [bool]$ProfileHash) -or
            ([bool]$ProfileHash -eq [bool]$ReleasePackage) -or
            (($CityFrames -in 'Vanilla','ScaleActive','ScaleTrace') -ne [bool]$CityBaseline) -or
            $AllSaveTypes -or $Lifecycle -or $ControlForRun -or $SkipRevertCheck -or $RecoveryHash) {
            throw '[blocked] City frames requires matching build, observer and scenario. Supply CityBaseline for Vanilla, ScaleActive or ScaleTrace.'
        }
        $script:Run.revertRequested = $false
    }
    if ($ProfileHash -and ($ReleasePackage -or $RecoveryHash -or $ControlForRun -or $SkipRevertCheck -or $Lifecycle)) {
        throw '[blocked] Profiling requires its own full appearance run without lifecycle, control, recovery or release options.'
    }
    if ($AlternateHash -or $AlternateSave) {
        if (!$Lifecycle -or !$AlternateHash -or !$AlternateSave -or
            [IO.Path]::GetFileName($AlternateSave) -notmatch '^(?:auto|quick|exit)?save\d+_[0-9a-f]{8}M(?:[0-9a-f]{2})+_.*\.sfs$' -or
            (Get-FileHash -LiteralPath $AlternateSave).Hash -cne $AlternateHash) {
            throw '[blocked] Alternate character requires Lifecycle and a matching pinned SFS with its original game-generated filename.'
        }
    }
    if ($Lifecycle -and ($SkipRevertCheck -or $ControlForRun)) { throw '[blocked] Lifecycle requires a full run.' }
    if ($RecoveryHash -and (!$Lifecycle -or $ReleasePackage)) { throw '[blocked] Fault injection is private to lifecycle tests.' }
    if ($AllSaveTypes -and ($SkipRevertCheck -or $ControlForRun)) { throw '[blocked] All save types require a full appearance run.' }
    if ($ControlForRun -and $ReleasePackage) { throw '[blocked] A control must run without Identity.' }
    if ($ControlForRun -and $SkipRevertCheck) { throw '[blocked] A control requires a reload.' }

    if (@(Get-GameProcess).Count) {
        throw '[blocked] An existing Starfield session is running; refusing to interrupt it.'
    }
    # Even another portable install (including Skyrim) can intercept the
    # forwarded profile launch before the Starfield instance starts.
    if (@(Get-Process -Name ModOrganizer -ErrorAction SilentlyContinue).Count) {
        throw '[blocked] Mod Organizer is open; close it normally before running automated tests.'
    }

    $snapshotDir = Join-Path $script:Run.path 'appearances'
    $null = New-Item -ItemType Directory -Path $snapshotDir
    Copy-Item -LiteralPath $PSCommandPath -Destination $script:Run.path
    Copy-Tree (Join-Path $PSScriptRoot 'runtime') (Join-Path $script:Run.path 'runtime')

    if (-not $SkipBuild) {
        $verification = @{ Recovery=[bool]$RecoveryHash }
        & (Join-Path $PSScriptRoot 'verify.ps1') @verification
        if ($LASTEXITCODE -ne 0) { throw '[blocked] Verification failed.' }
    }
    $expectedHashes = Read-JsonFile (Join-Path $repoRoot 'build\verified-debug.json')
    if ($ReleasePackage) {
        $builtDll = Get-IdentityRelease $ReleasePackage
        $expectedHashes['OSF Identity.dll'] = $script:Run.release.dll
    } elseif ($ProfileHash) {
        $builtDll = Join-Path $repoRoot 'build\identity-profile\OSF Identity.dll'
        if ($scale) {
            Copy-Item -LiteralPath $builtDll -Destination $script:Run.path
            $builtDll = Join-Path $script:Run.path 'OSF Identity.dll'
        }
        $expectedHashes['OSF Identity.dll'] = $ProfileHash
        $script:Run.profileHash = $ProfileHash
    } elseif ($RecoveryHash) {
        $builtDll = Join-Path $repoRoot 'build\recovery\OSF Identity.dll'
        if ($expectedHashes['recovery'] -cne $RecoveryHash) { throw '[blocked] Run tools\verify.ps1 -Recovery and use its recovery hash.' }
        $expectedHashes['OSF Identity.dll'] = $RecoveryHash
        $script:Run.recoveryHash = $RecoveryHash
    }
    $binaries = @($builtDll, $observer)
    if ($CityFrames) {
        $frameDll = Join-Path $repoRoot 'build\windows\x64\debug\OSFIdentityFrames.dll'
        $expectedHashes['OSFIdentityFrames.dll'] = $FrameHash
        $binaries += $frameDll
    }
    if ($ManagerSwitch) {
        $probe = Join-Path (Split-Path $observer) 'OSFPortraitProbe.dll'
        $movies = 'OSFIdentityManagerMenu.swf','OSFIdentityManagerMenu_LRG.swf'
        $binaries += $probe
        foreach ($movie in $movies) {
            if ($ReleasePackage) { $expectedHashes[$movie] = $script:Run.release[$movie] }
            $binaries += Join-Path (Split-Path $builtDll) $movie
        }
    }
    if ($AlternateSave) { $binaries += $menuDriver }
    foreach ($binary in $binaries) {
        $name = Split-Path $binary -Leaf
        if (-not $expectedHashes -or -not (Test-Path -LiteralPath $binary -PathType Leaf) -or
            (Get-FileHash -LiteralPath $binary).Hash -cne $expectedHashes[$name]) {
            throw "[blocked] Missing or unverified $name. Run tools\verify.ps1."
        }
    }
    if (-not (Test-Path -LiteralPath $harnessDll -PathType Leaf)) { throw "[blocked] Missing $harnessDll" }
    if (@(Get-GameProcess).Count) { throw '[blocked] Starfield appeared during setup.' }

    # Prepare staged packs before allocating a save or MO2 profile.
    if (-not $ControlForRun) { $payload = @(Get-IdentityPayload) }

    # Prepare isolated per-run state, save directory, MO2 profile, and staged test mod.
    $script:StateRoot = Join-Path $script:Run.path 'state'
    [IO.Directory]::CreateDirectory($script:StateRoot) | Out-Null

    $saveOwner = New-IdentitySaveFolder (Join-Path $script:GameDocuments 'OSFTestingFixture') $script:Run.id
    $script:SaveRoot = $saveOwner.path
    $script:Run.saveCleanup = 'pending'
    $script:Run.saveDirectory = $script:SaveRoot
    if (-not $ControlForRun) {
        $managerConfigBackup = Stash-IdentityManagerConfig
        $script:Run.managerConfigIsolation = if ($managerConfigBackup) { 'stashed' } else { 'absent' }
        $studioDirBackup = Stash-IdentityStudioDir
        $script:Run.studioDirIsolation = if ($studioDirBackup) { 'stashed' } else { 'absent' }
    }

    $testName = 'OSF Identity Testing ' + $script:Run.id
    $script:Config.TestProfile = $testName
    $script:ProfileRoot = Assert-ChildPath (Join-Path $script:Config.MO2 'profiles') (Join-Path $script:Config.MO2 ('profiles\' + $testName))
    $script:HarnessModName = $testName
    $script:AutoLoadModName = $testName
    $stagedModDir = Assert-ChildPath $script:ModRoot (Join-Path $script:ModRoot $testName)

    $sourceProfile = Join-Path $script:Config.MO2 ('profiles\' + $script:Config.SourceProfile)
    if (-not (Test-Path -LiteralPath (Join-Path $sourceProfile 'modlist.txt'))) {
        throw "[blocked] Source MO2 profile missing: $sourceProfile"
    }

    New-TemporaryMO2Directory profiles $script:ProfileRoot
    foreach ($file in Get-ChildItem -LiteralPath $sourceProfile -File) {
        Copy-Item -LiteralPath $file.FullName -Destination $script:ProfileRoot -Force
    }
    Write-JsonFile (Join-Path $script:ProfileRoot '.osf-test-harness.json') @{ harnessRoot = $script:HarnessRoot; scenario = $Scenario }

    New-TemporaryMO2Directory mods $stagedModDir
    $autoLoadSource = Join-Path $script:ModRoot 'Auto Load'
    if (-not (Test-Path -LiteralPath $autoLoadSource)) {
        $fallbackAutoLoad = Join-Path $script:ModRoot 'OSF Testing - Auto Load'
        if (Test-Path -LiteralPath $fallbackAutoLoad) {
            $autoLoadSource = $fallbackAutoLoad
        } else {
            throw "[blocked] Missing required dependency mod: $autoLoadSource"
        }
    }
    Copy-Tree $autoLoadSource $stagedModDir
    if ($PackPortraits) { Add-PortraitDependencies }

    $pluginsDir = Join-Path $stagedModDir 'SFSE\Plugins'
    [IO.Directory]::CreateDirectory($pluginsDir) | Out-Null
    Copy-Item -LiteralPath $harnessDll -Destination $pluginsDir -Force
    Copy-Item -LiteralPath $observer -Destination $pluginsDir
    if ($CityFrames) { Copy-Item -LiteralPath $frameDll -Destination $pluginsDir }
    # Refuse shared overwrite shadowing our staged test DLL or packs.
    foreach ($file in Get-ChildItem -LiteralPath $stagedModDir -Recurse -File) {
        $relative = [IO.Path]::GetRelativePath($stagedModDir, $file.FullName)
        if ($relative -eq 'meta.ini' -or $relative -eq '.osf-temporary-mo2.json') { continue }
        if (Test-Path -LiteralPath (Join-Path $script:Config.MO2 ('overwrite\' + $relative))) {
            throw "[blocked] Shared MO2 overwrite shadows staged test file: $relative"
        }
    }

    $modLines = @(Get-Content -LiteralPath (Join-Path $sourceProfile 'modlist.txt') | ForEach-Object {
        $name = $_.TrimStart('+', '-')
        if ($name -match '^(OSF[ -]|OSFSettings|OSF-UI|CharacterStudio|Auto Load|Suit Protocol(?:\s|$)|Undelayed Launching(?:\s|$))') {
            '-' + $name
        } else {
            $_
        }
    })
    [IO.File]::WriteAllLines((Join-Path $script:ProfileRoot 'modlist.txt'), [string[]](@('+' + $testName) + $modLines), [Text.UTF8Encoding]::new($false))

    $settingsIni = Join-Path $script:ProfileRoot 'settings.ini'
    Set-IniValue $settingsIni 'General' 'LocalSaves' 'false'
    Set-IniValue $settingsIni 'General' 'LocalSettings' 'true'
    Set-IniValue $settingsIni 'custom_overwrites' ($script:Config.Executable.Replace(' ', '%20')) $testName
    $saveRelPath = [IO.Path]::GetRelativePath($script:GameDocuments, $script:SaveRoot) + '\'
    foreach ($iniName in @('Starfield.ini', 'StarfieldCustom.ini')) {
        Set-IniValue (Join-Path $script:ProfileRoot $iniName) 'General' 'sLocalSavePath' $saveRelPath
    }
    Set-IniValue (Join-Path $script:ProfileRoot 'StarfieldCustom.ini') 'Camera' 'bDisableAutoVanityMode' '1'
    if ($PackPortraits -or $ManagerSwitch) {
        # Loose dependency files must override the game's archives.
        Set-IniValue (Join-Path $script:ProfileRoot 'StarfieldCustom.ini') 'Archive' 'bInvalidateOlderFiles' '1'
        Set-IniValue (Join-Path $script:ProfileRoot 'StarfieldCustom.ini') 'Archive' 'sResourceDataDirsFinal' ''
    }
    $prefsIni = Join-Path $script:ProfileRoot 'StarfieldPrefs.ini'
    foreach ($key in @('bSaveOnPause', 'bSaveOnTravel', 'bSaveOnWait', 'bSaveOnRest')) {
        Set-IniValue $prefsIni 'GamePlay' $key '0'
    }
    Set-IniValue $prefsIni 'Display' 'uiFrameGenerationTech' '0'

    $compareArgs = @((Join-Path $PSScriptRoot 'runtime\compare.py'), $snapshotDir)
    if ($AllSaveTypes) { $compareArgs += '--all-saves' }
    if ($ExitSave) { $compareArgs += '--exit-save' }
    if (!$ControlForRun) {
        # Copy pinned baseline fixture save into a per-run fixture folder.
        $seedFixture = $script:FixtureRoot
        $script:FixtureRoot = Join-Path $script:Run.path 'fixture'
        Copy-Tree (Join-Path $seedFixture 'saves') (Join-Path $script:FixtureRoot 'saves')
        Copy-Item -LiteralPath (Join-Path $seedFixture 'fixture.json') -Destination $script:FixtureRoot -Force
        [IO.Directory]::CreateDirectory((Join-Path $script:FixtureRoot 'settings-values')) | Out-Null
    }

    if ($SophiaPreset) {
        Set-IdentityPayload active
        Start-IdentitySession active $true
        Invoke-SophiaReload
        Stop-TestGame
    } elseif ($ManagerSwitch) {
        Set-IdentityPayload active
        $script:Run.managerConfigCase = $ManagerConfigCase
        $managerFixture = New-IdentityManagerFixture $ManagerConfigCase
        Start-IdentitySession active $true
        Invoke-IdentityManagerSwitch $managerFixture
        Stop-TestGame
    } elseif ($portraits) {
        Invoke-IdentityPortraits
    } elseif ($CompatibilityMaster) {
        Invoke-IdentityCompatibility
    } elseif ($CityFrames) {
        Invoke-IdentityCity
    } elseif ($ControlForRun) {
        Invoke-IdentityControl
        $compareArgs += '--control'
    } else {
        # Create the control save with no framework loaded. All later phases
        # observe this same spawned actor, including after a runtime ID remap.
        Start-IdentitySession baseline $false
        $null = Invoke-ConsoleCommand 'tai'
        $null = Invoke-ConsoleCommand '00005986.moveto player'
        $null = Invoke-ConsoleCommand '000059A9.moveto player'
        $null = Invoke-ConsoleCommand 'player.placeatme 000124AD 1 1'
        $first = Get-IdentitySnapshot -Marker 0
        Assert-Test ($first.clones[0].scale -ne 125) 'Fresh clone does not already carry the scale marker'
        $null = Invoke-ConsoleCommand ('{0:X8}.setscale 1.25' -f $first.clones[0].ref)
        Save-IdentitySnapshot
        Assert-Test ($script:Capture.snapshot.clones[0].ref -eq $first.clones[0].ref) 'Marked the summoned clone'
        Save-IdentityGame 'identitybaseline'
        Stop-TestGame
        Set-IdentityFixture 'identitybaseline'

        Set-IdentityPayload active
        Start-IdentitySession active $true
        $identityLogPath = Join-Path $script:Run.logs 'OSF Identity.log'

        $startupLog = Wait-Observed 'OSF Identity startup scan armed' { Read-SharedText $identityLogPath } {
            param($text) $text -and $text.Contains('[PackScanner] startup scan complete; overlay runtime armed')
        } 20

        Assert-IdentityLog $startupLog
        Assert-Test ($startupLog.Contains('[OverlayRuntime] startup apply complete: ready=1 awaitingAVM=6 failed=0')) 'Startup applied all 7 vanilla-valid presets cleanly (1 zero-AVM ready, 6 awaiting AVM, 0 failed)' $null
        Assert-Test ($startupLog.Contains("shadowed by pack='$activePack'") -and
            $startupLog.Contains('reason=alphabetical')) "Sarah winner is $activePack"
        Assert-Test (Test-IdentityRejection $startupLog '00005983.json' 'plugin_not_loaded' 'ExampleHairMod.esm') 'Missing hair plugin rejected'
        Assert-Test (Test-IdentityRejection $startupLog '000124B8.npc' 'headpart_not_found') 'Missing headpart rejected'
        Assert-Test (Test-IdentityRejection $startupLog '000143A0.json' 'texture_not_found') 'Missing direct texture rejected before selection'

        if (-not $optimized) {
            $applyMatches = [regex]::Matches($startupLog, '\[NPCPresetApplicator\] applied preset directly to base=(0x00[0-9A-Fa-f]{6}) avmLayers=(\d+) runtimeFaceFlag=(true|false) faceNPC=0x[0-9A-Fa-f]+->0x[0-9A-Fa-f]+ formChangeFlags=(0x[0-9A-Fa-f]+)->(0x[0-9A-Fa-f]+) changeFlags=(0x[0-9A-Fa-f]+)->(0x[0-9A-Fa-f]+)')
            Assert-Test ($applyMatches.Count -eq 7) "Logged direct preset application for all 7 configured NPCs (actual=$($applyMatches.Count))" $null
            foreach ($m in $applyMatches) {
                $baseHex = $m.Groups[1].Value
                $fBefore = $m.Groups[4].Value
                $fAfter = $m.Groups[5].Value
                $cBefore = $m.Groups[6].Value
                $cAfter = $m.Groups[7].Value
                Assert-Test ($fBefore -eq $fAfter -and $cBefore -eq $cAfter) "Direct apply on $baseHex did not dirty formChangeFlags ($fBefore->$fAfter) or changeFlags ($cBefore->$cAfter)" $null
            }
        }

        # Freeze AI before summoning so actors stay framed and cannot enter combat or block saving.
        $null = Invoke-ConsoleCommand 'tai'
        if ($RecoveryHash) { Invoke-IdentityReentry }
        else { $null = Invoke-ConsoleCommand 'player.placeatme 000143A0 1' }
        $null = Invoke-ConsoleCommand 'player.placeatme 00005638 1'

        if ($optimized) {
            Wait-IdentityFaces
        } else {
            $afterSummonLog = Wait-Observed 'AVM compositing and actor refreshes complete for Sarah, Andreja, CharGen JSON (000143A0), and leveled 15-AVM NPC (000124AD)' {
                Read-SharedText $identityLogPath
            } {
                param($text)
                $text -and
                $text.Contains("face-texture publication barrier cleared for base=0x00005983 pack='$activePack'") -and
                ($text.Contains('refreshed actor ref=0x00005986 base=0x00005983') -or
                    ($RecoveryHash -and $text.Contains('waiting ref=0x00005986 for configuredBase=0x00005983 changed or unloaded, refresh skipped'))) -and
                $text.Contains('face-texture publication barrier cleared for base=0x000059A7') -and
                ($text.Contains('refreshed actor ref=0x000059A9 base=0x000059A7') -or
                    ($RecoveryHash -and $text.Contains('waiting ref=0x000059A9 for configuredBase=0x000059A7 changed or unloaded, refresh skipped'))) -and
                $text.Contains('face-texture publication barrier cleared for base=0x000143A0') -and
                ($text -match "leveled actor inherited preset: ref=0x[0-9A-Fa-f]+ configuredBase=0x000124AD runtimeBase=(0xFF[0-9A-Fa-f]+)") -and
                $text.Contains("face-texture publication barrier cleared for base=0x000124AD pack='03-leveled-npc'") -and
                ($text -match "refreshed actor ref=0x[0-9A-Fa-f]+ base=0xFF[0-9A-Fa-f]+ pack='03-leveled-npc'")
            } 60

            $leveledMatch = [regex]::Match($afterSummonLog, 'leveled actor inherited preset: ref=(0x[0-9A-Fa-f]+) configuredBase=0x000124AD runtimeBase=(0xFF[0-9A-Fa-f]+)')
            Assert-Test $leveledMatch.Success 'Leveled NPC (0x000124AD) inherited preset onto dynamic FFxxxxxx runtime base and completed 15-layer AVM compositing via configured faceNPC' $null
            Assert-Test ($afterSummonLog -match 'submitted \d+ generated face-texture requests for base=0x000124AD layers=15 loadOrderIndex=0x0000') 'Leveled NPC composited on plugin-owned configured base 0x000124AD (loadOrderIndex=0x0000)' $null

            Assert-IdentityLog $afterSummonLog
            Assert-Test (-not $afterSummonLog.Contains('[NativeMainThreadQueue] DROP')) 'No native main-thread queue drops observed' $null

            $refreshMatches = [regex]::Matches($afterSummonLog, '\[OverlayRuntime\] refreshed actor ref=(0x[0-9A-Fa-f]+) base=(0x[0-9A-Fa-f]+) pack=''([^'']+)'' formChangeFlags=(0x[0-9A-Fa-f]+)->(0x[0-9A-Fa-f]+) changeFlags=(0x[0-9A-Fa-f]+)->(0x[0-9A-Fa-f]+)')
            # The recovery transition can unload the companions before publication.
            # Each skipped companion must be observed with its applied face on re-entry.
            $minimum = 4
            if ($RecoveryHash) {
                foreach ($ref in '00005986','000059A9') {
                    if (!$afterSummonLog.Contains("refreshed actor ref=0x$ref ")) { $minimum-- }
                }
            }
            Assert-Test ($refreshMatches.Count -ge $minimum) "Logged actor refreshes after AVM publication (actual=$($refreshMatches.Count))" $null
            foreach ($m in $refreshMatches) {
                $refHex = $m.Groups[1].Value
                $baseHex = $m.Groups[2].Value
                $fBefore = $m.Groups[4].Value
                $fAfter = $m.Groups[5].Value
                $cBefore = $m.Groups[6].Value
                $cAfter = $m.Groups[7].Value
                Assert-Test ($fBefore -eq $fAfter -and $cBefore -eq $cAfter) "RefreshAppearance on $refHex ($baseHex) did not dirty formChangeFlags ($fBefore->$fAfter) or changeFlags ($cBefore->$cAfter)" $null
            }
        }

        Save-IdentitySnapshot
        $clone = $script:Capture.snapshot.clones[0]
        $firstRef = '0x{0:X8}' -f $clone.ref
        $firstBase = '0x{0:X8}' -f $clone.base
        if (-not $optimized) {
            Assert-Test ((Get-IdentityClonePairs $afterSummonLog)[$firstRef] -eq $firstBase) 'Refresh matched the saved clone'
        }
        if (-not $SkipRevertCheck) {
            if ($Lifecycle) { Test-IdentityRefusedLoad }
            Save-IdentityGame 'osfidentitytest'
            Assert-IdentityResumed 'save'
            if ($AllSaveTypes) {
                $script:Capture.extraSaves = @{}
                foreach ($kind in 'quick','auto') {
                    $script:Capture.extraSaves[$kind] = Save-IdentitySlot $kind
                    Write-JsonFile (Join-Path $snapshotDir 'active.json') $script:Capture
                    Assert-IdentityResumed $kind
                }
            }
        }

        if ($Lifecycle) { Invoke-IdentityReloads }

        # Teleport to New Atlantis Lodge for natural indoor lighting and capture Sarah (plugin-owned + bold AVM)
        # alongside a second leveled Star Wars NPC clone (000124AD -> second FFxxxxxx, exercising the kReady fast-path).
        $initialState = Get-GameState
        $null = Invoke-ConsoleCommand 'coc CityNewAtlantisLodgeInt'
        $lodgeState = Wait-Observed 'New Atlantis Lodge interior loaded' { Get-GameState } {
            param($s) $s -and -not $s.snapshotStale -and $s.loaded -and $s.cellFormId -ne $initialState.cellFormId -and $s.menus.Count -eq 0
        } 45
        Start-Sleep -Seconds 2

        $inv = [Globalization.CultureInfo]::InvariantCulture
        $px = [double]$lodgeState.position.x
        $py = [double]$lodgeState.position.y
        $pz = [double]$lodgeState.position.z
        $floorZ = $pz.ToString('F3', $inv)

        function Place-ActorAt([string]$RefHex, [double]$X, [double]$Y, [double]$Yaw) {
            $null = Invoke-ConsoleCommand "prid $RefHex"
            $null = Invoke-ConsoleCommand ('setpos x ' + $X.ToString('F3', $inv))
            $null = Invoke-ConsoleCommand ('setpos y ' + $Y.ToString('F3', $inv))
            $null = Invoke-ConsoleCommand "setpos z $floorZ"
            $null = Invoke-ConsoleCommand ('setangle z ' + $Yaw.ToString('F0', $inv))
        }

        $null = Invoke-ConsoleCommand '00005986.moveto player'
        $null = Invoke-ConsoleCommand ('player.setpos x ' + ($px - 1.25).ToString('F3', $inv))
        $null = Invoke-ConsoleCommand ('player.setpos y ' + ($py + 0.55).ToString('F3', $inv))
        $null = Invoke-ConsoleCommand "player.setpos z $floorZ"
        $null = Invoke-ConsoleCommand 'player.setangle z 90'
        Start-Sleep -Milliseconds 300
        $null = Invoke-ConsoleCommand 'player.placeatme 000124AD 1'

        $null = Invoke-ConsoleCommand ('player.setpos x ' + $px.ToString('F3', $inv))
        $null = Invoke-ConsoleCommand ('player.setpos y ' + $py.ToString('F3', $inv))
        $null = Invoke-ConsoleCommand "player.setpos z $floorZ"
        $null = Invoke-ConsoleCommand 'player.setangle x 0'
        $null = Invoke-ConsoleCommand 'player.setangle z 270'

        if ($optimized -or $Lifecycle) {
            Assert-IdentityLodgeClone $firstRef $firstBase
        } else {
            $afterLodgeLog = Wait-Observed 'Leveled Star Wars NPC Clone 2 refreshed via kReady fast-path in Lodge' {
                Read-SharedText $identityLogPath
            } {
                param($text)
                $pairs = Get-IdentityClonePairs $text
                $pairs[$firstRef] -eq $firstBase -and @($pairs.Keys | Where-Object {
                    $_ -ne $firstRef -and $pairs[$_] -ne $firstBase
                }).Count -gt 0
            } 30

            $compositeCount124AD = [regex]::Matches($afterLodgeLog, 'submitted \d+ generated face-texture requests for base=0x000124AD').Count
            Assert-Test ($compositeCount124AD -eq 1) "Configured leveled template 0x000124AD composited exactly once across 2 clones (actual=$compositeCount124AD)" $null
            Assert-IdentityLog $afterLodgeLog
        }

        Place-ActorAt '00005986' ($px - 1.25) ($py + 0.05) 90
        Start-Sleep -Seconds 2
        $null = Save-Capture 'active-avm-closeup'
        if ($ProfileHash) { Save-IdentityProfile }
        if ($ExitSave) {
            # Use the same marked actor and companions as the other save types.
            Invoke-IdentityReload 'before-exit' 'qload' 1
        }
        if ($Lifecycle) { Invoke-IdentityMenu }

        $activeLog = Read-SharedText $identityLogPath
        Copy-Item -LiteralPath $identityLogPath -Destination (Join-Path $script:Run.path 'active.log')
        Assert-IdentityLog $activeLog
        Stop-TestGame

        if ($SkipRevertCheck) {
            $compareArgs += '--apply-only'
        } else {
            Set-IdentityFixture 'osfidentitytest'
            $fixtures = [ordered]@{named=$script:FixtureRoot}
            if ($AllSaveTypes) {
                foreach ($kind in 'quick','auto','exit') {
                    if ($kind -eq 'exit' -and !$ExitSave) { continue }
                    $slot = $script:Capture.extraSaves[$kind]
                    Set-IdentityFixture $slot.name $slot.sha256 $kind
                    $fixtures[$kind] = $script:FixtureRoot
                }
            }
            foreach ($phase in @('fallback','removed','uninstalled')) {
                Set-IdentityPayload $phase
                foreach ($kind in $fixtures.Keys) {
                    $script:FixtureRoot = $fixtures[$kind]
                    $captureName = if ($kind -eq 'named') { $phase } else { "$kind-$phase" }
                    Start-IdentitySession $phase ($phase -ne 'uninstalled') $captureName
                    $null = Invoke-ConsoleCommand 'tai'
                    if ($phase -eq 'fallback' -and $optimized) {
                        Wait-IdentityFaces -SarahOnly
                        Assert-Test ((Read-SharedText $identityLogPath).Contains('ready=0 awaitingAVM=1 failed=0')) 'Only Sarah has a fallback'
                    } elseif ($phase -eq 'fallback') {
                        $null = Wait-Observed 'Fallback pack published for Sarah' { Read-SharedText $identityLogPath } {
                            param($text)
                            $text.Contains('ready=0 awaitingAVM=1 failed=0') -and
                            $text.Contains("face-texture publication barrier cleared for base=0x00005983 pack='$fallbackPack'") -and
                            $text.Contains('refreshed actor ref=0x00005986 base=0x00005983')
                        } 60
                    }
                    Save-IdentitySnapshot
                    if ($phase -ne 'uninstalled') {
                        $log = Read-SharedText $identityLogPath
                        Copy-Item -LiteralPath $identityLogPath -Destination (Join-Path $script:Run.path "$captureName.log")
                        Assert-IdentityLog $log
                        if ($phase -eq 'removed') {
                            Assert-Test ($log.Contains('[PackScanner] startup scan found no active assignments; overlay runtime armed for Studio/Manager')) 'No active packs'
                        }
                    }
                    Stop-TestGame
                }
            }
        }
    }

    if ($SophiaPreset) {
        $outcome = 'passed'
        $message = 'Sophia kept the preset and attached hair across same-save, cross-save and cell re-entry checks.'
    } elseif ($ManagerSwitch) {
        $outcome = 'passed'
        $message = 'Manager switching matched the live NPC records. Scrolling, filtering, pack order and action feedback passed.'
    } elseif ($portraits) {
        $outcome = 'passed'
        $message = "$($portraitTargets.Count) vanilla and replacement pairs captured. Live face values matched the presets. Review PNGs for visual quality."
    } elseif ($CompatibilityMaster) {
        $outcome = 'passed'
        $message = 'Verified small and medium masters, custom race and replacement semantics.'
    } elseif ($CityFrames) {
        $outcome = 'passed'
        $message = "Neon Core with Identity $CityFrames. Captured ambient, spawn and crowded frames."
    } else {
        $json = & python @compareArgs
        $comparisonCode = $LASTEXITCODE
        $comparison = $json -join [Environment]::NewLine | ConvertFrom-Json -AsHashtable
        Write-JsonFile (Join-Path $script:Run.path 'comparison.json') $comparison
        $script:Run.appearanceComparison = $comparison
        if ($comparisonCode -eq 2) { throw "[blocked] Incomplete comparison: $($comparison.error)" }
        $mismatches = @($comparison.checks | Where-Object { -not $_.passed } | ForEach-Object { "$($_.phase)/$($_.target)" })
        if ($Lifecycle) {
            if (!$comparison.ContainsKey('lifecycle')) { throw '[blocked] Missing lifecycle results.' }
            $mismatches += @($comparison.lifecycle.Keys | Where-Object { !$comparison.lifecycle[$_] })
        }
        Assert-Test ($comparisonCode -eq 0 -and $comparison.outcome -eq 'passed') "Appearance comparison. Mismatches [$($mismatches -join ', ')]" $comparison
        $outcome = 'passed'
        $message = if ($ControlForRun) { 'Control matched baseline before and after reloading without Identity.' }
            elseif ($SkipRevertCheck) { 'Baseline and application passed. Fallback, removal and uninstall skipped by request.' }
            elseif ($ExitSave) { 'Fallback, pack removal and uninstall passed for named, quick, auto and exit saves.' }
            elseif ($AllSaveTypes) { 'Application and all three reload scenarios passed for named saves, quicksaves and autosaves.' }
            else { 'Baseline, application, fallback, pack removal and framework removal passed.' }
    }
    $exitCode = 0
} catch {
    $message = $_.Exception.Message
    if ($message.StartsWith('[failed]')) { $outcome = 'failed'; $exitCode = 1 }
    Write-Warning $_.ScriptStackTrace
    try {
        if ($script:Session -and (Get-OwnedGame) -and $script:Capture.identity) {
            Copy-Item -LiteralPath (Join-Path $script:Run.logs 'OSF Identity.log') -Destination (Join-Path $script:Run.path 'failure-identity.log')
        }
    } catch { Write-Warning "Identity log unavailable. $_" }
    try { if ($script:Session -and (Get-OwnedGame)) { $null = Save-Capture 'failure' } } catch { Write-Warning "Failure capture unavailable: $_" }
} finally {
    try {
        if ($managerFixture -and $managerFixture.lock) { $managerFixture.lock.Dispose() }
        $stopped = $true
        try { if ($script:Session) { Stop-TestGame } } catch {
            $stopped = $false
            $message += " | shutdown: $_"
            $outcome = 'blocked'
            $exitCode = 2
        }
        if ($saveOwner) {
            try {
                if (-not $stopped) { throw 'Session shutdown failed.' }
                Remove-IdentitySaveFolder $saveOwner
                $script:Run.saveCleanup = 'removed'
            } catch {
                $script:Run.saveCleanup = 'retained'
                $message += " | save cleanup: $_"
                $outcome = 'blocked'
                $exitCode = 2
            }
        }
        if ($managerConfigBackup -or ($ManagerSwitch -and $script:Run -and $script:Run.ContainsKey('managerConfigIsolation'))) {
            try {
                if (-not $stopped) { throw 'Session shutdown failed.' }
                if ($managerConfigBackup) {
                    Restore-IdentityManagerConfig $managerConfigBackup
                } else {
                    if (@(Get-GameProcess).Count) { throw 'A game is still running.' }
                    $path = Assert-ChildPath $script:GameDocuments (Join-Path $script:GameDocuments 'SFSE\OSFIdentity\manager.json')
                    if (Test-Path -LiteralPath $path -PathType Leaf) { Remove-Item -LiteralPath $path -ErrorAction Stop }
                }
                $script:Run.managerConfigIsolation = 'restored'
            } catch {
                $script:Run.managerConfigIsolation = 'retained-backup'
                $message += " | manager config restore: $_"
                if ($managerConfigBackup) { $message += " (backup: $($managerConfigBackup.sibling))" }
                $outcome = 'blocked'
                $exitCode = 2
            }
        }
        if ($studioDirBackup -or ($script:Run -and $script:Run.ContainsKey('studioDirIsolation'))) {
            try {
                if (-not $stopped) { throw 'Session shutdown failed.' }
                if ($studioDirBackup) {
                    Restore-IdentityStudioDir $studioDirBackup
                } else {
                    if (@(Get-GameProcess).Count) { throw 'A game is still running.' }
                    $path = Assert-ChildPath $script:GameDocuments (Join-Path $script:GameDocuments 'SFSE\OSFIdentity\Studio')
                    if (Test-Path -LiteralPath $path -PathType Container) { Remove-Item -LiteralPath $path -Recurse -Force -ErrorAction Stop }
                }
                $script:Run.studioDirIsolation = 'restored'
            } catch {
                $script:Run.studioDirIsolation = 'retained-backup'
                $message += " | Studio restore: $_"
                if ($studioDirBackup) { $message += " (backup: $($studioDirBackup.sibling))" }
                $outcome = 'blocked'
                $exitCode = 2
            }
        }
        if ($script:Run) {
            Finish-RunArtifacts $outcome $message
            $report = Join-Path $script:Run.path 'report.md'
            if ($script:Run.ContainsKey('temporaryCleanup') -and $script:Run.temporaryCleanup.status -ne 'removed') {
                $script:Run.outcome = 'blocked'
                $script:Run.message = "$message | MO2 cleanup incomplete"
                Write-JsonFile (Join-Path $script:Run.path 'result.json') $script:Run
                $content = [IO.File]::ReadAllText($report).Replace("**$outcome** — $message", "**blocked** — $($script:Run.message)")
                [IO.File]::WriteAllText($report, $content)
                $exitCode = 2
            }
            if ($script:Run.ContainsKey('appearanceComparison')) {
                $rows = @(
                    ''
                    '## Appearance comparison'
                    ''
                    if ($ControlForRun) { "No Identity or packs. Control for $ControlForRun." }
                    else { "Sarah's expected active pack is $activePack. Her expected fallback is $fallbackPack." }
                    ''
                    '[Expected and observed fields](comparison.json) · [Raw captures](appearances/)'
                    ''
                    '| Phase | Target | Result | Fields changed from baseline |'
                    '| --- | --- | --- | --- |'
                    foreach ($check in $comparison.checks) {
                        $status = if ($check.passed) { 'Pass' } else { 'Fail' }
                        "| $($check.phase) | $($check.target) | $status | $($check.detail.changedFields -join ', ') |"
                    }
                    foreach ($skipped in $comparison.skipped) { "| $skipped | All | Skipped | |" }
                    if ($comparison.ContainsKey('lifecycle')) {
                        ''
                        '## Same-process checks'
                        ''
                        foreach ($test in $comparison.lifecycle.Keys) {
                            $status = if ($comparison.lifecycle[$test]) { 'Pass' } else { 'Fail' }
                            "- $test — $status"
                        }
                    }
                )
                Add-Content -LiteralPath $report -Value $rows
            }
            if ($ProfileHash -and !$scale -and $exitCode -eq 0) {
                try {
                    & python -B (Join-Path $script:Run.path 'runtime\performance.py') $script:Run.path
                    if ($LASTEXITCODE) { throw 'Incomplete performance capture. See performance.json.' }
                    Add-Content -LiteralPath $report -Value "`n[Active process timings](performance.md) · [Timeline](trace.json)"
                } catch {
                    $exitCode = 2
                    $script:Run.outcome = 'blocked'
                    $script:Run.message = "Performance scoring blocked. $_"
                    Write-JsonFile (Join-Path $script:Run.path 'result.json') $script:Run
                    $content = [IO.File]::ReadAllText($report).Replace("**$outcome** — $message", "**blocked** — $($script:Run.message)")
                    [IO.File]::WriteAllText($report, $content)
                    Write-Warning $script:Run.message
                }
            }
        }
    } finally {
        if ($lock) { $lock.Dispose() }
    }
}

exit $exitCode
